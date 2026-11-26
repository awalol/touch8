#pragma once

#include <stdint.h>
#include "esp_err.h"

esp_err_t touch8_display_init(void);

// Write columns [x_start, x_end) from a row-major 2170x60 BGR888 framebuffer.
// NULL clears the same range.
esp_err_t touch8_display_draw(const uint8_t *bgr, unsigned x_start, unsigned x_end);
