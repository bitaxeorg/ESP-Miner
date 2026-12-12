#include "esp_log.h"
#include "esp_transport.h"
#include "esp_transport_tcp.h"
#include <lwip/sockets.h>
#include "esp_timer.h"
#include "system.h"
#include "global_state.h"
#include "stratum_v2_client.h"
#include "stratum_driver.h"
#include "stratum_task.h"
#include "stratum_socket.h"
#include "connect.h"
#include "sv2_protocol.h"
#include "sv2_noise.h"
#include "utils.h"
#include "libbase58.h"
#include "device_config.h"
#include "esp_heap_caps.h"
#include "power_management_task.h"

#include <string.h>
#include <stdlib.h>

static const char *TAG = "stratum_v2";

static sv2_conn_t *s_v2_conns[MAX_POOLS] = {0};
static pthread_mutex_t s_v2_conn_mutex = PTHREAD_MUTEX_INITIALIZER;

static bool add_active_job_id(uint32_t *active_job_ids, int *count, uint32_t job_id)
{
    for (int i = 0; i < *count; i++) {
        if (active_job_ids[i] == job_id) {
            return false;
        }
    }
    if (*count < SV2_MAX_ACTIVE_JOB_IDS) {
        active_job_ids[*count] = job_id;
        (*count)++;
    } else {
        for (int i = 1; i < SV2_MAX_ACTIVE_JOB_IDS; i++) {
            active_job_ids[i - 1] = active_job_ids[i];
        }
        active_job_ids[SV2_MAX_ACTIVE_JOB_IDS - 1] = job_id;
    }
    return true;
}

static void clear_active_job_ids(uint32_t *active_job_ids, int *count)
{
    memset(active_job_ids, 0, sizeof(uint32_t) * SV2_MAX_ACTIVE_JOB_IDS);
    *count = 0;
}

static bool is_active_job_id(const uint32_t *active_job_ids, int count, uint32_t job_id)
{
    for (int i = 0; i < count; i++) {
        if (active_job_ids[i] == job_id) {
            return true;
        }
    }
    return false;
}

static bool stratum_v2_load_authority_pubkey(uint8_t out[SV2_AUTHORITY_PUBKEY_SIZE], const char *b58_key)
{
    if (!b58_key || strlen(b58_key) == 0) {
        return false;
    }

    uint8_t decoded[64];
    size_t decoded_len = sizeof(decoded);

    if (!b58tobin(decoded, &decoded_len, b58_key, 0)) {
        ESP_LOGE(TAG, "Failed to decode base58 authority pubkey");
        return false;
    }

    if (decoded_len != SV2_BASE58_AUTHORITY_KEY_LEN) {
        ESP_LOGE(TAG, "Invalid decoded length: %zu (expected %d)", decoded_len, SV2_BASE58_AUTHORITY_KEY_LEN);
        return false;
    }

    uint8_t *data = decoded + (sizeof(decoded) - decoded_len);

    if (data[0] != 0x01 || data[1] != 0x00) {
        ESP_LOGE(TAG, "Invalid key version: 0x%02x%02x (expected 0x0100)", data[1], data[0]);
        return false;
    }

    memcpy(out, data + 2, SV2_AUTHORITY_PUBKEY_SIZE);
    ESP_LOGI(TAG, "Successfully decoded base58 authority pubkey");
    return true;
}

void stratum_v2_abort_connection(uint16_t pool_idx)
{
    if (pool_idx >= MAX_POOLS) return;
    pthread_mutex_lock(&s_v2_conn_mutex);
    sv2_conn_t *conn = s_v2_conns[pool_idx];
    if (conn != NULL && conn->transport != NULL) {
        int sock = esp_transport_get_socket(conn->transport);
        if (sock >= 0) {
            shutdown(sock, SHUT_RDWR);
        }
    }
    pthread_mutex_unlock(&s_v2_conn_mutex);
}

void stratum_v2_close_connection(GlobalState *GLOBAL_STATE, uint16_t pool_idx)
{
    if (pool_idx >= MAX_POOLS) return;
    pthread_mutex_lock(&s_v2_conn_mutex);
    sv2_conn_t *conn = s_v2_conns[pool_idx];
    s_v2_conns[pool_idx] = NULL;
    pthread_mutex_unlock(&s_v2_conn_mutex);

    if (conn && conn->noise_ctx) {
        sv2_noise_destroy(conn->noise_ctx);
        conn->noise_ctx = NULL;
    }
    if (conn != NULL) {
        if (conn->transport != NULL) {
            esp_transport_close(conn->transport);
            esp_transport_destroy(conn->transport);
            conn->transport = NULL;
        }
        clear_active_job_ids(conn->active_job_ids, &conn->active_job_ids_count);
        free(conn);
    }
}

