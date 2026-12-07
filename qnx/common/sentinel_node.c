#define _POSIX_C_SOURCE 200809L
#define _QNX_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <inttypes.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <stdatomic.h>
#include <time.h>
#include <unistd.h>
#include <semaphore.h>
#include <dirent.h>
#include <signal.h>
#include <ctype.h>

#include "sentinel_protocol.h"
#include "sentinel_trace.h"

#define START_DELAY_NS              500000000ULL
#define MONITOR_IDLE_NS             200000ULL
#define MONITOR_BATCH_MAX           64u
#define DEFAULT_INIT_TIMEOUT_NS     15000000000ULL
#define DEFAULT_MON_ACK_TIMEOUT_NS  15000000000ULL
/*
 * Watchdog grace period added to max(expected_duration_ns, stall_end_ns)
 * so normal completion and post-stall draining never false-trigger while
 * a crashed injector is bounded on CLOCK_MONOTONIC.
 */
#define DEFAULT_WATCHDOG_GRACE_NS   5000000000ULL

_Static_assert(sizeof(sentinel_trace_header_t) == 48,
               "Trace header ABI mismatch");
_Static_assert(sizeof(sentinel_trace_record_t) == 24,
               "Trace record ABI mismatch");

typedef struct {
    uint32_t trace_seq;
    uint32_t offer_seq;
    uint64_t scheduled_ns;
    uint64_t offer_ns;
    uint64_t lateness_ns;
    uint32_t enqueued;
} injector_row_t;

typedef struct {
    uint32_t trace_seq;
    uint32_t offer_seq;
    uint64_t offer_ns;
    uint64_t examine_ns;
    uint64_t latency_ns;
    uint16_t can_id;
    uint8_t alert;
} monitor_row_t;

typedef struct {
    const char *trace_path;
    const char *log_path;
    uint64_t init_delay_ns;
    int fail_before_pub;
    int has_fail_after_pub;
    uint32_t fail_after_pub_frames;
} injector_opts_t;

typedef struct {
    const char *log_path;
    uint64_t stall_start_ns;
    uint64_t stall_duration_ns;
    uint64_t init_timeout_ns;
    uint64_t watchdog_grace_ns;
    int has_abort_after;
    size_t abort_after;
} monitor_opts_t;

static uint64_t add_u64_sat(uint64_t a, uint64_t b)
{
    if (UINT64_MAX - a < b)
        return UINT64_MAX;
    return a + b;
}

static int monotonic_ns(uint64_t *result)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return -1;

    *result = (uint64_t)ts.tv_sec * 1000000000ULL
            + (uint64_t)ts.tv_nsec;

    return 0;
}

static void ns_to_timespec(uint64_t ns, struct timespec *ts)
{
    ts->tv_sec = (time_t)(ns / 1000000000ULL);
    ts->tv_nsec = (long)(ns % 1000000000ULL);
}

static int sleep_ns(uint64_t ns)
{
    struct timespec req;

    ns_to_timespec(ns, &req);

    while (nanosleep(&req, &req) != 0) {
        if (errno != EINTR)
            return -1;
    }

    return 0;
}

static int wait_until(uint64_t target_ns)
{
    for (;;) {
        uint64_t now;

        if (monotonic_ns(&now) != 0)
            return -1;

        if (now >= target_ns)
            return 0;

        uint64_t remaining = target_ns - now;

        if (remaining > 200000ULL)
            remaining = 200000ULL;

        if (sleep_ns(remaining) != 0)
            return -1;
    }
}

static int load_trace(
    const char *path,
    sentinel_trace_header_t *header,
    sentinel_trace_record_t **records)
{
    FILE *fp = fopen(path, "rb");

    if (fp == NULL) {
        perror("trace fopen");
        return -1;
    }

    if (fread(header, sizeof(*header), 1, fp) != 1) {
        fprintf(stderr, "Invalid trace header\n");
        fclose(fp);
        return -1;
    }

    if (memcmp(header->magic, SENTINEL_TRACE_MAGIC, 8) != 0 ||
        header->version != SENTINEL_TRACE_VERSION ||
        header->header_size != sizeof(*header) ||
        header->record_size != sizeof(sentinel_trace_record_t) ||
        header->flags != 0 ||
        header->record_count == 0 ||
        header->record_count > UINT32_MAX) {
        fprintf(stderr, "Trace header validation failed\n");
        fclose(fp);
        return -1;
    }

    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return -1;
    }

    long file_size = ftell(fp);
    uint64_t expected_size = sizeof(*header)
        + header->record_count * sizeof(sentinel_trace_record_t);

    if (file_size < 0 || (uint64_t)file_size != expected_size) {
        fprintf(stderr, "Trace file size mismatch\n");
        fclose(fp);
        return -1;
    }

    if (fseek(fp, (long)sizeof(*header), SEEK_SET) != 0) {
        fclose(fp);
        return -1;
    }

    *records = calloc((size_t)header->record_count, sizeof(**records));

    if (*records == NULL) {
        perror("trace allocation");
        fclose(fp);
        return -1;
    }

    size_t count = (size_t)header->record_count;

    if (fread(*records, sizeof(**records), count, fp) != count) {
        fprintf(stderr, "Incomplete trace records\n");
        free(*records);
        *records = NULL;
        fclose(fp);
        return -1;
    }

    fclose(fp);

    for (size_t i = 0; i < count; ++i) {
        sentinel_trace_record_t *r = &(*records)[i];

        if (r->can_id > 0x7FF || r->dlc > 8 || r->flags != 0 ||
            r->scheduled_ns > header->duration_ns ||
            (i == 0 && r->scheduled_ns != 0) ||
            (i > 0 &&
             r->scheduled_ns < (*records)[i - 1].scheduled_ns)) {
            fprintf(stderr, "Invalid trace record at index %zu\n", i);
            free(*records);
            *records = NULL;
            return -1;
        }
    }

    return 0;
}

