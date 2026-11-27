#include "touch.h"

#ifdef TOUCH8_HAS_J79_FIRMWARE

#include <string.h>

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "touch_j79.h"
#include "usb_touch_report.h"

enum {
    TOUCH_GPIO2 = GPIO_NUM_26,
    TOUCH_MISO = GPIO_NUM_27,  // PH13
    TOUCH_SCLK = GPIO_NUM_28,  // PH11
    TOUCH_MOSI = GPIO_NUM_29,  // PH12
    TOUCH_CS = GPIO_NUM_30,    // PH14
    TOUCH_DETECT = GPIO_NUM_32,
    TOUCH_LID = GPIO_NUM_33,   // PE13
    TOUCH_CLKIN = GPIO_NUM_34, // PE10
    TOUCH_RESET = GPIO_NUM_36, // PE11
    TOUCH_IRQ = GPIO_NUM_16,   // PE12
    TOUCH_SPI_HZ = 125000,
    TOUCH_REF_HZ = 32768,
    SPI_CHUNK = 16384,
    TOUCH_CS_IDLE_US = 200,
    EVENT_POLL_MS = 30,
    EVENT_RESYNC_INTERVAL = 4,
    EVENT_RESTART_MS = 300,
    BOOT_RETRY_MS = 2000,
};

extern const uint8_t j79_firmware[] asm("_binary_j79_firmware_bin_start");
#ifdef TOUCH8_HAS_J79_CALIBRATION
extern const uint8_t j79_calibration_blob[] asm("_binary_j79_calibration_bin_start");
static const uint8_t *const j79_calibration = j79_calibration_blob;
#else
static const uint8_t *const j79_calibration = NULL;
#endif

static const char *TAG = "touch_j79";
static const ledc_mode_t clock_mode = LEDC_LOW_SPEED_MODE;
static const ledc_channel_t clock_channel = LEDC_CHANNEL_0;
static bool clock_routed;
static spi_device_handle_t spi;
static int64_t cs_ready_at_us;
static uint8_t tx_buffer[J79_MAX_PACKET];
static uint8_t rx_buffer[J79_MAX_PACKET];
static j79_info_t info;
static struct {
    bool active;
    j79_contact_t contact;
} slots[DFR_TOUCH_SLOTS];

static void delay_ms(unsigned ms)
{
    if (ms < portTICK_PERIOD_MS) {
        esp_rom_delay_us(ms * 1000);
        return;
    }
    vTaskDelay(pdMS_TO_TICKS(ms) + 1);
}

static void gpio_spi_transfer(const uint8_t *tx, size_t len, uint8_t *rx)
{
    // Match the tested J79 adapter waveform, sampling during the high phase.
    for (size_t i = 0; i < len; ++i) {
        uint8_t value = 0;
        for (unsigned mask = 0x80; mask != 0; mask >>= 1) {
            gpio_set_level(TOUCH_MOSI, (tx[i] & mask) != 0);
            esp_rom_delay_us(4);
            gpio_set_level(TOUCH_SCLK, 1);
            esp_rom_delay_us(3);
            value = (value << 1) | gpio_get_level(TOUCH_MISO);
            esp_rom_delay_us(1);
            gpio_set_level(TOUCH_SCLK, 0);
        }
        if (rx != NULL) {
            rx[i] = value;
        }
        if ((i & 4095) == 4095) {
            vTaskDelay(1);
        }
    }
}

static esp_err_t spi_transfer(const uint8_t *tx, size_t len, uint8_t *rx)
{
    if (spi == NULL) {
        gpio_spi_transfer(tx, len, rx);
        return ESP_OK;
    }
    spi_transaction_t transaction = {
        .length = len * 8,
        .tx_buffer = tx,
        .rx_buffer = rx,
    };
    return spi_device_transmit(spi, &transaction);
}

static void wait_for_cs_idle(void)
{
    const int64_t wait_us = cs_ready_at_us - esp_timer_get_time();
    if (wait_us > 0) {
        esp_rom_delay_us((uint32_t)wait_us);
    }
}