int stratum_v2_submit_share(GlobalState *GLOBAL_STATE, const asic_job_t *active_job,
                            uint32_t nonce, uint32_t rolled_version, uint64_t *sent_time_us)
{
    if (!GLOBAL_STATE || !active_job || active_job->pool_id >= MAX_POOLS) {
        return -1;
    }

    uint8_t extranonce_2[SV2_MAX_EXTRANONCE_SIZE];
    uint8_t en2_len = 0;

    if (active_job->source_type == JOB_TYPE_SV2_EXTENDED) {
        en2_len = (uint8_t)(strlen(active_job->extranonce2) / 2);
        if (en2_len > sizeof(extranonce_2)) en2_len = sizeof(extranonce_2);
        hex2bin(active_job->extranonce2, extranonce_2, en2_len);
    }

    pthread_mutex_lock(&s_v2_conn_mutex);
    sv2_conn_t *conn = s_v2_conns[active_job->pool_id];

    if (!conn || !conn->transport || !conn->noise_ctx) {
        pthread_mutex_unlock(&s_v2_conn_mutex);
        return -1;
    }

    uint32_t sv2_job_id = (uint32_t)strtoul(active_job->job_id, NULL, 10);
    if (!is_active_job_id(conn->active_job_ids, conn->active_job_ids_count, sv2_job_id)) {
        pthread_mutex_unlock(&s_v2_conn_mutex);
        ESP_LOGW(TAG, "Dropping stale share for job %lu (not in active jobs)", (unsigned long)sv2_job_id);
        return -1;
    }

    uint32_t sequence_number = conn->sequence_number++;
    uint8_t buf[SV2_SUBMIT_SHARES_MAX_FRAME_SIZE];
    int len = sv2_build_submit_shares(buf, sizeof(buf),
                                      conn->channel_id,
                                      sequence_number,
                                      sv2_job_id, nonce, active_job->ntime, rolled_version,
                                      en2_len > 0 ? extranonce_2 : NULL, en2_len);
    if (len < 0) {
        pthread_mutex_unlock(&s_v2_conn_mutex);
        return -1;
    }

    uint64_t now_us = esp_timer_get_time();
    POOL_timing_record(GLOBAL_STATE, active_job->pool_id, sequence_number, now_us);

    int ret = sv2_noise_send(conn->noise_ctx, conn->transport, buf, len);
    if (ret >= 0) {
        if (sent_time_us) {
            *sent_time_us = now_us;
        }
        POOL_notify_submitted_share(GLOBAL_STATE, active_job->pool_id);
    } else {
        POOL_timing_record(GLOBAL_STATE, active_job->pool_id, sequence_number, 0);
    }
    pthread_mutex_unlock(&s_v2_conn_mutex);
    return ret;
}

static uint8_t sv2_pick_job_slot(GlobalState *GLOBAL_STATE, uint16_t pool_idx,
                                 const sv2_conn_t *conn, uint32_t job_id)
{
    uint8_t active_slot = GLOBAL_STATE->SYSTEM_MODULE.pool_sessions[pool_idx].active_job_slot_idx;
    uint8_t slot = (uint8_t)(job_id % MINER_JOB_POOL_SIZE);
    for (uint8_t i = 0; i < MINER_JOB_POOL_SIZE; i++) {
        bool in_use = (slot == active_slot) || (conn->has_notified_slot && slot == conn->last_notified_slot);
        if (!in_use) {
            return slot;
        }
        slot = (uint8_t)((slot + 1U) % MINER_JOB_POOL_SIZE);
    }
    return (uint8_t)(job_id % MINER_JOB_POOL_SIZE);
}

static void stratum_v2_handle_new_extended_mining_job(GlobalState *GLOBAL_STATE, uint16_t pool_idx, sv2_conn_t *conn,
                                                       const uint8_t *payload, uint32_t len)
{
    if (len < 8) {
        ESP_LOGE(TAG, "NewExtendedMiningJob payload too short (%lu bytes)", (unsigned long)len);
        return;
    }

    uint32_t job_id = (uint32_t)payload[4] | ((uint32_t)payload[5] << 8) |
                      ((uint32_t)payload[6] << 16) | ((uint32_t)payload[7] << 24);
    uint8_t slot = sv2_pick_job_slot(GLOBAL_STATE, pool_idx, conn, job_id);
    miner_job_t *job = POOL_get_job_slot(GLOBAL_STATE, pool_idx, slot);
    if (!job) {
        ESP_LOGE(TAG, "Failed to allocate job slot for pool %u", pool_idx);
        return;
    }
    uint32_t channel_id = 0;
    bool has_min_ntime = false;
    bool version_rolling_allowed = false;

    if (sv2_parse_new_extended_mining_job(payload, len, &channel_id, job, &has_min_ntime, &version_rolling_allowed) != 0) {
        ESP_LOGE(TAG, "Failed to parse NewExtendedMiningJob");
        conn->pending_jobs_valid &= ~(1U << slot);
        return;
    }

    if (!sv2_channel_or_group_matches(channel_id, conn->channel_id, conn->group_channel_id)) {
        ESP_LOGW(TAG, "Dropping NewExtendedMiningJob for unexpected channel %lu (expected %lu or group %lu)",
                 (unsigned long)channel_id, (unsigned long)conn->channel_id, (unsigned long)conn->group_channel_id);
        conn->pending_jobs_valid &= ~(1U << slot);
        return;
    }

    job->pool_id = (uint8_t)pool_idx;
    memcpy(job->pool_target, conn->target, 32);
    job->version_mask = version_rolling_allowed ? conn->version_mask : 0;
    job->extranonce1_len = conn->extranonce_prefix_len;
    if (job->extranonce1_len > sizeof(job->extranonce1)) job->extranonce1_len = sizeof(job->extranonce1);
    if (job->extranonce1_len > 0) {
        memcpy(job->extranonce1, conn->extranonce_prefix, job->extranonce1_len);
    }
    job->extranonce2_len = conn->extranonce_size;

    conn->pending_jobs_valid |= (1U << slot);

    if (has_min_ntime && conn->has_prev_hash) {
        bool is_first_job = (conn->active_job_ids_count == 0);
        if (!add_active_job_id(conn->active_job_ids, &conn->active_job_ids_count, job_id)) {
            ESP_LOGW(TAG, "Ignoring duplicate V2 job %s", job->job_id);
            return;
        }
        memcpy(job->prev_hash, conn->prev_hash, 32);
        job->nbits = conn->prev_hash_nbits;
        job->clean_jobs = is_first_job;

        POOL_notify_work_received(GLOBAL_STATE, pool_idx);
        bool is_active_pool = stratum_check_primary_handover(GLOBAL_STATE, pool_idx);
        if (GLOBAL_STATE->SYSTEM_MODULE.pool_sessions[pool_idx].pool_difficulty == 0.0) {
            POOL_set_difficulty(GLOBAL_STATE, pool_idx, target_to_diff(conn->target));
        }
        if (is_active_pool) {
            conn->last_notified_slot = slot;
            conn->has_notified_slot = true;
            SYSTEM_notify_new_ntime(GLOBAL_STATE, job->ntime);
            if (GLOBAL_STATE->create_jobs_task_handle) {
                xTaskNotify(GLOBAL_STATE->create_jobs_task_handle,
                            POOL_encode_job_notification(pool_idx, slot),
                            eSetValueWithOverwrite);
            }
        }
    }
}

