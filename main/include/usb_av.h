//
// Created by awalol on 2026/11/26.
//

#ifndef TOUCH8_USB_AV_H
#define TOUCH8_USB_AV_H

void tud_av_rx_cb(const uint8_t *buffer, uint32_t len);
uint32_t tud_av_write(const void *buffer, uint32_t len);

#endif //TOUCH8_USB_AV_H
