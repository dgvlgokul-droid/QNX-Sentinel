#ifndef SENTINEL_PROTOCOL_H
#define SENTINEL_PROTOCOL_H

#include <stdint.h>
#include <stddef.h>
#include <limits.h>
#include <stdatomic.h>

/* Shared-memory and semaphore objects */
#define SENTINEL_SHM_NAME       "/sentinel_rx"
#define SENTINEL_INIT_SEM_NAME  "/sentinel_rx_ready"

/* Protocol identity */
#define SENTINEL_MAGIC          UINT32_C(0x534E5431)
#define SENTINEL_ABI_VERSION    2u
#define SENTINEL_LAYOUT_TAG     UINT32_C(0x534E5431)

/* Ring configuration */
#define SENTINEL_RING_CAPACITY  4096u
#define SENTINEL_FRAME_SIZE     32u
#define SENTINEL_MAX_DLC        8u

#if (SENTINEL_RING_CAPACITY & (SENTINEL_RING_CAPACITY - 1u)) != 0
#error "Ring capacity must be a power of two"
#endif

#if SENTINEL_RING_CAPACITY >= 0x80000000u
#error "Ring capacity must be less than 2^31"
#endif

#if ATOMIC_INT_LOCK_FREE != 2
#error "32-bit unsigned integer atomics must always be lock-free"
#endif

_Static_assert(sizeof(unsigned int) == 4,
               "Protocol requires 32-bit unsigned int");

/*
 * Frame record: exactly 32 bytes.
 *
 * trace_seq: index of the original trace record.
 * offer_seq: monotonically increasing injector-attempt sequence.
 * t_offer_ns: nanoseconds relative to run_start_mono_ns.
 * can_id: standard 11-bit Classical CAN identifier.
 * dlc: payload length, 0 to 8.
 * flags: reserved; must be zero in the initial implementation.
 * data: Classical CAN payload.
 * pad: explicit padding to preserve the 32-byte record size.
 */
typedef struct {
    uint32_t trace_seq;
    uint32_t offer_seq;
    uint64_t t_offer_ns;
    uint16_t can_id;
    uint8_t  dlc;
    uint8_t  flags;
    uint8_t  data[8];
    uint8_t  pad[4];
} sentinel_frame_t;

_Static_assert(sizeof(sentinel_frame_t) == SENTINEL_FRAME_SIZE,
               "Frame record must be exactly 32 bytes");

_Static_assert(offsetof(sentinel_frame_t, t_offer_ns) == 8,
               "Unexpected timestamp offset");

_Static_assert(offsetof(sentinel_frame_t, can_id) == 16,
               "Unexpected CAN identifier offset");

_Static_assert(offsetof(sentinel_frame_t, data) == 20,
               "Unexpected payload offset");

/* Shared ring lifecycle states */
#define SENTINEL_STATE_EMPTY          0u
#define SENTINEL_STATE_INITIALIZING   1u
#define SENTINEL_STATE_READY          2u
#define SENTINEL_STATE_RUNNING        3u
#define SENTINEL_STATE_STOPPING       4u
#define SENTINEL_STATE_FINISHED       5u
#define SENTINEL_STATE_ERROR          6u

/* Monitor completion acknowledgement states (stored in monitor_done) */
#define SENTINEL_MON_ACK_PENDING      0u
#define SENTINEL_MON_ACK_DONE         1u
#define SENTINEL_MON_ACK_FAILED       2u

/*
 * Shared ring metadata.
 *
 * Producer-owned:
 *   head, producer_attempted, producer_enqueued,
 *   producer_dropped, producer_done, pulse_send_failures.
 *
 * Consumer-owned:
 *   tail, monitor_consumed, monitor_done.
 *
 * state is controlled by the process responsible for lifecycle
 * transitions. Do not let both processes independently modify it.
 */
typedef struct {
    uint32_t magic;
    uint32_t abi_version;
    uint32_t header_size;
    uint32_t frame_size;
    uint32_t capacity;
    uint32_t layout_tag;

    uint64_t run_id;
    uint64_t run_start_mono_ns;
    uint64_t run_end_mono_ns;
    uint64_t expected_duration_ns;

    uint32_t generation;
    uint32_t creator_pid;

    atomic_uint state;

    atomic_uint head;
    atomic_uint tail;

    atomic_uint producer_attempted;
    atomic_uint producer_enqueued;
    atomic_uint producer_dropped;
    atomic_uint producer_done;
    atomic_uint pulse_send_failures;

    atomic_uint monitor_consumed;
    atomic_uint monitor_done;
} sentinel_ring_header_t;

_Static_assert(sizeof(sentinel_ring_header_t) == 104,
               "Unexpected shared header size");

/*
 * One producer and one consumer only.
 * Head is owned by the producer; tail is owned by the consumer.
 */
typedef struct {
    sentinel_ring_header_t header;
    sentinel_frame_t slots[SENTINEL_RING_CAPACITY];
} sentinel_ring_t;

/*
 * Producer operation:
 * Returns 1 when inserted, 0 when full.
 *
 * The caller is responsible for updating attempt/enqueued/drop counters.
 */
static inline int sentinel_ring_try_push(
    sentinel_ring_t *ring,
    const sentinel_frame_t *frame)
{
    uint32_t head = atomic_load_explicit(
        &ring->header.head, memory_order_relaxed);

    uint32_t tail = atomic_load_explicit(
        &ring->header.tail, memory_order_acquire);

    if ((uint32_t)(head - tail) >= SENTINEL_RING_CAPACITY)
        return 0;

    ring->slots[head & (SENTINEL_RING_CAPACITY - 1u)] = *frame;

    atomic_store_explicit(
        &ring->header.head, head + 1u, memory_order_release);

    return 1;
}

/*
 * Consumer operation:
 * Returns 1 when a frame is retrieved, 0 when empty.
 */
static inline int sentinel_ring_try_pop(
    sentinel_ring_t *ring,
    sentinel_frame_t *frame)
{
    uint32_t tail = atomic_load_explicit(
        &ring->header.tail, memory_order_relaxed);

    uint32_t head = atomic_load_explicit(
        &ring->header.head, memory_order_acquire);

    if (tail == head)
        return 0;

    *frame = ring->slots[tail & (SENTINEL_RING_CAPACITY - 1u)];

    atomic_store_explicit(
        &ring->header.tail, tail + 1u, memory_order_release);

    return 1;
}

#endif
