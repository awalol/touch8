#include "usb_av.h"

#include "tinyusb.h"
#include "device/usbd_pvt.h"
#include "esp_cache.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "usb_dfr.h"

enum { RX_MAX_PACKET = 512, RX_BUFFER_SIZE = 32 * 1024, TX_EPSIZE = 128 };

static const char *TAG = "usb_av";
static struct {
    uint8_t rhport;
    uint8_t ep_out;
    uint8_t ep_in;
    uint16_t max_packet;
    bool receiving;
    bool processing;
    uint32_t session;
    uint32_t work_session;
    uint8_t *rx_buffer;
    uint16_t rx_capacity;
    size_t rx_length;
    size_t rx_offset;
    size_t reply_length;
    int64_t reply_frame_committed_at;
    int64_t in_frame_committed_at;
    touch8_av_udcl_timing_t last_udcl;
    uint8_t reply[TX_EPSIZE];
} av;

typedef struct {
    TUD_EPBUF_DEF(out, RX_BUFFER_SIZE);
    TUD_EPBUF_DEF(in, TX_EPSIZE);
} av_buffers_t;

CFG_TUD_MEM_SECTION static av_buffers_t epbuf;

static void av_pump(void)
{
    if (!av.ep_out || av.processing) {
        return;
    }

    if (av.reply_length) {
        if (!usbd_edpt_ready(av.rhport, av.ep_in)) {
            return;
        }
        memcpy(epbuf.in, av.reply, av.reply_length);
        if (!usbd_edpt_xfer(av.rhport, av.ep_in, epbuf.in, av.reply_length, false)) {
            ESP_LOGE(TAG, "Could not submit Bulk IN transfer");
            usbd_edpt_stall(av.rhport, av.ep_in);
            return;
        }
        av.in_frame_committed_at = av.reply_frame_committed_at;
        if (av.in_frame_committed_at != 0) {
            av.last_udcl.completed_at = 0;
        }
        av.reply_length = 0;
    }

    while (av.rx_offset < av.rx_length) {
        size_t used = touch8_dfr_receive(av.rx_buffer + av.rx_offset, av.rx_length - av.rx_offset);
        if (!used) {
            break;
        }
        av.rx_offset += used;
        size_t length = touch8_dfr_message_length();
        if (length) {
            av.processing = true;
            av.work_session = av.session;
            // Leave OUT unarmed until the worker releases the message buffer.
            touch8_dfr_process(length);
            return;
        }
    }

    av.rx_length = 0;
    av.rx_offset = 0;
    if (!av.receiving && usbd_edpt_ready(av.rhport, av.ep_out)) {
        // Read whole packets in batches within a known message. A single packet
        // at either end lets short messages and non-aligned tails complete promptly.
        size_t remaining = touch8_dfr_message_remaining();
        size_t batch = tu_min32(remaining, sizeof(epbuf.out));
        uint16_t packets = tu_max32(1, batch / av.max_packet);
        uint16_t length = packets * av.max_packet;
        av.rx_buffer = epbuf.out;
#if CFG_TUD_DWC2_DMA_ENABLE && CFG_TUD_MEM_DCACHE_ENABLE
        if (av.max_packet == RX_MAX_PACKET) {
            // DMA writes into the message buffer, so the batch is limited by
            // TinyUSB's uint16_t transfer length and whole USB packets.
            uint16_t direct_length = tu_min32(remaining, UINT16_MAX) / RX_MAX_PACKET * RX_MAX_PACKET;
            uint8_t *direct = touch8_dfr_dma_buffer(direct_length);
            // The whole aligned span belongs to this transfer; invalidate old
            // contents before DMA so a dirty line cannot overwrite received data.
            if (direct != NULL && esp_cache_msync(direct, direct_length, ESP_CACHE_MSYNC_FLAG_DIR_M2C) == ESP_OK) {
                av.rx_buffer = direct;
                length = direct_length;
            }
        }
#endif
        av.rx_capacity = length;
        av.receiving = usbd_edpt_xfer(av.rhport, av.ep_out, av.rx_buffer, length, false);
        if (!av.receiving) {
            ESP_LOGE(TAG, "Could not submit Bulk OUT transfer");
            usbd_edpt_stall(av.rhport, av.ep_out);
        }
    }
}

void touch8_av_complete(const uint8_t *reply, size_t length, int64_t frame_committed_at)
{
    av.processing = false;
    if (av.work_session == av.session && length <= sizeof(av.reply)) {
        memcpy(av.reply, reply, length);
        av.reply_length = length;
        av.reply_frame_committed_at = frame_committed_at;
    }
    av_pump();
}

touch8_av_udcl_timing_t touch8_av_last_udcl(void)
{
    return av.last_udcl;
}

static void av_init(void)
{
}

