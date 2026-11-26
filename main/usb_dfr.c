#include "usb_dfr.h"

#include <stdlib.h>
#include "dfr_mcu_reference.h"
#include "device/usbd_pvt.h"
#include "display.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "usb_av.h"

enum {
    ENVELOPE_BYTES = 16,
    COMMAND_BYTES = 32,
    FRAME_PREFIX_BYTES = 48,
    RECT_HEADER_BYTES = 12,
    FRAME_FOOTER_BYTES = 80,
    FLAG_HOST_COMMAND = 0x1512,
    FLAG_FRAME = 0x0012,
};

static const char *TAG = "usb_dfr";
static uint8_t *message;
static uint8_t *framebuffer;
static size_t received;
static size_t expected;
static TaskHandle_t worker;
static uint8_t reply[sizeof(dfr_ginf_reply_seq0)];
static size_t reply_length;
static bool first_frame_sent;
static bool redraw_full;

static uint16_t read_le16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

void touch8_dfr_reset(void)
{
    received = 0;
    expected = 0;
}

size_t touch8_dfr_receive(const uint8_t *data, size_t len)
{
    size_t consumed = 0;
    if (received < ENVELOPE_BYTES) {
        consumed = tu_min32(len, ENVELOPE_BYTES - received);
        memcpy(message + received, data, consumed);
        received += consumed;
        if (received < ENVELOPE_BYTES) {
            return consumed;
        }

        expected = ENVELOPE_BYTES + (dfr_read_le32(message + 12) & 0x00ffffff);
        if (read_le16(message) != 2 || expected > DFR_MAX_MESSAGE_BYTES ||
            expected < ENVELOPE_BYTES + 1) {
            ESP_LOGW(TAG, "Invalid DFR header (version=%u, length=%zu)", read_le16(message), expected);
            touch8_dfr_reset();
            return 0;
        }
    }

    size_t body = tu_min32(len - consumed, expected - received);
    memcpy(message + received, data + consumed, body);
    received += body;
    return consumed + body;
}

size_t touch8_dfr_message_length(void)
{
    return received == expected ? expected : 0;
}

size_t touch8_dfr_message_remaining(void)
{
    return expected > received ? expected - received : 0;
}

// Return the footer only after validating all rectangles. The framebuffer is
// updated in a second pass so a malformed message cannot leave partial pixels.
static const uint8_t *find_footer(const uint8_t *data, size_t length)
{
    if (length < FRAME_PREFIX_BYTES + FRAME_FOOTER_BYTES || length % 16 != 0) {
        return NULL;
    }

    size_t offset = FRAME_PREFIX_BYTES;
    while (length - offset >= FRAME_FOOTER_BYTES) {
        const uint8_t *rect = data + offset;
        if (length - offset < FRAME_FOOTER_BYTES + 16 &&
            dfr_read_le32(rect + 12) == 0x0000fffe &&
            dfr_read_le32(rect + 28) == 0x00080001 &&
            dfr_read_le32(rect + 52) == 0x00080002 &&
            dfr_read_le32(rect + 76) == 0x0000ffff && data[0x12] == rect[0x20]) {
            return rect;
        }

        unsigned x = read_le16(rect);
        unsigned y = read_le16(rect + 2);
        unsigned width = read_le16(rect + 4);
        unsigned height = read_le16(rect + 6);
        uint32_t bytes = dfr_read_le32(rect + 8);
        if (width == 0 || height == 0 || x + width > DFR_WIDTH || y + height > DFR_HEIGHT ||
            bytes != width * height * 3 ||
            RECT_HEADER_BYTES + bytes > length - offset - FRAME_FOOTER_BYTES) {
            return NULL;
        }
        offset += RECT_HEADER_BYTES + bytes;
    }
    return NULL;
}

static bool flush_frame(unsigned x_start, unsigned x_end)
{
    if (redraw_full) {
        x_start = 0;
        x_end = DFR_WIDTH;
    }
    if (x_start >= x_end) {
        return true;
    }

    esp_err_t err = touch8_display_draw(framebuffer, x_start, x_end);
    // A failed transfer can leave GRAM out of sync with the composed frame.
    redraw_full = err != ESP_OK;
    if (redraw_full) {
        ESP_LOGE(TAG, "Display transfer failed: %s", esp_err_to_name(err));
    }
    return !redraw_full;
}

