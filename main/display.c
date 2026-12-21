#include "display.h"

#include <string.h>
#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_ldo_regulator.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal/mipi_dsi_hal.h"
#include "hal/mipi_dsi_host_ll.h"

enum {
    PANEL_WIDTH = 2170,
    PANEL_HEIGHT = 60,
    RESET_GPIO = 31,
    DSI_BUS = 0,
    DSI_VC = 0,
    FIFO_TIMEOUT_US = 10000,
    GET_ADDRESS_MODE = 0x0b,
    SET_ADDRESS_MODE = 0x36,
    WRITE_MEMORY_START = 0x2c,
    WRITE_MEMORY_CONTINUE = 0x3c,
    PANEL_COLUMN_REVERSE = 1 << 6,
};

static const char *TAG = "display";
static esp_lcd_dsi_bus_handle_t panel_bus;
static dsi_host_dev_t *const host = MIPI_DSI_LL_GET_HOST(DSI_BUS);

static const uint8_t column_window[] = {0x2a, 0x00, 0x00, 0x00, PANEL_HEIGHT - 1};

static esp_err_t wait_tx_empty(void)
{
    int64_t deadline = esp_timer_get_time() + FIFO_TIMEOUT_US;
    while (!mipi_dsi_host_ll_gen_is_cmd_fifo_empty(host) ||
           !mipi_dsi_host_ll_gen_is_write_fifo_empty(host)) {
        if (esp_timer_get_time() >= deadline) {
            return ESP_ERR_TIMEOUT;
        }
    }
    return ESP_OK;
}

static esp_err_t wait_cmd_space(int64_t deadline)
{
    while (mipi_dsi_host_ll_gen_is_cmd_fifo_full(host)) {
        if (esp_timer_get_time() >= deadline) {
            return ESP_ERR_TIMEOUT;
        }
    }
    return ESP_OK;
}

static esp_err_t write_long_packet(uint32_t first_word, const uint32_t *remaining_words, uint16_t len)
{
    int64_t deadline = esp_timer_get_time() + FIFO_TIMEOUT_US;
    uint32_t word = first_word;
    for (size_t sent = sizeof(word); ; sent += sizeof(word)) {
        while (mipi_dsi_host_ll_gen_is_write_fifo_full(host)) {
            if (esp_timer_get_time() >= deadline) {
                return ESP_ERR_TIMEOUT;
            }
        }
        mipi_dsi_host_ll_gen_write_payload_fifo(host, word);
        if (sent >= len) {
            break;
        }
        word = *remaining_words++;
    }

    esp_err_t ret = wait_cmd_space(deadline);
    if (ret == ESP_OK) {
        mipi_dsi_host_ll_gen_set_packet_header(host, DSI_VC, MIPI_DSI_DT_GENERIC_LONG_WRITE,
                                               len >> 8, len & 0xff);
    }
    return ret;
}

static esp_err_t write_command(const uint8_t *packet, uint16_t len)
{
    if (len > 2) {
        uint32_t words[2] = {0};
        if (len > sizeof(words)) {
            return ESP_ERR_INVALID_SIZE;
        }
        memcpy(words, packet, len);
        return write_long_packet(words[0], words + 1, len);
    }

    esp_err_t ret = wait_cmd_space(esp_timer_get_time() + FIFO_TIMEOUT_US);
    if (ret == ESP_OK) {
        mipi_dsi_host_ll_gen_set_packet_header(host, DSI_VC,
                                               len == 1 ? MIPI_DSI_DT_GENERIC_SHORT_WRITE_1
                                                        : MIPI_DSI_DT_GENERIC_SHORT_WRITE_2,
                                               len == 1 ? 0 : packet[1], packet[0]);
    }
    return ret;
}

static esp_err_t set_write_window(unsigned x_start, unsigned x_end)
{
    // The mounted display's x axis maps to the native GRAM page address.
    unsigned last = x_end - 1;
    const uint8_t page_window[] = {0x2b, x_start >> 8, x_start & 0xff, last >> 8, last & 0xff};
    ESP_RETURN_ON_ERROR(write_command(column_window, sizeof(column_window)), TAG, "set column window");
    return write_command(page_window, sizeof(page_window));
}

