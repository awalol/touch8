#include "usb_dfr.h"

#include <inttypes.h>
#include <stdlib.h>
#include "dfr_mcu_reference.h"
#include "device/usbd_pvt.h"
#include "display.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "usb_av.h"

enum {
    ENVELOPE_BYTES = 16,
    COMMAND_BYTES = 32,
    FRAME_PREFIX_BYTES = 48,
    RECT_HEADER_BYTES = 12,
    FRAME_FOOTER_BYTES = 80,
    FLAG_HOST_COMMAND = 0x1512,
    FLAG_FRAME = 0x0012,
    MERGE_COLUMN_GAP = 16,
    FRAME_REUSE_MIN_BYTES = 128 * 1024,
    PROFILE_INTERVAL_US = 1000000,
    PARALLEL_COMPOSE_MIN_PIXELS = 16384,
    DFR_DMA_ALIGNMENT = CONFIG_CACHE_L1_CACHE_LINE_SIZE > CONFIG_CACHE_L2_CACHE_LINE_SIZE
                       ? CONFIG_CACHE_L1_CACHE_LINE_SIZE : CONFIG_CACHE_L2_CACHE_LINE_SIZE,
};

typedef struct {
    _Alignas(DFR_DMA_ALIGNMENT) bool changed[DFR_WIDTH];
    unsigned x_start;
    unsigned x_end;
    uint64_t id;
    size_t rectangle_bytes;
    bool repeated;
    unsigned parallel_rectangles;
} frame_update_t;

typedef struct {
    const uint8_t *pixels;
    size_t stride;
    unsigned x;
    unsigned y;
    unsigned height;
} compose_input_t;

typedef struct {
    unsigned start;
    unsigned end;
} column_range_t;

typedef struct {
    int64_t started_at;
    int64_t ready_at;
    touch8_av_udcl_timing_t previous_udcl;
    unsigned chunks;
    size_t direct_bytes;
} message_timing_t;

static const char *TAG = "usb_dfr";
static uint8_t *message;
static uint8_t *previous_frame;
static size_t previous_rectangle_bytes;
static touch8_display_row_t *framebuffer;
static size_t received;
static size_t expected;
static message_timing_t message_timing;
static TaskHandle_t worker;
static uint8_t reply[sizeof(dfr_ginf_reply_seq0)];
static size_t reply_length;
static int64_t reply_frame_committed_at;
static bool first_frame_sent;
static bool redraw_full;

#if CONFIG_FREERTOS_NUMBER_OF_CORES > 1
static TaskHandle_t compose_helper;
static SemaphoreHandle_t compose_done;
static struct {
    const compose_input_t *input;
    bool *changed;
    unsigned start;
    unsigned end;
    column_range_t result;
} compose_job;
#endif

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
    if (received == 0 && len != 0) {
        message_timing.started_at = esp_timer_get_time();
        message_timing.previous_udcl = touch8_av_last_udcl();
        message_timing.chunks = 0;
        message_timing.direct_bytes = 0;
    }
    message_timing.chunks += len != 0;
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
    if (message + received == data + consumed) {
        message_timing.direct_bytes += body;
    } else {
        memcpy(message + received, data + consumed, body);
    }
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

uint8_t *touch8_dfr_dma_buffer(size_t length)
{
    if (length == 0 || length > touch8_dfr_message_remaining() ||
        ((received | length) & (DFR_DMA_ALIGNMENT - 1)) != 0) {
        return NULL;
    }
    return message + received;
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
    esp_err_t err = touch8_display_draw(framebuffer, x_start, x_end);
    // A failed transfer can leave GRAM out of sync with the composed frame.
    redraw_full = err != ESP_OK;
    if (redraw_full) {
        ESP_LOGE(TAG, "Display transfer failed: %s", esp_err_to_name(err));
    }
    return !redraw_full;
}

static bool flush_changed_columns(const frame_update_t *update, unsigned *columns)
{
    if (redraw_full) {
        *columns = DFR_WIDTH;
        return flush_frame(0, DFR_WIDTH);
    }

    for (unsigned start = update->x_start; start < update->x_end;) {
        unsigned end = start + 1;
        // Leave short gaps in the same window to amortize the LP window commands.
        for (unsigned x = end; x < update->x_end && x - end < MERGE_COLUMN_GAP; ++x) {
            if (update->changed[x]) {
                end = x + 1;
            }
        }
        if (!flush_frame(start, end)) {
            return false;
        }
        *columns += end - start;
        start = end;
        while (start < update->x_end && !update->changed[start]) {
            ++start;
        }
    }
    return true;
}

