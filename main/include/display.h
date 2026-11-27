#pragma once

#include <stdint.h>
#include "dfr_mcu_reference.h"
#include "esp_err.h"

enum {
    TOUCH8_DISPLAY_ROW_BYTES = 1 + DFR_HEIGHT * 3,
    TOUCH8_DISPLAY_ROW_WORDS = (TOUCH8_DISPLAY_ROW_BYTES + sizeof(uint32_t) - 1) / sizeof(uint32_t),
};

// One native GRAM row per mounted-screen column. Byte 0 is reserved for the
// write command, and the pixels follow in USB DFR byte order, top to bottom.
typedef struct {
    uint32_t words[TOUCH8_DISPLAY_ROW_WORDS];
} touch8_display_row_t;

esp_err_t touch8_display_init(void);

// Write columns [x_start, x_end) from the framebuffer in native GRAM order.
// NULL clears the same range.
esp_err_t touch8_display_draw(const touch8_display_row_t *framebuffer, unsigned x_start, unsigned x_end);
