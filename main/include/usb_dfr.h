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
void touch8_dfr_process(size_t length);
