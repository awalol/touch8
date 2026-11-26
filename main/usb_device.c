//
// Created by awalol on 2026/11/20.
//

#include <string.h>
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "usb_descriptors.h"
#include "usb_device.h"
#include "usb_dfr.h"
#include "usb_touch_report.h"

static const char *TAG = "usb_device";

_Static_assert(CFG_TUD_HID_EP_BUFSIZE >= sizeof(dfr_touch_report_t), "HID buffer must fit the A1706 touch report");

static portMUX_TYPE touch_lock = portMUX_INITIALIZER_UNLOCKED;
static dfr_touch_report_t touch_report;
static unsigned usb_generation;

static void usb_event(tinyusb_event_t *event, void *arg)
{
    if (event->id == TINYUSB_EVENT_ATTACHED || event->id == TINYUSB_EVENT_DETACHED) {
        portENTER_CRITICAL(&touch_lock);
        ++usb_generation;
        portEXIT_CRITICAL(&touch_lock);
    }
    if (event->id == TINYUSB_EVENT_ATTACHED) {
        ESP_LOGI(TAG, "USB configured at %s speed", tud_speed_get() == TUSB_SPEED_HIGH ? "high" : "full");
    } else if (event->id == TINYUSB_EVENT_DETACHED) {
        ESP_LOGI(TAG, "USB deconfigured");
    }
}

esp_err_t touch8_usb_device_init(void)
{
    esp_err_t err = touch8_dfr_init();
    if (err != ESP_OK) {
        return err;
    }
    for (unsigned i = 0; i < DFR_TOUCH_SLOTS; ++i) {
        touch_report.fingers[i][0] = i + 1;
    }

    tinyusb_config_t tusb_cfg = TINYUSB_DEFAULT_CONFIG(usb_event);
    tusb_cfg.descriptor = touch8_usb_descriptors;
    return tinyusb_driver_install(&tusb_cfg);
}

// The touch worker is the sole producer. GET_REPORT runs in the USB task.
static bool flush_touch(void)
{
    static unsigned sent_generation = UINT32_MAX;
    static dfr_touch_report_t sent;
    dfr_touch_report_t report;
    portENTER_CRITICAL(&touch_lock);
    report = touch_report;
    unsigned generation = usb_generation;
    portEXIT_CRITICAL(&touch_lock);

    if (!tud_ready() || (sent_generation == generation && memcmp(&sent, &report, sizeof(report)) == 0)) {
        return true;
    }
    if (!tud_hid_ready() || !tud_hid_report(0, &report, sizeof(report))) {
        return false;
    }
    sent_generation = generation;
    sent = report;
    return true;
}

void touch8_usb_flush_touch(void)
{
    flush_touch();
}

void touch8_usb_report_touch(const dfr_touch_report_t *report)
{
    portENTER_CRITICAL(&touch_lock);
    touch_report = *report;
    portEXIT_CRITICAL(&touch_lock);

    // Give the preceding report time to clear before accepting another touch frame.
    for (unsigned retry = 0; retry < 3 && !flush_touch(); ++retry) {
        vTaskDelay(1);
    }
}

void tud_hid_report_complete_cb(uint8_t instance, const uint8_t *report, uint16_t length)
{
    static bool down;
    static bool moved;
    static uint16_t first_x, first_y;
    if (instance != 0 || length != sizeof(dfr_touch_report_t)) {
        return;
    }
    const uint8_t *finger = report;
    for (unsigned i = 0; i < DFR_TOUCH_SLOTS; ++i) {
        const uint8_t *slot = report + i * DFR_TOUCH_FINGER_SIZE;
        if (slot[0] & DFR_TOUCH_ACTIVE) {
            finger = slot;
            break;
        }
    }
    const bool tip = (finger[0] & DFR_TOUCH_ACTIVE) != 0;
    const uint16_t x = finger[1] | (uint16_t)finger[2] << 8;
    const uint8_t y = finger[3];
    if (tip != down) {
        down = tip;
        moved = false;
        first_x = x;
        first_y = y;
        ESP_LOGD(TAG, "HID touch %s complete: id=%u x=%u y=%u", tip ? "down" : "up", finger[0] & 0x0f, x, y);
    } else if (tip && !moved && (x != first_x || y != first_y)) {
        moved = true;
        ESP_LOGD(TAG, "HID touch move complete: id=%u x=%u y=%u", finger[0] & 0x0f, x, y);
    }
}

void tud_hid_report_failed_cb(uint8_t instance, hid_report_type_t type, const uint8_t *report, uint16_t length)
{
    ESP_LOGD(TAG, "HID transfer failed: instance=%u type=%u length=%u", instance, type, length);
}

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type, uint8_t *buffer,
                               uint16_t reqlen) {
    if (instance != 0 || report_id != 0 || report_type != HID_REPORT_TYPE_INPUT) {
        return 0;
    }
    uint16_t len = tu_min16(reqlen, sizeof(touch_report));
    portENTER_CRITICAL(&touch_lock);
    memcpy(buffer, &touch_report, len);
    portEXIT_CRITICAL(&touch_lock);
    return len;
}

void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type, uint8_t const *buffer,
                           uint16_t bufsize) {
    ESP_LOGD(TAG, "tud_hid_set_report_cb(instance=%d, report_id=%d, type=%d len=%d)", instance, report_id, report_type,
             bufsize);
}
