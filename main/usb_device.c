//
// Created by awalol on 2026/11/20.
//

#include "esp_err.h"
#include "esp_log.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "usb_descriptors.h"
#include "usb_device.h"

static const char *TAG = "usb_device";

esp_err_t touch8_usb_device_init() {
    tinyusb_config_t tusb_cfg = TINYUSB_DEFAULT_CONFIG();
    tusb_cfg.descriptor = touch8_usb_descriptors;
    return tinyusb_driver_install(&tusb_cfg);
}

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type, uint8_t *buffer,
                               uint16_t reqlen) {
    ESP_LOGD(TAG, "tud_hid_get_report_cb(instance=%d, report_id=%d, type=%d len=%d)", instance, report_id, report_type,
             reqlen);

    return 0;
}

void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type, uint8_t const *buffer,
                           uint16_t bufsize) {
    ESP_LOGD(TAG, "tud_hid_set_report_cb(instance=%d, report_id=%d, type=%d len=%d)", instance, report_id, report_type,
             bufsize);
}
