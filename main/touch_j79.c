#include "touch_j79.h"

#include <string.h>

enum { COMMAND_SIZE = 16, CONTACT_OFFSET = 24, CONTACT_SIZE = 30 };

static uint16_t read_le16(const uint8_t *data)
{
    return data[0] | (uint16_t)data[1] << 8;
}

static void write_be16(uint8_t *data, uint16_t value)
{
    data[0] = value >> 8;
    data[1] = value;
}

static uint16_t checksum(const uint8_t *data, size_t len)
{
    uint16_t sum = 0;
    for (size_t i = 0; i < len; ++i) {
        sum += data[i];
    }
    return sum;
}

static bool valid_checksum(const uint8_t *data, size_t len)
{
    return checksum(data, len - 2) == read_le16(data + len - 2);
}

static void finish_command(uint8_t command[COMMAND_SIZE])
{
    const uint16_t sum = checksum(command, COMMAND_SIZE - 2);
    command[COMMAND_SIZE - 2] = sum;
    command[COMMAND_SIZE - 1] = sum >> 8;
}

static esp_err_t boot_write(j79_t *j79, const uint8_t *tx, size_t len, uint16_t expected)
{
    uint8_t reply[2];
    esp_err_t err = j79->exchange(tx, len, reply, true);
    if (err != ESP_OK) {
        return err;
    }
    return (reply[0] == (expected >> 8) && reply[1] == (uint8_t)expected) ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

static esp_err_t upload_calibration(j79_t *j79, const uint8_t *data)
{
    if (memcmp(data, "\x4a\x4e\x01\x01", 4) != 0 || memcmp(data + 0x20, "PL", 2) != 0 ||
        (uint8_t)checksum(data + 0x20, 0x698 - 0x20) != 0) {
        return ESP_ERR_INVALID_CRC;
    }

    uint8_t *packet = j79->packet;
    // HBPP write to controller RAM address 0x10009000 with a leading no-op.
    memcpy(packet, "\x18\xe1\x30\x01", 4);
    write_be16(packet + 4, J79_CALIBRATION_SIZE / 4);
    write_be16(packet + 6, 0x9000);
    write_be16(packet + 8, 0x1000);
    write_be16(packet + 10, checksum(packet + 4, 6));
    uint32_t sum = 0;
    for (size_t i = 0; i < J79_CALIBRATION_SIZE; ++i) {
        packet[12 + (i ^ 1)] = data[i];
        sum += data[i];
    }
    write_be16(packet + 12 + J79_CALIBRATION_SIZE, sum);
    write_be16(packet + 14 + J79_CALIBRATION_SIZE, sum >> 16);
    return boot_write(j79, packet, J79_CALIBRATION_SIZE + 16, 0x4bc1);
}

esp_err_t j79_boot(j79_t *j79, const uint8_t *firmware, const uint8_t *calibration)
{
    static const uint8_t mode[] = {0x1a, 0xa1, 0x18, 0xe1};
    static const uint8_t spi_setup[] = {
        0x1e, 0x33, 0x40, 0x28, 0x10, 0x00, 0xff, 0xff, 0xff, 0xff, 0x10, 0x88, 0, 0, 0x05, 0x0c,
    };
    // J79 Boot Sequence Data from the original firmware configuration.
    static const uint8_t startup[][COMMAND_SIZE] = {
        {0x1e, 0x33, 0x30, 0x60, 0x10, 0, 0xff, 0xff, 0xff, 0xff, 0x17, 0xd3, 0, 0, 0x05, 0x86},
        {0x1e, 0x33, 0x30, 0x5c, 0x10, 0, 0xff, 0xff, 0xff, 0xff, 0, 2, 0, 0, 0x04, 0x9a},
        {0x1e, 0x33, 0x30, 0x58, 0x10, 0, 0xff, 0xff, 0xff, 0xff, 0, 6, 0, 0, 0x04, 0x9a},
        {0x1e, 0x33, 0x30, 0x00, 0x10, 0, 0xff, 0xff, 0xff, 0xff, 0, 3, 0, 0, 0x04, 0x3f},
        {0x1e, 0x33, 0x35, 0x18, 0x10, 0, 0xff, 0xff, 0xff, 0xff, 0, 1, 0, 0, 0x04, 0x5a},
    };
    static const uint8_t calibrate[] = {0x1f, 0x01};
    static const uint8_t start[] = {
        0x1e, 0x33, 0x34, 0x00, 0x10, 0, 0xff, 0xff, 0xff, 0xff, 0, 1, 0, 0, 0x04, 0x41,
    };

    j79->stage = "ROM handshake";
    memset(j79->packet, 0, sizeof(mode));
    esp_err_t err = j79->exchange(mode, sizeof(mode), j79->packet, false);
    if (err != ESP_OK) {
        return err;
    }
    if (memcmp(j79->packet, "\x1f\x01\x48\x79", sizeof(mode)) != 0) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    err = boot_write(j79, spi_setup, sizeof(spi_setup), 0x4ad1);
    if (err == ESP_OK) {
        j79->stage = "RAM firmware upload";
        err = boot_write(j79, firmware, J79_FIRMWARE_SIZE, 0x4bc1);
    }
    if (err == ESP_OK && calibration != NULL) {
        j79->stage = "MtCl upload";
        err = upload_calibration(j79, calibration);
    }
    if (err == ESP_OK) {
        j79->stage = "32 kHz reference clock";
        err = j79->start_clock();
    }
    if (err == ESP_OK) {
        j79->stage = "firmware startup sequence";
    }
    for (size_t i = 0; err == ESP_OK && i < sizeof(startup) / sizeof(startup[0]); ++i) {
        err = boot_write(j79, startup[i], sizeof(startup[i]), 0x4ad1);
    }
    if (err == ESP_OK) {
        err = j79->exchange(calibrate, sizeof(calibrate), NULL, false);
    }
    if (err == ESP_OK) {
        j79->delay_ms(65);
        err = boot_write(j79, NULL, 0, 0x4969);
    }
    if (err == ESP_OK) {
        err = boot_write(j79, start, sizeof(start), 0x4ad1);
    }
    if (err == ESP_OK) {
        j79->delay_ms(35);
        j79->sequence = 1;
        j79->max_packet = 696;
    }
    return err;
}

static esp_err_t command_read(j79_t *j79, uint8_t request[COMMAND_SIZE], size_t reply_size)
{
    uint8_t fetch[COMMAND_SIZE] = {0xe1};
    finish_command(fetch);
    finish_command(request);

    for (unsigned attempt = 0; attempt < 4; ++attempt) {
        esp_err_t err = j79->exchange(request, COMMAND_SIZE, NULL, false);
        if (err != ESP_OK) {
            return err;
        }
        err = j79->exchange(reply_size == COMMAND_SIZE ? fetch : NULL, reply_size, j79->packet, false);
        if (err != ESP_OK) {
            return err;
        }
        if (j79->packet[0] == request[0] && valid_checksum(j79->packet, reply_size) &&
            (request[0] == 0xe2 || (j79->packet[1] == request[1] && j79->packet[2] == 0))) {
            return ESP_OK;
        }
        j79->delay_ms(5);
    }
    return ESP_ERR_INVALID_RESPONSE;
}

static esp_err_t read_feature(j79_t *j79, uint8_t id, uint8_t *data, uint8_t size)
{
    uint8_t request[COMMAND_SIZE] = {size <= 11 ? 0xe6 : 0xe7, id, 0, size};
    esp_err_t err = command_read(j79, request, size <= 11 ? COMMAND_SIZE : size + 5);
    if (err == ESP_OK) {
        memcpy(data, j79->packet + 3, size);
    }
    return err;
}

static esp_err_t write_feature(j79_t *j79, uint8_t id, const uint8_t *data, uint8_t size)
{
    uint8_t request[COMMAND_SIZE] = {0xe4, id, size};
    uint8_t fetch[COMMAND_SIZE] = {0xe1};
    memcpy(request + 3, data, size);
    finish_command(request);
    finish_command(fetch);
    esp_err_t err = j79->exchange(request, sizeof(request), NULL, false);
    if (err == ESP_OK) {
        err = j79->exchange(fetch, sizeof(fetch), NULL, false);
    }
    if (err == ESP_OK) {
        uint8_t readback[COMMAND_SIZE - 5];
        err = read_feature(j79, id, readback, size);
        if (err == ESP_OK && memcmp(readback, data, size) != 0) {
            err = ESP_ERR_INVALID_RESPONSE;
        }
    }
    return err;
}

esp_err_t j79_configure(j79_t *j79, j79_info_t *info)
{
    for (unsigned attempt = 0; attempt < 5; ++attempt) {
        size_t length;
        if (j79_read_event(j79, &length) == ESP_OK && length != 0) {
            break;
        }
        j79->delay_ms(4);
    }

    j79->stage = "DeviceInfo";
    uint8_t request[COMMAND_SIZE] = {0xe2};
    esp_err_t err = command_read(j79, request, COMMAND_SIZE);
    if (err != ESP_OK) {
        return err;
    }
    info->platform = j79->packet[1];
    info->version = j79->packet[2];
    j79->max_packet = read_le16(j79->packet + 3);
    if (info->platform != 0xb0 || info->version != 1 ||
        j79->max_packet < 24 || j79->max_packet > J79_MAX_PACKET) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    uint8_t surface[16];
    j79->stage = "surface descriptor 0xd9";
    err = read_feature(j79, 0xd9, surface, sizeof(surface));
    if (err != ESP_OK) {
        return err;
    }
    info->left = (int16_t)read_le16(surface + 8);
    info->top = (int16_t)read_le16(surface + 10);
    info->right = (int16_t)read_le16(surface + 12);
    info->bottom = (int16_t)read_le16(surface + 14);
    if (info->left >= info->right || info->top >= info->bottom) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    uint8_t status[4];
    j79->stage = "calibration status 0x7f";
    err = read_feature(j79, 0x7f, status, sizeof(status));
    if (err != ESP_OK) {
        return err;
    }
    info->calibration_status = read_le16(status) | (uint32_t)read_le16(status + 2) << 16;

    uint8_t gain[2];
    j79->stage = "image gain 0x9f";
    err = read_feature(j79, 0x9f, gain, sizeof(gain));
    if (err != ESP_OK) {
        return err;
    }
    info->image_gain = read_le16(gain);
    if (info->image_gain == 0) {
        const uint8_t unity_gain[] = {0, 4};
        err = write_feature(j79, 0x9f, unity_gain, sizeof(unity_gain));
        if (err != ESP_OK) {
            return err;
        }
        info->image_gain = read_le16(unity_gain);
    }
    uint8_t settings[4];
    j79->stage = "touch settings 0xbf";
    err = read_feature(j79, 0xbf, settings, sizeof(settings));
    if (err == ESP_OK && !(settings[1] & 0x80)) {
        settings[1] |= 0x80;
        err = write_feature(j79, 0xbf, settings, sizeof(settings));
    }
    uint8_t mask;
    if (err == ESP_OK) {
        j79->stage = "touch report mask 0xc8";
        err = read_feature(j79, 0xc8, &mask, 1);
    }
    if (err == ESP_OK && !(mask & 1)) {
        mask |= 1;
        err = write_feature(j79, 0xc8, &mask, 1);
    }
    return err;
}

esp_err_t j79_read_event(j79_t *j79, size_t *length)
{
    uint8_t request[COMMAND_SIZE] = {0xeb, j79->sequence};
    uint8_t reply[COMMAND_SIZE];
    *length = 0;
    j79->stage = "event length";
    finish_command(request);
    esp_err_t err = j79->exchange(request, sizeof(request), reply, false);
    if (err != ESP_OK) {
        return err;
    }
    if (reply[0] != 0xe1) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    if (!valid_checksum(reply, sizeof(reply))) {
        return ESP_ERR_INVALID_CRC;
    }
    const size_t size = read_le16(reply + 1);
    if (size != 0) {
        if (size < 2 || size + J79_EVENT_HEADER_SIZE > j79->max_packet) {
            return ESP_ERR_INVALID_SIZE;
        }
        const size_t aligned = (size + J79_EVENT_HEADER_SIZE + 3) & ~(size_t)3;
        uint8_t *packet = j79->packet;
        j79->stage = "event payload";
        err = j79->exchange(NULL, aligned, packet, false);
        if (err != ESP_OK) {
            return err;
        }
        if ((packet[0] & 0xfe) != 0xea || read_le16(packet + 2) != size ||
            (uint8_t)checksum(packet, J79_EVENT_HEADER_SIZE) != 0) {
            return ESP_ERR_INVALID_RESPONSE;
        }
        if (!valid_checksum(packet + J79_EVENT_HEADER_SIZE, size)) {
            return ESP_ERR_INVALID_CRC;
        }
        *length = size - 2;
    }
    j79->sequence = 3 - j79->sequence;
    return ESP_OK;
}

esp_err_t j79_resync(j79_t *j79, size_t *length)
{
    uint8_t wake[COMMAND_SIZE] = {0xee};
    *length = 0;
    j79->stage = "event wake";
    finish_command(wake);
    esp_err_t err = j79->exchange(wake, sizeof(wake), NULL, false);
    if (err != ESP_OK) {
        return err;
    }
    j79->delay_ms(2);

    const uint8_t sequence = j79->sequence;
    err = j79_read_event(j79, length);
    if (err == ESP_OK) {
        return ESP_OK;
    }
    // The controller may already have consumed the original request.
    j79->sequence = 3 - sequence;
    err = j79_read_event(j79, length);
    if (err != ESP_OK) {
        j79->sequence = sequence;
    }
    return err;
}

static esp_err_t decode_report(const uint8_t *data, size_t len, void (*report)(const uint8_t *, size_t))
{
    if (len == 0 || data[0] != 0x44) {
        return ESP_OK;
    }
    if (len < CONTACT_OFFSET || data[16] > (len - CONTACT_OFFSET) / CONTACT_SIZE) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (report != NULL) {
        report(data + CONTACT_OFFSET, data[16]);
    }
    return ESP_OK;
}

static esp_err_t decode_mux(const uint8_t *data, size_t len, void (*report)(const uint8_t *, size_t))
{
    while (len != 0) {
        if (len < 4 || data[0] != 0x90) {
            return ESP_ERR_INVALID_RESPONSE;
        }
        const size_t size = read_le16(data + 2);
        if (size > len - 4) {
            return ESP_ERR_INVALID_SIZE;
        }
        if (data[1] & 1) {
            esp_err_t err = decode_report(data + 4, size, report);
            if (err != ESP_OK) {
                return err;
            }
        }
        data += size + 4;
        len -= size + 4;
    }
    return ESP_OK;
}

esp_err_t j79_decode_contacts(const uint8_t *data, size_t len, void (*report)(const uint8_t *, size_t))
{
    if (len == 0 || data[0] != 0x90) {
        return decode_report(data, len, report);
    }
    esp_err_t err = decode_mux(data, len, NULL);
    return err == ESP_OK ? decode_mux(data, len, report) : err;
}

bool j79_get_contact(const uint8_t *fingers, size_t index, j79_contact_t *contact)
{
    const uint8_t *finger = fingers + index * CONTACT_SIZE;
    if (finger[1] != 3 && finger[1] != 4) {
        return false;
    }
    *contact = (j79_contact_t){
        .id = finger[0],
        .x = (int16_t)read_le16(finger + 4),
        .y = (int16_t)read_le16(finger + 6),
    };
    return true;
}
