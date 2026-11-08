#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_transport.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_timer.h"
#include "global_state.h"
#include "stratum_task.h"
#include "stratum_v1_client.h"
#include "stratum_v2_client.h"
#include "stratum_local_client.h"
#include "stratum_api.h"
#include "connect.h"
#include "system.h"
#include <sys/socket.h>
#include <string.h>

#define TAG "stratum_task"
#define MAX_RETRY_ATTEMPTS 3
#define HEARTBEAT_INTERVAL_MS 60000
#define INITIAL_HEARTBEAT_DELAY_MS 10000
#define RECOVERY_PROBE_INTERVAL_MS 30000
#define SHARE_TX_QUEUE_LEN 16

typedef struct {
    asic_job_t job;
    uint32_t nonce;
    uint32_t rolled_version;
} stratum_tx_item_t;

static GlobalState *s_global_state = NULL;
static volatile bool s_should_reconnect = false;
static TaskHandle_t s_heartbeat_task_handle = NULL;
static QueueHandle_t s_share_tx_queue = NULL;

static int stratum_dispatch_share_tx(GlobalState *GLOBAL_STATE, const asic_job_t *active_job,
                                     uint32_t nonce, uint32_t rolled_version, uint64_t *sent_time_us)
{
    uint16_t active_pool_idx = GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback
        ? GLOBAL_STATE->SYSTEM_MODULE.secondary_pool_index
        : GLOBAL_STATE->SYSTEM_MODULE.primary_pool_index;

    if (active_job->pool_id != (uint8_t)active_pool_idx) {
        ESP_LOGW(TAG, "Dropping share for stale pool index %u (active pool is %u)",
                 active_job->pool_id, active_pool_idx);
        return -1;
    }

    int ret;
    if (active_job->source_type == JOB_TYPE_LOCAL) {
        ret = stratum_local_submit_share(GLOBAL_STATE, active_job, nonce, rolled_version, sent_time_us);
    } else if (active_job->source_type == JOB_TYPE_SV2_STANDARD || active_job->source_type == JOB_TYPE_SV2_EXTENDED) {
        ret = stratum_v2_submit_share(GLOBAL_STATE, active_job, nonce, rolled_version, sent_time_us);
    } else {
        ret = stratum_v1_submit_share(GLOBAL_STATE, active_job, nonce, rolled_version, sent_time_us);
    }

    if (ret < 0) {
        ESP_LOGW(TAG, "Failed to submit share to socket (ret: %d, errno %d: %s)", ret, errno, strerror(errno));
        // stratum_task recv loop will detect a broken connection on its next read and handle reconnection
    }
    return ret;
}

static void stratum_tx_task(void *pvParameters)
{
    GlobalState *gs = (GlobalState *)pvParameters;
    stratum_tx_item_t item;

    while (1) {
        if (xQueueReceive(s_share_tx_queue, &item, portMAX_DELAY) == pdTRUE) {
            stratum_dispatch_share_tx(gs, &item.job, item.nonce, item.rolled_version, NULL);
        }
    }
}

void stratum_request_reconnect(void)
{
    s_should_reconnect = true;
    if (s_global_state) {
        pthread_mutex_lock(&s_global_state->transport_mutex);
        esp_transport_handle_t transport = s_global_state->transport;
        if (transport) {
            int sock = esp_transport_get_socket(transport);
            if (sock >= 0) {
                shutdown(sock, SHUT_RDWR);
            }
        }
        pthread_mutex_unlock(&s_global_state->transport_mutex);
    }
}

bool stratum_reconnect_requested(void)
{
    return s_should_reconnect;
}

bool stratum_probe_pool(GlobalState *gs, uint16_t pool_idx)
{
    if (!gs || pool_idx >= MAX_POOLS) return false;
    const PoolConfig *pool = &gs->SYSTEM_MODULE.pools[pool_idx];
    if (!pool->url || pool->url[0] == '\0' || pool->port == 0) return false;

    if (pool->protocol == STRATUM_PROTOCOL_LOCAL) {
        return stratum_local_probe_pool(gs, pool_idx);
    }
    if (pool->protocol == STRATUM_PROTOCOL_V2) {
        return stratum_v2_probe_pool(gs, pool_idx);
    }
    return stratum_v1_probe_pool(gs, pool_idx);
}