static size_t handle_frame(const uint8_t *data, size_t length)
{
    const uint8_t *footer = find_footer(data, length);
    if (footer == NULL) {
        ESP_LOGW(TAG, "Invalid DFR frame (%zu bytes)", length);
        return 0;
    }

    unsigned x_start = DFR_WIDTH;
    unsigned x_end = 0;
    for (const uint8_t *rect = data + FRAME_PREFIX_BYTES; rect < footer;) {
        unsigned x = read_le16(rect);
        unsigned y = read_le16(rect + 2);
        unsigned width = read_le16(rect + 4);
        unsigned height = read_le16(rect + 6);
        size_t stride = width * 3;
        x_start = tu_min32(x_start, x);
        x_end = tu_max32(x_end, x + width);
        const uint8_t *pixels = rect + RECT_HEADER_BYTES;
        for (unsigned row = 0; row < height; ++row) {
            memcpy(framebuffer + (y + row) * DFR_STRIDE + x * 3, pixels + row * stride, stride);
        }
        rect = pixels + height * stride;
    }

    uint64_t id = dfr_read_le64(footer + 32);
    if (!flush_frame(x_start, x_end)) {
        return 0;
    }
    if (!first_frame_sent && x_start < x_end) {
        ESP_LOGI(TAG, "First DFR frame %llu (%zu bytes) sent to panel", (unsigned long long)id, length);
        first_frame_sent = true;
    }
    return dfr_build_udcl(reply, sizeof(reply), id);
}

static size_t handle_message(const uint8_t *data, size_t length)
{
    uint16_t flags = read_le16(data + 2);
    if (flags == FLAG_FRAME) {
        return handle_frame(data, length);
    }
    if (flags != FLAG_HOST_COMMAND || length < COMMAND_BYTES ||
        dfr_read_le32(data + 28) != length - ENVELOPE_BYTES) {
        ESP_LOGW(TAG, "Unsupported DFR message (flags=%04x, length=%zu)", flags, length);
        return 0;
    }

    uint32_t tag = dfr_read_le32(data + 16);
    switch (tag) {
    case UINT32_C(0x47494e46): // GINF
        ESP_LOGI(TAG, "GINF request");
        return dfr_build_ginf(reply, sizeof(reply), dfr_read_le32(data + 20));
    case UINT32_C(0x52454459): // REDY
        ESP_LOGI(TAG, "Host ready");
        break;
    case UINT32_C(0x434c5244): // CLRD
        memset(framebuffer, 0, DFR_FRAMEBUFFER_BYTES);
        flush_frame(0, DFR_WIDTH);
        break;
    default:
        ESP_LOGD(TAG, "Unhandled DFR command %08lx", (unsigned long)tag);
        break;
    }
    return 0;
}

static void finish_message(void *arg)
{
    touch8_av_complete(reply, reply_length);
}

static void dfr_worker(void *arg)
{
    while (true) {
        uint32_t length = 0;
        xTaskNotifyWait(0, 0, &length, portMAX_DELAY);
        reply_length = handle_message(message, length);
        usbd_defer_func(finish_message, NULL, false);
    }
}

void touch8_dfr_process(size_t length)
{
    touch8_dfr_reset();
    xTaskNotify(worker, (uint32_t)length, eSetValueWithOverwrite);
}

esp_err_t touch8_dfr_init(void)
{
    if (worker != NULL) {
        return ESP_OK;
    }
    message = heap_caps_malloc(DFR_MAX_MESSAGE_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    framebuffer = heap_caps_calloc(1, DFR_FRAMEBUFFER_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (message != NULL && framebuffer != NULL &&
        xTaskCreate(dfr_worker, "dfr", 4096, NULL, 4, &worker) == pdPASS) {
        return ESP_OK;
    }
    free(message);
    free(framebuffer);
    message = NULL;
    framebuffer = NULL;
    return ESP_ERR_NO_MEM;
}
