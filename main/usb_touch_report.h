#pragma once

#include <stdint.h>

enum {
    DFR_TOUCH_SLOTS = 10,
    DFR_TOUCH_FINGER_SIZE = 4,
    DFR_TOUCH_ACTIVE = 0x30, // Digitizer Touch and In Range.
    DFR_TOUCH_X_MAX = 32767,
    DFR_TOUCH_Y_MAX = 127,
};

typedef struct {
    uint8_t fingers[DFR_TOUCH_SLOTS][DFR_TOUCH_FINGER_SIZE];
    uint8_t vendor[12];
} dfr_touch_report_t;

_Static_assert(sizeof(dfr_touch_report_t) == 52, "Invalid A1706 input report size");

void touch8_usb_report_touch(const dfr_touch_report_t *report);
void touch8_usb_flush_touch(void);
