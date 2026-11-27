#pragma once

#include <stddef.h>
#include <stdint.h>

typedef struct {
    int64_t completed_at;
    int64_t duration_us;
} touch8_av_udcl_timing_t;

// Called in the TinyUSB task after the DFR worker releases its message buffer.
// A nonzero frame_committed_at marks a UDCL reply.
void touch8_av_complete(const uint8_t *reply, size_t length, int64_t frame_committed_at);
touch8_av_udcl_timing_t touch8_av_last_udcl(void);
