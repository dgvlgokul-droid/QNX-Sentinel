#ifndef SENTINEL_TRACE_H
#define SENTINEL_TRACE_H

#include <stdint.h>
#include <stddef.h>

#define SENTINEL_TRACE_MAGIC "SNTTRC1"
#define SENTINEL_TRACE_VERSION 1u

typedef struct {
    uint8_t  magic[8];
    uint32_t version;
    uint32_t header_size;
    uint32_t record_size;
    uint32_t flags;
    uint64_t record_count;
    uint64_t bitrate;
    uint64_t duration_ns;
} sentinel_trace_header_t;

typedef struct {
    uint64_t scheduled_ns;
    uint16_t can_id;
    uint8_t  dlc;
    uint8_t  flags;
    uint8_t  data[8];
    uint32_t reserved;
} sentinel_trace_record_t;

_Static_assert(sizeof(sentinel_trace_header_t) == 48,
               "Trace header must be 48 bytes");

_Static_assert(sizeof(sentinel_trace_record_t) == 24,
               "Trace record must be 24 bytes");

_Static_assert(offsetof(sentinel_trace_record_t, can_id) == 8,
               "Unexpected CAN ID offset");

#endif