static int write_injector_log(
    const char *path,
    const injector_row_t *rows,
    size_t count)
{
    FILE *fp = fopen(path, "w");

    if (fp == NULL) {
        perror("injector log");
        return -1;
    }

    fprintf(fp,
        "trace_seq,offer_seq,scheduled_ns,offer_ns,lateness_ns,enqueued\n");

    for (size_t i = 0; i < count; ++i) {
        fprintf(fp, "%u,%u,%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%u\n",
            rows[i].trace_seq, rows[i].offer_seq,
            rows[i].scheduled_ns, rows[i].offer_ns,
            rows[i].lateness_ns, rows[i].enqueued);
    }

    if (ferror(fp)) {
        fprintf(stderr, "Error writing injector log\n");
        fclose(fp);
        return -1;
    }

    return fclose(fp);
}

static int write_monitor_log(
    const char *path,
    const monitor_row_t *rows,
    size_t count)
{
    FILE *fp = fopen(path, "w");

    if (fp == NULL) {
        perror("monitor log");
        return -1;
    }

    fprintf(fp,
        "trace_seq,offer_seq,t_offer_ns,t_examine_ns,"
        "service_latency_ns,can_id,alert\n");

    for (size_t i = 0; i < count; ++i) {
        fprintf(fp, "%u,%u,%" PRIu64 ",%" PRIu64 ",%" PRIu64
                     ",0x%03X,%u\n",
            rows[i].trace_seq, rows[i].offer_seq,
            rows[i].offer_ns, rows[i].examine_ns,
            rows[i].latency_ns, rows[i].can_id, rows[i].alert);
    }

    if (ferror(fp)) {
        fprintf(stderr, "Error writing monitor log\n");
        fclose(fp);
        return -1;
    }

    return fclose(fp);
}

static int allowed_can_id(uint16_t id)
{
    return id == 0x100 || id == 0x101 ||
           id == 0x102 || id == 0x103;
}

static int publish_init_once(sem_t *init_sem, int *readiness_published)
{
    if (*readiness_published)
        return 0;
    if (init_sem == SEM_FAILED)
        return -1;
    if (sem_post(init_sem) != 0) {
        perror("injector sem_post");
        return -1;
    }
    *readiness_published = 1;
    return 0;
}

