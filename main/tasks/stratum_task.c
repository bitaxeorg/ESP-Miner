#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_psram.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_timer.h"
#include "global_state.h"
#include "stratum_task.h"
#include "stratum_driver.h"
#include "stratum_v1_client.h"
#include "stratum_v2_client.h"
#include "connect.h"
#include "stratum_socket.h"
#include "esp_timer.h"
#include "system.h"
#include <inttypes.h>
#include <stdatomic.h>
#include <string.h>

#define TAG "stratum_task"
#define MAX_RETRY_ATTEMPTS 3
#define RECOVERY_PROBE_INTERVAL_MS 30000
#define SHARE_TX_QUEUE_LEN 16
#define IPV6_RETRY_INTERVAL_US (5 * 60 * 1000000LL)

typedef struct {
    asic_job_t job;
    uint32_t nonce;
    uint32_t rolled_version;
    uint64_t found_time_us;
    uint32_t session_id;
} stratum_tx_item_t;

static TaskHandle_t s_primary_task_handle = NULL;
static TaskHandle_t s_fallback_task_handle = NULL;
static GlobalState *s_global_state = NULL;
static volatile bool s_should_reconnect[MAX_POOLS] = {false};
static int64_t s_ipv6_retry_after_us[MAX_POOLS] = {0};
static volatile uint32_t s_pool_session_id[MAX_POOLS] = {0};
static QueueHandle_t s_tx_worker_queue = NULL;
static QueueHandle_t s_share_tx_queue = NULL;
static _Atomic uint32_t s_share_tx_dropped = 0;
static _Atomic uint32_t s_share_tx_failed = 0;

static bool stratum_is_job_for_active_pool(const GlobalState *gs, const asic_job_t *active_job)
{
    uint16_t active_pool_idx = gs->SYSTEM_MODULE.is_using_fallback
        ? gs->SYSTEM_MODULE.secondary_pool_index
        : gs->SYSTEM_MODULE.primary_pool_index;

    if (active_job->pool_id != (uint8_t)active_pool_idx) {
        ESP_LOGW(TAG, "Dropping share for stale pool %u (active pool is %u)",
                 active_job->pool_id, active_pool_idx);
        return false;
    }
    return true;
}

static int stratum_dispatch_share_tx(GlobalState *GLOBAL_STATE, const asic_job_t *active_job,
                                     uint32_t nonce, uint32_t rolled_version,
                                     uint64_t found_time_us, uint32_t expected_session_id)
{
    if (!stratum_is_job_for_active_pool(GLOBAL_STATE, active_job)) {
        return -1;
    }

    if (expected_session_id != s_pool_session_id[active_job->pool_id]) {
        ESP_LOGW(TAG, "Dropping share for stale session (pool %u, job %s)",
                 active_job->pool_id, active_job->job_id);
        return -1;
    }

    const stratum_driver_t *driver = stratum_get_driver_for_job(active_job);
    if (!driver || !driver->submit_share) {
        return -1;
    }

    uint64_t sent_time_us = 0;
    int ret = driver->submit_share(GLOBAL_STATE, active_job, nonce, rolled_version, &sent_time_us);

    if (ret < 0) {
        uint32_t total_failed = atomic_fetch_add_explicit(&s_share_tx_failed, 1, memory_order_relaxed) + 1;
        ESP_LOGW(TAG, "Failed to submit share to socket for pool %u (ret: %d, total failed: %" PRIu32 ")",
                 active_job->pool_id, ret, total_failed);
        return ret;
    }

    if (sent_time_us > 0 && found_time_us > 0 && sent_time_us >= found_time_us) {
        float process_time = (sent_time_us - found_time_us) / 1000.0f;
        GLOBAL_STATE->SYSTEM_MODULE.process_time = process_time;
        ESP_LOGI(TAG, "Processing time: %0.1f ms", process_time);
    }
    return ret;
}

static void stratum_tx_task(void *pvParameters)
{
    GlobalState *gs = (GlobalState *)pvParameters;
    stratum_tx_item_t item;

    while (1) {
        if (xQueueReceive(s_tx_worker_queue, &item, portMAX_DELAY) == pdTRUE) {
            stratum_dispatch_share_tx(gs, &item.job, item.nonce, item.rolled_version,
                                      item.found_time_us, item.session_id);
        }
    }
}