static esp_err_t reset_panel(void)
{
    const gpio_config_t reset = {
        .pin_bit_mask = 1ULL << RESET_GPIO,
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_RETURN_ON_ERROR(gpio_set_level(RESET_GPIO, 1), TAG, "set panel reset high");
    ESP_RETURN_ON_ERROR(gpio_config(&reset), TAG, "configure panel reset");
    vTaskDelay(pdMS_TO_TICKS(10));
    ESP_RETURN_ON_ERROR(gpio_set_level(RESET_GPIO, 0), TAG, "assert panel reset");
    vTaskDelay(pdMS_TO_TICKS(100));
    ESP_RETURN_ON_ERROR(gpio_set_level(RESET_GPIO, 1), TAG, "release panel reset");
    vTaskDelay(pdMS_TO_TICKS(10));
    return ESP_OK;
}

static esp_err_t init_panel(void)
{
    static const struct {
        uint8_t len;
        uint8_t delay_ms;
        uint8_t data[6];
    } commands[] = {
        {1, 200, {0x11}},
        // The native GRAM columns run along the mounted screen's short edge.
        {2, 0,   {SET_ADDRESS_MODE, PANEL_COLUMN_REVERSE}},
        {2, 0,   {WRITE_MEMORY_START, 0xff}},
        {2, 0,   {0x51, 192}},
        {2, 10,  {0xb0, 0xac}},
        {6, 0,   {0xd4, 0x07, 0xc0, 0x80, 0x00, 0x80}},
        {2, 0,   {0xb0, 0xca}},
        {1, 0,   {0x35}},
        {1, 0,   {0x29}},
        {2, 20,  {0x53, 0x20}},
    };

    mipi_dsi_host_ll_set_clock_lane_state(host, MIPI_DSI_LL_CLOCK_LANE_STATE_LP);
    mipi_dsi_host_ll_enable_te_ack(host, false);
    mipi_dsi_host_ll_enable_cmd_ack(host, false);
    mipi_dsi_host_ll_set_gen_short_wr_speed_mode(host, 1, MIPI_DSI_LL_TRANS_SPEED_LP);
    mipi_dsi_host_ll_set_gen_short_wr_speed_mode(host, 2, MIPI_DSI_LL_TRANS_SPEED_LP);
    mipi_dsi_host_ll_set_gen_long_wr_speed_mode(host, MIPI_DSI_LL_TRANS_SPEED_LP);

    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i) {
        bool initial_window = commands[i].data[0] == WRITE_MEMORY_START;
        if (initial_window) {
            ESP_RETURN_ON_ERROR(set_write_window(0, PANEL_WIDTH), TAG, "set initial panel window");
        }
        ESP_RETURN_ON_ERROR(write_command(commands[i].data, commands[i].len), TAG,
                            "send panel command %02x", commands[i].data[0]);
        if (initial_window || commands[i].delay_ms) {
            ESP_RETURN_ON_ERROR(wait_tx_empty(), TAG, "wait for panel command");
        }
        if (commands[i].delay_ms) {
            vTaskDelay(pdMS_TO_TICKS(commands[i].delay_ms));
        }
    }

    uint8_t id[3] = {0};
    mipi_dsi_hal_context_t hal = {.host = host};
    mipi_dsi_host_ll_set_gen_short_rd_speed_mode(host, 1, MIPI_DSI_LL_TRANS_SPEED_LP);
    mipi_dsi_host_ll_set_mrps_speed_mode(host, MIPI_DSI_LL_TRANS_SPEED_LP);
    if (mipi_dsi_hal_host_gen_read_short_packet(&hal, DSI_VC, MIPI_DSI_DT_GENERIC_READ_REQUEST_1,
                                                0x04, id, sizeof(id))) {
        ESP_LOGI(TAG, "Panel ID: %02x %02x %02x", id[0], id[1], id[2]);
    } else {
        ESP_LOGW(TAG, "Panel ID read timed out");
    }
    uint8_t address_mode = 0;
    if (!mipi_dsi_hal_host_gen_read_short_packet(&hal, DSI_VC, MIPI_DSI_DT_GENERIC_READ_REQUEST_1,
                                                 GET_ADDRESS_MODE, &address_mode, sizeof(address_mode))) {
        ESP_LOGW(TAG, "Panel address mode read timed out");
    } else if (address_mode != PANEL_COLUMN_REVERSE) {
        ESP_LOGW(TAG, "Panel address mode 0x%02x differs from 0x%02x", address_mode, PANEL_COLUMN_REVERSE);
    } else {
        ESP_LOGI(TAG, "Panel address mode: 0x%02x", address_mode);
    }
    mipi_dsi_host_ll_enable_bta(host, false);
    mipi_dsi_host_ll_set_clock_lane_state(host, MIPI_DSI_LL_CLOCK_LANE_STATE_HS);
    vTaskDelay(pdMS_TO_TICKS(10));
    return ESP_OK;
}