static void stratum_heartbeat_task(void *pvParameters)
{
    GlobalState *gs = (GlobalState *)pvParameters;

    while (1) {
        // Wait for periodic heartbeat or immediate wake-up via stratum_trigger_heartbeat_check()
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(HEARTBEAT_INTERVAL_MS));

        if (!gs) continue;

        if (gs->SYSTEM_MODULE.is_using_fallback &&
            !gs->SYSTEM_MODULE.use_fallback_stratum &&
            wifi_is_connected()) {

            uint16_t prim_idx = gs->SYSTEM_MODULE.primary_pool_index;
            const char *url = gs->SYSTEM_MODULE.pools[prim_idx].url;
            ESP_LOGI(TAG, "Heartbeat: probing primary pool %u (%s)...", prim_idx, url ? url : "unknown");
            if (stratum_probe_pool(gs, prim_idx)) {
                ESP_LOGI(TAG, "Primary pool %u is back online! Switching from fallback.", prim_idx);
                gs->SYSTEM_MODULE.is_using_fallback = false;
                stratum_request_reconnect();
            } else {
                ESP_LOGI(TAG, "Heartbeat: primary pool %u is still offline", prim_idx);
            }
        }
    }
}

void stratum_trigger_heartbeat_check(void)
{
    if (s_heartbeat_task_handle) {
        xTaskNotifyGive(s_heartbeat_task_handle);
    }
}

static uint16_t s_running_pool_idx = 0;

void stratum_notify_pool_modified(GlobalState *gs, uint16_t pool_idx)
{
    if (!gs) return;

    gs->SYSTEM_MODULE.primary_pool_error[0] = '\0';
    gs->SYSTEM_MODULE.pool_banner[0] = '\0';
    uint16_t prim_idx = gs->SYSTEM_MODULE.primary_pool_index;

    if (pool_idx == s_running_pool_idx) {
        stratum_request_reconnect();
    } else if (pool_idx == prim_idx && gs->SYSTEM_MODULE.is_using_fallback && !gs->SYSTEM_MODULE.use_fallback_stratum) {
        stratum_trigger_heartbeat_check();
    }
}

void stratum_notify_pool_payout_updated(GlobalState *gs, uint16_t pool_idx)
{
    if (!gs) return;

    if (pool_idx == s_running_pool_idx) {
        const PoolConfig *pool = &gs->SYSTEM_MODULE.pools[pool_idx];
        if (pool->protocol == STRATUM_PROTOCOL_LOCAL) {
            if (stratum_local_apply_payout_update(gs, pool_idx)) {
                return;
            }
        }
        stratum_request_reconnect();
    }
}

void stratum_notify_pool_selection_changed(GlobalState *gs)
{
    if (!gs) return;

    gs->SYSTEM_MODULE.primary_pool_error[0] = '\0';
    gs->SYSTEM_MODULE.pool_banner[0] = '\0';
    uint16_t prim_idx = gs->SYSTEM_MODULE.primary_pool_index;
    uint16_t sec_idx = gs->SYSTEM_MODULE.secondary_pool_index;
    uint16_t target_idx = gs->SYSTEM_MODULE.is_using_fallback ? sec_idx : prim_idx;

    if (target_idx != s_running_pool_idx) {
        stratum_request_reconnect();
    } else if (gs->SYSTEM_MODULE.is_using_fallback && !gs->SYSTEM_MODULE.use_fallback_stratum) {
        stratum_trigger_heartbeat_check();
    }
}

