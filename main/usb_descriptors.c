//
// Created by awalol on 2026/11/20.
//
#include "tinyusb.h"
#include "dfr_mcu_reference.h"
#include "usb_descriptors.h"
#include "usb_touch_report.h"

#if CFG_TUD_HID != 1
#error "Touch8 requires CONFIG_TINYUSB_HID_COUNT=1"
#endif

enum {
    DFR_HID_INTERFACE = 0,
    DFR_AV_INTERFACE = 1, // Matches DFRDisplayKm's 05AC:8600 MI_01 binding.
};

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

// The J79/A1706 m8DFRHID interface encodes ten four-byte contacts and twelve
// vendor bytes. This expands to the 782-byte 14Y901 descriptor in the research.
#define DFR_FINGER_DESCRIPTOR \
    0x05, 0x0d, 0x09, 0x22, 0xa1, 0x02, \
    0x05, 0x0d, 0x09, 0x38, 0x75, 0x04, 0x95, 0x01, 0x81, 0x02, \
    0x09, 0x33, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02, \
    0x09, 0x32, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x01, 0x81, 0x02, \
    0x75, 0x02, 0x95, 0x01, 0x81, 0x01, \
    0x05, 0x01, 0x09, 0x30, 0x15, 0x00, 0x26, U16_TO_U8S_LE(DFR_TOUCH_X_MAX), \
    0x75, 0x10, 0x95, 0x01, 0x81, 0x02, \
    0x09, 0x31, 0x15, 0x00, 0x25, DFR_TOUCH_Y_MAX, 0x75, 0x08, 0x95, 0x01, 0x81, 0x02, 0xc0

static const uint8_t a1706_touch_descriptor[] = {
    0x05, 0x0d, 0x09, 0x05, 0xa1, 0x01, // Touch Pad application.
    DFR_FINGER_DESCRIPTOR, DFR_FINGER_DESCRIPTOR, DFR_FINGER_DESCRIPTOR, DFR_FINGER_DESCRIPTOR, DFR_FINGER_DESCRIPTOR,
    DFR_FINGER_DESCRIPTOR, DFR_FINGER_DESCRIPTOR, DFR_FINGER_DESCRIPTOR, DFR_FINGER_DESCRIPTOR, DFR_FINGER_DESCRIPTOR,
    0x06, 0x00, 0xff, 0x09, 0x23, 0xa1, 0x00, // Apple vendor data collection.
    0x06, 0x11, 0xff, 0x09, 0x01, 0x95, 0x01, 0x75, 0x40, 0x81, 0x02,
    0x09, 0x02, 0x75, 0x20, 0x95, 0x01, 0x81, 0x02, 0xc0,
    0x06, 0x00, 0xff, 0x09, 0x16, 0xa1, 0x01, 0xc0, 0xc0, // DFR application marker.
};

_Static_assert(sizeof(a1706_touch_descriptor) == 782, "Invalid A1706 HID descriptor length");

#define TOUCH8_DFR_HID_DESCRIPTOR(_interval) \
    9, TUSB_DESC_INTERFACE, DFR_HID_INTERFACE, 0, 1, TUSB_CLASS_HID, 0, 1, 0, \
    9, HID_DESC_TYPE_HID, U16_TO_U8S_LE(0x0101), 0, 1, HID_DESC_TYPE_REPORT, \
        U16_TO_U8S_LE(sizeof(a1706_touch_descriptor)), \
    7, TUSB_DESC_ENDPOINT, DFR_HID_IN, TUSB_XFER_INTERRUPT, U16_TO_U8S_LE(64), _interval

#define TOUCH8_CONFIG_LENGTH (TUD_CONFIG_DESC_LEN + 9 + 7 + 7 + TUD_HID_DESC_LEN)

static const uint8_t config_descriptor_hs[] = {
    TUD_CONFIG_DESCRIPTOR(1, 2, 0, TOUCH8_CONFIG_LENGTH, 0, 100),

    TOUCH8_DFR_HID_DESCRIPTOR(5),
    TUD_AUDIO_VIDEO_DESCRIPTOR(DFR_AV_INTERFACE, 0, DFR_BULK_OUT, DFR_BULK_IN, 512)
};

static const uint8_t config_descriptor_fs[] = {
    TUD_CONFIG_DESCRIPTOR(1, 2, 0, TOUCH8_CONFIG_LENGTH, 0, 100),

    TOUCH8_DFR_HID_DESCRIPTOR(2),
    TUD_AUDIO_VIDEO_DESCRIPTOR(DFR_AV_INTERFACE, 0, DFR_BULK_OUT, DFR_BULK_IN, 64)
};

_Static_assert(sizeof(config_descriptor_hs) == TOUCH8_CONFIG_LENGTH, "Invalid HS configuration length");
_Static_assert(sizeof(config_descriptor_fs) == TOUCH8_CONFIG_LENGTH, "Invalid FS configuration length");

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
    .bcdDevice = 0x0103,
    .iManufacturer = 1,
    .iProduct = 2,
    .iSerialNumber = 3,
    .bNumConfigurations = 1,
};

uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance) {
    return a1706_touch_descriptor;
}

const tinyusb_desc_config_t touch8_usb_descriptors = {
    .device = &device_descriptor,
    .qualifier = &qualifier_descriptors,
    .string = strings,
    .string_count = 4,
    .full_speed_config = config_descriptor_fs,
    .high_speed_config = config_descriptor_hs,
};
