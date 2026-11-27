#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

enum {
    J79_MAX_PACKET = 4096,
    J79_FIRMWARE_SIZE = 53864,
    J79_CALIBRATION_SIZE = 1732,
    J79_CALIBRATION_ERROR_MASK = 0x813,
    J79_EVENT_HEADER_SIZE = 5,
};

typedef struct {
    // A NULL tx clocks dummy 0xa5 bytes. boot_ack appends the ROM ACK query
    // within the same CS window and returns only its two response bytes.
    esp_err_t (*exchange)(const uint8_t *tx, size_t len, uint8_t *rx, bool boot_ack);
    esp_err_t (*start_clock)(void);
    void (*delay_ms)(unsigned ms);
    const char *stage;
    uint8_t packet[J79_MAX_PACKET];
    uint16_t max_packet;
    uint8_t sequence;
} j79_t;

typedef struct {
    int16_t left, top, right, bottom;
    uint32_t calibration_status;
    uint16_t image_gain;
    uint8_t platform, version;
} j79_info_t;

typedef struct {
    uint8_t id;
    int16_t x, y;
} j79_contact_t;

esp_err_t j79_boot(j79_t *j79, const uint8_t *firmware, const uint8_t *calibration);
esp_err_t j79_configure(j79_t *j79, j79_info_t *info);
esp_err_t j79_read_event(j79_t *j79, size_t *length);
esp_err_t j79_resync(j79_t *j79, size_t *length);
esp_err_t j79_decode_contacts(const uint8_t *payload, size_t length,
                              void (*report)(const uint8_t *, size_t));
bool j79_get_contact(const uint8_t *fingers, size_t index, j79_contact_t *contact);
