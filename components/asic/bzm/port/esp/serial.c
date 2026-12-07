#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "driver/uart.h"
#include "driver/gpio.h"

#include "esp_log.h"

#include "bzm/serial.h"
#include "serial.h"
#include "serial_internal.h"

static const char * TAG = "serial";
static UartPins uart_pins;
static bool uart_pins_bound;

esp_err_t BZM_SERIAL_set_pins(const UartPins * pins)
{
    if (pins == NULL || !GPIO_IS_VALID_OUTPUT_GPIO(pins->tx) ||
        !GPIO_IS_VALID_GPIO(pins->rx) || pins->tx == pins->rx) {
        return ESP_ERR_INVALID_ARG;
    }
    if (uart_pins_bound) {
        return uart_pins.tx == pins->tx && uart_pins.rx == pins->rx ? ESP_OK : ESP_ERR_INVALID_STATE;
    }
    uart_pins = *pins;
    uart_pins_bound = true;
    return ESP_OK;
}

esp_err_t BZM_SERIAL_init(void)
{
    if (!uart_pins_bound || SERIAL_is_initialized()) {
        return ESP_ERR_INVALID_STATE;
    }
    ESP_LOGI(TAG, "Initializing serial");
    // Configure UART1 parameters
    uart_config_t uart_config = {
        .baud_rate = BZM_UART_FREQ,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .rx_flow_ctrl_thresh = 122,
    };
    // Configure UART1 parameters
    esp_err_t err = uart_param_config(UART_NUM_1, &uart_config);
    if (err != ESP_OK) {
        return err;
    }
    err = uart_set_pin(UART_NUM_1, uart_pins.tx, uart_pins.rx, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (err != ESP_OK) {
        return err;
    }

    // Retain RX headroom for scheduler and interrupt delays between polls.
    err = uart_driver_install(
        UART_NUM_1, BZM_SERIAL_RX_BUFFER_BYTES, BZM_SERIAL_TX_BUFFER_BYTES, 0, NULL, 0
    );
    if (err != ESP_OK) {
        return err;
    }

    /* The ESP32-S3 UART FIFO is only 128 bytes. Keep the early threshold at
     * the 5 Mbaud bridge rate so the remaining 96 bytes absorb bounded
     * interrupt latency before the 32 KiB software ring takes ownership. */
    err = uart_set_rx_full_threshold(UART_NUM_1,
                                     BZM_SERIAL_RX_FIFO_FULL_THRESHOLD);
    if (err != ESP_OK) {
        (void) uart_driver_delete(UART_NUM_1);
        return err;
    }
    return ESP_OK;
}

esp_err_t BZM_SERIAL_set_baud(int baud)
{
    if (!SERIAL_is_initialized()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (baud <= 0) {
        return ESP_ERR_INVALID_ARG;
    }
    ESP_LOGI(TAG, "Changing UART baud to %i", baud);

    // Make sure that we are done writing before setting a new baudrate.
    esp_err_t err = uart_wait_tx_done(UART_NUM_1, pdMS_TO_TICKS(1000));
    if (err != ESP_OK) {
        return err;
    }

    return uart_set_baudrate(UART_NUM_1, baud);
}

esp_err_t BZM_SERIAL_wait_tx_done(uint32_t timeout_ms)
{
    if (!SERIAL_is_initialized()) {
        return ESP_ERR_INVALID_STATE;
    }
    TickType_t timeout_ticks = pdMS_TO_TICKS(timeout_ms);
    if (timeout_ms != 0 && timeout_ticks == 0) {
        timeout_ticks = 1;
    }
    return uart_wait_tx_done(UART_NUM_1, timeout_ticks);
}

static TickType_t timeout_ticks(uint32_t timeout_ms)
{
    if (timeout_ms == 0) return 0;
    TickType_t ticks = pdMS_TO_TICKS(timeout_ms);
    return ticks == 0 ? 1 : ticks;
}

int16_t BZM_SERIAL_rx(uint8_t * buf, uint16_t size, uint16_t timeout_ms)
{
    if (buf == NULL || size == 0 || !SERIAL_is_initialized()) return -1;
    if (size > INT16_MAX) size = INT16_MAX;
    return SERIAL_rx_ticks(buf, size, timeout_ticks(timeout_ms));
}