void stratum_abort_pool(uint16_t pool_idx)
{
    if (pool_idx >= MAX_POOLS) return;
    s_pool_session_id[pool_idx]++;
    s_should_reconnect[pool_idx] = true;
    const stratum_driver_t *v1 = stratum_get_driver(STRATUM_PROTOCOL_V1);
    const stratum_driver_t *v2 = stratum_get_driver(STRATUM_PROTOCOL_V2);
    if (v1 && v1->abort_connection) v1->abort_connection(pool_idx);
    if (v2 && v2->abort_connection) v2->abort_connection(pool_idx);
    if (s_fallback_task_handle && s_global_state && pool_idx == s_global_state->SYSTEM_MODULE.secondary_pool_index) {
        xTaskNotifyGive(s_fallback_task_handle);
    }
}

void stratum_abort_connection(void)
{
    for (uint16_t i = 0; i < MAX_POOLS; i++) {
        stratum_abort_pool(i);
    }
}

bool stratum_reconnect_requested(void)
{
    if (!s_global_state) return false;
    bool is_fallback_task = (xTaskGetCurrentTaskHandle() == s_fallback_task_handle);
    if (is_fallback_task &&
        !s_global_state->SYSTEM_MODULE.is_using_fallback &&
        !s_global_state->SYSTEM_MODULE.use_fallback_stratum) {
        return true;
    }
    uint16_t pool_idx = is_fallback_task
        ? s_global_state->SYSTEM_MODULE.secondary_pool_index
        : s_global_state->SYSTEM_MODULE.primary_pool_index;
    return (pool_idx < MAX_POOLS) ? s_should_reconnect[pool_idx] : true;
}

void stratum_set_pool_error(GlobalState *gs, uint16_t pool_idx, const char *err_msg)
{
    POOL_set_error(gs, pool_idx, err_msg);
}

bool stratum_is_pool_configured(const GlobalState *gs, uint16_t pool_idx)
{
    if (!gs || pool_idx >= MAX_POOLS) return false;
    const PoolConfig *pool = &gs->SYSTEM_MODULE.pools[pool_idx];
    return (pool->url != NULL && pool->url[0] != '\0' && pool->port != 0);
}

bool stratum_check_primary_handover(GlobalState *gs, uint16_t pool_idx)
{
    if (!gs) return false;
    if (pool_idx == gs->SYSTEM_MODULE.primary_pool_index &&
        !gs->SYSTEM_MODULE.use_fallback_stratum) {
        if (gs->SYSTEM_MODULE.is_using_fallback) {
            ESP_LOGI(TAG, "Primary pool %u received work! Switching from fallback.", pool_idx);
            uint16_t sec_idx = gs->SYSTEM_MODULE.secondary_pool_index;
            POOL_reset_session(gs, sec_idx);
            gs->SYSTEM_MODULE.is_using_fallback = false;
            stratum_abort_pool(sec_idx);
        }
        gs->SYSTEM_MODULE.pools_unavailable = false;
        POOL_set_error(gs, pool_idx, NULL);
        return true;
    }
    if (pool_idx == gs->SYSTEM_MODULE.secondary_pool_index &&
        gs->SYSTEM_MODULE.is_using_fallback) {
        gs->SYSTEM_MODULE.pools_unavailable = false;
        POOL_set_error(gs, pool_idx, NULL);
        return true;
    }
    return false;
}

