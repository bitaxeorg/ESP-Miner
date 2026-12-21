#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>

#include "esp_log.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_bit_defs.h"
#include "esp_private/startup_internal.h"

#include "log_buffer.h"
#include "websocket.h"
#include "esp_cache.h"
#include "esp_psram.h"
#include "esp_system.h"
#include "esp_private/system_internal.h"
#include "esp_rom_sys.h"

static const char * TAG = "log_buffer";

// Increment this when log_buffer_header_t struct changes
#define LOG_BUFFER_MAGIC 0xB17A5E10 
#define RTC_LOG_MAGIC    0x80071062

typedef struct {
    uint32_t magic;
    uint32_t checksum;
    uint64_t total_written;
} log_buffer_header_t;

static uint32_t calculate_header_checksum(const log_buffer_header_t *h)
{
    uint32_t checksum = h->magic;
    checksum ^= (uint32_t)(h->total_written & 0xFFFFFFFF);
    checksum ^= (uint32_t)(h->total_written >> 32);
    return checksum;
}

static uint32_t calculate_rtc_checksum(const rtc_log_header_t *h)
{
    uint32_t checksum = h->magic;
    checksum ^= h->len;
    return checksum;
}

static EXT_RAM_NOINIT_ATTR log_buffer_header_t s_header;
static EXT_RAM_NOINIT_ATTR char s_buffer[LOG_BUFFER_SIZE];

static RTC_NOINIT_ATTR char s_rtc_log_area[RTC_LOG_BUFFER_SIZE + sizeof(rtc_log_header_t)];
#define RTC_LOG_BUFFER_INTERNAL (s_rtc_log_area)

#define S_RTC_HEADER (*(rtc_log_header_t *)RTC_LOG_BUFFER_INTERNAL)
#define S_RTC_BUFFER ((char *)(RTC_LOG_BUFFER_INTERNAL + sizeof(rtc_log_header_t)))

static SemaphoreHandle_t s_log_mutex = NULL;
static SemaphoreHandle_t s_stdout_sem = NULL;
static uint64_t s_stdout_pos = 0;
static uint64_t s_stdout_dropped_bytes = 0;
static char s_vprintf_buffer[2048];