static void stratum_v2_handle_new_mining_job(GlobalState *GLOBAL_STATE, uint16_t pool_idx, sv2_conn_t *conn,
                                             const uint8_t *payload, uint32_t len)
{
    uint32_t channel_id, job_id, version, min_ntime;
    uint8_t merkle_root[32];
    bool has_min_ntime = false;

    if (sv2_parse_new_mining_job(payload, len, &channel_id, &job_id,
                                 &has_min_ntime, &min_ntime,
                                 &version, merkle_root) != 0) {
        ESP_LOGE(TAG, "Failed to parse NewMiningJob");
        return;
    }

    if (!sv2_channel_or_group_matches(channel_id, conn->channel_id, conn->group_channel_id)) {
        ESP_LOGW(TAG, "Dropping NewMiningJob for unexpected channel %lu (expected %lu or group %lu)",
                 (unsigned long)channel_id, (unsigned long)conn->channel_id, (unsigned long)conn->group_channel_id);
        return;
    }

    uint8_t slot = sv2_pick_job_slot(GLOBAL_STATE, pool_idx, conn, job_id);
    miner_job_t *job = POOL_get_job_slot(GLOBAL_STATE, pool_idx, slot);
    if (!job) {
        ESP_LOGE(TAG, "Failed to allocate job slot for pool %u", pool_idx);
        return;
    }
    uint8_t *p_buf = job->coinbase_prefix;
    uint8_t *s_buf = job->coinbase_suffix;
    memset(job, 0, sizeof(miner_job_t));
    job->coinbase_prefix = p_buf;
    job->coinbase_suffix = s_buf;

    job->type = JOB_TYPE_SV2_STANDARD;
    snprintf(job->job_id, sizeof(job->job_id), "%lu", (unsigned long)job_id);
    job->version = version;
    memcpy(job->merkle_root, merkle_root, 32);
    job->pool_id = (uint8_t)pool_idx;
    memcpy(job->pool_target, conn->target, 32);
    job->version_mask = conn->version_mask;
    conn->pending_jobs_valid |= (1U << slot);

    if (has_min_ntime && conn->has_prev_hash) {
        bool is_first_job = (conn->active_job_ids_count == 0);
        if (!add_active_job_id(conn->active_job_ids, &conn->active_job_ids_count, job_id)) {
            ESP_LOGW(TAG, "Ignoring duplicate V2 job %s", job->job_id);
            return;
        }
        memcpy(job->prev_hash, conn->prev_hash, 32);
        job->ntime = min_ntime;
        job->nbits = conn->prev_hash_nbits;
        job->clean_jobs = is_first_job;

        POOL_notify_work_received(GLOBAL_STATE, pool_idx);
        bool is_active_pool = stratum_check_primary_handover(GLOBAL_STATE, pool_idx);
        if (GLOBAL_STATE->SYSTEM_MODULE.pool_sessions[pool_idx].pool_difficulty == 0.0) {
            POOL_set_difficulty(GLOBAL_STATE, pool_idx, target_to_diff(conn->target));
        }
        if (is_active_pool) {
            conn->last_notified_slot = slot;
            conn->has_notified_slot = true;
            SYSTEM_notify_new_ntime(GLOBAL_STATE, job->ntime);
            if (GLOBAL_STATE->create_jobs_task_handle) {
                xTaskNotify(GLOBAL_STATE->create_jobs_task_handle,
                            POOL_encode_job_notification(pool_idx, slot),
                            eSetValueWithOverwrite);
            }
        }
    }
}

