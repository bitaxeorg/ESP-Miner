#include "esp_log.h"
#include "system.h"
#include "global_state.h"
#include <lwip/tcpip.h>
#include "stratum_v1_client.h"
#include "stratum_driver.h"
#include "stratum_task.h"
#include "stratum_api.h"
#include "stratum_socket.h"
#include "connect.h"
#include <esp_sntp.h>
#include "esp_timer.h"
#include "esp_transport.h"
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include "utils.h"
#include "miner_job.h"
#include <esp_heap_caps.h>
#include "esp_transport_ssl.h"
#include "freertos/task.h"

static const char *TAG = "stratum_v1";

static sv1_conn_t *s_v1_conns[MAX_POOLS] = {0};
static pthread_mutex_t s_v1_conn_mutex = PTHREAD_MUTEX_INITIALIZER;
static bool add_active_job_id(char active_job_ids[][MAX_JOB_ID_LEN], int *count, const char *job_id)
{
    for (int i = 0; i < *count; i++) {
        if (strncmp(active_job_ids[i], job_id, MAX_JOB_ID_LEN) == 0) {
            return false;
        }
    }
    if (*count < SV1_MAX_ACTIVE_JOB_IDS) {
        strlcpy(active_job_ids[*count], job_id, MAX_JOB_ID_LEN);
        (*count)++;
    } else {
        for (int i = 1; i < SV1_MAX_ACTIVE_JOB_IDS; i++) {
            memcpy(active_job_ids[i - 1], active_job_ids[i], MAX_JOB_ID_LEN);
        }
        strlcpy(active_job_ids[SV1_MAX_ACTIVE_JOB_IDS - 1], job_id, MAX_JOB_ID_LEN);
    }
    return true;
}

static void clear_active_job_ids(char active_job_ids[][MAX_JOB_ID_LEN], int *count)
{
    *count = 0;
}

static bool is_active_job_id(char active_job_ids[][MAX_JOB_ID_LEN], int count, const char *job_id)
{
    if (!job_id) return false;
    for (int i = 0; i < count; i++) {
        if (strncmp(active_job_ids[i], job_id, MAX_JOB_ID_LEN) == 0) {
            return true;
        }
    }
    return false;
}

static int stratum_get_next_uid(sv1_conn_t *conn)
{
    pthread_mutex_lock(&s_v1_conn_mutex);
    int uid = conn ? conn->send_uid++ : 1;
    pthread_mutex_unlock(&s_v1_conn_mutex);
    return uid;
}

static void stratum_v1_reset_uid(sv1_conn_t *conn)
{
    pthread_mutex_lock(&s_v1_conn_mutex);
    if (conn) conn->send_uid = 1;
    pthread_mutex_unlock(&s_v1_conn_mutex);
}

int stratum_v1_submit_share(GlobalState *GLOBAL_STATE, const asic_job_t *active_job,
                            uint32_t nonce, uint32_t rolled_version, uint64_t *sent_time_us)
{
    if (!GLOBAL_STATE || !active_job || active_job->pool_id >= MAX_POOLS) return -1;
    uint32_t version_bits = rolled_version & active_job->version_mask;

    pthread_mutex_lock(&s_v1_conn_mutex);
    sv1_conn_t *conn = s_v1_conns[active_job->pool_id];
    if (conn == NULL || conn->transport == NULL) {
        pthread_mutex_unlock(&s_v1_conn_mutex);
        return -1;
    }

    if (!is_active_job_id(conn->active_job_ids, conn->active_job_ids_count, active_job->job_id)) {
        pthread_mutex_unlock(&s_v1_conn_mutex);
        ESP_LOGW(TAG, "Dropping stale share for job %s (not in active jobs)", active_job->job_id[0] ? active_job->job_id : "null");
        return -1;
    }

    int uid = conn->send_uid++;
    uint64_t now = esp_timer_get_time();
    POOL_timing_record(GLOBAL_STATE, active_job->pool_id, (uint32_t)uid, now);
    int ret = STRATUM_V1_submit_share(
        conn->transport,
        uid,
        conn->user,
        active_job->job_id,
        active_job->extranonce2,
        active_job->ntime,
        nonce,
        version_bits,
        NULL);

    if (ret >= 0) {
        if (sent_time_us) {
            *sent_time_us = now;
        }
        POOL_notify_submitted_share(GLOBAL_STATE, active_job->pool_id);
    } else {
        POOL_timing_record(GLOBAL_STATE, active_job->pool_id, (uint32_t)uid, 0);
    }
    pthread_mutex_unlock(&s_v1_conn_mutex);
    return ret;
}

