//
// Created by awalol on 2026/11/20.
//

#include "esp_log.h"
#include "tinyusb.h"
#include "device/usbd_pvt.h"
#include "usb_av.h"

static const char *TAG = "usb_av";

typedef struct {
    uint8_t itf_num;
    uint8_t ep_out;
    uint8_t ep_in;
    uint16_t rx_xfer_len;
    uint8_t rhport;
} av_interface_t;

static av_interface_t av_itf;

#define RX_EPSIZE 512
#define TX_EPSIZE 128

typedef struct {
    TUD_EPBUF_DEF(epout, RX_EPSIZE);

    TUD_EPBUF_DEF(epin, TX_EPSIZE);
} av_epbuf_t;

CFG_TUD_MEM_SECTION static av_epbuf_t av_epbuf;

static void av_init() {
}

static void av_reset(uint8_t rhport) {
    av_itf.itf_num = 0;
    av_itf.ep_out = 0;
    av_itf.ep_in = 0;
    av_itf.rhport = 0;
}

static uint16_t av_open(uint8_t rhport, tusb_desc_interface_t const *desc_intf, uint16_t max_len) {
    TU_VERIFY(desc_intf->bInterfaceClass == TUSB_CLASS_AUDIO_VIDEO &&
              desc_intf->bInterfaceSubClass == 0 &&
              desc_intf->bInterfaceProtocol == 0, 0);

    const uint16_t drv_len = sizeof(tusb_desc_interface_t) + 2 * sizeof(tusb_desc_endpoint_t);
    TU_VERIFY(max_len >= drv_len && desc_intf->bNumEndpoints == 2, 0);
    // 从描述符打开一对 USB 端点，并把 IN、OUT 地址写给你的驱动
    TU_VERIFY(usbd_open_edpt_pair(rhport, tu_desc_next(desc_intf), 2, TUSB_XFER_BULK,
                  &av_itf.ep_out, &av_itf.ep_in), 0);

    const uint8_t *p_desc = tu_desc_next(desc_intf);
    const tusb_desc_endpoint_t *desc_ep = (const tusb_desc_endpoint_t *) p_desc;

    av_itf.itf_num = desc_intf->bInterfaceNumber;
    av_itf.rx_xfer_len = tu_edpt_packet_size(desc_ep);
    av_itf.rhport = rhport;

    if (av_itf.ep_out != 0) {
        TU_ASSERT(usbd_edpt_xfer(rhport, av_itf.ep_out, av_epbuf.epout, av_itf.rx_xfer_len, false));
    }

    return drv_len;
}


// 处理主机通过 EP0 发来的控制请求
static bool av_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request) {
    return false;
}

void tud_av_rx_cb(const uint8_t *buffer, uint32_t len) {
    // uint8_t *rx = av_epbuf.epout;

    ESP_LOG_BUFFER_HEXDUMP(TAG, buffer, len,ESP_LOG_DEBUG);
}

uint32_t tud_av_write(const void *buffer, uint32_t len) {
    TU_VERIFY(usbd_edpt_claim(av_itf.rhport, av_itf.ep_in), 0);
    const uint32_t xact_len = tu_min32(len, TX_EPSIZE);
    memcpy(av_epbuf.epin, buffer, xact_len);
    TU_ASSERT(usbd_edpt_xfer(av_itf.rhport, av_itf.ep_in, av_epbuf.epin, (uint16_t)xact_len, false), 0);
    return xact_len;
}

// 处理驱动所属的非 EP0 端点的传输完成事件
static bool av_xfer_cb(uint8_t rhport, uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes) {
    if (ep_addr == av_itf.ep_out) {
        tud_av_rx_cb(av_epbuf.epout, xferred_bytes);

        usbd_edpt_xfer(rhport, av_itf.ep_out, av_epbuf.epout, av_itf.rx_xfer_len, false);
    } else if (ep_addr == av_itf.ep_in) {
        // Send Complete
    }

    return true;
}

static usbd_class_driver_t const av_driver =
{
#if CFG_TUSB_DEBUG >= CFG_TUD_LOG_LEVEL
    .name = DRIVER_NAME("AudioVideo"),
#endif
    .init = av_init,
    .reset = av_reset,
    .open = av_open,
    .control_xfer_cb = av_control_xfer_cb,
    .xfer_cb = av_xfer_cb,
};

usbd_class_driver_t const *usbd_app_driver_get_cb(uint8_t *driver_count) {
    *driver_count = 1;
    return &av_driver;
}