static void stratum_v2_handle_set_new_prev_hash(GlobalState *GLOBAL_STATE, uint16_t pool_idx, sv2_conn_t *conn,
                                                const uint8_t *payload, uint32_t len)
{
    uint32_t channel_id, job_id, min_ntime, nbits;
    uint8_t prev_hash[32];

    if (sv2_parse_set_new_prev_hash(payload, len, &channel_id, &job_id,
                                    prev_hash, &min_ntime, &nbits) != 0) {
        ESP_LOGE(TAG, "Failed to parse SetNewPrevHash");
        return;
    }

    if (nbits == 0) {
        ESP_LOGW(TAG, "Rejecting SetNewPrevHash with zero nbits");
        return;
    }

    if (!sv2_channel_or_group_matches(channel_id, conn->channel_id, conn->group_channel_id)) {
        ESP_LOGW(TAG, "Dropping SetNewPrevHash for unexpected channel %lu (expected %lu or group %lu)",
                 (unsigned long)channel_id, (unsigned long)conn->channel_id, (unsigned long)conn->group_channel_id);
        return;
    }

    memcpy(conn->prev_hash, prev_hash, 32);
    conn->prev_hash_ntime = min_ntime;
    conn->prev_hash_nbits = nbits;
    conn->has_prev_hash = true;

    // SetNewPrevHash invalidates every queued future job except the one it
    // references (SV2 spec 5.3.17), whether or not that job is still in a slot.
    uint8_t slot = 0;
    miner_job_t *job = NULL;
    bool job_valid = false;
    for (uint8_t s = 0; s < MINER_JOB_POOL_SIZE; s++) {
        if (!(conn->pending_jobs_valid & (1U << s))) {
            continue;
        }
        miner_job_t *candidate = POOL_get_job_slot(GLOBAL_STATE, pool_idx, s);
        if (candidate && (uint32_t)strtoul(candidate->job_id, NULL, 10) == job_id) {
            slot = s;
            job = candidate;
            job_valid = true;
            break;
        }
    }
    conn->pending_jobs_valid = 0;

    if (job_valid) {
        conn->pending_jobs_valid = (uint16_t)(1U << slot);
        clear_active_job_ids(conn->active_job_ids, &conn->active_job_ids_count);
        add_active_job_id(conn->active_job_ids, &conn->active_job_ids_count, job_id);

        memcpy(job->prev_hash, prev_hash, 32);
        job->ntime = min_ntime;
        job->nbits = nbits;
        job->clean_jobs = true;
        job->pool_id = (uint8_t)pool_idx;
        memcpy(job->pool_target, conn->target, 32);
        // An extended job keeps the extranonce prefix captured when it arrived:
        // SetExtranoncePrefix applies only to jobs sent after it (spec 5.3.10).
        if (job->type == JOB_TYPE_SV2_STANDARD) {
            job->version_mask = conn->version_mask;
        }

        POOL_notify_work_received(GLOBAL_STATE, pool_idx);
        bool is_active_pool = stratum_check_primary_handover(GLOBAL_STATE, pool_idx);
        if (GLOBAL_STATE->SYSTEM_MODULE.pool_sessions[pool_idx].pool_difficulty == 0.0) {
            POOL_set_difficulty(GLOBAL_STATE, pool_idx, target_to_diff(conn->target));
        }
        if (is_active_pool) {
            conn->last_notified_slot = slot;
            conn->has_notified_slot = true;
            SYSTEM_notify_new_ntime(GLOBAL_STATE, job->ntime);
            if (GLOBAL_STATE->create_jobs_task_handle) {
                xTaskNotify(GLOBAL_STATE->create_jobs_task_handle,
                            POOL_encode_job_notification(pool_idx, slot),
                            eSetValueWithOverwrite);
            }
        }
    } else {
        ESP_LOGW(TAG, "SetNewPrevHash for unknown job_id %lu", (unsigned long)job_id);
    }
}

static void stratum_v2_handle_set_target(GlobalState *GLOBAL_STATE, uint16_t pool_idx, sv2_conn_t *conn,
                                         const uint8_t *payload, uint32_t len)
{
    uint32_t channel_id;
    uint8_t max_target[32];

    if (sv2_parse_set_target(payload, len, &channel_id, max_target) != 0) {
        ESP_LOGE(TAG, "Failed to parse SetTarget");
        return;
    }

    if (!sv2_channel_or_group_matches(channel_id, conn->channel_id, conn->group_channel_id)) {
        ESP_LOGW(TAG, "Dropping SetTarget for unexpected channel %lu (expected %lu or group %lu)",
                 (unsigned long)channel_id, (unsigned long)conn->channel_id, (unsigned long)conn->group_channel_id);
        return;
    }

    double pdiff = target_to_diff(max_target);
    if (pdiff < MIN_POOL_DIFFICULTY || pdiff > MAX_POOL_DIFFICULTY) {
        ESP_LOGW(TAG, "Ignoring out-of-range SV2 target pdiff: %g", pdiff);
        return;
    }

    memcpy(conn->target, max_target, 32);
    POOL_set_difficulty(GLOBAL_STATE, pool_idx, pdiff);

    ESP_LOGI(TAG, "Set pool difficulty: %g", pdiff);
}