void stratum_v1_abort_connection(uint16_t pool_idx)
{
    if (pool_idx >= MAX_POOLS) return;
    pthread_mutex_lock(&s_v1_conn_mutex);
    sv1_conn_t *conn = s_v1_conns[pool_idx];
    if (conn != NULL && conn->transport != NULL) {
        int sock = esp_transport_get_socket(conn->transport);
        if (sock >= 0) {
            shutdown(sock, SHUT_RDWR);
        }
    }
    pthread_mutex_unlock(&s_v1_conn_mutex);
}

void stratum_v1_close_connection(GlobalState *GLOBAL_STATE, uint16_t pool_idx)
{
    if (pool_idx >= MAX_POOLS) return;
    pthread_mutex_lock(&s_v1_conn_mutex);
    sv1_conn_t *conn = s_v1_conns[pool_idx];
    s_v1_conns[pool_idx] = NULL;
    pthread_mutex_unlock(&s_v1_conn_mutex);

    if (conn != NULL) {
        if (conn->transport != NULL) {
            esp_transport_close(conn->transport);
            esp_transport_destroy(conn->transport);
            conn->transport = NULL;
        }
        stratum_rx_stream_free(&conn->rx_stream);
        clear_active_job_ids(conn->active_job_ids, &conn->active_job_ids_count);
        free(conn);
    }
}