static esp_err_t exchange(const uint8_t *tx, size_t len, uint8_t *rx, bool boot_ack)
{
    // Let packet processing overlap the CS-high interval.
    wait_for_cs_idle();
    if (spi != NULL) {
        ESP_RETURN_ON_ERROR(spi_device_acquire_bus(spi, portMAX_DELAY), TAG, "acquire touch SPI");
    }
    gpio_set_level(TOUCH_CS, 0);
    esp_rom_delay_us(10);
    esp_err_t err = ESP_OK;
    if (boot_ack) {
        // P4 limits each SPI transaction to less than 32 KiB. CS stays low
        // over the whole RAM upload, including the final ACK clocks.
        while (len > sizeof(tx_buffer) - 2 && err == ESP_OK) {
            size_t chunk = len - (sizeof(tx_buffer) - 2);
            if (chunk > SPI_CHUNK) {
                chunk = SPI_CHUNK;
            }
            err = spi_transfer(tx, chunk, NULL);
            tx += chunk;
            len -= chunk;
        }
        if (err == ESP_OK) {
            if (len != 0) {
                memcpy(tx_buffer, tx, len);
            }
            tx_buffer[len] = 0x1a;
            tx_buffer[len + 1] = 0xa1;
            err = spi_transfer(tx_buffer, len + 2, rx_buffer);
            if (err == ESP_OK) {
                memcpy(rx, rx_buffer + len, 2);
            }
        }
    } else {
        if (tx == NULL) {
            memset(tx_buffer, 0xa5, len);
            tx = tx_buffer;
        }
        err = spi_transfer(tx, len, rx);
    }
    esp_rom_delay_us(4);
    gpio_set_level(TOUCH_CS, 1);
    // Round up the deadline to account for the timer's microsecond resolution.
    cs_ready_at_us = esp_timer_get_time() + TOUCH_CS_IDLE_US + 1;
    if (spi != NULL) {
        spi_device_release_bus(spi);
    }
    return err;
}

static esp_err_t start_clock(void)
{
    wait_for_cs_idle();
    if (clock_routed) {
        return ledc_update_duty(clock_mode, clock_channel);
    }
    const ledc_channel_config_t config = {
        .gpio_num = TOUCH_CLKIN,
        .speed_mode = clock_mode,
        .channel = clock_channel,
        .timer_sel = LEDC_TIMER_0,
        .duty = 8,
    };
    ESP_RETURN_ON_ERROR(ledc_channel_config(&config), TAG, "route 32 kHz reference clock");
    clock_routed = true;
    return ESP_OK;
}

static esp_err_t hold_clock(unsigned level)
{
    return clock_routed ? ledc_stop(clock_mode, clock_channel, level) : gpio_set_level(TOUCH_CLKIN, level);
}

static void touch_irq(void *arg)
{
    BaseType_t wake = pdFALSE;
    vTaskNotifyGiveFromISR((TaskHandle_t)arg, &wake);
    if (wake) {
        portYIELD_FROM_ISR();
    }
}

static esp_err_t init_io(void)
{
    const gpio_config_t reset = {
        .pin_bit_mask = 1ULL << TOUCH_RESET,
        .mode = GPIO_MODE_INPUT_OUTPUT_OD,
    };
    const gpio_config_t outputs = {
        .pin_bit_mask = (1ULL << TOUCH_CLKIN) | (1ULL << TOUCH_CS),
        .mode = GPIO_MODE_OUTPUT,
    };
    // LID, DETECT and GPIO2 stay high impedance during controller startup.
    const gpio_config_t inputs = {
        .pin_bit_mask = (1ULL << TOUCH_IRQ) | (1ULL << TOUCH_LID) | (1ULL << TOUCH_DETECT) | (1ULL << TOUCH_GPIO2),
        .mode = GPIO_MODE_INPUT,
    };
    const ledc_timer_config_t timer = {
        .speed_mode = clock_mode,
        .timer_num = LEDC_TIMER_0,
        .duty_resolution = LEDC_TIMER_4_BIT,
        .freq_hz = TOUCH_REF_HZ,
        .clk_cfg = LEDC_USE_XTAL_CLK,
    };
    const spi_bus_config_t bus = {
        .mosi_io_num = TOUCH_MOSI,
        .miso_io_num = TOUCH_MISO,
        .sclk_io_num = TOUCH_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = SPI_CHUNK,
    };
    const spi_device_interface_config_t device = {
        .mode = 0,
        .clock_source = SPI_CLK_SRC_XTAL,
        .clock_speed_hz = TOUCH_SPI_HZ,
        // Delay MISO sampling by half a period, about 4 us at this rate.
        .sample_point = SPI_SAMPLING_POINT_PHASE_0,
        .spics_io_num = -1,
        .queue_size = 1,
    };

    gpio_set_level(TOUCH_RESET, 0);
    gpio_set_level(TOUCH_CLKIN, 0);
    gpio_set_level(TOUCH_CS, 1);
    ESP_RETURN_ON_ERROR(gpio_config(&reset), TAG, "configure open-drain reset");
    ESP_RETURN_ON_ERROR(gpio_config(&outputs), TAG, "configure CLKIN and CS");
    ESP_RETURN_ON_ERROR(gpio_config(&inputs), TAG, "configure IRQ and auxiliary pins");
    gpio_set_drive_capability(TOUCH_CS, GPIO_DRIVE_CAP_0);
    gpio_set_drive_capability(TOUCH_CLKIN, GPIO_DRIVE_CAP_0);
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), TAG, "configure reference clock timer");
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO), TAG, "configure touch SPI");
    esp_err_t err = spi_bus_add_device(SPI2_HOST, &device, &spi);
    if (err != ESP_OK) {
        spi_bus_free(SPI2_HOST);
    } else {
        gpio_set_drive_capability(TOUCH_SCLK, GPIO_DRIVE_CAP_0);
        gpio_set_drive_capability(TOUCH_MOSI, GPIO_DRIVE_CAP_0);
    }
    return err;
}