static int run_injector(const injector_opts_t *opts)
{
    sentinel_trace_header_t trace_header;
    sentinel_trace_record_t *records = NULL;
    sentinel_ring_t *ring = MAP_FAILED;
    injector_row_t *rows = NULL;
    sem_t *init_sem = SEM_FAILED;
    int fd = -1;
    int ring_atomics_ready = 0;
    int readiness_published = 0;

    if (load_trace(opts->trace_path, &trace_header, &records) != 0)
        return 1;

    size_t count = (size_t)trace_header.record_count;
    rows = calloc(count, sizeof(*rows));

    if (rows == NULL) {
        perror("injector log allocation");
        free(records);
        return 1;
    }

    init_sem = sem_open(SENTINEL_INIT_SEM_NAME, O_CREAT | O_EXCL, 0600, 0);
    if (init_sem == SEM_FAILED) {
        perror("injector sem_open");
        fprintf(stderr,
            "Refusing to unlink an existing initialization semaphore.\n");
        goto fail;
    }

    fd = shm_open(SENTINEL_SHM_NAME, O_CREAT | O_EXCL | O_RDWR, 0600);
    if (fd < 0) {
        perror("injector shm_open");
        fprintf(stderr,
            "Refusing to unlink an existing shared-memory object.\n");
        /* Only unlink the semaphore we just exclusively created above. */
        sem_close(init_sem);
        init_sem = SEM_FAILED;
        sem_unlink(SENTINEL_INIT_SEM_NAME);
        goto fail;
    }

    if (ftruncate(fd, (off_t)sizeof(sentinel_ring_t)) != 0) {
        perror("injector ftruncate");
        goto fail;
    }

    ring = mmap(NULL, sizeof(*ring), PROT_READ | PROT_WRITE,
                MAP_SHARED, fd, 0);

    if (ring == MAP_FAILED) {
        perror("injector mmap");
        goto fail;
    }

    memset(ring, 0, sizeof(*ring));

    ring->header.magic = SENTINEL_MAGIC;
    ring->header.abi_version = SENTINEL_ABI_VERSION;
    ring->header.header_size = sizeof(sentinel_ring_header_t);
    ring->header.frame_size = sizeof(sentinel_frame_t);
    ring->header.capacity = SENTINEL_RING_CAPACITY;
    ring->header.layout_tag = SENTINEL_LAYOUT_TAG;
    ring->header.expected_duration_ns = trace_header.duration_ns;
    ring->header.generation = 1;
    ring->header.creator_pid = (uint32_t)getpid();

    atomic_init(&ring->header.state, SENTINEL_STATE_INITIALIZING);
    atomic_init(&ring->header.head, 0);
    atomic_init(&ring->header.tail, 0);
    atomic_init(&ring->header.producer_attempted, 0);
    atomic_init(&ring->header.producer_enqueued, 0);
    atomic_init(&ring->header.producer_dropped, 0);
    atomic_init(&ring->header.producer_done, 0);
    atomic_init(&ring->header.pulse_send_failures, 0);
    atomic_init(&ring->header.monitor_consumed, 0);
    atomic_init(&ring->header.monitor_done, SENTINEL_MON_ACK_PENDING);

    if (!atomic_is_lock_free(&ring->header.state) ||
        !atomic_is_lock_free(&ring->header.head) ||
        !atomic_is_lock_free(&ring->header.tail) ||
        !atomic_is_lock_free(&ring->header.producer_done) ||
        !atomic_is_lock_free(&ring->header.monitor_done)) {
        fprintf(stderr, "Shared atomics are not lock-free\n");
        goto fail;
    }

    ring_atomics_ready = 1;

    if (opts->init_delay_ns > 0) {
        printf("INJECTOR: delaying initialization by %" PRIu64 " ns\n",
               opts->init_delay_ns);
        fflush(stdout);
        if (sleep_ns(opts->init_delay_ns) != 0)
            goto fail;
    }

    if (opts->fail_before_pub) {
        fprintf(stderr,
            "INJECTOR: simulated failure before readiness publication\n");
        goto fail;
    }

    uint64_t now;
    if (monotonic_ns(&now) != 0)
        goto fail;

    uint64_t start_ns = now + START_DELAY_NS;

    ring->header.run_id = start_ns ^ ((uint64_t)getpid() << 32);
    ring->header.run_start_mono_ns = start_ns;

    atomic_store_explicit(&ring->header.state,
                          SENTINEL_STATE_READY, memory_order_release);

    if (publish_init_once(init_sem, &readiness_published) != 0)
        goto fail;

    printf("INJECTOR: shared ring ready; %zu trace records\n", count);
    fflush(stdout);

    if (opts->has_fail_after_pub && opts->fail_after_pub_frames == 0) {
        fprintf(stderr,
            "INJECTOR: simulated failure immediately after publication\n");
        goto fail;
    }

    if (wait_until(start_ns) != 0)
        goto fail;

    atomic_store_explicit(&ring->header.state,
                          SENTINEL_STATE_RUNNING, memory_order_release);

    for (size_t i = 0; i < count; ++i) {
        if (opts->has_fail_after_pub &&
            i >= opts->fail_after_pub_frames) {
            fprintf(stderr,
                "INJECTOR: simulated failure after %zu frames\n", i);
            goto fail;
        }

        sentinel_trace_record_t *src = &records[i];
        uint64_t due_ns = start_ns + src->scheduled_ns;

        if (wait_until(due_ns) != 0)
            goto fail;

        uint64_t offer_abs;

        if (monotonic_ns(&offer_abs) != 0 || offer_abs < due_ns) {
            fprintf(stderr, "Injector timestamp error\n");
            goto fail;
        }

        uint64_t offer_rel = offer_abs - start_ns;

        sentinel_frame_t frame = {0};
        frame.trace_seq = (uint32_t)i;
        frame.offer_seq = (uint32_t)i;
        frame.t_offer_ns = offer_rel;
        frame.can_id = src->can_id;
        frame.dlc = src->dlc;
        frame.flags = src->flags;
        memcpy(frame.data, src->data, 8);

        atomic_fetch_add_explicit(
            &ring->header.producer_attempted, 1, memory_order_relaxed);

        int inserted = sentinel_ring_try_push(ring, &frame);

        if (inserted) {
            atomic_fetch_add_explicit(
                &ring->header.producer_enqueued, 1, memory_order_relaxed);
        } else {
            atomic_fetch_add_explicit(
                &ring->header.producer_dropped, 1, memory_order_relaxed);
        }

        rows[i].trace_seq = (uint32_t)i;
        rows[i].offer_seq = (uint32_t)i;
        rows[i].scheduled_ns = src->scheduled_ns;
        rows[i].offer_ns = offer_rel;
        rows[i].lateness_ns = offer_rel - src->scheduled_ns;
        rows[i].enqueued = (uint32_t)inserted;
    }

    if (monotonic_ns(&ring->header.run_end_mono_ns) != 0)
        goto fail;

    atomic_store_explicit(&ring->header.producer_done, 1,
                          memory_order_release);
    atomic_store_explicit(&ring->header.state,
                          SENTINEL_STATE_STOPPING, memory_order_release);

    int log_ok = write_injector_log(opts->log_path, rows, count) == 0;

    printf("INJECTOR: trace completed; waiting for monitor\n");
    fflush(stdout);

    uint64_t ack_now;
    if (monotonic_ns(&ack_now) != 0)
        goto fail;

    uint64_t ack_deadline = add_u64_sat(ack_now, DEFAULT_MON_ACK_TIMEOUT_NS);
    uint32_t ack_state = SENTINEL_MON_ACK_PENDING;

    for (;;) {
        ack_state = atomic_load_explicit(&ring->header.monitor_done,
                                         memory_order_acquire);
        if (ack_state != SENTINEL_MON_ACK_PENDING)
            break;

        if (monotonic_ns(&ack_now) != 0 || ack_now >= ack_deadline)
            break;

        sleep_ns(1000000ULL);
    }

    if (ack_state == SENTINEL_MON_ACK_PENDING) {
        fprintf(stderr,
            "INJECTOR: monitor acknowledgement timeout; retaining shared objects.\n");
        goto fail;
    }

    if (ack_state != SENTINEL_MON_ACK_DONE) {
        fprintf(stderr,
            "INJECTOR: monitor reported failure (ack=%u); retaining shared objects.\n",
            ack_state);
        goto fail;
    }

    uint32_t attempted = atomic_load(&ring->header.producer_attempted);
    uint32_t enqueued = atomic_load(&ring->header.producer_enqueued);
    uint32_t dropped = atomic_load(&ring->header.producer_dropped);
    uint32_t consumed = atomic_load(&ring->header.monitor_consumed);

    int reconciled =
        attempted == enqueued + dropped && enqueued == consumed;

    if (!reconciled || !log_ok) {
        fprintf(stderr,
            "INJECTOR: post-run reconciliation/log failure; retaining shared objects.\n");
        goto fail;
    }

    atomic_store_explicit(&ring->header.state,
                          SENTINEL_STATE_FINISHED, memory_order_release);

    printf("INJECTOR: attempted=%u enqueued=%u dropped=%u consumed=%u\n",
           attempted, enqueued, dropped, consumed);
    printf("INJECTOR: accounting PASS\n");

    munmap(ring, sizeof(*ring));
    close(fd);
    shm_unlink(SENTINEL_SHM_NAME);

    sem_close(init_sem);
    sem_unlink(SENTINEL_INIT_SEM_NAME);

    free(rows);
    free(records);

    return 0;

fail:
    if (ring != MAP_FAILED && ring_atomics_ready) {
        atomic_store_explicit(&ring->header.state, SENTINEL_STATE_ERROR,
                              memory_order_release);
        if (!readiness_published) {
            publish_init_once(init_sem, &readiness_published);
        } else {
            atomic_store_explicit(&ring->header.producer_done, 1,
                                  memory_order_release);
        }
    }

    if (ring != MAP_FAILED)
        munmap(ring, sizeof(*ring));

    if (fd >= 0)
        close(fd);

    if (init_sem != SEM_FAILED)
        sem_close(init_sem);

    /* Do not automatically unlink objects after an abnormal run. */
    free(rows);
    free(records);

    return 1;
}

