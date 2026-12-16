//
// Created by awalol on 2026/11/19.
//

#include <stdio.h>
#include <inttypes.h>

#include "esp_check.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_ldo_regulator.h"
#include "esp_log.h"
#include "wt_bsp.h"
#include "hal/mipi_dsi_hal.h"
#include "hal/mipi_dsi_host_ll.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_lcd_panel_io.h"

#include "include/display.h"

#define MIPI_RESET_IO 31
#define TOUCHBAR_WIDTH 2170
#define TOUCHBAR_HEIGHT 60

static const char *TAG = "display";

#define REGFLAG_DELAY         0XFE
#define REGFLAG_END_OF_TABLE  0xFC   /* END OF REGISTERS MARKER */

struct touchbar_disp_cmd {
    uint8_t cmd; // 0x3C
    uint8_t rgb[TOUCHBAR_HEIGHT][3]; // 一行 60 个像素
};

struct LCM_setting_table {
    uint8_t cmd;
    uint8_t count;
    uint8_t para_list[52];
};

static struct LCM_setting_table lcm_initialization_setting[] = {
    // 退出休眠
    {0x11, 0, {}},
    {REGFLAG_DELAY, 200, {}},

    // 初始化序列
    {0x2A, 4, {0x00, 0x00, 0x00, 0x3B}},
    {0x2B, 4, {0x00, 0x00, 0x08, 0x79}},
    {0x2C, 1, {0xFF}},

    // 设置屏幕亮度
    {0x51, 1, {0xFF}},

    {0xB0, 1, {0xAC}},
    {REGFLAG_DELAY, 10, {}},
    {0xD4, 5, {0x07, 0xC0, 0x80, 0x00, 0x80}},
    {0xB0, 1, {0xCA}},
    {0x35, 0, {}},

    // 开启显示
    {0x29, 0, {}},

    // 应用亮度
    {0x53, 1, {0x20}},

    // {, , {}},

    {REGFLAG_END_OF_TABLE, 0x00, {}}
};

esp_err_t lcd_power_on() {
    gpio_config_t reset_config = {
        .pin_bit_mask = BIT(MIPI_RESET_IO),
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&reset_config), TAG, "configure reset GPIO failed");

    gpio_set_level(MIPI_RESET_IO, 1);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(MIPI_RESET_IO, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(MIPI_RESET_IO, 1);

    return ESP_OK;
}

esp_err_t lcd_panel_init(esp_lcd_panel_io_handle_t io) {
    dsi_host_dev_t *host = MIPI_DSI_LL_GET_HOST(0);
    // 让时钟Lane保持LP
    mipi_dsi_host_ll_set_clock_lane_state(host, MIPI_DSI_LL_CLOCK_LANE_STATE_LP);
    vTaskDelay(pdMS_TO_TICKS(10));

    for (uint32_t i = 0;; i++) {
        if (lcm_initialization_setting[i].cmd == REGFLAG_END_OF_TABLE) {
            break;
        }
        if (lcm_initialization_setting[i].cmd == REGFLAG_DELAY) {
            vTaskDelay(pdMS_TO_TICKS(lcm_initialization_setting[i].count));
        } else {
            ESP_RETURN_ON_ERROR(esp_lcd_panel_io_tx_param(io,
                                    lcm_initialization_setting[i].cmd,
                                    lcm_initialization_setting[i].para_list,
                                    lcm_initialization_setting[i].count),
                                TAG,
                                "send command failed");
        }
    }

    mipi_dsi_host_ll_set_clock_lane_state(host, MIPI_DSI_LL_CLOCK_LANE_STATE_HS);

    return ESP_OK;
}

esp_err_t lcd_panel_get_id(esp_lcd_panel_io_handle_t io) {
    uint8_t id[4] = {0};
    ESP_RETURN_ON_ERROR(esp_lcd_panel_io_rx_param(io, 0x04, id, sizeof(id)),
                        TAG,
                        "receive get id failed");

    ESP_LOGI(TAG, "Touchbar ID: %02x %02x %02x", id[0], id[1], id[2]);

    return ESP_OK;
}

