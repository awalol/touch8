#ifndef DFR_MCU_REFERENCE_H
#define DFR_MCU_REFERENCE_H

/* MCU 移植参考，配套 ../13-mcu-implementation-summary.md。
 * USB 枚举由目标 USB 栈完成；这里不是完整固件。
 * HID report 与 GINF 数据已对照既有实验原始文件。
 * Device/Configuration 是按实验结构整理的 MCU 模板，未在 MCU 实测。
 * EP 地址 02/85/81/01 是模板选择，必须与控制器和 USB 栈一致。
 * 多字节字段均显式按 LE 编码，不使用未对齐的指针强制转换。
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum {
    DFR_AV_INTERFACE = 0,
    DFR_HID_INTERFACE = 1,
    DFR_BULK_OUT = 0x02,
    DFR_BULK_IN = 0x85,
    DFR_HID_IN = 0x81,
    DFR_HID_OUT = 0x01,
    DFR_WIDTH = 2170,
    DFR_HEIGHT = 60,
    DFR_STRIDE = 6510,
    DFR_FRAMEBUFFER_BYTES = 390600,
    DFR_MAX_MESSAGE_BYTES = 0x80000
};

static const uint8_t dfr_usb_device[] = {
    0x12, 0x01,             /* bLength=18, DEVICE */
    0x00, 0x02,             /* bcdUSB=0x0200 */
    0x00, 0x00, 0x00,       /* 每个接口独立指定 class/subclass/protocol */
    0x40,                   /* EP0 maxPacketSize=64 */
    0xAC, 0x05,             /* idVendor=0x05AC，沿用已验证实验身份 */
    0x00, 0x86,             /* idProduct=0x8600 */
    0x01, 0x01,             /* bcdDevice=0x0101 */
    0x01, 0x02, 0x03,       /* Manufacturer/Product/Serial string index */
    0x01                    /* 唯一 Configuration */
};

/* HS：64 bytes = Config9 + AV(9+7+7) + HID(9+9+7+7)。
 * HID OUT 保留与 Linux hidg 双端点相同的结构，本 report 没有 Output。
 * bmAttributes=0x80：总线供电、不声明 Remote Wakeup。
 * bMaxPower=0x32：100mA；接屏后按真实电源设计修改。
 */
static const uint8_t dfr_usb_config_hs[] = {
    0x09, 0x02, 0x40, 0x00, 0x02, 0x01, 0x00, 0x80, 0x32,
    /* Interface 0: alt0, 2 endpoints, AV class10/sub00/proto00 */
    0x09, 0x04, 0x00, 0x00, 0x02, 0x10, 0x00, 0x00, 0x00,
    0x07, 0x05, 0x02, 0x02, 0x00, 0x02, 0x00, /* Bulk OUT02, 512 */
    0x07, 0x05, 0x85, 0x02, 0x00, 0x02, 0x00, /* Bulk IN85, 512 */
    /* Interface 1: HID class03, subclass0, protocol0（非 Boot） */
    0x09, 0x04, 0x01, 0x00, 0x02, 0x03, 0x00, 0x00, 0x00,
    /* HID 1.01, country0, one Report descriptor, length65 */
    0x09, 0x21, 0x01, 0x01, 0x00, 0x01, 0x22, 0x41, 0x00,
    /* HS bInterval=4 -> 2^(4-1) * 125us = 1ms */
    0x07, 0x05, 0x81, 0x03, 0x07, 0x00, 0x04, /* Interrupt IN81 */
    0x07, 0x05, 0x01, 0x03, 0x07, 0x00, 0x04  /* Interrupt OUT01 */
};

static const uint8_t dfr_usb_config_fs[] = {
    0x09, 0x02, 0x40, 0x00, 0x02, 0x01, 0x00, 0x80, 0x32,
    0x09, 0x04, 0x00, 0x00, 0x02, 0x10, 0x00, 0x00, 0x00,
    0x07, 0x05, 0x02, 0x02, 0x40, 0x00, 0x00, /* FS Bulk max64 */
    0x07, 0x05, 0x85, 0x02, 0x40, 0x00, 0x00,
    0x09, 0x04, 0x01, 0x00, 0x02, 0x03, 0x00, 0x00, 0x00,
    0x09, 0x21, 0x01, 0x01, 0x00, 0x01, 0x22, 0x41, 0x00,
    0x07, 0x05, 0x81, 0x03, 0x07, 0x00, 0x01, /* FS interval=1ms */
    0x07, 0x05, 0x01, 0x03, 0x07, 0x00, 0x01
};

/* 仅双速设备提供 Qualifier；FS-only 固件应按规范 STALL 此请求。 */
static const uint8_t dfr_usb_qualifier[] = {
    0x0A, 0x06, 0x00, 0x02, 0x00, 0x00, 0x00, 0x40, 0x01, 0x00
};

