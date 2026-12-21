#include "display.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "wt_bsp.h"

void app_main(void)
{
    ESP_ERROR_CHECK(wt_bsp_init());
    ESP_ERROR_CHECK(touch8_display_init());

    for (unsigned phase = 0; ; phase = (phase + 1) % 128) {
        ESP_ERROR_CHECK(touch8_display_rainbow(phase));
        vTaskDelay(1);
    }
}
