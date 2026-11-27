#pragma once

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

esp_err_t touch8_dfr_init(void);
void touch8_dfr_reset(void);

// Collect at most one message. Zero with a nonempty input means a bad header.
size_t touch8_dfr_receive(const uint8_t *data, size_t len);
size_t touch8_dfr_message_length(void);
// Bytes still needed for a message whose envelope has been validated.
size_t touch8_dfr_message_remaining(void);
// Return cache-line-aligned space inside the current validated message for DMA,
// or NULL if the caller must use its own buffer. Commit via touch8_dfr_receive().
uint8_t *touch8_dfr_dma_buffer(size_t length);
void touch8_dfr_process(size_t length);
