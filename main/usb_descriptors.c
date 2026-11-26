//
// Created by awalol on 2026/11/20.
//
#include "tinyusb.h"
#include "usb_descriptors.h"

static const char *strings[] = {
    (char[]){0x09, 0x04}, // 0: English (US)
    "Touch8", // 1: Manufacturer
    "Touch Bar", // 2: Product
    "1234567890", // 3: Serial number (example)
};

// Interface number, string index, EP Out & IN address, EP size
#define TUD_AUDIO_VIDEO_DESCRIPTOR(_itfnum, _stridx, _epout, _epin, _epsize) \
  /* Interface */\
  9, TUSB_DESC_INTERFACE, _itfnum, 0, 2, TUSB_CLASS_AUDIO_VIDEO, 0x00, 0x00, _stridx,\
  /* Endpoint Out */\
  7, TUSB_DESC_ENDPOINT, _epout, TUSB_XFER_BULK, U16_TO_U8S_LE(_epsize), 0,\
  /* Endpoint In */\
  7, TUSB_DESC_ENDPOINT, _epin, TUSB_XFER_BULK, U16_TO_U8S_LE(_epsize), 0

static const uint8_t config_descriptor_hs[] = {
    TUD_CONFIG_DESCRIPTOR(1, 2, 0, 64, 0, 100),

    TUD_AUDIO_VIDEO_DESCRIPTOR(0, 0, 0x02, 0x85, 512),
    TUD_HID_INOUT_DESCRIPTOR(1, 0, HID_ITF_PROTOCOL_NONE, 65, 0x01, 0x81, 7, 4)
};

static const uint8_t config_descriptor_fs[] = {
    TUD_CONFIG_DESCRIPTOR(1, 2, 0, 64, 0, 100),

    TUD_AUDIO_VIDEO_DESCRIPTOR(0, 0, 0x02, 0x85, 64),
    TUD_HID_INOUT_DESCRIPTOR(1, 0, HID_ITF_PROTOCOL_NONE, 65, 0x01, 0x81, 7, 1)
};

static const tusb_desc_device_qualifier_t qualifier_descriptors = {
    .bLength = 0x0A,
    .bDescriptorType = TUSB_DESC_DEVICE_QUALIFIER,
    .bcdUSB = 0x0200,
    .bDeviceClass = 0,
    .bDeviceSubClass = 0,
    .bDeviceProtocol = 0,
    .bMaxPacketSize0 = 64,
    .bNumConfigurations = 1,
    .bReserved = 0
};

static const tusb_desc_device_t device_descriptor = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = 0,
    .bDeviceSubClass = 0,
    .bDeviceProtocol = 0,
    .bMaxPacketSize0 = 64,
    .idVendor = 0x05AC,
    .idProduct = 0x8600, // T1: 0x8600 T2: 0x8302
    .bcdDevice = 0x0101,
    .iManufacturer = 1,
    .iProduct = 2,
    .iSerialNumber = 3,
    .bNumConfigurations = 1,
};

static const uint8_t hid_report_descriptor[] = {
    0x06, 0x00, 0xFF,       /* Usage Page (Vendor 0xff00) */
    0x09, 0x16,             /* Usage 0x16：DFR application */
    0xA1, 0x01,             /* Collection (Application) */
    0x85, 0x01,             /* Report ID 1 */
    0x05, 0x0D,             /* Usage Page (Digitizers) */
    0x09, 0x22,             /* Usage (Finger) */
    0xA1, 0x02,             /* Collection (Logical) */
    0x09, 0x42,             /* Usage (Tip Switch) */
    0x15, 0x00, 0x25, 0x01, /* Logical Min0 / Max1 */
    0x75, 0x01, 0x95, 0x01, /* Report Size1, Count1 */
    0x81, 0x02,             /* Input (Data, Variable, Absolute) */
    0x75, 0x07, 0x95, 0x01, /* 7-bit padding */
    0x81, 0x03,             /* Input (Constant) */
    0x09, 0x51,             /* Usage (Contact Identifier) */
    0x15, 0x00, 0x26, 0xFF, 0x00, /* Logical Min0 / Max255 */
    0x75, 0x08, 0x95, 0x01, /* 8-bit contact ID */
    0x81, 0x02,
    0x05, 0x01,             /* Usage Page (Generic Desktop) */
    0x09, 0x30, 0x09, 0x31, /* Usage X, Y */
    0x15, 0x00, 0x26, 0xFF, 0x7F, /* Logical Min0 / Max32767 */
    0x75, 0x10, 0x95, 0x02, /* 16-bit X + 16-bit Y */
    0x81, 0x02,             /* Absolute axes */
    0xC0, 0xC0              /* End Logical / Application */
};

uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance) {
    return hid_report_descriptor;
}

const tinyusb_desc_config_t touch8_usb_descriptors = {
    .device = &device_descriptor,
    .qualifier = &qualifier_descriptors,
    .string = strings,
    .string_count = 4,
    .full_speed_config = config_descriptor_fs,
    .high_speed_config = config_descriptor_hs,
};
