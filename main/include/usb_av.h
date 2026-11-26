#pragma once

#include <stddef.h>
#include <stdint.h>

// Called in the TinyUSB task after the DFR worker releases its message buffer.
void touch8_av_complete(const uint8_t *reply, size_t length);