esp_err_t touch8_display_init(void)
{
    const esp_lcd_dsi_bus_config_t bus = {
        .bus_id = DSI_BUS,
        .num_data_lanes = 1,
        .lane_bit_rate_mbps = 513,
    };
    const esp_ldo_channel_config_t ldo = {.chan_id = 3, .voltage_mv = 2500};
    esp_ldo_channel_handle_t ldo_handle = NULL;
    esp_err_t ret;

    ESP_RETURN_ON_ERROR(esp_ldo_acquire_channel(&ldo, &ldo_handle), TAG, "enable DSI PHY supply");
    ESP_GOTO_ON_ERROR(esp_lcd_new_dsi_bus(&bus, &panel_bus), fail, TAG, "create DSI bus");
    ESP_GOTO_ON_ERROR(reset_panel(), fail, TAG, "reset Touch Bar panel");
    ESP_GOTO_ON_ERROR(init_panel(), fail, TAG, "initialize Touch Bar panel");
    ESP_LOGI(TAG, "Initialized 2170x60 Touch Bar panel, 1 DSI lane");
    return ESP_OK;

fail:
    if (panel_bus != NULL) {
        esp_lcd_del_dsi_bus(panel_bus);
        panel_bus = NULL;
    }
    esp_ldo_release_channel(ldo_handle);
    return ret;
}

esp_err_t touch8_display_rainbow(unsigned phase)
{
    if (panel_bus == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    mipi_dsi_host_ll_set_gen_long_wr_speed_mode(host, MIPI_DSI_LL_TRANS_SPEED_LP);
    ESP_RETURN_ON_ERROR(set_write_window(0, PANEL_WIDTH), TAG, "set panel write window");
    ESP_RETURN_ON_ERROR(wait_tx_empty(), TAG, "drain panel window commands");
    // The payload FIFO can empty before the final LP bits have reached the panel.
    esp_rom_delay_us(20);
    mipi_dsi_host_ll_set_gen_long_wr_speed_mode(host, MIPI_DSI_LL_TRANS_SPEED_HS);

    static const uint8_t colors[][3] = {
        {255, 0, 0}, {255, 255, 0}, {0, 255, 0}, {0, 255, 255},
        {0, 0, 255}, {255, 0, 255}, {255, 0, 0},
    };
    enum { PERIOD = 6 * 256, ROW_BYTES = 1 + PANEL_HEIGHT * 3 };
    // Pad the final FIFO word, but send only the command and RGB888 pixels.
    uint32_t words[(ROW_BYTES + 3) / 4] = {0};
    uint8_t *row = (uint8_t *)words;
    for (unsigned x = 0; x < PANEL_WIDTH; ++x) {
        unsigned hue = (x * PERIOD / PANEL_WIDTH + phase * 12) % PERIOD;
        unsigned segment = hue / 256;
        unsigned t = hue % 256;
        row[0] = x == 0 ? WRITE_MEMORY_START : WRITE_MEMORY_CONTINUE;
        for (unsigned c = 0; c < 3; ++c) {
            row[1 + c] = (colors[segment][c] * (256 - t) + colors[segment + 1][c] * t) / 256;
        }
        for (unsigned y = 1; y < PANEL_HEIGHT; ++y) {
            memcpy(row + 1 + 3 * y, row + 1, 3);
        }
        ESP_RETURN_ON_ERROR(write_long_packet(words[0], words + 1, ROW_BYTES),
                            TAG, "write panel column %u", x);
    }
    ESP_RETURN_ON_ERROR(wait_tx_empty(), TAG, "drain panel FIFO");
    esp_rom_delay_us(10);
    return ESP_OK;
}
