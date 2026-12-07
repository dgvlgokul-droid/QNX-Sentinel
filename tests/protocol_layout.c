#include <stdio.h>
#include <string.h>
#include <stdatomic.h>

#include "sentinel_protocol.h"

int main(void)
{
    sentinel_ring_t ring;
    sentinel_frame_t input = {0};
    sentinel_frame_t output = {0};

    ring.header.magic = SENTINEL_MAGIC;
    ring.header.abi_version = SENTINEL_ABI_VERSION;
    ring.header.header_size = sizeof(sentinel_ring_header_t);
    ring.header.frame_size = sizeof(sentinel_frame_t);
    ring.header.capacity = SENTINEL_RING_CAPACITY;
    ring.header.layout_tag = SENTINEL_LAYOUT_TAG;
    ring.header.expected_duration_ns = 6000000000ULL;

    atomic_init(&ring.header.state, SENTINEL_STATE_READY);
    atomic_init(&ring.header.head, 0);
    atomic_init(&ring.header.tail, 0);
    atomic_init(&ring.header.producer_attempted, 0);
    atomic_init(&ring.header.producer_enqueued, 0);
    atomic_init(&ring.header.producer_dropped, 0);
    atomic_init(&ring.header.producer_done, 0);
    atomic_init(&ring.header.pulse_send_failures, 0);
    atomic_init(&ring.header.monitor_consumed, 0);
    atomic_init(&ring.header.monitor_done, SENTINEL_MON_ACK_PENDING);

    printf("===== SENTINEL PROTOCOL LAYOUT =====\n");
    printf("SHM name:         %s\n", SENTINEL_SHM_NAME);
    printf("Init sem name:    %s\n", SENTINEL_INIT_SEM_NAME);
    printf("ABI version:      %u\n", SENTINEL_ABI_VERSION);
    printf("Frame size:       %zu bytes\n", sizeof(sentinel_frame_t));
    printf("Header size:      %zu bytes\n", sizeof(sentinel_ring_header_t));
    printf("Ring capacity:    %u frames\n", SENTINEL_RING_CAPACITY);
    printf("Total ring size:  %zu bytes\n", sizeof(sentinel_ring_t));

    printf("\n===== ATOMIC SUPPORT =====\n");
    printf("head:             %s\n",
           atomic_is_lock_free(&ring.header.head) ? "PASS" : "FAIL");
    printf("tail:             %s\n",
           atomic_is_lock_free(&ring.header.tail) ? "PASS" : "FAIL");
    printf("producer_done:    %s\n",
           atomic_is_lock_free(&ring.header.producer_done) ? "PASS" : "FAIL");

    input.trace_seq = 123;
    input.offer_seq = 456;
    input.t_offer_ns = 987654321ULL;
    input.can_id = 0x123;
    input.dlc = 8;
    input.flags = 0;
    memcpy(input.data, "SENTINEL", 8);

    printf("\n===== RING OPERATION =====\n");

    if (!sentinel_ring_try_push(&ring, &input)) {
        fprintf(stderr, "FAIL: push operation\n");
        return 1;
    }

    if (!sentinel_ring_try_pop(&ring, &output)) {
        fprintf(stderr, "FAIL: pop operation\n");
        return 1;
    }

    if (output.trace_seq != input.trace_seq ||
        output.offer_seq != input.offer_seq ||
        output.t_offer_ns != input.t_offer_ns ||
        output.can_id != input.can_id ||
        output.dlc != input.dlc ||
        memcmp(output.data, input.data, 8) != 0) {
        fprintf(stderr, "FAIL: frame integrity\n");
        return 1;
    }

    printf("Frame push/pop:   PASS\n");
    printf("Frame integrity:  PASS\n");

    if (!atomic_is_lock_free(&ring.header.head) ||
        !atomic_is_lock_free(&ring.header.tail) ||
        !atomic_is_lock_free(&ring.header.producer_done)) {
        return 1;
    }

    printf("\nPROTOCOL LAYOUT TEST: PASS\n");
    return 0;
}
