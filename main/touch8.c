#include "display.h"
#include "esp_err.h"
#include "esp_log.h"
#include "touch.h"
#include "usb_device.h"

static const char *TAG = "touch8";

void app_main(void)
{
    esp_err_t ret = touch8_display_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Display initialization failed: %s", esp_err_to_name(ret));
    }

    ret = touch8_usb_device_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "USB initialization failed: %s", esp_err_to_name(ret));
        return;
    }

    ret = touch8_touch_init();
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "SPI touch unavailable: %s", esp_err_to_name(ret));
    }
}
