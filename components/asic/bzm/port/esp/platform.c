#include "bzm/platform.h"
#include "bzm/serial.h"
#include "serial.h"
#include "bzm/esp.h"
#include "esp_heap_caps.h"
#include "esp_psram.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "utils.h"
#include <inttypes.h>
#include <stdio.h>

static int64_t now_us(void *ctx) { (void)ctx; return esp_timer_get_time(); }
static void sleep_us(void *ctx, uint32_t us)
{
    (void)ctx;
    if (us == 0) return;
    if (us < 1000) esp_rom_delay_us(us);
    else {
        uint64_t ms = ((uint64_t)us + 999U) / 1000U;
        vTaskDelay(pdMS_TO_TICKS(ms) + 1);
    }
}
static void *allocate(void *ctx, size_t count, size_t size, bool large)
{
    (void)ctx;
#if CONFIG_SPIRAM
    if (large && !esp_psram_is_initialized()) return NULL;
#else
    if (large) return NULL;
#endif
    return heap_caps_calloc(count, size, large ? MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT : MALLOC_CAP_DEFAULT);
}
static void release(void *ctx, void *ptr) { (void)ctx; heap_caps_free(ptr); }
static bzm_status_t sha256(void *ctx, const uint8_t *data, size_t size, uint8_t digest[32])
{
    (void)ctx;
    return sha256_bin(data, size, digest) ? BZM_OK : BZM_ERR_IO;
}
static void log_message(void *ctx, char level, const char *tag, const char *format, va_list args)
{
    (void)ctx;
    const char *effective_tag = tag != NULL ? tag : "bzm";
    esp_log_level_t severity = level == 'E' ? ESP_LOG_ERROR : level == 'W' ? ESP_LOG_WARN :
                               level == 'I' ? ESP_LOG_INFO : level == 'D' ? ESP_LOG_DEBUG : ESP_LOG_VERBOSE;
    if (severity > esp_log_level_get(effective_tag)) return;
    char line[256];
    int n = vsnprintf(line, sizeof(line), format, args);
    if (n < 0) return;
    esp_log_write(severity, effective_tag, "%c (%" PRIu32 ") %s: %s\n",
                  level, esp_log_timestamp(), effective_tag, line);
}
static bzm_status_t bzm_esp_to_status(esp_err_t err)
{
    switch (err) {
    case ESP_OK: return BZM_OK;
    case ESP_ERR_INVALID_ARG: return BZM_ERR_INVALID_ARG;
    case ESP_ERR_INVALID_STATE: return BZM_ERR_INVALID_STATE;
    case ESP_ERR_NOT_SUPPORTED: return BZM_ERR_NOT_SUPPORTED;
    case ESP_ERR_NO_MEM: return BZM_ERR_NO_MEM;
    case ESP_ERR_TIMEOUT: return BZM_ERR_TIMEOUT;
    default: return BZM_ERR_IO;
    }
}
static bzm_status_t serial_init(void *ctx) { (void)ctx; return bzm_esp_to_status(BZM_SERIAL_init()); }
static bool serial_ready(void *ctx) { (void)ctx; return SERIAL_is_initialized(); }
static bzm_status_t serial_baud(void *ctx, int baud) { (void)ctx; return bzm_esp_to_status(BZM_SERIAL_set_baud(baud)); }
static bzm_status_t serial_wait(void *ctx, uint32_t ms) { (void)ctx; return bzm_esp_to_status(BZM_SERIAL_wait_tx_done(ms)); }
static int serial_write(void *ctx, const uint8_t *data, size_t size)
{ (void)ctx; return SERIAL_send((uint8_t *)data, (int)size, false); }
static int16_t serial_read(void *ctx, uint8_t *data, uint16_t size, uint16_t ms)
{ (void)ctx; return BZM_SERIAL_rx(data, size, ms); }
static bzm_status_t serial_clear(void *ctx) { (void)ctx; return bzm_esp_to_status(uart_flush_input(UART_NUM_1)); }

bool bzm_platform_esp_init(void)
{
    static bool initialized;
    if (initialized) return true;
    const bzm_platform_ops_t platform = {
        .now_us = now_us, .sleep_us = sleep_us, .calloc = allocate, .free = release,
        .sha256 = sha256, .log = log_message,
        .serial_init = serial_init, .serial_is_initialized = serial_ready, .serial_set_baud = serial_baud,
        .serial_wait_tx = serial_wait, .serial_write = serial_write, .serial_read = serial_read,
        .serial_clear_rx = serial_clear,
    };
    initialized = bzm_platform_bind(&platform, NULL);
    return initialized;
}