static int run_monitor(const monitor_opts_t *opts)
{
    int fd = -1;
    sem_t *init_sem = SEM_FAILED;
    struct stat st;
    uint64_t wait_start_ns;

    if (monotonic_ns(&wait_start_ns) != 0)
        return 1;

    uint64_t init_deadline_ns =
        add_u64_sat(wait_start_ns, opts->init_timeout_ns);

    printf("MONITOR: waiting for initialization semaphore\n");
    fflush(stdout);

    for (;;) {
        init_sem = sem_open(SENTINEL_INIT_SEM_NAME, 0);
        if (init_sem != SEM_FAILED)
            break;

        if (errno != ENOENT) {
            perror("monitor sem_open");
            return 1;
        }

        uint64_t now;
        if (monotonic_ns(&now) != 0)
            return 1;

        if (now >= init_deadline_ns) {
            fprintf(stderr,
                "MONITOR: initialization semaphore did not appear within timeout\n");
            return 1;
        }

        uint64_t rem = init_deadline_ns - now;
        if (rem > 10000000ULL)
            rem = 10000000ULL;

        if (sleep_ns(rem) != 0)
            return 1;
    }

    struct timespec abs_deadline;
    ns_to_timespec(init_deadline_ns, &abs_deadline);

    while (sem_timedwait_monotonic(init_sem, &abs_deadline) != 0) {
        if (errno == EINTR)
            continue;
        if (errno == ETIMEDOUT) {
            fprintf(stderr, "MONITOR: initialization handshake timed out\n");
        } else {
            perror("monitor sem_timedwait_monotonic");
        }
        sem_close(init_sem);
        return 1;
    }

    sem_close(init_sem);
    init_sem = SEM_FAILED;

    fd = shm_open(SENTINEL_SHM_NAME, O_RDWR, 0);
    if (fd < 0) {
        perror("monitor shm_open");
        return 1;
    }

    if (fstat(fd, &st) != 0 ||
        (uint64_t)st.st_size != sizeof(sentinel_ring_t)) {
        fprintf(stderr, "MONITOR: shared-memory size mismatch\n");
        close(fd);
        return 1;
    }

    sentinel_ring_t *ring = mmap(
        NULL, sizeof(*ring), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);

    if (ring == MAP_FAILED) {
        perror("monitor mmap");
        close(fd);
        return 1;
    }

    if (ring->header.magic != SENTINEL_MAGIC ||
        ring->header.abi_version != SENTINEL_ABI_VERSION ||
        ring->header.header_size != sizeof(sentinel_ring_header_t) ||
        ring->header.frame_size != sizeof(sentinel_frame_t) ||
        ring->header.capacity != SENTINEL_RING_CAPACITY ||
        ring->header.layout_tag != SENTINEL_LAYOUT_TAG ||
        !atomic_is_lock_free(&ring->header.state) ||
        !atomic_is_lock_free(&ring->header.head) ||
        !atomic_is_lock_free(&ring->header.tail) ||
        !atomic_is_lock_free(&ring->header.producer_done) ||
        !atomic_is_lock_free(&ring->header.monitor_done)) {
        fprintf(stderr, "MONITOR: shared protocol validation failed\n");
        munmap(ring, sizeof(*ring));
        close(fd);
        return 1;
    }

    unsigned state = atomic_load_explicit(
        &ring->header.state, memory_order_acquire);

    if (state == SENTINEL_STATE_ERROR) {
        fprintf(stderr, "MONITOR: injector reported initialization error\n");
        atomic_store_explicit(&ring->header.monitor_done,
                              SENTINEL_MON_ACK_FAILED, memory_order_release);
        munmap(ring, sizeof(*ring));
        close(fd);
        return 1;
    }

    if (state != SENTINEL_STATE_READY &&
        state != SENTINEL_STATE_RUNNING &&
        state != SENTINEL_STATE_STOPPING &&
        state != SENTINEL_STATE_FINISHED) {
        fprintf(stderr, "MONITOR: unexpected ring state %u\n", state);
        atomic_store_explicit(&ring->header.monitor_done,
                              SENTINEL_MON_ACK_FAILED, memory_order_release);
        munmap(ring, sizeof(*ring));
        close(fd);
        return 1;
    }

    uint64_t run_start = ring->header.run_start_mono_ns;
    uint64_t expected_duration = ring->header.expected_duration_ns;
    uint64_t start_wait_deadline =
        add_u64_sat(run_start, opts->watchdog_grace_ns);

    uint64_t active_window = expected_duration;
    if (opts->stall_duration_ns > 0) {
        uint64_t stall_end =
            add_u64_sat(opts->stall_start_ns, opts->stall_duration_ns);
        if (stall_end > active_window)
            active_window = stall_end;
    }
    uint64_t watchdog_deadline =
        add_u64_sat(add_u64_sat(run_start, active_window),
                    opts->watchdog_grace_ns);

    int started = 0;
    for (;;) {
        state = atomic_load_explicit(
            &ring->header.state, memory_order_acquire);

        if (state == SENTINEL_STATE_RUNNING ||
            state == SENTINEL_STATE_STOPPING ||
            state == SENTINEL_STATE_FINISHED) {
            started = 1;
            break;
        }

        if (state == SENTINEL_STATE_ERROR) {
            fprintf(stderr, "MONITOR: injector reported an error\n");
            atomic_store_explicit(&ring->header.monitor_done,
                                  SENTINEL_MON_ACK_FAILED,
                                  memory_order_release);
            munmap(ring, sizeof(*ring));
            close(fd);
            return 1;
        }

        uint64_t now;
        if (monotonic_ns(&now) != 0) {
            atomic_store_explicit(&ring->header.monitor_done,
                                  SENTINEL_MON_ACK_FAILED,
                                  memory_order_release);
            munmap(ring, sizeof(*ring));
            close(fd);
            return 1;
        }

        if (now < run_start) {
            uint64_t rem = run_start - now;
            if (rem > 200000ULL)
                rem = 200000ULL;
            sleep_ns(rem);
        } else if (now >= start_wait_deadline) {
            break;
        } else {
            sleep_ns(50000ULL);
        }
    }

    if (!started) {
        fprintf(stderr, "MONITOR: run did not start within watchdog grace\n");
        atomic_store_explicit(&ring->header.monitor_done,
                              SENTINEL_MON_ACK_FAILED, memory_order_release);
        munmap(ring, sizeof(*ring));
        close(fd);
        return 1;
    }

    size_t capacity = 4096;
    size_t count = 0;
    size_t alert_count = 0;
    int valid = 1;

    monitor_row_t *rows = calloc(capacity, sizeof(*rows));

    if (rows == NULL) {
        perror("monitor allocation");
        atomic_store_explicit(&ring->header.monitor_done,
                              SENTINEL_MON_ACK_FAILED, memory_order_release);
        munmap(ring, sizeof(*ring));
        close(fd);
        return 1;
    }

    printf("MONITOR: protocol validated; consuming frames\n");
    fflush(stdout);

    int stall_done = (opts->stall_duration_ns == 0);

    for (;;) {
        if (opts->has_abort_after && count >= opts->abort_after) {
            fprintf(stderr,
                "MONITOR: simulated abort after %zu frames\n", count);
            valid = 0;
            goto monitor_end;
        }

        if (!stall_done) {
            uint64_t current_abs;
            if (monotonic_ns(&current_abs) != 0 ||
                current_abs < run_start) {
                valid = 0;
                goto monitor_end;
            }
            if (current_abs - run_start >= opts->stall_start_ns) {
                uint64_t actual_start, actual_end;
                if (monotonic_ns(&actual_start) != 0) {
                    valid = 0;
                    goto monitor_end;
                }
                printf("MONITOR: injected stall starting; requested=%" PRIu64 " ns\n",
                       opts->stall_duration_ns);
                fflush(stdout);
                if (sleep_ns(opts->stall_duration_ns) != 0 ||
                    monotonic_ns(&actual_end) != 0) {
                    valid = 0;
                    goto monitor_end;
                }
                printf("MONITOR: injected stall ended; actual=%" PRIu64 " ns\n",
                       actual_end - actual_start);
                fflush(stdout);
                stall_done = 1;
            }
        }

        unsigned batch = 0;
        sentinel_frame_t frame;

        while (batch < MONITOR_BATCH_MAX &&
               sentinel_ring_try_pop(ring, &frame)) {

            if (opts->has_abort_after && count >= opts->abort_after) {
                fprintf(stderr,
                    "MONITOR: simulated abort after %zu frames\n", count);
                valid = 0;
                goto monitor_end;
            }

            if (count == capacity) {
                capacity *= 2;
                monitor_row_t *tmp =
                    realloc(rows, capacity * sizeof(*rows));

                if (tmp == NULL) {
                    perror("monitor log expansion");
                    valid = 0;
                    goto monitor_end;
                }

                rows = tmp;
            }

            uint64_t exam_abs;

            if (monotonic_ns(&exam_abs) != 0 ||
                exam_abs < run_start ||
                frame.t_offer_ns > exam_abs - run_start ||
                frame.can_id > 0x7FF || frame.dlc > 8) {
                valid = 0;
                goto monitor_end;
            }

            uint64_t exam_rel = exam_abs - run_start;
            uint64_t latency = exam_rel - frame.t_offer_ns;
            uint8_t alert = (uint8_t)!allowed_can_id(frame.can_id);

            rows[count].trace_seq = frame.trace_seq;
            rows[count].offer_seq = frame.offer_seq;
            rows[count].offer_ns = frame.t_offer_ns;
            rows[count].examine_ns = exam_rel;
            rows[count].latency_ns = latency;
            rows[count].can_id = frame.can_id;
            rows[count].alert = alert;

            if (alert)
                ++alert_count;

            ++count;
            ++batch;

            atomic_fetch_add_explicit(
                &ring->header.monitor_consumed, 1, memory_order_relaxed);
        }

        uint32_t done = atomic_load_explicit(
            &ring->header.producer_done, memory_order_acquire);

        uint32_t head = atomic_load_explicit(
            &ring->header.head, memory_order_acquire);

        uint32_t tail = atomic_load_explicit(
            &ring->header.tail, memory_order_acquire);

        if (done == 1 && head == tail)
            break;

        uint64_t wd_now;
        if (monotonic_ns(&wd_now) != 0) {
            valid = 0;
            goto monitor_end;
        }
        if (done == 0 && wd_now >= watchdog_deadline) {
            fprintf(stderr,
                "MONITOR: watchdog timeout waiting for producer_done\n");
            valid = 0;
            goto monitor_end;
        }

        if (batch == 0)
            sleep_ns(MONITOR_IDLE_NS);
        else if (batch == MONITOR_BATCH_MAX)
            sleep_ns(10000ULL);
    }

    {
        uint32_t final_state = atomic_load_explicit(
            &ring->header.state, memory_order_acquire);
        if (final_state == SENTINEL_STATE_ERROR) {
            fprintf(stderr, "MONITOR: injector ended in error state\n");
            valid = 0;
        }
    }

    if (opts->stall_duration_ns > 0 && !stall_done) {
        fprintf(stderr,
            "MONITOR: warning: requested stall did not trigger before trace end\n");
    }

monitor_end:
    if (write_monitor_log(opts->log_path, rows, count) != 0)
        valid = 0;

    uint32_t attempted = atomic_load(&ring->header.producer_attempted);
    uint32_t enqueued = atomic_load(&ring->header.producer_enqueued);
    uint32_t dropped = atomic_load(&ring->header.producer_dropped);
    uint32_t consumed = atomic_load(&ring->header.monitor_consumed);

    int reconciled =
        attempted == enqueued + dropped && enqueued == consumed;

    printf("MONITOR: consumed=%u alerts=%zu\n", consumed, alert_count);
    printf("MONITOR: accounting %s\n",
           reconciled ? "PASS" : "FAIL");

    uint32_t ack_value =
        (valid && reconciled) ? SENTINEL_MON_ACK_DONE : SENTINEL_MON_ACK_FAILED;

    free(rows);
    atomic_store_explicit(&ring->header.monitor_done, ack_value,
                          memory_order_release);
    munmap(ring, sizeof(*ring));
    close(fd);

    return (valid && reconciled) ? 0 : 1;
}