static esp_err_t run_pool_session(GlobalState *gs, uint16_t pool_idx)
{
    if (!stratum_is_pool_configured(gs, pool_idx)) {
        return ESP_ERR_INVALID_ARG;
    }
    const PoolConfig *pool = &gs->SYSTEM_MODULE.pools[pool_idx];

    const stratum_driver_t *driver = stratum_get_driver(pool->protocol);
    if (!driver || !driver->run) {
        ESP_LOGE(TAG, "No driver found for protocol %d", pool->protocol);
        return ESP_ERR_NOT_FOUND;
    }

    s_pool_session_id[pool_idx]++;
    s_should_reconnect[pool_idx] = false;

    // Prefer IPv6 for hostnames with an AAAA record the device can reach, unless
    // IPv4 recently worked after IPv6 failed for this pool.
    stratum_connection_info_t addr;
    bool ipv6_preferred;
    if (stratum_socket_resolve_preferred(pool->url, pool->port,
                                         esp_timer_get_time() >= s_ipv6_retry_after_us[pool_idx],
                                         &addr, &ipv6_preferred) != ESP_OK) {
        ESP_LOGE(TAG, "Address resolution failed for %s", pool->url);
        stratum_set_pool_error(gs, pool_idx, "Pool unreachable");
        return ESP_FAIL;
    }
    if (!ipv6_preferred) {
        return driver->run(gs, pool_idx, &addr);
    }

    uint64_t work_before = gs->SYSTEM_MODULE.pool_sessions[pool_idx].work_received;
    esp_err_t err = driver->run(gs, pool_idx, &addr);
    bool had_work = gs->SYSTEM_MODULE.pool_sessions[pool_idx].work_received > work_before;
    if (err != ESP_FAIL || had_work || stratum_reconnect_requested()) {
        return err;
    }

    // IPv6 failed before the pool sent work: try IPv4 for the same host. If
    // that works, skip IPv6 for a while so a broken route is not retried on
    // every reconnect.
    if (stratum_socket_resolve(pool->url, pool->port, AF_INET, &addr) != ESP_OK) {
        return err;
    }
    ESP_LOGW(TAG, "Pool %u (%s) gave no work over IPv6, trying IPv4", pool_idx, pool->url);
    s_ipv6_retry_after_us[pool_idx] = esp_timer_get_time() + IPV6_RETRY_INTERVAL_US;
    err = driver->run(gs, pool_idx, &addr);
    if (gs->SYSTEM_MODULE.pool_sessions[pool_idx].work_received <= work_before) {
        s_ipv6_retry_after_us[pool_idx] = 0;
    }
    return err;
}

static void start_fallback_if_needed(GlobalState *gs)
{
    uint16_t sec_idx = gs->SYSTEM_MODULE.secondary_pool_index;
    if (!stratum_is_pool_configured(gs, sec_idx)) {
        gs->SYSTEM_MODULE.is_using_fallback = false;
        gs->SYSTEM_MODULE.pools_unavailable = true;
        return;
    }

    if (s_fallback_task_handle == NULL) {
        const PoolConfig *pool = &gs->SYSTEM_MODULE.pools[sec_idx];
        uint32_t caps = esp_psram_is_initialized() ? MALLOC_CAP_SPIRAM : MALLOC_CAP_8BIT;
        ESP_LOGI(TAG, "Starting stratum_task for fallback pool %u (%s)", sec_idx, pool->url);
        if (xTaskCreateWithCaps(stratum_task, "stratum_fb", 16384, (void *)gs, 16, &s_fallback_task_handle, caps) != pdPASS) {
            ESP_LOGE(TAG, "Failed to start fallback stratum task");
            gs->SYSTEM_MODULE.is_using_fallback = false;
            gs->SYSTEM_MODULE.pools_unavailable = true;
        }
    }
}

void stratum_notify_pool_modified(GlobalState *gs, uint16_t pool_idx)
{
    if (!gs || pool_idx >= MAX_POOLS) return;

    bool was_unavailable = gs->SYSTEM_MODULE.pools_unavailable;
    uint16_t prim_idx = gs->SYSTEM_MODULE.primary_pool_index;
    uint16_t sec_idx = gs->SYSTEM_MODULE.secondary_pool_index;

    POOL_clear_status(gs, pool_idx);
    gs->SYSTEM_MODULE.pools_unavailable = false;
    s_ipv6_retry_after_us[pool_idx] = 0;

    stratum_abort_pool(pool_idx);

    bool wake_primary = false;
    if (pool_idx == prim_idx && !gs->SYSTEM_MODULE.use_fallback_stratum &&
        (gs->SYSTEM_MODULE.is_using_fallback || was_unavailable)) {
        wake_primary = true;
    } else if (pool_idx == sec_idx && s_fallback_task_handle == NULL &&
               (gs->SYSTEM_MODULE.use_fallback_stratum || was_unavailable)) {
        wake_primary = true;
    }

    if (wake_primary && s_primary_task_handle) {
        xTaskNotifyGive(s_primary_task_handle);
    }

    if (pool_idx == sec_idx && was_unavailable && s_fallback_task_handle) {
        xTaskNotifyGive(s_fallback_task_handle);
    }
}

void stratum_notify_pool_selection_changed(GlobalState *gs)
{
    if (!gs) return;

    stratum_abort_connection();

    for (int i = 0; i < MAX_POOLS; i++) {
        POOL_reset_session(gs, i);
    }
    gs->SYSTEM_MODULE.pools_unavailable = false;

    if (s_primary_task_handle) {
        xTaskNotifyGive(s_primary_task_handle);
    }
}

