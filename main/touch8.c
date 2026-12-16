#include "display.h"
#include "esp_check.h"
#include "esp_err.h"
#include "esp_log.h"
// #include "usb_device.h"
#include "wt_bsp.h"

static const char *TAG = "touch8";

void app_main(void) {
    ESP_LOGI(TAG, "Initializing BSP");
    esp_err_t ret = wt_bsp_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "BSP initialization failed: %s", esp_err_to_name(ret));
        return;
    }

    ESP_GOTO_ON_ERROR(touch8_display_init(), err, TAG, "initialize display failed");

    // ESP_GOTO_ON_ERROR(touch8_usb_device_init(), err, TAG, "initialize USB device failed");
    return;

err:
    ESP_LOGE(TAG, "Touch Bar startup stopped: %s", esp_err_to_name(ret));
}