static int is_numeric_name(const char *s)
{
    if (*s == '\0')
        return 0;
    for (const char *p = s; *p != '\0'; ++p) {
        if (!isdigit((unsigned char)*p))
            return 0;
    }
    return 1;
}

static const char *path_basename_c(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

static int proc_uses_sentinel(pid_t pid)
{
    char path[128];
    char cmdbuf[4096];
    char line[512];

    snprintf(path, sizeof(path), "/proc/%ld/cmdline", (long)pid);
    int cfd = open(path, O_RDONLY);
    if (cfd >= 0) {
        ssize_t n = read(cfd, cmdbuf, sizeof(cmdbuf) - 1);
        close(cfd);
        if (n > 0) {
            cmdbuf[n] = '\0';
            const char *arg0 = cmdbuf;
            const char *arg1 = NULL;
            size_t len0 = strlen(arg0);
            if ((ssize_t)(len0 + 1) < n)
                arg1 = cmdbuf + len0 + 1;

            if (strcmp(path_basename_c(arg0), "sentinel_node") == 0 &&
                arg1 != NULL &&
                (strcmp(arg1, "injector") == 0 ||
                 strcmp(arg1, "monitor") == 0)) {
                return 1;
            }
        }
    }

    snprintf(path, sizeof(path), "/proc/%ld/mappings", (long)pid);
    FILE *mfp = fopen(path, "r");
    if (mfp != NULL) {
        while (fgets(line, sizeof(line), mfp) != NULL) {
            if (strstr(line, "sentinel_rx") != NULL) {
                fclose(mfp);
                return 1;
            }
        }
        fclose(mfp);
    }

    return 0;
}

static int run_recover(void)
{
    DIR *dir = opendir("/proc");
    if (dir == NULL) {
        perror("recover opendir /proc");
        return 1;
    }

    pid_t self_pid = getpid();
    struct dirent *ent;

    while ((ent = readdir(dir)) != NULL) {
        if (!is_numeric_name(ent->d_name))
            continue;

        char *end = NULL;
        errno = 0;
        long parsed = strtol(ent->d_name, &end, 10);
        if (errno != 0 || end == ent->d_name || *end != '\0' || parsed <= 0)
            continue;

        pid_t pid = (pid_t)parsed;
        if (pid == self_pid)
            continue;

        if (proc_uses_sentinel(pid)) {
            fprintf(stderr,
                "RECOVER: refusing unlink; active PID %ld uses sentinel objects\n",
                (long)pid);
            closedir(dir);
            return 1;
        }
    }

    closedir(dir);

    int shm_fd = shm_open(SENTINEL_SHM_NAME, O_RDONLY, 0);
    if (shm_fd >= 0) {
        struct stat st;
        if (fstat(shm_fd, &st) == 0 &&
            (uint64_t)st.st_size == sizeof(sentinel_ring_t)) {
            sentinel_ring_t *ring = mmap(
                NULL, sizeof(*ring), PROT_READ, MAP_SHARED, shm_fd, 0);
            if (ring != MAP_FAILED) {
                if (ring->header.magic == SENTINEL_MAGIC &&
                    ring->header.abi_version == SENTINEL_ABI_VERSION &&
                    ring->header.creator_pid > 0 &&
                    (pid_t)ring->header.creator_pid != self_pid) {
                    pid_t cpid = (pid_t)ring->header.creator_pid;
                    if (kill(cpid, 0) == 0 || errno == EPERM) {
                        fprintf(stderr,
                            "RECOVER: refusing unlink; creator PID %ld is alive\n",
                            (long)cpid);
                        munmap(ring, sizeof(*ring));
                        close(shm_fd);
                        return 1;
                    }
                }
                munmap(ring, sizeof(*ring));
            }
        }
        close(shm_fd);
    }

    int removed_shm = 0;
    int removed_sem = 0;

    if (shm_unlink(SENTINEL_SHM_NAME) == 0) {
        removed_shm = 1;
    } else if (errno != ENOENT) {
        perror("recover shm_unlink");
        return 1;
    }

    if (sem_unlink(SENTINEL_INIT_SEM_NAME) == 0) {
        removed_sem = 1;
    } else if (errno != ENOENT) {
        perror("recover sem_unlink");
        return 1;
    }

    printf("RECOVER: shm=%s sem=%s\n",
           removed_shm ? "unlinked" : "absent",
           removed_sem ? "unlinked" : "absent");
    return 0;
}

static int parse_u64(const char *text, uint64_t *value)
{
    char *end = NULL;
    errno = 0;
    unsigned long long parsed = strtoull(text, &end, 10);

    if (errno != 0 || end == text || *end != '\0')
        return -1;

    *value = (uint64_t)parsed;
    return 0;
}

static int parse_u32(const char *text, uint32_t *value)
{
    uint64_t v = 0;
    if (parse_u64(text, &v) != 0 || v > UINT32_MAX)
        return -1;
    *value = (uint32_t)v;
    return 0;
}

static void print_usage(void)
{
    fprintf(stderr,
        "Usage:\n"
        "  sentinel_node injector TRACE_FILE INJECTOR_LOG"
        " [--init-delay-ns NS] [--fail-before-pub] [--fail-after-pub N]\n"
        "  sentinel_node monitor MONITOR_LOG [STALL_START_NS STALL_DURATION_NS]"
        " [--init-timeout-ns NS] [--watchdog-grace-ns NS] [--abort-after N]\n"
        "  sentinel_node recover\n");
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "recover") == 0)
        return run_recover();

    if (argc >= 4 && strcmp(argv[1], "injector") == 0) {
        injector_opts_t opts = {
            .trace_path = argv[2],
            .log_path = argv[3],
            .init_delay_ns = 0,
            .fail_before_pub = 0,
            .has_fail_after_pub = 0,
            .fail_after_pub_frames = 0,
        };

        for (int i = 4; i < argc; ++i) {
            if (strcmp(argv[i], "--init-delay-ns") == 0 && i + 1 < argc) {
                if (parse_u64(argv[++i], &opts.init_delay_ns) != 0) {
                    fprintf(stderr, "Invalid --init-delay-ns value\n");
                    return 1;
                }
            } else if (strcmp(argv[i], "--fail-before-pub") == 0) {
                opts.fail_before_pub = 1;
            } else if (strcmp(argv[i], "--fail-after-pub") == 0 &&
                       i + 1 < argc) {
                if (parse_u32(argv[++i], &opts.fail_after_pub_frames) != 0) {
                    fprintf(stderr, "Invalid --fail-after-pub value\n");
                    return 1;
                }
                opts.has_fail_after_pub = 1;
            } else {
                print_usage();
                return 1;
            }
        }

        return run_injector(&opts);
    }

    if (argc >= 3 && strcmp(argv[1], "monitor") == 0) {
        monitor_opts_t opts = {
            .log_path = argv[2],
            .stall_start_ns = 0,
            .stall_duration_ns = 0,
            .init_timeout_ns = DEFAULT_INIT_TIMEOUT_NS,
            .watchdog_grace_ns = DEFAULT_WATCHDOG_GRACE_NS,
            .has_abort_after = 0,
            .abort_after = 0,
        };

        int idx = 3;
        if (idx < argc && argv[idx][0] != '-') {
            if (idx + 1 >= argc ||
                parse_u64(argv[idx], &opts.stall_start_ns) != 0 ||
                parse_u64(argv[idx + 1], &opts.stall_duration_ns) != 0 ||
                opts.stall_duration_ns == 0) {
                fprintf(stderr, "Invalid stall timing arguments\n");
                return 1;
            }
            idx += 2;
        }

        for (; idx < argc; ++idx) {
            if (strcmp(argv[idx], "--init-timeout-ns") == 0 &&
                idx + 1 < argc) {
                if (parse_u64(argv[++idx], &opts.init_timeout_ns) != 0 ||
                    opts.init_timeout_ns == 0) {
                    fprintf(stderr, "Invalid --init-timeout-ns value\n");
                    return 1;
                }
            } else if (strcmp(argv[idx], "--watchdog-grace-ns") == 0 &&
                       idx + 1 < argc) {
                if (parse_u64(argv[++idx], &opts.watchdog_grace_ns) != 0 ||
                    opts.watchdog_grace_ns == 0) {
                    fprintf(stderr, "Invalid --watchdog-grace-ns value\n");
                    return 1;
                }
            } else if (strcmp(argv[idx], "--abort-after") == 0 &&
                       idx + 1 < argc) {
                uint64_t val = 0;
                if (parse_u64(argv[++idx], &val) != 0) {
                    fprintf(stderr, "Invalid --abort-after value\n");
                    return 1;
                }
                opts.has_abort_after = 1;
                opts.abort_after = (size_t)val;
            } else {
                print_usage();
                return 1;
            }
        }

        return run_monitor(&opts);
    }

    print_usage();
    return 1;
}