void stratum_task(void *pvParameters)
{
    GlobalState *GLOBAL_STATE = (GlobalState *)pvParameters;
    s_global_state = GLOBAL_STATE;

    int consecutive_pool_failures = 0;
    int retry_attempts = 0;

    ESP_LOGI(TAG, "Starting");

    // Periodic heartbeat task to probe primary pool while running fallback
    if (xTaskCreateWithCaps(stratum_heartbeat_task, "stratum_hb", 8192, (void *)GLOBAL_STATE, 2, &s_heartbeat_task_handle, MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGE(TAG, "Failed to create stratum heartbeat task");
    }

    if (!s_share_tx_queue) {
        s_share_tx_queue = xQueueCreateWithCaps(SHARE_TX_QUEUE_LEN, sizeof(stratum_tx_item_t), MALLOC_CAP_SPIRAM);
        if (s_share_tx_queue) {
            if (xTaskCreateWithCaps(stratum_tx_task, "stratum_tx", 8192, (void *)GLOBAL_STATE, 16, NULL, MALLOC_CAP_SPIRAM) != pdPASS) {
                ESP_LOGE(TAG, "Failed to create stratum TX task");
            }
        } else {
            ESP_LOGE(TAG, "Failed to create stratum share TX queue");
        }
    }

    while (1) {
        if (GLOBAL_STATE->SYSTEM_MODULE.mining_paused || GLOBAL_STATE->SYSTEM_MODULE.hardware_fault) {
            vTaskDelay(1000 / portTICK_PERIOD_MS);
            continue;
        }

        if (!wifi_is_connected()) {
            ESP_LOGI(TAG, "WiFi disconnected, waiting...");
            vTaskDelay(5000 / portTICK_PERIOD_MS);
            continue;
        }

        uint16_t prim_idx = GLOBAL_STATE->SYSTEM_MODULE.primary_pool_index;
        uint16_t sec_idx = GLOBAL_STATE->SYSTEM_MODULE.secondary_pool_index;
        bool has_fallback = (GLOBAL_STATE->SYSTEM_MODULE.pools[sec_idx].url != NULL &&
                             GLOBAL_STATE->SYSTEM_MODULE.pools[sec_idx].url[0] != '\0');

        int threshold = has_fallback ? 2 : 1;

        if (s_should_reconnect) {
            consecutive_pool_failures = 0;
            retry_attempts = 0;
            s_should_reconnect = false;
        }

        if (consecutive_pool_failures == 0) {
            if (GLOBAL_STATE->SYSTEM_MODULE.use_fallback_stratum) {
                GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback = has_fallback;
            }
        }

        // Paused state when all configured pools have exhausted retries
        if (consecutive_pool_failures >= threshold) {
            GLOBAL_STATE->SYSTEM_MODULE.pools_unavailable = true;
            ESP_LOGW(TAG, "All configured pools unreachable, pausing mining to conserve power.");
            vTaskDelay(pdMS_TO_TICKS(RECOVERY_PROBE_INTERVAL_MS));

            if (!wifi_is_connected()) continue;

            bool prefer_fallback = GLOBAL_STATE->SYSTEM_MODULE.use_fallback_stratum && has_fallback;
            uint16_t first_idx = prefer_fallback ? sec_idx : prim_idx;
            uint16_t second_idx = prefer_fallback ? prim_idx : sec_idx;

            if (stratum_probe_pool(GLOBAL_STATE, first_idx)) {
                ESP_LOGI(TAG, "Pool %u reachable, resuming mining", first_idx);
                GLOBAL_STATE->SYSTEM_MODULE.pools_unavailable = false;
                GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback = (first_idx == sec_idx);
                if (first_idx == prim_idx) {
                    GLOBAL_STATE->SYSTEM_MODULE.primary_pool_error[0] = '\0';
                }
                consecutive_pool_failures = 0;
                retry_attempts = 0;
                GLOBAL_STATE->SYSTEM_MODULE.work_received = 0;
                SYSTEM_reset_pool_session(GLOBAL_STATE);
            } else if (has_fallback && stratum_probe_pool(GLOBAL_STATE, second_idx)) {
                ESP_LOGI(TAG, "Pool %u reachable, resuming mining", second_idx);
                GLOBAL_STATE->SYSTEM_MODULE.pools_unavailable = false;
                GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback = (second_idx == sec_idx);
                if (second_idx == prim_idx) {
                    GLOBAL_STATE->SYSTEM_MODULE.primary_pool_error[0] = '\0';
                }
                consecutive_pool_failures = 0;
                retry_attempts = 0;
                GLOBAL_STATE->SYSTEM_MODULE.work_received = 0;
                SYSTEM_reset_pool_session(GLOBAL_STATE);
            }
            continue;
        }

        uint16_t active_idx = GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback ? sec_idx : prim_idx;
        stratum_protocol_t protocol = GLOBAL_STATE->SYSTEM_MODULE.pools[active_idx].protocol;

        s_running_pool_idx = active_idx;
        s_should_reconnect = false;
        esp_err_t err;

        if (protocol == STRATUM_PROTOCOL_LOCAL) {
            err = stratum_local_run(GLOBAL_STATE, active_idx);
        } else if (protocol == STRATUM_PROTOCOL_V2) {
            err = stratum_v2_run(GLOBAL_STATE, active_idx);
        } else {
            err = stratum_v1_run(GLOBAL_STATE, active_idx);
        }

        if (err == ESP_OK || s_should_reconnect || GLOBAL_STATE->SYSTEM_MODULE.work_received > 0) {
            // Clean disconnect, mode switch, reconnect requested, or was actively mining
            consecutive_pool_failures = 0;
            retry_attempts = 0;
            GLOBAL_STATE->SYSTEM_MODULE.pools_unavailable = false;
            if (!GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback) {
                GLOBAL_STATE->SYSTEM_MODULE.primary_pool_error[0] = '\0';
            }
            GLOBAL_STATE->SYSTEM_MODULE.work_received = 0;
            SYSTEM_reset_pool_session(GLOBAL_STATE);
            s_should_reconnect = false;
        } else {
            retry_attempts++;
            ESP_LOGW(TAG, "Pool %u (%s) connection failed (attempt %d/%d)",
                     active_idx, GLOBAL_STATE->SYSTEM_MODULE.pools[active_idx].url,
                     retry_attempts, MAX_RETRY_ATTEMPTS);

            if (retry_attempts >= MAX_RETRY_ATTEMPTS) {
                consecutive_pool_failures++;
                retry_attempts = 0;

                if (has_fallback) {
                    if (!GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback) {
                        strlcpy(GLOBAL_STATE->SYSTEM_MODULE.primary_pool_error,
                                GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info,
                                sizeof(GLOBAL_STATE->SYSTEM_MODULE.primary_pool_error));
                    }
                    GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback = !GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback;
                    ESP_LOGI(TAG, "Switching to %s pool (%s)",
                             GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback ? "fallback" : "primary",
                             GLOBAL_STATE->SYSTEM_MODULE.pools[GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback ? sec_idx : prim_idx].url);
                    GLOBAL_STATE->SYSTEM_MODULE.work_received = 0;
                    SYSTEM_reset_pool_session(GLOBAL_STATE);
                }
            }
            vTaskDelay(2000 / portTICK_PERIOD_MS);
        }
    }
}

int stratum_submit_share(GlobalState *GLOBAL_STATE, const asic_job_t *active_job,
                         uint32_t nonce, uint32_t rolled_version, uint64_t *sent_time_us)
{
    if (!GLOBAL_STATE || !active_job) {
        return -1;
    }

    uint16_t active_pool_idx = GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback
        ? GLOBAL_STATE->SYSTEM_MODULE.secondary_pool_index
        : GLOBAL_STATE->SYSTEM_MODULE.primary_pool_index;

    if (active_job->pool_id != (uint8_t)active_pool_idx) {
        ESP_LOGW(TAG, "Dropping share for stale pool index %u (active pool is %u)",
                 active_job->pool_id, active_pool_idx);
        return -1;
    }

    if (!s_share_tx_queue) {
        return stratum_dispatch_share_tx(GLOBAL_STATE, active_job, nonce, rolled_version, sent_time_us);
    }

    stratum_tx_item_t item = {
        .job = *active_job,
        .nonce = nonce,
        .rolled_version = rolled_version,
    };

    if (sent_time_us) {
        *sent_time_us = esp_timer_get_time();
    }

    if (xQueueSend(s_share_tx_queue, &item, 0) != pdTRUE) {
        ESP_LOGW(TAG, "Share TX queue full, dropping share for job %s", active_job->job_id);
        return -1;
    }

    return 0;
}