static void ring_write(const char *data, size_t len)
{
    if (len == 0) return;
    if (len > LOG_BUFFER_SIZE) {
        size_t skipped = len - LOG_BUFFER_SIZE;
        data += skipped;
        s_header.total_written += skipped;
        len = LOG_BUFFER_SIZE;
    }

    size_t write_offset = s_header.total_written % LOG_BUFFER_SIZE;
    size_t till_end = LOG_BUFFER_SIZE - write_offset;

    if (len <= till_end) {
        memcpy(&s_buffer[write_offset], data, len);
        esp_cache_msync(&s_buffer[write_offset], len, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
    } else {
        memcpy(&s_buffer[write_offset], data, till_end);
        esp_cache_msync(&s_buffer[write_offset], till_end, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
        memcpy(s_buffer, data + till_end, len - till_end);
        esp_cache_msync(s_buffer, len - till_end, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
    }

    s_header.total_written += len;
    
    // Update header checksum and flush header
    s_header.checksum = calculate_header_checksum(&s_header);
    esp_cache_msync(&s_header, sizeof(s_header), ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
}

static void stdout_flush_task(void *arg)
{
    char flush_buf[512];

    while (1) {
        while (1) {
            size_t read_bytes = 0;
            uint64_t dropped_now = 0;

            if (s_log_mutex && xSemaphoreTakeRecursive(s_log_mutex, portMAX_DELAY) == pdTRUE) {
                uint64_t total = s_header.total_written;
                if (s_stdout_pos > total) {
                    s_stdout_pos = total;
                }
                if (total >= LOG_BUFFER_SIZE && s_stdout_pos < total - LOG_BUFFER_SIZE) {
                    dropped_now = (total - LOG_BUFFER_SIZE) - s_stdout_pos;
                    s_stdout_dropped_bytes += dropped_now;
                    s_stdout_pos = total - LOG_BUFFER_SIZE;
                }
                size_t available = (size_t)(total - s_stdout_pos);
                read_bytes = (available < sizeof(flush_buf)) ? available : sizeof(flush_buf);
                if (read_bytes > 0) {
                    size_t read_offset = s_stdout_pos % LOG_BUFFER_SIZE;
                    size_t till_end = LOG_BUFFER_SIZE - read_offset;
                    if (read_bytes <= till_end) {
                        memcpy(flush_buf, &s_buffer[read_offset], read_bytes);
                    } else {
                        memcpy(flush_buf, &s_buffer[read_offset], till_end);
                        memcpy(flush_buf + till_end, s_buffer, read_bytes - till_end);
                    }
                    s_stdout_pos += read_bytes;
                }
                xSemaphoreGiveRecursive(s_log_mutex);
            }

            if (dropped_now > 0) {
                char drop_msg[64];
                int drop_len = snprintf(drop_msg, sizeof(drop_msg),
                                        "\n--- [UART LOG DROPPED %" PRIu64 " BYTES] ---\n", dropped_now);
                if (drop_len > 0) {
                    fwrite(drop_msg, 1, drop_len, stdout);
                }
            }

            if (read_bytes == 0) {
                break;
            }

            fwrite(flush_buf, 1, read_bytes, stdout);
        }
        fflush(stdout);

        xSemaphoreTake(s_stdout_sem, pdMS_TO_TICKS(100));
    }
}

static int log_buffer_vprintf(const char *format, va_list args)
{
    if (s_log_mutex == NULL) {
        /* Fallback before init completes – just print to stdout */
        return vprintf(format, args);
    }

    if (xSemaphoreTakeRecursive(s_log_mutex, portMAX_DELAY) != pdTRUE) {
        return vprintf(format, args);
    }

    char *output = NULL;
    va_list args_copy;

    // Try using static buffer first to avoid malloc
    va_copy(args_copy, args);
    int needed = vsnprintf(s_vprintf_buffer, sizeof(s_vprintf_buffer), format, args_copy);
    va_end(args_copy);

    if (needed < 0) {
        xSemaphoreGiveRecursive(s_log_mutex);
        return 0;
    }

    if (needed < sizeof(s_vprintf_buffer)) {
        output = s_vprintf_buffer;
    } else {
        // Fallback to malloc for long lines
        output = (char *)heap_caps_malloc(needed + 1, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (!output) {
            output = (char *)heap_caps_malloc(needed + 1, MALLOC_CAP_SPIRAM);
        }

        if (output) {
            va_copy(args_copy, args);
            vsnprintf(output, needed + 1, format, args_copy);
            va_end(args_copy);
        }
    }

    if (output) {
        ring_write(output, needed);
        websocket_log_notify();
        if (s_stdout_sem) {
            xSemaphoreGive(s_stdout_sem);
        }
        
        if (output != s_vprintf_buffer) {
            free(output);
        }
    }

    // Standard UART handover: use the original format and args
    vprintf(format, args);

    xSemaphoreGiveRecursive(s_log_mutex);
    return needed;
}

static int log_buffer_vprintf_early(const char *format, va_list args)
{
    // NO MUTEX here, we are in early boot
    va_list args_copy;
    va_copy(args_copy, args);
    int needed = vsnprintf(s_vprintf_buffer, sizeof(s_vprintf_buffer), format, args_copy);
    va_end(args_copy);

    if (needed > 0) {
        // Write to RTC buffer
        size_t available = RTC_LOG_BUFFER_SIZE - S_RTC_HEADER.len;
        size_t to_copy = (needed < available) ? needed : available;
        if (to_copy > 0) {
            memcpy(&S_RTC_BUFFER[S_RTC_HEADER.len], s_vprintf_buffer, to_copy);
            S_RTC_HEADER.len += to_copy;
            S_RTC_HEADER.checksum = calculate_rtc_checksum(&S_RTC_HEADER);
        }
        // Also print to UART
        vprintf(format, args);
    }
    return needed;
}

void log_buffer_early_init(void)
{
    // By using the 's_rtc_log_area' variable with RTC_NOINIT_ATTR,
    // the linker automatically reserves this space from the RTC heap.
    
    // Check RTC header
    if (S_RTC_HEADER.magic != RTC_LOG_MAGIC || S_RTC_HEADER.checksum != calculate_rtc_checksum(&S_RTC_HEADER)) {
        S_RTC_HEADER.magic = RTC_LOG_MAGIC;
        S_RTC_HEADER.len = 0;
        S_RTC_HEADER.checksum = calculate_rtc_checksum(&S_RTC_HEADER);
    }

    esp_log_set_vprintf(log_buffer_vprintf_early);
}

// Use ESP_SYSTEM_INIT_FN to ensure this is called as early as possible
// during application startup, before heap/PSRAM initialization logs are lost.
ESP_SYSTEM_INIT_FN(log_buffer_early_init_hook, CORE, BIT(0), 100)
{
    log_buffer_early_init();
    return ESP_OK;
}

void log_buffer_init(void)
{
    s_log_mutex = xSemaphoreCreateRecursiveMutex();
    if (s_log_mutex == NULL) {
        ESP_LOGW(TAG, "Failed to create recursive mutex");
        return;
    }

    s_stdout_sem = xSemaphoreCreateBinary();
    if (s_stdout_sem == NULL) {
        ESP_LOGW(TAG, "Failed to create stdout flush semaphore");
        vSemaphoreDelete(s_log_mutex);
        s_log_mutex = NULL;
        return;
    }

    uint32_t expected_checksum = calculate_header_checksum(&s_header);

    if (s_header.magic != LOG_BUFFER_MAGIC || s_header.checksum != expected_checksum) {
        memset(s_buffer, 0, LOG_BUFFER_SIZE);
        esp_cache_msync(s_buffer, LOG_BUFFER_SIZE, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);

        s_header.total_written = 0;
        s_header.magic = LOG_BUFFER_MAGIC;
        s_header.checksum = calculate_header_checksum(&s_header);
        esp_cache_msync(&s_header, sizeof(s_header), ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);

        s_stdout_pos = 0;

        ESP_LOGI(TAG, "Cold boot or corrupted header, buffer initialized (%d KB)\n", LOG_BUFFER_SIZE / 1024);
    } else {
        const char * reboot_msg = "\n--- SYSTEM RESTART ---\n";
        ring_write(reboot_msg, strlen(reboot_msg));

        s_stdout_pos = s_header.total_written;
        ESP_LOGI(TAG, "Soft reboot detected, %" PRIu64 " bytes of logs preserved", s_header.total_written);
    }

    BaseType_t ret = xTaskCreate(stdout_flush_task, "stdout_flush", 4096, NULL, 1, NULL);
    if (ret != pdPASS) {
        ESP_LOGW(TAG, "Failed to create stdout flush task");
        vSemaphoreDelete(s_stdout_sem);
        s_stdout_sem = NULL;
        vSemaphoreDelete(s_log_mutex);
        s_log_mutex = NULL;
        return;
    }

    // Drain RTC buffer into main buffer
    if (S_RTC_HEADER.magic == RTC_LOG_MAGIC && S_RTC_HEADER.checksum == calculate_rtc_checksum(&S_RTC_HEADER)) {
        if (S_RTC_HEADER.len > 0 && S_RTC_HEADER.len <= RTC_LOG_BUFFER_SIZE) {
            ring_write(S_RTC_BUFFER, S_RTC_HEADER.len);
            // Clear RTC buffer for next use
            S_RTC_HEADER.len = 0;
            S_RTC_HEADER.checksum = calculate_rtc_checksum(&S_RTC_HEADER);
        }
    }

    esp_log_set_vprintf(log_buffer_vprintf);
}

uint64_t log_buffer_get_total_written(void)
{
    if (s_log_mutex && xSemaphoreTakeRecursive(s_log_mutex, portMAX_DELAY) == pdTRUE) {
        uint64_t val = s_header.total_written;
        xSemaphoreGiveRecursive(s_log_mutex);
        return val;
    }
    return 0;
}

uint64_t log_buffer_get_stdout_dropped_bytes(void)
{
    if (s_log_mutex && xSemaphoreTakeRecursive(s_log_mutex, portMAX_DELAY) == pdTRUE) {
        uint64_t val = s_stdout_dropped_bytes;
        xSemaphoreGiveRecursive(s_log_mutex);
        return val;
    }
    return 0;
}

size_t log_buffer_read_absolute(uint64_t *abs_pos, char *dest, size_t max_len)
{
    if (s_log_mutex == NULL || abs_pos == NULL || dest == NULL || max_len == 0) {
        return 0;
    }

    if (xSemaphoreTakeRecursive(s_log_mutex, portMAX_DELAY) != pdTRUE) {
        return 0;
    }

    uint64_t total = s_header.total_written;
    uint64_t req_pos = *abs_pos;

    // Clamp position
    if (req_pos > total) {
        req_pos = total;
    }

    // Clamp on total buffer size
    if (total >= LOG_BUFFER_SIZE && req_pos < total - LOG_BUFFER_SIZE) {
        req_pos = total - LOG_BUFFER_SIZE;
        
        // Find next newline to resync to a line boundary.
        // Limit scan to 4KB to avoid holding the mutex for too long.
        size_t available_scan = (size_t)(total - req_pos);
        if (available_scan > 4096) available_scan = 4096;

        for (size_t i = 0; i < available_scan; i++) {
            if (s_buffer[(req_pos + i) % LOG_BUFFER_SIZE] == '\n') {
                req_pos += i + 1;
                break;
            }
        }
    }

    size_t available = (size_t)(total - req_pos);
    size_t to_read = (available < max_len) ? available : max_len;

    if (to_read > 0) {
        size_t newline_idx = 0;
        for (size_t i = 0; i < to_read; i++) {
            if (s_buffer[(req_pos + i) % LOG_BUFFER_SIZE] == '\n') {
                newline_idx = i + 1; // inclusive of newline
                break;
            }
        }
        if (newline_idx > 0) {
            to_read = newline_idx;
        }

        size_t read_offset = req_pos % LOG_BUFFER_SIZE;
        size_t till_end = LOG_BUFFER_SIZE - read_offset;

        if (to_read <= till_end) {
            memcpy(dest, &s_buffer[read_offset], to_read);
        } else {
            memcpy(dest, &s_buffer[read_offset], till_end);
            memcpy(dest + till_end, s_buffer, to_read - till_end);
        }
    }

    *abs_pos = req_pos + to_read;

    xSemaphoreGiveRecursive(s_log_mutex);
    return to_read;
}