static void stratum_v2_handle_set_extranonce_prefix(sv2_conn_t *conn,
                                                    const uint8_t *payload, uint32_t len)
{
    uint32_t channel_id;
    uint8_t prefix[SV2_MAX_EXTRANONCE_SIZE];
    uint8_t prefix_len;

    if (sv2_parse_set_extranonce_prefix(payload, len, &channel_id, prefix, &prefix_len) != 0) {
        ESP_LOGE(TAG, "Failed to parse SetExtranoncePrefix");
        return;
    }

    // Spec 5.3.10: applies to explicitly opened channels only; a client must
    // ignore it when addressed to a group channel.
    if (channel_id != conn->channel_id) {
        ESP_LOGW(TAG, "Ignoring SetExtranoncePrefix for channel %lu (own channel %lu)",
                 (unsigned long)channel_id, (unsigned long)conn->channel_id);
        return;
    }

    // extranonce_size is fixed at channel opening, so the new prefix must
    // still leave room for it within the B0_32 extranonce.
    if ((uint32_t)prefix_len + conn->extranonce_size > SV2_MAX_EXTRANONCE_SIZE) {
        ESP_LOGE(TAG, "Ignoring SetExtranoncePrefix: prefix %u + extranonce_size %u exceeds %u bytes",
                 prefix_len, conn->extranonce_size, SV2_MAX_EXTRANONCE_SIZE);
        return;
    }

    char prefix_hex[SV2_MAX_EXTRANONCE_SIZE * 2 + 1] = {0};
    bin2hex(prefix, prefix_len, prefix_hex, sizeof(prefix_hex));
    ESP_LOGI(TAG, "Set extranonce prefix: %s (applies to following jobs)", prefix_hex);

    conn->extranonce_prefix_len = prefix_len;
    if (prefix_len > 0) {
        memcpy(conn->extranonce_prefix, prefix, prefix_len);
    }
}