static void stratum_init_share_tx_queue(GlobalState *GLOBAL_STATE)
{
    uint32_t caps = esp_psram_is_initialized() ? MALLOC_CAP_SPIRAM : MALLOC_CAP_8BIT;
    QueueHandle_t q = xQueueCreateWithCaps(SHARE_TX_QUEUE_LEN, sizeof(stratum_tx_item_t), caps);
    if (!q) {
        ESP_LOGE(TAG, "Failed to create stratum share TX queue, falling back to synchronous submit");
        return;
    }

    s_tx_worker_queue = q;
    if (xTaskCreateWithCaps(stratum_tx_task, "stratum_tx", 8192, (void *)GLOBAL_STATE, 16, NULL, caps) != pdPASS) {
        ESP_LOGE(TAG, "Failed to create stratum TX task, falling back to synchronous submit");
        s_tx_worker_queue = NULL;
        vQueueDeleteWithCaps(q);
        return;
    }

    s_share_tx_queue = q;
}

void stratum_task(void *pvParameters)
{
    GlobalState *GLOBAL_STATE = (GlobalState *)pvParameters;
    s_global_state = GLOBAL_STATE;
    bool is_primary;

    if (s_primary_task_handle == NULL || xTaskGetCurrentTaskHandle() == s_primary_task_handle) {
        s_primary_task_handle = xTaskGetCurrentTaskHandle();
        is_primary = true;
        ESP_LOGI(TAG, "Primary stratum task started");
    } else {
        s_fallback_task_handle = xTaskGetCurrentTaskHandle();
        is_primary = false;
        ESP_LOGI(TAG, "Fallback stratum task started");
    }

    if (is_primary && !s_share_tx_queue) {
        stratum_init_share_tx_queue(GLOBAL_STATE);
    }

    int retry_attempts = 0;

    while (1) {
        // Fallback task exits when primary has recovered and fallback is not forced
        if (!is_primary && !GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback && !GLOBAL_STATE->SYSTEM_MODULE.use_fallback_stratum) {
            break;
        }

        if (GLOBAL_STATE->SYSTEM_MODULE.mining_paused || GLOBAL_STATE->SYSTEM_MODULE.hardware_fault) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }

        if (!wifi_is_connected()) {
            ESP_LOGI(TAG, "WiFi disconnected, waiting...");
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }

        // If force fallback is toggled on, Primary steps down and sleeps
        if (is_primary && GLOBAL_STATE->SYSTEM_MODULE.use_fallback_stratum) {
            uint16_t prim_idx = GLOBAL_STATE->SYSTEM_MODULE.primary_pool_index;
            uint16_t sec_idx = GLOBAL_STATE->SYSTEM_MODULE.secondary_pool_index;
            stratum_abort_pool(prim_idx);
            if (stratum_is_pool_configured(GLOBAL_STATE, sec_idx)) {
                if (!GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback) {
                    POOL_reset_session(GLOBAL_STATE, prim_idx);
                    GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback = true;
                }
                start_fallback_if_needed(GLOBAL_STATE);
            } else {
                if (GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback) {
                    POOL_reset_session(GLOBAL_STATE, sec_idx);
                    GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback = false;
                }
                GLOBAL_STATE->SYSTEM_MODULE.pools_unavailable = true;
            }
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5000));
            continue;
        }

        uint16_t pool_idx = is_primary ? GLOBAL_STATE->SYSTEM_MODULE.primary_pool_index
                                       : GLOBAL_STATE->SYSTEM_MODULE.secondary_pool_index;

        const PoolConfig *pool = &GLOBAL_STATE->SYSTEM_MODULE.pools[pool_idx];
        if (!stratum_is_pool_configured(GLOBAL_STATE, pool_idx)) {
            ESP_LOGW(TAG, "%s pool %u not configured", is_primary ? "Primary" : "Fallback", pool_idx);
            GLOBAL_STATE->SYSTEM_MODULE.pools_unavailable = true;
            if (!is_primary) {
                GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback = false;
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }

        ESP_LOGI(TAG, "%s worker running pool %u (%s)", is_primary ? "Primary" : "Fallback", pool_idx, pool->url);
        uint64_t work_before = GLOBAL_STATE->SYSTEM_MODULE.pool_sessions[pool_idx].work_received;
        esp_err_t err = run_pool_session(GLOBAL_STATE, pool_idx);

        // Check if fallback should exit after session unblocks
        if (!is_primary && !GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback && !GLOBAL_STATE->SYSTEM_MODULE.use_fallback_stratum) {
            break;
        }

        // If primary was probing while fallback is active and failed to recover, sleep before next probe
        if (err != ESP_OK && is_primary && GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback) {
            start_fallback_if_needed(GLOBAL_STATE);
            ESP_LOGI(TAG, "Primary pool %u probe failed, waiting %d seconds...",
                     pool_idx, RECOVERY_PROBE_INTERVAL_MS / 1000);
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(RECOVERY_PROBE_INTERVAL_MS));
            continue;
        }

        bool session_had_work = (GLOBAL_STATE->SYSTEM_MODULE.pool_sessions[pool_idx].work_received > work_before);
        if (err == ESP_OK || session_had_work) {
            retry_attempts = 0;
            POOL_reset_session(GLOBAL_STATE, pool_idx);
        } else {

            retry_attempts++;
            ESP_LOGW(TAG, "%s pool %u (%s) failed (attempt %d/%d)",
                     is_primary ? "Primary" : "Fallback", pool_idx, pool->url, retry_attempts, MAX_RETRY_ATTEMPTS);

            if (retry_attempts >= MAX_RETRY_ATTEMPTS) {
                retry_attempts = 0;

                if (is_primary) {
                    POOL_set_error(GLOBAL_STATE, pool_idx, GLOBAL_STATE->SYSTEM_MODULE.pool_sessions[pool_idx].pool_connection_info);
                    uint16_t sec_idx = GLOBAL_STATE->SYSTEM_MODULE.secondary_pool_index;
                    if (stratum_is_pool_configured(GLOBAL_STATE, sec_idx)) {
                        GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback = true;
                        start_fallback_if_needed(GLOBAL_STATE);
                    } else {
                        GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback = false;
                        GLOBAL_STATE->SYSTEM_MODULE.pools_unavailable = true;
                        ESP_LOGW(TAG, "Primary pool unavailable and no fallback pool configured");
                    }

                    ESP_LOGI(TAG, "Primary waiting %d seconds before retry...", RECOVERY_PROBE_INTERVAL_MS / 1000);
                    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(RECOVERY_PROBE_INTERVAL_MS));
                } else {
                    GLOBAL_STATE->SYSTEM_MODULE.pools_unavailable = true;
                    ESP_LOGW(TAG, "Both primary and fallback pools unavailable");
                    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(RECOVERY_PROBE_INTERVAL_MS));
                }
            } else {
                vTaskDelay(pdMS_TO_TICKS(2000));
            }
        }
    }

    if (!is_primary) {
        ESP_LOGI(TAG, "Fallback stratum task exiting");
        s_fallback_task_handle = NULL;
        vTaskDelete(NULL);
    }
}