static void av_reset(uint8_t rhport)
{
    ++av.session;
    av.ep_out = 0;
    av.ep_in = 0;
    av.receiving = false;
    av.rx_length = 0;
    av.rx_offset = 0;
    av.reply_length = 0;
    av.in_frame_committed_at = 0;
    av.last_udcl.completed_at = 0;
    touch8_dfr_reset();
}

static uint16_t av_open(uint8_t rhport, const tusb_desc_interface_t *desc_intf, uint16_t max_len)
{
    TU_VERIFY(desc_intf->bInterfaceClass == TUSB_CLASS_AUDIO_VIDEO &&
              desc_intf->bInterfaceSubClass == 0 && desc_intf->bInterfaceProtocol == 0, 0);

    const uint16_t length = sizeof(*desc_intf) + 2 * sizeof(tusb_desc_endpoint_t);
    TU_VERIFY(max_len >= length && desc_intf->bNumEndpoints == 2, 0);

    const tusb_desc_endpoint_t *first = (const tusb_desc_endpoint_t *)tu_desc_next(desc_intf);
    const tusb_desc_endpoint_t *second = (const tusb_desc_endpoint_t *)tu_desc_next(first);
    const tusb_desc_endpoint_t *out = tu_edpt_dir(first->bEndpointAddress) == TUSB_DIR_OUT ? first : second;
    uint16_t max_packet = tu_edpt_packet_size(out);
    TU_VERIFY(max_packet > 0 && max_packet <= RX_MAX_PACKET, 0);

    TU_VERIFY(usbd_open_edpt_pair(rhport, (const uint8_t *)first, 2, TUSB_XFER_BULK,
                                  &av.ep_out, &av.ep_in), 0);
    TU_VERIFY(av.ep_out && av.ep_in, 0);
    av.rhport = rhport;
    av.max_packet = max_packet;
    ESP_LOGI(TAG, "Bulk OUT buffer: %u bytes (max packet %u)", RX_BUFFER_SIZE, max_packet);
    av_pump();
    return length;
}

static bool av_control_xfer_cb(uint8_t rhport, uint8_t stage, const tusb_control_request_t *request)
{
    if (stage == CONTROL_STAGE_SETUP && request->bmRequestType_bit.type == TUSB_REQ_TYPE_STANDARD &&
        request->bmRequestType_bit.recipient == TUSB_REQ_RCPT_ENDPOINT &&
        request->wValue == TUSB_REQ_FEATURE_EDPT_HALT) {
        if (request->bRequest == TUSB_REQ_SET_FEATURE && request->wIndex == av.ep_out) {
            av.receiving = false;
            av.rx_offset = av.rx_length = 0;
            touch8_dfr_reset();
        }
        if (request->bRequest == TUSB_REQ_CLEAR_FEATURE) {
            av_pump();
        }
    }
    return false;
}

static bool av_xfer_cb(uint8_t rhport, uint8_t endpoint, xfer_result_t result, uint32_t bytes)
{
    if (endpoint == av.ep_out) {
        if (!av.receiving) {
            return true;
        }
        av.receiving = false;
        if (result == XFER_RESULT_SUCCESS && bytes <= av.rx_capacity) {
#if CFG_TUD_DWC2_DMA_ENABLE && CFG_TUD_MEM_DCACHE_ENABLE
            // TinyUSB's completion invalidation rounds to its cache line size.
            // A short direct transfer may need the larger aligned PSRAM span.
            if (bytes != 0 && bytes < av.rx_capacity && av.rx_buffer != epbuf.out &&
                esp_cache_msync(av.rx_buffer, av.rx_capacity, ESP_CACHE_MSYNC_FLAG_DIR_M2C) != ESP_OK) {
                touch8_dfr_reset();
                ESP_LOGW(TAG, "Could not invalidate a short Bulk OUT transfer");
                av_pump();
                return true;
            }
#endif
            av.rx_length = bytes;
            av.rx_offset = 0;
        } else {
            touch8_dfr_reset();
            ESP_LOGW(TAG, "Bulk OUT transfer failed (%d)", result);
        }
    } else if (endpoint == av.ep_in) {
        if (result != XFER_RESULT_SUCCESS) {
            ESP_LOGW(TAG, "Bulk IN transfer failed (%d)", result);
        } else if (av.in_frame_committed_at != 0) {
            int64_t completed_at = esp_timer_get_time();
            av.last_udcl = (touch8_av_udcl_timing_t) {
                .completed_at = completed_at,
                .duration_us = completed_at - av.in_frame_committed_at,
            };
        }
        av.in_frame_committed_at = 0;
    }
    av_pump();
    return true;
}

static const usbd_class_driver_t av_driver = {
    .name = "AudioVideo",
    .init = av_init,
    .reset = av_reset,
    .open = av_open,
    .control_xfer_cb = av_control_xfer_cb,
    .xfer_cb = av_xfer_cb,
};

const usbd_class_driver_t *usbd_app_driver_get_cb(uint8_t *driver_count)
{
    *driver_count = 1;
    return &av_driver;
}