esp_err_t stratum_v1_run(GlobalState *GLOBAL_STATE, uint16_t pool_idx, const stratum_connection_info_t *addr)
{
    if (!GLOBAL_STATE || pool_idx >= MAX_POOLS) {
        return ESP_ERR_INVALID_ARG;
    }

    PoolConfig *pool = &GLOBAL_STATE->SYSTEM_MODULE.pools[pool_idx];
    char stratum_url[256] = {0};
    char username[256] = {0};
    char password[256] = {0};

    if (pool->url) strlcpy(stratum_url, pool->url, sizeof(stratum_url));
    if (pool->user) strlcpy(username, pool->user, sizeof(username));
    if (pool->pass) strlcpy(password, pool->pass, sizeof(password));

    uint16_t port = pool->port;
    tls_mode tls = (tls_mode)pool->tls;
    uint16_t difficulty = pool->difficulty;
    bool extranonce_subscribe = pool->extranonce_subscribe;

    if (stratum_url[0] == '\0' || port == 0) {
        ESP_LOGE(TAG, "Invalid pool configuration for pool %u", pool_idx);
        return ESP_ERR_INVALID_ARG;
    }

    if (s_v1_conns[pool_idx] != NULL) {
        stratum_v1_close_connection(GLOBAL_STATE, pool_idx);
    }

    sv1_conn_t *conn = calloc(1, sizeof(sv1_conn_t));
    if (!conn) {
        ESP_LOGE(TAG, "Failed to allocate sv1_conn");
        return ESP_ERR_NO_MEM;
    }
    conn->send_uid = 1;
    strlcpy(conn->user, username, sizeof(conn->user));
    diff_to_target(1.0, conn->pool_target);
    conn->version_mask = 0;

    if (!stratum_rx_stream_init(&conn->rx_stream)) {
        ESP_LOGE(TAG, "Failed to initialize Stratum V1 RX stream");
        free(conn);
        return ESP_ERR_NO_MEM;
    }
    conn->rx_stream.recv_timeout_ms = STRATUM_V1_SETUP_RECV_TIMEOUT_MS;

    pthread_mutex_lock(&s_v1_conn_mutex);
    s_v1_conns[pool_idx] = conn;
    pthread_mutex_unlock(&s_v1_conn_mutex);

    stratum_connection_info_t conn_info;
    if (addr) {
        conn_info = *addr;
    } else if (stratum_socket_resolve(stratum_url, port, AF_UNSPEC, &conn_info) != ESP_OK) {
        ESP_LOGE(TAG, "Address resolution failed for %s", stratum_url);
        stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Pool unreachable");
        stratum_v1_close_connection(GLOBAL_STATE, pool_idx);
        return ESP_FAIL;
    }

    bool bare_ipv6 = strchr(stratum_url, ':') && stratum_url[0] != '[';
    ESP_LOGI(TAG, "Connecting to: stratum+tcp://%s%s%s:%d (%s)", bare_ipv6 ? "[" : "", stratum_url, bare_ipv6 ? "]" : "", port, conn_info.host_ip);

    // Custom CA certificates can be up to 3000 characters, so copy the whole one
    // instead of truncating it into a fixed buffer. Only needed until connect returns.
    char *cert_copy = (pool->cert && pool->cert[0]) ? strdup(pool->cert) : NULL;
    esp_transport_handle_t transport = STRATUM_V1_transport_init(tls, cert_copy);
    if (!transport) {
        free(cert_copy);
        ESP_LOGE(TAG, "Transport initialization failed.");
        stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Internal error");
        stratum_v1_close_connection(GLOBAL_STATE, pool_idx);
        return ESP_FAIL;
    }

    // Certificates name IPv6 literals without brackets. The transport keeps this pointer, so it must outlive connect.
    char tls_host[INET6_ADDRSTRLEN + 16];
    if (tls != DISABLED) {
        esp_transport_ssl_set_common_name(transport, stratum_socket_strip_brackets(stratum_url, tls_host, sizeof(tls_host)));
    }

    esp_err_t ret = stratum_socket_connect_async(transport, conn_info.host_ip, port,
                                                 TRANSPORT_TIMEOUT_MS, stratum_reconnect_requested);
    free(cert_copy);
    if (ret == ESP_ERR_INVALID_STATE) {
        ESP_LOGI(TAG, "Reconnect requested during connection attempt, aborting");
        esp_transport_close(transport);
        esp_transport_destroy(transport);
        stratum_v1_close_connection(GLOBAL_STATE, pool_idx);
        return ESP_ERR_INVALID_STATE;
    } else if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Transport unable to connect to %s:%d (errno %d)", stratum_url, port, ret);
        stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Connection failed");
        esp_transport_close(transport);
        esp_transport_destroy(transport);
        conn->transport = NULL;
        stratum_v1_close_connection(GLOBAL_STATE, pool_idx);
        return ESP_FAIL;
    }

    stratum_socket_set_options(transport);

    pthread_mutex_lock(&s_v1_conn_mutex);
    conn->transport = transport;
    pthread_mutex_unlock(&s_v1_conn_mutex);

    const char *protocol = (conn_info.addr_family == AF_INET6) ? "IPv6" : "IPv4";
    const char *tls_status = (tls == BUNDLED_CRT) ? " (TLS)" : (tls == CUSTOM_CRT) ? " (TLS Cert)" : "";
    char conn_str[64];
    snprintf(conn_str, sizeof(conn_str), "%s%s", protocol, tls_status);
    POOL_set_connection_info(GLOBAL_STATE, pool_idx, conn_str);

    stratum_v1_reset_uid(conn);

    int configure_message_id = stratum_get_next_uid(conn);
    // mining.configure - ID: 1
    if (STRATUM_V1_configure_version_rolling(transport, configure_message_id, &conn->version_mask) < 0) {
        ESP_LOGE(TAG, "Failed to send mining.configure");
        stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Connection lost");
        stratum_v1_close_connection(GLOBAL_STATE, pool_idx);
        return ESP_FAIL;
    }

    int subscribe_message_id = stratum_get_next_uid(conn);
    // mining.subscribe - ID: 2
    if (STRATUM_V1_subscribe(transport, subscribe_message_id, GLOBAL_STATE->DEVICE_CONFIG.family.asic.name) < 0) {
        ESP_LOGE(TAG, "Failed to send mining.subscribe");
        stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Connection lost");
        stratum_v1_close_connection(GLOBAL_STATE, pool_idx);
        return ESP_FAIL;
    }

    int authorize_message_id = stratum_get_next_uid(conn);
    int suggest_diff_message_id = -1;
    int extranonce_sub_message_id = -1;

    // mining.authorize - ID: 3
    if (STRATUM_V1_authorize(transport, authorize_message_id, username, password) < 0) {
        ESP_LOGE(TAG, "Failed to send mining.authorize");
        stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Connection lost");
        stratum_v1_close_connection(GLOBAL_STATE, pool_idx);
        return ESP_FAIL;
    }

    StratumApiV1Message v1_msg = {0};
    esp_err_t run_result = ESP_OK;
    uint8_t last_notified_slot = GLOBAL_STATE->SYSTEM_MODULE.pool_sessions[pool_idx].active_job_slot_idx;
    uint8_t next_slot = 0;

    while (1) {
        if (stratum_reconnect_requested()) {
            ESP_LOGI(TAG, "Reconnect requested");
            run_result = ESP_OK;
            break;
        }

        if (GLOBAL_STATE->SYSTEM_MODULE.mining_paused || GLOBAL_STATE->SYSTEM_MODULE.hardware_fault) {
            ESP_LOGI(TAG, "Mining paused, disconnecting from pool");
            run_result = ESP_OK;
            break;
        }

        int64_t receive_time_us = 0;
        bool reconnect_requested = false;

        uint8_t active_slot = GLOBAL_STATE->SYSTEM_MODULE.pool_sessions[pool_idx].active_job_slot_idx;
        while (next_slot == active_slot || next_slot == last_notified_slot) {
            next_slot = (uint8_t)((next_slot + 1U) % 3U);
        }
        uint8_t target_slot = next_slot;
        miner_job_t *target_job = POOL_get_job_slot(GLOBAL_STATE, pool_idx, target_slot);
        if (!target_job) {
            ESP_LOGE(TAG, "Failed to allocate job slot for pool %u", pool_idx);
            continue;
        }

        stratum_v1_rx_status_t rx_status = STRATUM_V1_receive_message(conn->transport, &conn->rx_stream, &v1_msg, target_job, &receive_time_us);
        if (rx_status == STRATUM_V1_RX_TRANSPORT_ERROR) {
            if (stratum_reconnect_requested()) {
                ESP_LOGI(TAG, "Reconnect requested during read");
                run_result = ESP_OK;
            } else {
                ESP_LOGE(TAG, "Failed to receive JSON-RPC line, reconnecting...");
                stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Connection lost");
                run_result = ESP_FAIL;
            }
            break;
        }
        if (rx_status == STRATUM_V1_RX_PARSE_ERROR) {
            ESP_LOGE(TAG, "Failed to parse Stratum message, ignoring");
            STRATUM_V1_reset_message(&v1_msg);
            continue;
        }

        switch (v1_msg.method) {
            case METHOD_UNKNOWN:
                break;

            case MINING_NOTIFY: {
                int64_t notify_start_us = esp_timer_get_time();
                bool is_duplicate = false;
                if (target_job->job_id[0] != '\0') {
                    if (target_job->clean_jobs) {
                        clear_active_job_ids(conn->active_job_ids, &conn->active_job_ids_count);
                    }
                    is_duplicate = !add_active_job_id(conn->active_job_ids, &conn->active_job_ids_count, target_job->job_id);
                }

                if (is_duplicate) {
                    ESP_LOGW(TAG, "Ignoring duplicate notify for job %s", target_job->job_id);
                } else {
                    conn->rx_stream.recv_timeout_ms = STRATUM_V1_RECV_TIMEOUT_MS;
                    POOL_notify_work_received(GLOBAL_STATE, pool_idx);
                    bool is_active_pool = stratum_check_primary_handover(GLOBAL_STATE, pool_idx);
                    int64_t notify_dt = esp_timer_get_time() - notify_start_us;
                    if (notify_dt > 0) {
                        uint64_t total_parse = (uint64_t)target_job->parse_time_us + (uint64_t)notify_dt;
                        target_job->parse_time_us = (total_parse > UINT32_MAX) ? UINT32_MAX : (uint32_t)total_parse;
                    }
                    last_notified_slot = target_slot;
                    next_slot = (uint8_t)((target_slot + 1U) % 3U);

                    target_job->pool_id = (uint8_t)pool_idx;
                    memcpy(target_job->pool_target, conn->pool_target, 32);
                    if (GLOBAL_STATE->SYSTEM_MODULE.pool_sessions[pool_idx].pool_difficulty == 0.0) {
                        POOL_set_difficulty(GLOBAL_STATE, pool_idx, target_to_diff(conn->pool_target));
                    }
                    target_job->version_mask = conn->version_mask;
                    target_job->extranonce1_len = conn->extranonce1_len;
                    if (conn->extranonce1_len > 0) {
                        memcpy(target_job->extranonce1, conn->extranonce1, conn->extranonce1_len);
                    }
                    target_job->extranonce2_len = conn->extranonce2_len;

                    if (is_active_pool) {
                        SYSTEM_notify_new_ntime(GLOBAL_STATE, target_job->ntime);
                        if (GLOBAL_STATE->create_jobs_task_handle) {
                            xTaskNotify(GLOBAL_STATE->create_jobs_task_handle,
                                        POOL_encode_job_notification(pool_idx, target_slot),
                                        eSetValueWithOverwrite);
                        }
                    }
                }
                break;
            }

            case MINING_SET_DIFFICULTY: {
                double requested_diff = v1_msg.new_difficulty;
                diff_to_target(requested_diff, conn->pool_target);
                ESP_LOGI(TAG, "Set pool difficulty: %.2f", requested_diff);
                POOL_set_difficulty(GLOBAL_STATE, pool_idx, requested_diff);
                break;
            }

            case MINING_SET_VERSION_MASK:
                ESP_LOGI(TAG, "Set version mask: %08lx", v1_msg.version_mask);
                conn->version_mask = v1_msg.version_mask;
                break;

            case STRATUM_RESULT_CONFIGURE:
                if (v1_msg.response_success) {
                    ESP_LOGI(TAG, "Configure result accepted, version mask: %08lx", v1_msg.version_mask);
                    conn->version_mask = v1_msg.version_mask;
                } else {
                    ESP_LOGW(TAG, "Configure result rejected: %s", v1_msg.error_str);
                }
                break;

            case MINING_SET_EXTRANONCE:
            case STRATUM_RESULT_SUBSCRIBE:
                if (v1_msg.extranonce_2_len < 0 || v1_msg.extranonce_2_len > MAX_EXTRANONCE_2_LEN) {
                    ESP_LOGW(TAG, "Invalid extranonce_2_len %d, clamping to 0..%d",
                             v1_msg.extranonce_2_len, MAX_EXTRANONCE_2_LEN);
                    v1_msg.extranonce_2_len = (v1_msg.extranonce_2_len < 0) ? 0 : MAX_EXTRANONCE_2_LEN;
                }
                conn->extranonce2_len = (uint8_t)v1_msg.extranonce_2_len;
                if (v1_msg.extranonce_str && v1_msg.extranonce_str[0] != '\0') {
                    size_t slen = strlen(v1_msg.extranonce_str) / 2;
                    if (slen > sizeof(conn->extranonce1)) slen = sizeof(conn->extranonce1);
                    hex2bin(v1_msg.extranonce_str, conn->extranonce1, slen);
                    conn->extranonce1_len = (uint8_t)slen;
                } else {
                    conn->extranonce1_len = 0;
                }
                ESP_LOGI(TAG, "Set extranonce: %s, extranonce_2_len: %d",
                         v1_msg.extranonce_str ? v1_msg.extranonce_str : "", conn->extranonce2_len);
                break;

            case MINING_PING:
                pthread_mutex_lock(&s_v1_conn_mutex);
                STRATUM_V1_pong(transport, v1_msg.message_id);
                pthread_mutex_unlock(&s_v1_conn_mutex);
                break;

            case CLIENT_RECONNECT:
                ESP_LOGW(TAG, "Pool requested client reconnect, pausing 1s before reconnecting...");
                stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Pool requested reconnect");
                vTaskDelay(pdMS_TO_TICKS(1000));
                reconnect_requested = true;
                break;

            case CLIENT_SHOW_MESSAGE:
                if (v1_msg.show_message) {
                    POOL_set_banner(GLOBAL_STATE, pool_idx, v1_msg.show_message);
                }
                break;

            case CLIENT_GET_VERSION:
                pthread_mutex_lock(&s_v1_conn_mutex);
                STRATUM_V1_send_version(transport, v1_msg.message_id);
                pthread_mutex_unlock(&s_v1_conn_mutex);
                break;

            case STRATUM_RESULT: {
                bool is_setup_msg = (v1_msg.message_id > 0 &&
                                     (v1_msg.message_id == configure_message_id ||
                                      v1_msg.message_id == subscribe_message_id ||
                                      v1_msg.message_id == authorize_message_id ||
                                      v1_msg.message_id == suggest_diff_message_id ||
                                      v1_msg.message_id == extranonce_sub_message_id));

                if (is_setup_msg) {
                    if (v1_msg.response_success) {
                        ESP_LOGI(TAG, "setup message accepted");
                        if (v1_msg.message_id == authorize_message_id) {
                            if (difficulty > 0) {
                                suggest_diff_message_id = stratum_get_next_uid(conn);
                                pthread_mutex_lock(&s_v1_conn_mutex);
                                STRATUM_V1_suggest_difficulty(transport, suggest_diff_message_id, difficulty);
                                pthread_mutex_unlock(&s_v1_conn_mutex);
                            }
                            if (extranonce_subscribe) {
                                extranonce_sub_message_id = stratum_get_next_uid(conn);
                                pthread_mutex_lock(&s_v1_conn_mutex);
                                STRATUM_V1_extranonce_subscribe(transport, extranonce_sub_message_id);
                                pthread_mutex_unlock(&s_v1_conn_mutex);
                            }
                        }
                    } else {
                        ESP_LOGE(TAG, "setup message rejected: %s", v1_msg.error_str);
                        if (v1_msg.message_id == authorize_message_id) {
                            stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Auth rejected");
                            reconnect_requested = true;
                        } else if (v1_msg.message_id == subscribe_message_id) {
                            stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Subscribe rejected");
                            reconnect_requested = true;
                        } else {
                            stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Setup rejected");
                        }
                    }
                } else if (v1_msg.message_id > 0) {
                    float response_time_ms = POOL_timing_calculate_ms(GLOBAL_STATE, pool_idx, (uint32_t)v1_msg.message_id, (uint64_t)receive_time_us);
                    if (v1_msg.response_success) {
                        if (response_time_ms >= 0) {
                            ESP_LOGI(TAG, "message result accepted");
                            ESP_LOGI(TAG, "Stratum response time: %.1f ms", response_time_ms);
                            POOL_record_response_time(GLOBAL_STATE, pool_idx, response_time_ms, 1);
                        } else {
                            ESP_LOGI(TAG, "message result accepted");
                        }
                        POOL_notify_accepted_share(GLOBAL_STATE, pool_idx);
                    } else {
                        ESP_LOGW(TAG, "message result rejected: %s", v1_msg.error_str);
                        if (response_time_ms >= 0) {
                            POOL_record_response_time(GLOBAL_STATE, pool_idx, response_time_ms, 1);
                        }
                        POOL_notify_rejected_share(GLOBAL_STATE, pool_idx, v1_msg.error_str);
                    }
                } else {
                    ESP_LOGW(TAG, "Received result with invalid message_id: %d", v1_msg.message_id);
                }
                break;
            }
        }

        STRATUM_V1_reset_message(&v1_msg);
        if (reconnect_requested) {
            run_result = ESP_FAIL;
            break;
        }
    }

    STRATUM_V1_reset_message(&v1_msg);
    stratum_v1_close_connection(GLOBAL_STATE, pool_idx);
    return run_result;
}

const stratum_driver_t g_stratum_v1_driver = {
    .protocol = STRATUM_PROTOCOL_V1,
    .name = "Stratum V1",
    .run = stratum_v1_run,
    .close_connection = stratum_v1_close_connection,
    .abort_connection = stratum_v1_abort_connection,
    .submit_share = stratum_v1_submit_share,
};