static const uint8_t dfr_usb_string0[] = {0x04, 0x03, 0x09, 0x04}; /* en-US */
static const uint8_t dfr_usb_string1[] = { /* UTF-16LE: DFR Research */
    0x1A, 0x03, 0x44, 0x00, 0x46, 0x00, 0x52, 0x00, 0x20, 0x00,
    0x52, 0x00, 0x65, 0x00, 0x73, 0x00, 0x65, 0x00, 0x61, 0x00,
    0x72, 0x00, 0x63, 0x00, 0x68, 0x00
};
static const uint8_t dfr_usb_string2[] = { /* UTF-16LE: DFR MCU */
    0x10, 0x03, 0x44, 0x00, 0x46, 0x00, 0x52, 0x00, 0x20, 0x00,
    0x4D, 0x00, 0x43, 0x00, 0x55, 0x00
};
static const uint8_t dfr_usb_string3[] = { /* UTF-16LE: DFRMCU0001 */
    0x16, 0x03, 0x44, 0x00, 0x46, 0x00, 0x52, 0x00, 0x4D, 0x00,
    0x43, 0x00, 0x55, 0x00, 0x30, 0x00, 0x30, 0x00, 0x30, 0x00,
    0x31, 0x00
};

/* 与 tests/mouse-free/dfr-digitizer-report.bin 逐字节一致。 */
static const uint8_t dfr_hid_report[] = {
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

/* 完整65字节 GINF 回复；seq=0，与实测 tx-47494e46-000000.bin 一致。
 * 不能固定使用seq=0：见下方 dfr_build_ginf()。
 */
static const uint8_t dfr_ginf_reply_seq0[] = {
    0x02, 0x00, 0x12, 0x01, /* version2, device flags0x0112 */
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x31, 0x00, 0x00, 0x00, /* body length49 (16 + payload33) */
    0x46, 0x4E, 0x49, 0x47, /* numeric GINF 0x47494e46, LE */
    0x00, 0x00, 0x00, 0x00, /* seq，回显主机请求偏移0x14 */
    0x00, 0x00, 0x00, 0x00, /* 保留 */
    0x31, 0x00, 0x00, 0x00, /* generic body length49 */
    0x7A, 0x08, 0x00, 0x00, /* width2170 */
    0x3C, 0x00, 0x00, 0x00, /* height60 */
    0x18,                   /* bpp24；后续u32从非对齐位置开始 */
    0x6E, 0x19, 0x00, 0x00, /* bytesPerRow6510 */
    0x00, 0x00, 0x00, 0x00, /* orientation0 */
    0x00, 0x00, 0x00, 0x00, /* bitmapInfo0 */
    0x41, 0x42, 0x47, 0x52, /* pixelFormat 标签 0x52474241，与上面的 24bpp 一起使用 */
    0xD7, 0xA3, 0x08, 0x41, /* float32 LE widthInches8.54 */
    0xFC, 0xA9, 0x71, 0x3E  /* float32 LE heightInches0.236 */
};

static inline uint32_t dfr_read_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline uint64_t dfr_read_le64(const uint8_t *p) {
    return (uint64_t)dfr_read_le32(p) | ((uint64_t)dfr_read_le32(p + 4) << 32);
}
static inline void dfr_write_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

/* 调用前检查完整GINF请求 >=32 bytes，且tag正确。
 * 缓冲必须活到USB IN DMA发送完成；返回0表示容量不足。
 */
static inline size_t dfr_build_ginf(uint8_t *dst, size_t capacity, uint32_t seq) {
    if (capacity < sizeof(dfr_ginf_reply_seq0)) return 0;
    memcpy(dst, dfr_ginf_reply_seq0, sizeof(dfr_ginf_reply_seq0));
    dfr_write_le32(dst + 0x14, seq);
    return sizeof(dfr_ginf_reply_seq0);
}

/* 使用footer中的完整64-bit ID，不要只回header中的低8-bit。
 * sequence采用已验证Linux responder的约定：frameID低32-bit。
 */
static inline size_t dfr_build_udcl(uint8_t *dst, size_t capacity, uint64_t frame_id) {
    if (capacity < 40) return 0;
    memset(dst, 0, 40);
    dst[0] = 0x02;
    dst[2] = 0x12; dst[3] = 0x01; /* flags0x0112 */
    dfr_write_le32(dst + 0x0C, 24);
    dfr_write_le32(dst + 0x10, UINT32_C(0x5544434C));
    dfr_write_le32(dst + 0x14, (uint32_t)frame_id);
    dfr_write_le32(dst + 0x1C, 24);
    dfr_write_le32(dst + 0x20, (uint32_t)frame_id);
    dfr_write_le32(dst + 0x24, (uint32_t)(frame_id >> 32));
    return 40;
}

/* OTHER_SPEED_CONFIGURATION：必须返回“另一速度”的配置，type改为7。
 * current_high_speed非0：当前HS，返回FS参数；反之返回HS参数。
 */
static inline size_t dfr_build_other_speed(uint8_t *dst, size_t capacity,
                                           int current_high_speed) {
    if (capacity < sizeof(dfr_usb_config_hs)) return 0;
    memcpy(dst, current_high_speed ? dfr_usb_config_fs : dfr_usb_config_hs,
           sizeof(dfr_usb_config_hs));
    dst[1] = 0x07;
    return sizeof(dfr_usb_config_hs);
}

#endif /* DFR_MCU_REFERENCE_H */