static esp_err_t use_gpio_spi(void)
{
    const gpio_config_t outputs = {
        .pin_bit_mask = (1ULL << TOUCH_SCLK) | (1ULL << TOUCH_MOSI),
        .mode = GPIO_MODE_OUTPUT,
    };
    const gpio_config_t input = {
        .pin_bit_mask = 1ULL << TOUCH_MISO,
        .mode = GPIO_MODE_INPUT,
    };
    ESP_RETURN_ON_ERROR(spi_bus_remove_device(spi), TAG, "remove touch SPI device");
    spi = NULL;
    ESP_RETURN_ON_ERROR(spi_bus_free(SPI2_HOST), TAG, "release touch SPI peripheral");
    gpio_set_level(TOUCH_MOSI, 0);
    gpio_set_level(TOUCH_SCLK, 0);
    ESP_RETURN_ON_ERROR(gpio_config(&outputs), TAG, "configure software SPI outputs");
    ESP_RETURN_ON_ERROR(gpio_config(&input), TAG, "configure software SPI MISO");
    gpio_set_drive_capability(TOUCH_SCLK, GPIO_DRIVE_CAP_0);
    gpio_set_drive_capability(TOUCH_MOSI, GPIO_DRIVE_CAP_0);
    ESP_LOGI(TAG, "Using GPIO SPI with delayed MISO sampling");
    return ESP_OK;
}

