#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_psram.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "global_state.h"
#include "stratum_task.h"
#include "stratum_driver.h"
#include "connect.h"
#include "stratum_socket.h"
#include "esp_timer.h"
#include "system.h"
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#define TAG "stratum_task"
#define MAX_RETRY_ATTEMPTS 3
#define RECOVERY_PROBE_INTERVAL_MS 30000
#define IPV6_RETRY_INTERVAL_US (5 * 60 * 1000000LL)

static TaskHandle_t s_primary_task_handle = NULL;
static TaskHandle_t s_fallback_task_handle = NULL;
static GlobalState *s_global_state = NULL;
static volatile bool s_should_reconnect[MAX_POOLS] = {false};
static int64_t s_ipv6_retry_after_us[MAX_POOLS] = {0};
static esp_transport_handle_t s_pool_transports[MAX_POOLS] = {0};
static pthread_mutex_t s_transport_mutex = PTHREAD_MUTEX_INITIALIZER;

void stratum_abort_pool(uint16_t pool_idx)
{
    if (pool_idx >= MAX_POOLS) return;
    s_should_reconnect[pool_idx] = true;
    pthread_mutex_lock(&s_transport_mutex);
    stratum_socket_abort(s_pool_transports[pool_idx]);
    pthread_mutex_unlock(&s_transport_mutex);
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

bool stratum_should_stop(const GlobalState *gs)
{
    if (stratum_reconnect_requested()) {
        ESP_LOGI(TAG, "Reconnect requested");
        return true;
    }
    if (gs && (gs->SYSTEM_MODULE.mining_paused || gs->SYSTEM_MODULE.hardware_fault)) {
        ESP_LOGI(TAG, "Mining paused, disconnecting from pool");
        return true;
    }
    return false;
}

void stratum_set_pool_error(GlobalState *gs, uint16_t pool_idx, const char *err_msg)
{
    POOL_set_error(gs, pool_idx, err_msg);
}

bool stratum_is_pool_configured(const GlobalState *gs, uint16_t pool_idx)
{
    if (!gs || pool_idx >= MAX_POOLS) return false;
    SYSTEM_pool_config_lock();
    const PoolConfig *pool = &gs->SYSTEM_MODULE.pools[pool_idx];
    bool configured = (pool->url != NULL && pool->url[0] != '\0' && pool->port != 0);
    SYSTEM_pool_config_unlock();
    return configured;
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

static void free_pool_snapshot(PoolConfig *snap)
{
    if (!snap) return;
    free(snap->url);
    free(snap->user);
    free(snap->pass);
    free(snap->cert);
    free(snap->sv2_authority_pubkey);
    memset(snap, 0, sizeof(*snap));
}

static bool snapshot_pool_config(const GlobalState *gs, uint16_t pool_idx, PoolConfig *out)
{
    memset(out, 0, sizeof(*out));
    if (!gs || pool_idx >= MAX_POOLS) return false;

    SYSTEM_pool_config_lock();
    const PoolConfig *src = &gs->SYSTEM_MODULE.pools[pool_idx];
    if (!src->url || src->url[0] == '\0' || src->port == 0) {
        SYSTEM_pool_config_unlock();
        return false;
    }

    *out = *src;
    out->url = strdup(src->url);
    out->user = src->user ? strdup(src->user) : NULL;
    out->pass = src->pass ? strdup(src->pass) : NULL;
    out->cert = (src->cert && src->cert[0]) ? strdup(src->cert) : NULL;
    out->sv2_authority_pubkey = (src->sv2_authority_pubkey && src->sv2_authority_pubkey[0])
                                ? strdup(src->sv2_authority_pubkey) : NULL;

    bool ok = out->url &&
              (!src->user || out->user) &&
              (!src->pass || out->pass) &&
              (!(src->cert && src->cert[0]) || out->cert) &&
              (!(src->sv2_authority_pubkey && src->sv2_authority_pubkey[0]) || out->sv2_authority_pubkey);
    SYSTEM_pool_config_unlock();

    if (!ok) {
        free_pool_snapshot(out);
        return false;
    }
    return true;
}

static bool should_abort_connect(void)
{
    return stratum_reconnect_requested() ||
           (s_global_state && (s_global_state->SYSTEM_MODULE.mining_paused ||
                               s_global_state->SYSTEM_MODULE.hardware_fault));
}

static esp_err_t open_and_run_driver(GlobalState *gs, uint16_t pool_idx,
                                     const PoolConfig *pool,
                                     const stratum_driver_t *driver,
                                     const stratum_connection_info_t *addr)
{
    if (!pool || !pool->url || pool->url[0] == '\0' || pool->port == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    const char *host = pool->url;
    uint16_t port = pool->port;
    tls_mode tls = driver->uses_tls ? (tls_mode)pool->tls : DISABLED;

    char host_buf[INET6_ADDRSTRLEN + 18];
    ESP_LOGI(TAG, "Connecting %s to %s:%u (%s)",
             driver->name, stratum_socket_format_host(host, host_buf, sizeof(host_buf)), port, addr->host_ip);

    // Custom CA certificates can be up to 3000 characters; pool snapshot keeps it alive until transport is destroyed.
    const char *cert = (tls != DISABLED && pool->cert && pool->cert[0]) ? pool->cert : NULL;
    esp_transport_handle_t transport = NULL;
    esp_err_t ret = stratum_socket_open(host, port, addr, tls, cert,
                                        TRANSPORT_TIMEOUT_MS, should_abort_connect, &transport);
    if (ret == ESP_ERR_INVALID_STATE) {
        ESP_LOGI(TAG, "Stop requested during connection attempt, aborting");
        return ESP_ERR_INVALID_STATE;
    }
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Unable to connect to %s:%u (%s) (err %d)", host, port, addr->host_ip, ret);
        stratum_set_pool_error(gs, pool_idx, (ret == ESP_FAIL) ? "Connection failed" : "Internal error");
        return ESP_FAIL;
    }

    pthread_mutex_lock(&s_transport_mutex);
    s_pool_transports[pool_idx] = transport;
    pthread_mutex_unlock(&s_transport_mutex);

    const char *conn_info = stratum_socket_format_connection_info(addr->addr_family, tls);
    esp_err_t err = should_abort_connect()
        ? ESP_ERR_INVALID_STATE
        : driver->run(gs, pool_idx, pool, transport, conn_info);

    pthread_mutex_lock(&s_transport_mutex);
    s_pool_transports[pool_idx] = NULL;
    pthread_mutex_unlock(&s_transport_mutex);
    stratum_socket_close(&transport);
    return err;
}

static esp_err_t run_pool_session(GlobalState *gs, uint16_t pool_idx)
{
    if (!stratum_is_pool_configured(gs, pool_idx)) {
        return ESP_ERR_INVALID_ARG;
    }

    s_should_reconnect[pool_idx] = false;

    PoolConfig pool;
    if (!snapshot_pool_config(gs, pool_idx, &pool)) {
        return ESP_ERR_NO_MEM;
    }

    esp_err_t err = ESP_FAIL;
    const stratum_driver_t *driver = stratum_get_driver(pool.protocol);
    if (!driver || !driver->run) {
        ESP_LOGE(TAG, "No driver found for protocol %d", pool.protocol);
        err = ESP_ERR_NOT_FOUND;
        goto done;
    }

    // Prefer IPv6 for hostnames with an AAAA record the device can reach, unless
    // IPv4 recently worked after IPv6 failed for this pool.
    stratum_connection_info_t addr;
    bool ipv6_preferred;
    if (stratum_socket_resolve_preferred(pool.url, pool.port,
                                         esp_timer_get_time() >= s_ipv6_retry_after_us[pool_idx],
                                         &addr, &ipv6_preferred) != ESP_OK) {
        ESP_LOGE(TAG, "Address resolution failed for %s", pool.url);
        stratum_set_pool_error(gs, pool_idx, "Pool unreachable");
        goto done;
    }
    if (!ipv6_preferred) {
        err = open_and_run_driver(gs, pool_idx, &pool, driver, &addr);
        goto done;
    }

    uint64_t work_before = gs->SYSTEM_MODULE.pool_sessions[pool_idx].work_received;
    err = open_and_run_driver(gs, pool_idx, &pool, driver, &addr);
    bool had_work = gs->SYSTEM_MODULE.pool_sessions[pool_idx].work_received > work_before;
    if (err != ESP_FAIL || had_work || should_abort_connect()) {
        goto done;
    }

    // IPv6 failed before the pool sent work: try IPv4 for the same host. If
    // that works, skip IPv6 for a while so a broken route is not retried on
    // every reconnect.
    if (stratum_socket_resolve(pool.url, pool.port, AF_INET, &addr) != ESP_OK) {
        goto done;
    }
    ESP_LOGW(TAG, "Pool %u (%s) gave no work over IPv6, trying IPv4", pool_idx, pool.url);
    s_ipv6_retry_after_us[pool_idx] = esp_timer_get_time() + IPV6_RETRY_INTERVAL_US;
    err = open_and_run_driver(gs, pool_idx, &pool, driver, &addr);
    if (gs->SYSTEM_MODULE.pool_sessions[pool_idx].work_received <= work_before) {
        s_ipv6_retry_after_us[pool_idx] = 0;
    }

done:
    free_pool_snapshot(&pool);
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
        uint32_t caps = esp_psram_is_initialized() ? MALLOC_CAP_SPIRAM : MALLOC_CAP_8BIT;
        SYSTEM_pool_config_lock();
        const PoolConfig *pool = &gs->SYSTEM_MODULE.pools[sec_idx];
        ESP_LOGI(TAG, "Starting stratum_task for fallback pool %u (%s)", sec_idx, pool->url ? pool->url : "");
        SYSTEM_pool_config_unlock();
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

        SYSTEM_pool_config_lock();
        ESP_LOGI(TAG, "%s worker running pool %u (%s)",
                 is_primary ? "Primary" : "Fallback", pool_idx, pool->url ? pool->url : "");
        SYSTEM_pool_config_unlock();
        uint64_t work_before = GLOBAL_STATE->SYSTEM_MODULE.pool_sessions[pool_idx].work_received;
        esp_err_t err = run_pool_session(GLOBAL_STATE, pool_idx);

        // Check if fallback should exit after session unblocks
        if (!is_primary && !GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback && !GLOBAL_STATE->SYSTEM_MODULE.use_fallback_stratum) {
            break;
        }

        // If primary was probing while fallback is active and failed to recover, sleep before next probe
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE && is_primary && GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback) {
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
        } else if (err == ESP_ERR_INVALID_STATE) {
            // Deliberate stop (reconnect, pause, or hardware fault): not a pool failure.
            continue;
        } else {

            retry_attempts++;
            SYSTEM_pool_config_lock();
            ESP_LOGW(TAG, "%s pool %u (%s) failed (attempt %d/%d)",
                     is_primary ? "Primary" : "Fallback", pool_idx, pool->url ? pool->url : "",
                     retry_attempts, MAX_RETRY_ATTEMPTS);
            SYSTEM_pool_config_unlock();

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

int stratum_submit_share(GlobalState *GLOBAL_STATE, const asic_job_t *active_job,
                         uint32_t nonce, uint32_t rolled_version, uint64_t *sent_time_us)
{
    if (!GLOBAL_STATE || !active_job || active_job->pool_id >= MAX_POOLS) {
        return -1;
    }

    uint16_t active_pool_idx = GLOBAL_STATE->SYSTEM_MODULE.is_using_fallback
        ? GLOBAL_STATE->SYSTEM_MODULE.secondary_pool_index
        : GLOBAL_STATE->SYSTEM_MODULE.primary_pool_index;
    if (active_job->pool_id != (uint8_t)active_pool_idx) {
        ESP_LOGW(TAG, "Dropping share for stale pool %u (active pool is %u)",
                 active_job->pool_id, active_pool_idx);
        return -1;
    }

    const stratum_driver_t *driver = stratum_get_driver_for_job(active_job);
    if (!driver || !driver->submit_share) {
        return -1;
    }

    int ret = driver->submit_share(GLOBAL_STATE, active_job, nonce, rolled_version, sent_time_us);

    if (ret < 0) {
        ESP_LOGW(TAG, "Failed to submit share to socket for pool %u (ret: %d)",
                 active_job->pool_id, ret);
    }
    return ret;
}