void stratum_get_tx_stats(stratum_tx_stats_t *out_stats)
{
    if (!out_stats) {
        return;
    }
    out_stats->queue_dropped = atomic_load_explicit(&s_share_tx_dropped, memory_order_relaxed);
    out_stats->tx_failed = atomic_load_explicit(&s_share_tx_failed, memory_order_relaxed);
}

int stratum_submit_share(GlobalState *GLOBAL_STATE, const asic_job_t *active_job,
                         uint32_t nonce, uint32_t rolled_version,
                         uint64_t found_time_us, bool is_block)
{
    if (!GLOBAL_STATE || !active_job || active_job->pool_id >= MAX_POOLS) {
        return -1;
    }

    if (!stratum_is_job_for_active_pool(GLOBAL_STATE, active_job)) {
        return -1;
    }

    uint32_t session_id = s_pool_session_id[active_job->pool_id];

    if (is_block || !s_share_tx_queue) {
        return stratum_dispatch_share_tx(GLOBAL_STATE, active_job, nonce, rolled_version,
                                         found_time_us, session_id);
    }

    stratum_tx_item_t item = {
        .job = *active_job,
        .nonce = nonce,
        .rolled_version = rolled_version,
        .found_time_us = found_time_us,
        .session_id = session_id,
    };

    if (xQueueSend(s_share_tx_queue, &item, 0) != pdTRUE) {
        uint32_t total_dropped = atomic_fetch_add_explicit(&s_share_tx_dropped, 1, memory_order_relaxed) + 1;
        ESP_LOGW(TAG, "Share TX queue full, dropping share for job %s (total dropped: %" PRIu32 ")",
                 active_job->job_id, total_dropped);
        return -1;
    }

    return 0;
}