static esp_err_t init_irq(void)
{
    esp_err_t err = gpio_install_isr_service(0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    ESP_RETURN_ON_ERROR(gpio_set_intr_type(TOUCH_IRQ, GPIO_INTR_NEGEDGE), TAG, "configure IRQ edge");
    return gpio_isr_handler_add(TOUCH_IRQ, touch_irq, xTaskGetCurrentTaskHandle());
}

static esp_err_t reset_controller(void)
{
    wait_for_cs_idle();
    ESP_RETURN_ON_ERROR(hold_clock(0), TAG, "hold CLKIN low");
    gpio_set_level(TOUCH_RESET, 0);
    delay_ms(20);
    ESP_RETURN_ON_ERROR(hold_clock(1), TAG, "hold CLKIN high");
    delay_ms(10);
    ulTaskNotifyTake(pdTRUE, 0);
    gpio_set_level(TOUCH_RESET, 1);
    TickType_t reset_at = xTaskGetTickCount();
    const TickType_t rom_delay = pdMS_TO_TICKS(45) + 1;
    if (ulTaskNotifyTake(pdTRUE, rom_delay) != 0) {
        xTaskDelayUntil(&reset_at, rom_delay);
    }
    return ESP_OK;
}

static uint16_t hid_axis(int16_t value, int16_t min, int16_t max, uint16_t limit)
{
    if (value <= min) {
        return 0;
    }
    if (value >= max) {
        return limit;
    }
    const int span = max - min;
    return ((value - min) * limit + span / 2) / span;
}

static void report_slots(void)
{
    dfr_touch_report_t report = {0};
    for (unsigned i = 0; i < DFR_TOUCH_SLOTS; ++i) {
        const j79_contact_t *contact = &slots[i].contact;
        const uint16_t x = hid_axis(contact->x, info.left, info.right, DFR_TOUCH_X_MAX);
        const uint8_t y = hid_axis(contact->y, info.top, info.bottom, DFR_TOUCH_Y_MAX);
        uint8_t *finger = report.fingers[i];
        finger[0] = (i + 1) | (slots[i].active ? DFR_TOUCH_ACTIVE : 0);
        finger[1] = x;
        finger[2] = x >> 8;
        finger[3] = y;
    }
    touch8_usb_report_touch(&report);
}

static void on_contacts(const uint8_t *fingers, size_t count)
{
    bool seen[DFR_TOUCH_SLOTS] = {0};
    for (size_t i = 0; i < count; ++i) {
        j79_contact_t contact;
        if (!j79_get_contact(fingers, i, &contact)) {
            continue;
        }
        int slot = -1;
        for (unsigned j = 0; j < DFR_TOUCH_SLOTS; ++j) {
            if (slots[j].active && slots[j].contact.id == contact.id) {
                slot = j;
                break;
            }
            if (slot < 0 && !slots[j].active && !seen[j]) {
                slot = j;
            }
        }
        if (slot >= 0) {
            if (!slots[slot].active) {
                ESP_LOGD(TAG, "Touch down id=%u x=%d y=%d", contact.id, contact.x, contact.y);
            }
            slots[slot].contact = contact;
            seen[slot] = true;
        }
    }
    for (unsigned i = 0; i < DFR_TOUCH_SLOTS; ++i) {
        slots[i].active = seen[i];
    }
    report_slots();
}

static j79_t j79 = {
    .exchange = exchange,
    .start_clock = start_clock,
    .delay_ms = delay_ms,
};

static esp_err_t start_controller(void)
{
    j79.stage = "reset";
    esp_err_t err = reset_controller();
    if (err == ESP_OK) {
        err = j79_boot(&j79, j79_firmware, j79_calibration);
    }
    if (err == ESP_OK) {
        err = j79_configure(&j79, &info);
    }
    if (err != ESP_OK) {
        return err;
    }
    if (j79_calibration != NULL && (info.calibration_status & J79_CALIBRATION_ERROR_MASK)) {
        ESP_LOGW(TAG, "Controller reported MtCl errors: 0x%08lx", (unsigned long)info.calibration_status);
    }
    ESP_LOGI(TAG, "J79 ready: platform=%02x interface=%u packet=%u x=%d..%d y=%d..%d gain=0x%04x MtCl=%s status=%08lx",
             info.platform, info.version, j79.max_packet, info.left, info.right, info.top, info.bottom,
             info.image_gain, j79_calibration == NULL ? "absent" : "uploaded", (unsigned long)info.calibration_status);
    return ESP_OK;
}

static esp_err_t read_contact_event(bool recover)
{
    size_t length;
    esp_err_t err = recover ? j79_resync(&j79, &length) : j79_read_event(&j79, &length);
    if (err == ESP_OK && length != 0) {
        j79.stage = "event report";
        err = j79_decode_contacts(j79.packet + J79_EVENT_HEADER_SIZE, length, on_contacts);
    }
    return err;
}

static void read_contacts(void)
{
    unsigned errors = 0;
    TickType_t first_error_at = 0;
    while (true) {
        touch8_usb_flush_touch();
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(EVENT_POLL_MS));
        esp_err_t err = read_contact_event(false);
        if (err == ESP_OK) {
            errors = 0;
            continue;
        }
        if (++errors == 1) {
            first_error_at = xTaskGetTickCount();
        }
        if (errors == 1 || errors % EVENT_RESYNC_INTERVAL == 0) {
            err = read_contact_event(true);
            if (err == ESP_OK) {
                ESP_LOGD(TAG, "J79 recovered after %u event errors", errors);
                errors = 0;
                continue;
            }
        }
        if (xTaskGetTickCount() - first_error_at >= pdMS_TO_TICKS(EVENT_RESTART_MS)) {
            ESP_LOGW(TAG, "J79 restarting after %u SPI errors at %s: %s",
                     errors, j79.stage, esp_err_to_name(err));
            on_contacts(NULL, 0);
            return;
        }
    }
}

static void worker(void *arg)
{
    esp_err_t err = init_io();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Touch I/O setup failed: %s", esp_err_to_name(err));
        vTaskDelete(NULL);
        return;
    }
    err = init_irq();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "IRQ unavailable, using timed polling: %s", esp_err_to_name(err));
    }
    ESP_LOGI(TAG, "Touch signals: IRQ=%d LID=%d DETECT=%d GPIO2=%d",
             gpio_get_level(TOUCH_IRQ), gpio_get_level(TOUCH_LID),
             gpio_get_level(TOUCH_DETECT), gpio_get_level(TOUCH_GPIO2));

    while (true) {
        err = start_controller();
        if (err == ESP_OK) {
            read_contacts();
            continue;
        }

        ESP_LOGW(TAG, "J79 %s failed: %s (RESET=%d IRQ=%d)", j79.stage, esp_err_to_name(err),
                 gpio_get_level(TOUCH_RESET), gpio_get_level(TOUCH_IRQ));
        wait_for_cs_idle();
        if (strcmp(j79.stage, "ROM handshake") == 0) {
            ESP_LOG_BUFFER_HEX_LEVEL(TAG, j79.packet, 4, ESP_LOG_WARN);
            if (spi != NULL && use_gpio_spi() == ESP_OK) {
                continue;
            }
        }
        gpio_set_level(TOUCH_RESET, 0);
        hold_clock(0);
        delay_ms(BOOT_RETRY_MS);
    }
}

esp_err_t touch8_touch_init(void)
{
    return xTaskCreate(worker, "touch_j79", 4096, NULL, 3, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

#else

esp_err_t touch8_touch_init(void)
{
    return ESP_ERR_NOT_FOUND;
}

#endif