static column_range_t compose_columns(const compose_input_t *input, unsigned start, unsigned end, bool *changed)
{
    unsigned height = input->height;
    size_t stride = input->stride;
    column_range_t result = {.start = DFR_WIDTH};
    for (unsigned x = start; x < end; ++x) {
        const uint8_t *src = input->pixels + (x - input->x) * 3;
        uint8_t *dst = (uint8_t *)framebuffer[x].words + 1 + input->y * 3;
        unsigned row = 0;
        while (row < height && memcmp(dst + row * 3, src + row * stride, 3) == 0) {
            ++row;
        }
        if (row == height) {
            continue;
        }
        changed[x] = true;
        result.start = tu_min32(result.start, x);
        result.end = x + 1;
        for (; row < height; ++row) {
            memcpy(dst + row * 3, src + row * stride, 3);
        }
    }
    return result;
}

#if CONFIG_FREERTOS_NUMBER_OF_CORES > 1
static void compose_helper_task(void *arg)
{
    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        compose_job.result = compose_columns(compose_job.input, compose_job.start, compose_job.end, compose_job.changed);
        xSemaphoreGive(compose_done);
    }
}
#endif

static const uint8_t *compose_rectangle(const uint8_t *rect, frame_update_t *update)
{
    unsigned width = read_le16(rect + 4);
    const compose_input_t input = {
        .pixels = rect + RECT_HEADER_BYTES,
        .stride = width * 3,
        .x = read_le16(rect),
        .y = read_le16(rect + 2),
        .height = read_le16(rect + 6),
    };
    unsigned end = input.x + width;
    unsigned split = end;
#if CONFIG_FREERTOS_NUMBER_OF_CORES > 1
    if (compose_helper != NULL && width >= 2 * DFR_DMA_ALIGNMENT &&
        width * input.height >= PARALLEL_COMPOSE_MIN_PIXELS) {
        // Split on cache-line boundaries in both the panel rows and the dirty map.
        split = (input.x + width / 2 + DFR_DMA_ALIGNMENT / 2) & ~(DFR_DMA_ALIGNMENT - 1);
        compose_job.input = &input;
        compose_job.changed = update->changed;
        compose_job.start = split;
        compose_job.end = end;
        xTaskNotifyGive(compose_helper);
    }
#endif

    column_range_t result = compose_columns(&input, input.x, split, update->changed);
#if CONFIG_FREERTOS_NUMBER_OF_CORES > 1
    if (split != end) {
        xSemaphoreTake(compose_done, portMAX_DELAY);
        result.start = tu_min32(result.start, compose_job.result.start);
        result.end = tu_max32(result.end, compose_job.result.end);
        ++update->parallel_rectangles;
    }
#endif
    update->x_start = tu_min32(update->x_start, result.start);
    update->x_end = tu_max32(update->x_end, result.end);
    return input.pixels + input.height * input.stride;
}

static size_t compose_frame(const uint8_t *data, size_t length, frame_update_t *update)
{
    const uint8_t *footer = find_footer(data, length);
    if (footer == NULL) {
        ESP_LOGW(TAG, "Invalid DFR frame (%zu bytes)", length);
        return 0;
    }

    update->x_start = DFR_WIDTH;
    update->x_end = 0;
    update->parallel_rectangles = 0;
    const uint8_t *rectangles = data + FRAME_PREFIX_BYTES;
    update->rectangle_bytes = footer - rectangles;
    update->repeated = update->rectangle_bytes >= FRAME_REUSE_MIN_BYTES &&
                       update->rectangle_bytes == previous_rectangle_bytes &&
                       memcmp(rectangles, previous_frame + FRAME_PREFIX_BYTES, update->rectangle_bytes) == 0;
    if (!update->repeated) {
        memset(update->changed, 0, sizeof(update->changed));
        for (const uint8_t *rect = rectangles; rect < footer;) {
            rect = compose_rectangle(rect, update);
        }
    }

    update->id = dfr_read_le64(footer + 32);
    return dfr_build_udcl(reply, sizeof(reply), update->id);
}

static size_t handle_command(const uint8_t *data, size_t length)
{
    uint16_t flags = read_le16(data + 2);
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
        memset(framebuffer, 0, DFR_WIDTH * sizeof(*framebuffer));
        previous_rectangle_bytes = 0;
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
    touch8_av_complete(reply, reply_length, reply_frame_committed_at);
}

static void retain_frame(size_t rectangle_bytes)
{
    if (previous_frame == NULL || rectangle_bytes < FRAME_REUSE_MIN_BYTES) {
        previous_rectangle_bytes = 0;
        return;
    }

    // Keep the validated message in place and hand the other buffer back to USB.
    uint8_t *next_message = previous_frame;
    previous_frame = message;
    message = next_message;
    previous_rectangle_bytes = rectangle_bytes;
}