esp_err_t stratum_v2_run(GlobalState *GLOBAL_STATE, uint16_t pool_idx, const stratum_connection_info_t *addr)
{
    if (!GLOBAL_STATE || pool_idx >= MAX_POOLS) {
        return ESP_ERR_INVALID_ARG;
    }

    PoolConfig *pool = &GLOBAL_STATE->SYSTEM_MODULE.pools[pool_idx];
    char stratum_url[256] = {0};
    char user[256] = {0};
    char auth_pubkey[128] = {0};

    if (pool->url) strlcpy(stratum_url, pool->url, sizeof(stratum_url));
    if (pool->user) strlcpy(user, pool->user, sizeof(user));
    if (pool->sv2_authority_pubkey) strlcpy(auth_pubkey, pool->sv2_authority_pubkey, sizeof(auth_pubkey));

    uint16_t port = pool->port;
    sv2_channel_type_t channel_type = pool->sv2_channel_type;
    bool require_auth = pool->sv2_require_auth;

    if (stratum_url[0] == '\0' || port == 0) {
        ESP_LOGE(TAG, "Invalid pool configuration for pool %u", pool_idx);
        return ESP_ERR_INVALID_ARG;
    }

    if (s_v2_conns[pool_idx] != NULL) {
        stratum_v2_close_connection(GLOBAL_STATE, pool_idx);
    }

    sv2_conn_t *conn = calloc(1, sizeof(sv2_conn_t));
    if (!conn) {
        ESP_LOGE(TAG, "Failed to allocate sv2_conn");
        return ESP_ERR_NO_MEM;
    }
    conn->version_mask = BIP323_VERSION_ROLLING_MASK;

    pthread_mutex_lock(&s_v2_conn_mutex);
    s_v2_conns[pool_idx] = conn;
    pthread_mutex_unlock(&s_v2_conn_mutex);

    uint8_t *frame_buf = heap_caps_malloc(SV2_MAX_SEND_FRAME_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t *recv_buf = heap_caps_malloc(SV2_MAX_RECV_FRAME_SIZE + SV2_NOISE_MAC_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);

    if (!frame_buf || !recv_buf) {
        ESP_LOGE(TAG, "Failed to allocate frame buffers");
        free(frame_buf);
        free(recv_buf);
        stratum_v2_close_connection(GLOBAL_STATE, pool_idx);
        return ESP_ERR_NO_MEM;
    }

    esp_err_t run_result = ESP_FAIL;

    bool bare_ipv6 = strchr(stratum_url, ':') && stratum_url[0] != '[';
    ESP_LOGI(TAG, "Connecting to stratum2+tcp://%s%s%s:%d", bare_ipv6 ? "[" : "", stratum_url, bare_ipv6 ? "]" : "", port);

    esp_transport_handle_t transport = esp_transport_tcp_init();
    if (!transport) {
        ESP_LOGE(TAG, "Failed to init TCP transport");
        stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Internal error");
        goto cleanup;
    }

    stratum_connection_info_t conn_info;
    if (addr) {
        conn_info = *addr;
    } else if (stratum_socket_resolve(stratum_url, port, AF_UNSPEC, &conn_info) != ESP_OK) {
        ESP_LOGE(TAG, "Address resolution failed for %s", stratum_url);
        stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Pool unreachable");
        esp_transport_close(transport);
        esp_transport_destroy(transport);
        goto cleanup;
    }

    int64_t connect_start_us = esp_timer_get_time();

    esp_err_t ret = stratum_socket_connect_async(transport, conn_info.host_ip, port,
                                                 TRANSPORT_TIMEOUT_MS, stratum_reconnect_requested);
    if (ret == ESP_ERR_INVALID_STATE) {
        ESP_LOGI(TAG, "Shutdown/reconnect requested during connection attempt");
        esp_transport_close(transport);
        esp_transport_destroy(transport);
        run_result = ESP_ERR_INVALID_STATE;
        goto cleanup;
    } else if (ret != ESP_OK) {
        ESP_LOGE(TAG, "TCP connect failed to %s:%d (%s) (err %d)", stratum_url, port, conn_info.host_ip, ret);
        stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Pool unreachable");
        esp_transport_close(transport);
        esp_transport_destroy(transport);
        goto cleanup;
    }

    ESP_LOGI(TAG, "TCP connected to %s:%d (%s)", stratum_url, port, conn_info.host_ip);

    pthread_mutex_lock(&s_v2_conn_mutex);
    conn->transport = transport;
    pthread_mutex_unlock(&s_v2_conn_mutex);

    stratum_socket_set_options(transport);

    sv2_noise_ctx_t *noise_ctx = sv2_noise_create();
    if (!noise_ctx) {
        ESP_LOGE(TAG, "Failed to create noise context");
        stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Internal error");
        goto cleanup;
    }
    conn->noise_ctx = noise_ctx;

    uint8_t auth_key[SV2_AUTHORITY_PUBKEY_SIZE];
    bool has_auth = stratum_v2_load_authority_pubkey(auth_key, auth_pubkey[0] ? auth_pubkey : NULL);

    if (require_auth && !has_auth) {
        ESP_LOGE(TAG, "SV2 authentication required but no authority pubkey configured, refusing to connect");
        stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Auth required - no key");
        goto cleanup;
    }

    if (has_auth) {
        ESP_LOGI(TAG, "Authority pubkey configured, will verify server certificate");
    } else {
        ESP_LOGW(TAG, "No authority pubkey configured, server identity will not be verified");
    }

    int hs_ret = sv2_noise_handshake(noise_ctx, transport, has_auth ? auth_key : NULL);
    if (hs_ret != 0) {
        ESP_LOGE(TAG, "Noise handshake failed, reconnecting...");
        // A date failure means the key matched, so don't point the user at it.
        stratum_set_pool_error(GLOBAL_STATE, pool_idx,
                               hs_ret == SV2_NOISE_ERR_CERT_DATES ? "Certificate invalid" : "Auth failed - check key");
        goto cleanup;
    }

    const char *ip_protocol = (conn_info.addr_family == AF_INET6) ? "IPv6" : "IPv4";
    POOL_set_connection_info(GLOBAL_STATE, pool_idx, ip_protocol);

    ESP_LOGI(TAG, "Encrypted channel established (ChaCha20-Poly1305)");

    uint8_t hdr_buf[6];
    sv2_frame_header_t hdr;
    int payload_len;

    conn->channel_type = channel_type;
    uint32_t setup_flags = sv2_setup_flags_for_channel(channel_type);

    // 1. Send SetupConnection
    {
        const char *device_model = GLOBAL_STATE->DEVICE_CONFIG.family.asic.name;
        ESP_LOGI(TAG, "Sending SetupConnection (vendor=bitaxe, hw=%s, channel=%s)",
                 device_model ? device_model : "",
                 sv2_channel_type_to_string(channel_type));
        int frame_len = sv2_build_setup_connection(frame_buf, SV2_MAX_SEND_FRAME_SIZE,
                                                   stratum_url, port,
                                                   "bitaxe", device_model ? device_model : "",
                                                   "", "", setup_flags);
        if (frame_len < 0 || sv2_noise_send(noise_ctx, transport, frame_buf, frame_len) != 0) {
            ESP_LOGE(TAG, "Failed to send SetupConnection");
            stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Connection lost");
            goto cleanup;
        }
    }

    // 2. Receive SetupConnectionSuccess
    {
        if (sv2_noise_recv(noise_ctx, transport, hdr_buf, recv_buf,
                           SV2_MAX_RECV_FRAME_SIZE, &payload_len) != 0) {
            ESP_LOGE(TAG, "Failed to receive SetupConnectionSuccess");
            stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Pool not responding");
            goto cleanup;
        }
        sv2_parse_frame_header(hdr_buf, &hdr);

        if (hdr.msg_type != SV2_MSG_SETUP_CONNECTION_SUCCESS) {
            ESP_LOGE(TAG, "SetupConnection rejected by pool (msg_type=0x%02x)", hdr.msg_type);
            stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Pool rejected config");
            goto cleanup;
        }

        uint16_t used_version;
        uint32_t flags;
        if (sv2_parse_setup_connection_success(recv_buf, payload_len, &used_version, &flags) != 0) {
            ESP_LOGE(TAG, "Failed to parse SetupConnectionSuccess");
            stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Protocol parse error");
            goto cleanup;
        }

        if (!sv2_setup_success_allows_version_rolling(flags)) {
            ESP_LOGE(TAG, "Pool requires fixed version, but miner hardware requires version rolling");
            stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Fixed version unsupported");
            goto cleanup;
        }

        ESP_LOGI(TAG, "Pool accepted connection: SV2 version=%d, flags=0x%08lx", used_version, flags);
    }

    // 3. Send OpenMiningChannel
    {
        float hash_rate = POWER_MANAGEMENT_get_nominal_hashrate(GLOBAL_STATE) * 1e9;
        int frame_len;

        if (channel_type == SV2_CHANNEL_EXTENDED) {
            ESP_LOGI(TAG, "Opening extended mining channel (user=%s)", user[0] ? user : "(empty)");
            frame_len = sv2_build_open_extended_mining_channel(frame_buf, SV2_MAX_SEND_FRAME_SIZE,
                                                               1, user, hash_rate, SV2_MIN_EXTRANONCE_SIZE);
        } else {
            ESP_LOGI(TAG, "Opening standard mining channel (user=%s)", user[0] ? user : "(empty)");
            frame_len = sv2_build_open_standard_mining_channel(frame_buf, SV2_MAX_SEND_FRAME_SIZE,
                                                                1, user, hash_rate);
        }

        if (frame_len < 0 || sv2_noise_send(noise_ctx, transport, frame_buf, frame_len) != 0) {
            ESP_LOGE(TAG, "Failed to send OpenMiningChannel");
            stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Connection lost");
            goto cleanup;
        }
    }

    // 4. Receive OpenMiningChannelSuccess
    {
        if (sv2_noise_recv(noise_ctx, transport, hdr_buf, recv_buf,
                           SV2_MAX_RECV_FRAME_SIZE, &payload_len) != 0) {
            ESP_LOGE(TAG, "Failed to receive OpenChannelSuccess");
            stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Pool not responding");
            goto cleanup;
        }
        sv2_parse_frame_header(hdr_buf, &hdr);

        uint8_t expected_msg = (channel_type == SV2_CHANNEL_EXTENDED)
                               ? SV2_MSG_OPEN_EXTENDED_MINING_CHANNEL_SUCCESS
                               : SV2_MSG_OPEN_STANDARD_MINING_CHANNEL_SUCCESS;

        if (hdr.msg_type != expected_msg) {
            ESP_LOGE(TAG, "OpenChannel rejected by pool (msg_type=0x%02x, expected=0x%02x)",
                     hdr.msg_type, expected_msg);
            stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Pool rejected miner");
            goto cleanup;
        }

        uint32_t request_id, channel_id, group_channel_id;
        uint8_t target[32];

        if (channel_type == SV2_CHANNEL_EXTENDED) {
            uint16_t extranonce_size;
            uint8_t extranonce_prefix[32];
            uint8_t extranonce_prefix_len;

            if (sv2_parse_open_extended_channel_success(recv_buf, payload_len,
                                                        &request_id, &channel_id, target,
                                                        &extranonce_size,
                                                        extranonce_prefix, &extranonce_prefix_len,
                                                        &group_channel_id) != 0) {
                ESP_LOGE(TAG, "Failed to parse OpenExtendedChannelSuccess");
                stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Protocol parse error");
                goto cleanup;
            }

            conn->extranonce_size = (uint8_t)extranonce_size;
            conn->extranonce_prefix_len = extranonce_prefix_len;
            memcpy(conn->extranonce_prefix, extranonce_prefix, extranonce_prefix_len);

            ESP_LOGI(TAG, "Extended channel: extranonce_size=%d, prefix_len=%d",
                     extranonce_size, extranonce_prefix_len);
        } else {
            uint8_t extranonce_prefix[32];
            uint8_t extranonce_prefix_len;

            if (sv2_parse_open_channel_success(recv_buf, payload_len,
                                                &request_id, &channel_id, target,
                                                extranonce_prefix, &extranonce_prefix_len,
                                                &group_channel_id) != 0) {
                ESP_LOGE(TAG, "Failed to parse OpenChannelSuccess");
                stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Protocol parse error");
                goto cleanup;
            }
        }

        conn->channel_id = channel_id;
        conn->group_channel_id = group_channel_id;
        conn->has_group_channel = (group_channel_id != 0);
        conn->channel_opened = true;
        memcpy(conn->target, target, 32);

        double pdiff = target_to_diff(target);
        POOL_set_difficulty(GLOBAL_STATE, pool_idx, pdiff);

        ESP_LOGI(TAG, "Mining channel opened: channel_id=%lu, group=%lu, type=%s",
                 channel_id, group_channel_id,
                 sv2_channel_type_to_string(channel_type));
        ESP_LOGI(TAG, "Set pool difficulty: %g", pdiff);
    }

    {
        float elapsed_ms = (float)(esp_timer_get_time() - connect_start_us) / 1000.0f;
        ESP_LOGI(TAG, "SV2+Noise connection ready (%.0f ms). Waiting for jobs from %s:%d",
                 elapsed_ms, stratum_url, port);
    }

    run_result = ESP_OK;

    while (1) {
        if (stratum_reconnect_requested()) {
            ESP_LOGI(TAG, "Reconnect requested");
            run_result = ESP_OK;
            break;
        }

        if (GLOBAL_STATE->SYSTEM_MODULE.mining_paused || GLOBAL_STATE->SYSTEM_MODULE.hardware_fault) {
            ESP_LOGI(TAG, "Mining paused, disconnecting from SV2 pool");
            run_result = ESP_OK;
            break;
        }

        if (sv2_noise_recv(noise_ctx, transport, hdr_buf, recv_buf,
                           SV2_MAX_RECV_FRAME_SIZE, &payload_len) != 0) {
            if (stratum_reconnect_requested()) {
                ESP_LOGI(TAG, "Reconnect requested during recv");
                run_result = ESP_OK;
            } else {
                ESP_LOGE(TAG, "Failed to receive frame, reconnecting...");
                stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Connection lost");
                run_result = ESP_FAIL;
            }
            break;
        }

        sv2_parse_frame_header(hdr_buf, &hdr);

        switch (hdr.msg_type) {
            // Job messages must match the channel we negotiated. Consumers pick
            // the job struct type from the channel type, so accepting the wrong
            // message here would have them read and free the wrong type.
            case SV2_MSG_NEW_MINING_JOB:
                if (conn->channel_type != SV2_CHANNEL_STANDARD) {
                    ESP_LOGW(TAG, "Ignoring NewMiningJob received on an extended channel");
                    break;
                }
                stratum_v2_handle_new_mining_job(GLOBAL_STATE, pool_idx, conn, recv_buf, hdr.msg_length);
                break;

            case SV2_MSG_NEW_EXTENDED_MINING_JOB:
                if (conn->channel_type != SV2_CHANNEL_EXTENDED) {
                    ESP_LOGW(TAG, "Ignoring NewExtendedMiningJob received on a standard channel");
                    break;
                }
                stratum_v2_handle_new_extended_mining_job(GLOBAL_STATE, pool_idx, conn, recv_buf, hdr.msg_length);
                break;

            case SV2_MSG_SET_EXTRANONCE_PREFIX:
                stratum_v2_handle_set_extranonce_prefix(conn, recv_buf, hdr.msg_length);
                break;

            case SV2_MSG_SET_NEW_PREV_HASH:
                stratum_v2_handle_set_new_prev_hash(GLOBAL_STATE, pool_idx, conn, recv_buf, hdr.msg_length);
                break;

            case SV2_MSG_SET_TARGET:
                stratum_v2_handle_set_target(GLOBAL_STATE, pool_idx, conn, recv_buf, hdr.msg_length);
                break;

            case SV2_MSG_SUBMIT_SHARES_SUCCESS: {
                uint32_t channel_id, last_sequence_number, accepted_count;
                if (sv2_parse_submit_shares_success(recv_buf, hdr.msg_length, &channel_id, &last_sequence_number, &accepted_count) == 0) {
                    if (channel_id != conn->channel_id) {
                        ESP_LOGW(TAG, "Dropping SubmitSharesSuccess for unexpected channel %lu (expected %lu)",
                                 (unsigned long)channel_id, (unsigned long)conn->channel_id);
                        break;
                    }
                    uint32_t reported_count = accepted_count;
                    accepted_count = sv2_account_accepted_shares(
                        conn->sequence_number, &conn->resolved_shares, accepted_count);
                    if (reported_count > accepted_count) {
                        ESP_LOGW(TAG, "Clamping accepted_count (%lu) to pending shares (%lu)",
                                 (unsigned long)reported_count, (unsigned long)accepted_count);
                    }
                    float response_time_ms = POOL_timing_calculate_ms(GLOBAL_STATE, pool_idx, last_sequence_number, esp_timer_get_time());
                    if (response_time_ms >= 0) {
                        ESP_LOGI(TAG, "Shares accepted: %lu (%.1f ms)", accepted_count, response_time_ms);
                        POOL_record_response_time(GLOBAL_STATE, pool_idx, response_time_ms, (uint16_t)accepted_count);
                    } else {
                        ESP_LOGI(TAG, "Shares accepted: %lu", accepted_count);
                    }
                    for (uint32_t i = 0; i < accepted_count; i++) {
                        POOL_notify_accepted_share(GLOBAL_STATE, pool_idx);
                    }
                }
                break;
            }

            case SV2_MSG_SUBMIT_SHARES_ERROR: {
                uint32_t channel_id, seq_num;
                char error_code[64];
                if (sv2_parse_submit_shares_error(recv_buf, hdr.msg_length,
                                                  &channel_id, &seq_num,
                                                  error_code, sizeof(error_code)) == 0) {
                    if (channel_id != conn->channel_id) {
                        ESP_LOGW(TAG, "Dropping SubmitSharesError for unexpected channel %lu (expected %lu)",
                                 (unsigned long)channel_id, (unsigned long)conn->channel_id);
                        break;
                    }
                    // A reply must refer to a sequence sent on this connection.
                    if (!sv2_account_rejected_share(
                            conn->sequence_number, &conn->resolved_shares, seq_num)) {
                        ESP_LOGW(TAG, "Dropping SubmitSharesError for unsent sequence %lu (sent %lu)",
                                 (unsigned long)seq_num, (unsigned long)conn->sequence_number);
                        break;
                    }
                    float response_time_ms = POOL_timing_calculate_ms(GLOBAL_STATE, pool_idx, seq_num, esp_timer_get_time());
                    if (response_time_ms >= 0) {
                        POOL_record_response_time(GLOBAL_STATE, pool_idx, response_time_ms, 1);
                    }
                    ESP_LOGW(TAG, "Share rejected: %s", error_code);
                    POOL_notify_rejected_share(GLOBAL_STATE, pool_idx, error_code);
                }
                break;
            }

            default:
                ESP_LOGW(TAG, "Unknown SV2 message type: 0x%02x (len=%lu)", hdr.msg_type, hdr.msg_length);
                break;
        }
    }

cleanup:
    stratum_v2_close_connection(GLOBAL_STATE, pool_idx);
    free(frame_buf);
    free(recv_buf);
    return run_result;
}

const stratum_driver_t g_stratum_v2_driver = {
    .protocol = STRATUM_PROTOCOL_V2,
    .name = "Stratum V2",
    .run = stratum_v2_run,
    .close_connection = stratum_v2_close_connection,
    .abort_connection = stratum_v2_abort_connection,
    .submit_share = stratum_v2_submit_share,
};