esp_err_t touch8_display_init() {
    ESP_LOGI(TAG, "Initializing TouchBar Display");
    esp_err_t ret;

    esp_lcd_dsi_bus_handle_t mipi_dsi_bus = NULL;
    esp_lcd_dsi_bus_config_t bus_config = {
        .bus_id = 0,
        .num_data_lanes = 1,
        // .lane_bit_rate_mbps = 400
        .lane_bit_rate_mbps = 513 // firmware value
    };

    // DBI 接口主要用作 esp_lcd 组件中的控制 IO 层。使用该接口可读写 LCD 设备内部的配置寄存器。
    esp_lcd_panel_io_handle_t mipi_dbi_io = NULL;
    esp_lcd_dbi_io_config_t dbi_config = {
        .virtual_channel = 0,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8
    };

    esp_ldo_channel_handle_t dphy_ldo = NULL;
    const esp_ldo_channel_config_t dphy_ldo_config = {
        .chan_id = 3,
        .voltage_mv = 2500,
    };
    ESP_GOTO_ON_ERROR(esp_ldo_acquire_channel(&dphy_ldo_config, &dphy_ldo), err, TAG, "enable DSI PHY LDO failed");

    ESP_GOTO_ON_ERROR(esp_lcd_new_dsi_bus(&bus_config,&mipi_dsi_bus), err, TAG, "create dsi bus failed");
    ESP_GOTO_ON_ERROR(esp_lcd_new_panel_io_dbi(mipi_dsi_bus,&dbi_config,&mipi_dbi_io), err, TAG,
                      "create dbi io failed");

    ESP_GOTO_ON_ERROR(lcd_power_on(), err, TAG, "lcd_power_on failed");
    ESP_GOTO_ON_ERROR(lcd_panel_init(mipi_dbi_io), err, TAG, "lcd_panel_init failed");
    ESP_GOTO_ON_ERROR(lcd_panel_get_id(mipi_dbi_io), err, TAG, "lcd_panel_get_id failed");

    struct touchbar_disp_cmd data = {.cmd = 0x3C};
    mipi_dsi_hal_context_t pixel_tx = {.host = MIPI_DSI_LL_GET_HOST(bus_config.bus_id)};
    mipi_dsi_host_ll_set_gen_long_wr_speed_mode(pixel_tx.host, MIPI_DSI_LL_TRANS_SPEED_HS);

    /*for (unsigned y = 0; y < TOUCHBAR_HEIGHT; ++y) {
        data.rgb[y][0] = 255;
        data.rgb[y][1] = 255;
        data.rgb[y][2] = 255;
    }

    while (1) {
        mipi_dsi_hal_host_gen_write_long_packet(&pixel_tx, dbi_config.virtual_channel,
                                              MIPI_DSI_DT_GENERIC_LONG_WRITE, &data, sizeof(data));
    }*/

    enum { ROWS = 2170, HUE_PERIOD = 6 * 256 };

    static const uint8_t rainbow[][3] = {
        {255, 0, 0}, // 红
        {255, 255, 0}, // 黄
        {0, 255, 0}, // 绿
        {0, 255, 255}, // 青
        {0, 0, 255}, // 蓝
        {255, 0, 255}, // 紫
        {255, 0, 0}, // 回到红
    };

    unsigned phase = 60;

    while (1) {
        for (unsigned x = 0; x < ROWS; ++x) {
            unsigned hue = (x * HUE_PERIOD / ROWS + phase) % HUE_PERIOD;
            unsigned segment = hue >> 8;
            unsigned t = hue & 0xFF;
            uint8_t rgb[3];

            for (unsigned c = 0; c < 3; ++c) {
                unsigned a = rainbow[segment][c];
                unsigned b = rainbow[segment + 1][c];
                rgb[c] = (a * (256 - t) + b * t) >> 8;
            }

            for (unsigned y = 0; y < 60; ++y) {
                data.rgb[y][0] = rgb[0];
                data.rgb[y][1] = rgb[1];
                data.rgb[y][2] = rgb[2];
            }

            mipi_dsi_hal_host_gen_write_long_packet(&pixel_tx, dbi_config.virtual_channel,
                                                    MIPI_DSI_DT_GENERIC_LONG_WRITE, &data, sizeof(data));
        }

        phase = (phase + 12) % HUE_PERIOD;

        vTaskDelay(1);
    }
    return ESP_OK;

err:
    ESP_LOGE(TAG, "Touch Bar Display startup stopped: %s", esp_err_to_name(ret));
    if (mipi_dbi_io) {
        esp_lcd_panel_io_del(mipi_dbi_io);
    }
    if (mipi_dsi_bus) {
        esp_lcd_del_dsi_bus(mipi_dsi_bus);
    }
    if (dphy_ldo) {
        esp_ldo_release_channel(dphy_ldo);
    }
    return ESP_FAIL;
}