static void report_frame_timing(size_t bytes, unsigned columns, const message_timing_t *timing,
                                int64_t work_started_at, int64_t composed_at, int64_t drawn_at,
                                const frame_update_t *update)
{
    static int64_t last_frame_at;
    static int64_t last_report_at;
    static int64_t max_gap_us;
    static unsigned frames;
    static unsigned repeats;

    int64_t gap_us = timing->ready_at - last_frame_at;
    if (last_frame_at && gap_us > max_gap_us) {
        max_gap_us = gap_us;
    }
    last_frame_at = timing->ready_at;
    ++frames;
    repeats += update->repeated;
    if (last_report_at && drawn_at - last_report_at < PROFILE_INTERVAL_US) {
        return;
    }
    const touch8_av_udcl_timing_t *udcl = &timing->previous_udcl;
    int64_t udcl_us = udcl->completed_at ? udcl->duration_us : -1;
    int64_t after_udcl_us = udcl->completed_at ? timing->started_at - udcl->completed_at : -1;
    ESP_LOGI(TAG, "DFR timing: frames=%u bytes=%zu columns=%u gap_max=%" PRId64
                 " rx=%" PRId64 " queue=%" PRId64 " compose=%" PRId64 " dsi=%" PRId64
                 " prev_udcl=%" PRId64 " after_udcl=%" PRId64 " us repeats=%u chunks=%u direct=%zu parallel=%u",
             frames, bytes, columns, max_gap_us, timing->ready_at - timing->started_at,
             work_started_at - timing->ready_at, composed_at - work_started_at, drawn_at - composed_at,
             udcl_us, after_udcl_us, repeats, timing->chunks, timing->direct_bytes, update->parallel_rectangles);
    last_report_at = drawn_at;
    max_gap_us = 0;
    frames = 0;
    repeats = 0;
}

static void dfr_worker(void *arg)
{
    static frame_update_t update;
    while (true) {
        uint32_t length = 0;
        xTaskNotifyWait(0, 0, &length, portMAX_DELAY);
        int64_t work_started_at = esp_timer_get_time();
        message_timing_t timing = message_timing;
        bool frame = read_le16(message + 2) == FLAG_FRAME;
        reply_length = frame ? compose_frame(message, length, &update) : handle_command(message, length);
        int64_t composed_at = frame && reply_length ? esp_timer_get_time() : 0;
        reply_frame_committed_at = composed_at;
        if (composed_at) {
            retain_frame(update.rectangle_bytes);
        }

        // UDCL acknowledges pixels committed to the framebuffer. USB can now reuse
        // the message buffer; only this worker can modify the framebuffer or GRAM.
        usbd_defer_func(finish_message, NULL, false);
        if (!composed_at) {
            continue;
        }

        unsigned columns = 0;
        if (!flush_changed_columns(&update, &columns)) {
            // The host may stop sending after UDCL. Attempt repair even if it does.
            if (!flush_frame(0, DFR_WIDTH)) {
                continue;
            }
            columns = DFR_WIDTH;
        }
        int64_t drawn_at = esp_timer_get_time();
        if (!first_frame_sent && columns != 0) {
            ESP_LOGI(TAG, "First DFR frame %llu (%zu bytes) sent to panel", (unsigned long long)update.id, length);
            first_frame_sent = true;
        }
        report_frame_timing(length, columns, &timing, work_started_at, composed_at, drawn_at, &update);
    }
}

void touch8_dfr_process(size_t length)
{
    message_timing.ready_at = esp_timer_get_time();
    touch8_dfr_reset();
    xTaskNotify(worker, (uint32_t)length, eSetValueWithOverwrite);
}

esp_err_t touch8_dfr_init(void)
{
    if (worker != NULL) {
        return ESP_OK;
    }
    const unsigned rx_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA;
    message = heap_caps_aligned_alloc(DFR_DMA_ALIGNMENT, DFR_MAX_MESSAGE_BYTES, rx_caps);
    framebuffer = heap_caps_aligned_calloc(DFR_DMA_ALIGNMENT, DFR_WIDTH, sizeof(*framebuffer),
                                           MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (message != NULL && framebuffer != NULL) {
        previous_frame = heap_caps_aligned_alloc(DFR_DMA_ALIGNMENT, DFR_MAX_MESSAGE_BYTES, rx_caps);
        if (xTaskCreatePinnedToCore(dfr_worker, "dfr", 4096, NULL, 4, &worker, 0) == pdPASS) {
#if CONFIG_FREERTOS_NUMBER_OF_CORES > 1
            compose_done = xSemaphoreCreateBinary();
            if (compose_done != NULL &&
                xTaskCreatePinnedToCore(compose_helper_task, "dfr_compose", 2048, NULL, 4, &compose_helper, 1) != pdPASS) {
                vSemaphoreDelete(compose_done);
                compose_done = NULL;
            }
#endif
            return ESP_OK;
        }
    }
    free(message);
    free(framebuffer);
    free(previous_frame);
    message = NULL;
    framebuffer = NULL;
    previous_frame = NULL;
    return ESP_ERR_NO_MEM;
}
