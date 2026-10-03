#include "stratum_local_client.h"
#include "stratum_local_protocol.h"
#include "capnp_wire.h"
#include "script_builder.h"
#include "global_state.h"
#include "miner_job.h"
#include "mining.h"
#include "system.h"
#include "utils.h"
#include "stratum_task.h"
#include "stratum_socket.h"
#include "connect.h"
#include "esp_log.h"
#include "esp_transport.h"
#include "esp_transport_tcp.h"
#include "esp_transport_ssl.h"
#include "esp_crt_bundle.h"
#include "esp_timer.h"
#include "esp_mac.h"
#include "esp_psram.h"
#include <string.h>
#include <ctype.h>
#include <inttypes.h>
#include <sys/socket.h>

static const char *TAG = "stratum_local";

#define STRATUM_LOCAL_REGISTRATION_TIMEOUT_US (10ULL * 1000000ULL)
#define STRATUM_LOCAL_JOB_WATCHDOG_TIMEOUT_US (60ULL * 1000000ULL)

typedef struct {
    uint64_t job_id;
    uint8_t  payout_outputs[128];
    size_t   payout_outputs_len;
    size_t   payout_outputs_count;
    char     custom_scriptsig[100];
    size_t   custom_scriptsig_len;
} local_job_payout_t;

static uint8_t s_assigned_prefix[STRATUM_LOCAL_MAX_PREFIX_LEN] = {0};
static size_t s_assigned_prefix_len = 0;
static uint8_t s_max_scriptsig_len = 100;
static uint32_t s_session_id = 0;
static double s_assigned_share_diff = 0.0;
#define STRATUM_LOCAL_TIMING_SLOTS 64
static uint32_t s_share_id = 0;
static uint64_t s_submit_timings[STRATUM_LOCAL_TIMING_SLOTS] = {0};
static size_t s_job_slot_idx = 0;
static int64_t s_last_job_time_us = 0;
static bool s_registered = false;
static local_job_payout_t s_job_payouts[MINER_JOB_POOL_SIZE];

static size_t write_compact_size(uint8_t *dest, uint64_t val)
{
    if (val < 253) {
        dest[0] = (uint8_t)val;
        return 1;
    } else if (val <= 0xFFFF) {
        dest[0] = 0xFD;
        dest[1] = (uint8_t)(val & 0xFF);
        dest[2] = (uint8_t)((val >> 8) & 0xFF);
        return 3;
    } else if (val <= 0xFFFFFFFF) {
        dest[0] = 0xFE;
        dest[1] = (uint8_t)(val & 0xFF);
        dest[2] = (uint8_t)((val >> 8) & 0xFF);
        dest[3] = (uint8_t)((val >> 16) & 0xFF);
        dest[4] = (uint8_t)((val >> 24) & 0xFF);
        return 5;
    } else {
        dest[0] = 0xFF;
        for (int i = 0; i < 8; i++) {
            dest[1 + i] = (uint8_t)((val >> (i * 8)) & 0xFF);
        }
        return 9;
    }
}

static bool get_payout_script(const PoolConfig *pool, uint8_t *script, size_t *script_len)
{
    if (pool->payout_address && pool->payout_address[0] != '\0') {
        char clean_addr[128];
        const char *start = pool->payout_address;
        while (isspace((unsigned char)*start)) start++;
        size_t len = strlen(start);
        while (len > 0 && isspace((unsigned char)start[len - 1])) len--;
        if (len > 0 && len < sizeof(clean_addr)) {
            memcpy(clean_addr, start, len);
            clean_addr[len] = '\0';
            if (address_to_scriptpubkey(clean_addr, script, script_len) == 0) {
                ESP_LOGI(TAG, "Resolved payout address '%s' (script len: %zu)", clean_addr, *script_len);
                return true;
            }
            ESP_LOGW(TAG, "Invalid payoutAddress '%s'", clean_addr);
        }
    }

    if (pool->user && pool->user[0] != '\0') {
        char user_addr[128];
        const char *start = pool->user;
        while (isspace((unsigned char)*start)) start++;
        size_t len = strlen(start);
        while (len > 0 && isspace((unsigned char)start[len - 1])) len--;
        if (len > 0 && len < sizeof(user_addr)) {
            memcpy(user_addr, start, len);
            user_addr[len] = '\0';
            char *dot = strchr(user_addr, '.');
            if (dot) *dot = '\0';
            char *colon = strchr(user_addr, ':');
            if (colon) *colon = '\0';

            if (address_to_scriptpubkey(user_addr, script, script_len) == 0) {
                ESP_LOGI(TAG, "Resolved user address '%s' as payout (script len: %zu)", user_addr, *script_len);
                return true;
            }
        }
    }

    return false;
}

static const local_job_payout_t *find_job_payout(uint64_t job_id)
{
    for (size_t i = 0; i < MINER_JOB_POOL_SIZE; i++) {
        if (s_job_payouts[i].job_id == job_id) {
            return &s_job_payouts[i];
        }
    }
    return NULL;
}

static esp_transport_handle_t stratum_local_transport_init(tls_mode tls, const char *cert)
{
    esp_transport_handle_t transport = NULL;
    if (tls == DISABLED) {
        transport = esp_transport_tcp_init();
    } else {
        transport = esp_transport_ssl_init();
        if (!transport) return NULL;
        if (tls == BUNDLED_CRT) {
            esp_transport_ssl_crt_bundle_attach(transport, esp_crt_bundle_attach);
        } else if (tls == CUSTOM_CRT) {
            if (!cert || cert[0] == '\0') {
                esp_transport_destroy(transport);
                return NULL;
            }
            esp_transport_ssl_set_cert_data(transport, cert, strlen(cert));
        }
    }
    return transport;
}

void stratum_local_close_connection(GlobalState *GLOBAL_STATE)
{
    pthread_mutex_lock(&GLOBAL_STATE->transport_mutex);
    esp_transport_handle_t t = GLOBAL_STATE->transport;
    GLOBAL_STATE->transport = NULL;
    if (t) {
        esp_transport_close(t);
        esp_transport_destroy(t);
    }
    pthread_mutex_unlock(&GLOBAL_STATE->transport_mutex);

    s_registered = false;
    s_assigned_prefix_len = 0;
    s_session_id = 0;
    s_assigned_share_diff = 0.0;
    s_last_job_time_us = 0;
    memset(s_submit_timings, 0, sizeof(s_submit_timings));
}

static esp_err_t send_registration(esp_transport_handle_t transport, const GlobalState *GLOBAL_STATE, const PoolConfig *pool)
{
    char ident[128];
    if (pool && pool->user && pool->user[0] != '\0') {
        strlcpy(ident, pool->user, sizeof(ident));
    } else {
        uint8_t mac[6] = {0};
        esp_read_mac(mac, ESP_MAC_WIFI_STA);
        snprintf(ident, sizeof(ident), "miner_%02X%02X", mac[4], mac[5]);
    }

    float expected_gh = GLOBAL_STATE->POWER_MANAGEMENT_MODULE.expected_hashrate;
    float hashrate = (expected_gh > 0.0f) ? (expected_gh * 1e9f) : 500e9f;

    const char *vendor = GLOBAL_STATE->DEVICE_CONFIG.family.name;
    if (!vendor || vendor[0] == '\0') {
        vendor = "Bitaxe";
    }

    stratum_local_register_req_t req = {
        .user_identity = ident,
        .nominal_hash_rate = hashrate,
        .vendor = vendor
    };

    uint8_t tx_buf[256] __attribute__((aligned(8)));
    size_t enc_len = stratum_local_encode_register_request(&req, tx_buf, sizeof(tx_buf));
    if (enc_len == 0) {
        ESP_LOGE(TAG, "Failed to encode RegisterRequest");
        return ESP_FAIL;
    }

    esp_err_t err = capnp_write_frame(transport, tx_buf, enc_len, 5000);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to write RegisterRequest frame: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "Sent Stratum Local Registration (identity: %s, hashrate: %.0f H/s, vendor: %s)",
             ident, hashrate, vendor);
    return ESP_OK;
}

static esp_err_t handle_mining_job(GlobalState *GLOBAL_STATE, uint16_t pool_idx, const uint8_t *rx_buf, size_t rx_len)
{
    if (!s_registered) {
        ESP_LOGW(TAG, "Ignoring MiningJob: miner not yet registered");
        return ESP_OK;
    }

    stratum_local_job_t job;
    esp_err_t err = stratum_local_decode_job(rx_buf, rx_len, &job);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to decode MiningJob: %s", esp_err_to_name(err));
        return ESP_FAIL;
    }

    const PoolConfig *pool = &GLOBAL_STATE->SYSTEM_MODULE.pools[pool_idx];
    uint8_t payout_buf[128];
    size_t payout_len = 0;
    size_t payout_count = 0;

    if (job.unallocated_reward_sats > 0) {
        uint8_t script[MAX_SCRIPTPUBKEY_LEN];
        size_t script_len = 0;
        if (get_payout_script(pool, script, &script_len)) {
            payout_len = build_coinbase_output(payout_buf, sizeof(payout_buf),
                                               job.unallocated_reward_sats, script, script_len);
            if (payout_len > 0) {
                payout_count = 1;
            } else {
                ESP_LOGE(TAG, "Failed to serialize coinbase payout output");
            }
        } else {
            ESP_LOGW(TAG, "No valid payout address found for %" PRIu64 " unallocated reward sats",
                     job.unallocated_reward_sats);
        }
    }

    // Cache payout outputs for share submission
    s_job_payouts[s_job_slot_idx].job_id = job.job_id;
    s_job_payouts[s_job_slot_idx].payout_outputs_count = payout_count;
    s_job_payouts[s_job_slot_idx].payout_outputs_len = payout_len;
    if (payout_len > 0) {
        memcpy(s_job_payouts[s_job_slot_idx].payout_outputs, payout_buf, payout_len);
    }

    // Headroom and scriptSig calculation
    size_t max_ss = (s_max_scriptsig_len > 0) ? s_max_scriptsig_len : 100;
    size_t b34_len = job.script_sig_prefix_len;
    size_t pfx_len = s_assigned_prefix_len;
    if (b34_len + pfx_len + 4 > max_ss) {
        ESP_LOGE(TAG, "Insufficient scriptSig headroom: max=%zu, bip34=%zu, prefix=%zu",
                 max_ss, b34_len, pfx_len);
        return ESP_OK;
    }

    size_t headroom = max_ss - b34_len - pfx_len - 4;
    const char *custom_ss = (pool && pool->stratum_scriptsig) ? pool->stratum_scriptsig : "";
    size_t custom_ss_len = strlen(custom_ss);
    if (custom_ss_len > headroom) {
        custom_ss_len = headroom;
    }
    if (custom_ss_len >= sizeof(s_job_payouts[s_job_slot_idx].custom_scriptsig)) {
        custom_ss_len = sizeof(s_job_payouts[s_job_slot_idx].custom_scriptsig) - 1;
    }
    s_job_payouts[s_job_slot_idx].custom_scriptsig_len = custom_ss_len;
    if (custom_ss_len > 0) {
        memcpy(s_job_payouts[s_job_slot_idx].custom_scriptsig, custom_ss, custom_ss_len);
        s_job_payouts[s_job_slot_idx].custom_scriptsig[custom_ss_len] = '\0';
    } else {
        s_job_payouts[s_job_slot_idx].custom_scriptsig[0] = '\0';
    }
    size_t total_ss_len = b34_len + pfx_len + custom_ss_len + 4;

    miner_job_t *mjob = miner_job_get_slot(s_job_slot_idx);
    mjob->type = JOB_TYPE_LOCAL;
    mjob->pool_id = (uint8_t)pool_idx;
    snprintf(mjob->job_id, sizeof(mjob->job_id), "%" PRIu64, job.job_id);
    mjob->clean_jobs = job.clean_jobs;
    mjob->version = job.version;
    mjob->version_mask = job.version_rolling_mask;
    mjob->ntime = job.min_ntime;
    mjob->nbits = job.nbits;
    mjob->pool_diff = (s_assigned_share_diff > 0.0) ? s_assigned_share_diff :
                      (GLOBAL_STATE->SYSTEM_MODULE.pool_difficulty > 0.0) ? GLOBAL_STATE->SYSTEM_MODULE.pool_difficulty :
                      (GLOBAL_STATE->DEVICE_CONFIG.family.asic.difficulty > 0) ? (double)GLOBAL_STATE->DEVICE_CONFIG.family.asic.difficulty :
                      256.0;
    GLOBAL_STATE->SYSTEM_MODULE.pool_difficulty = mjob->pool_diff;
    memcpy(mjob->prev_hash, job.prev_hash, 32);

    mjob->extranonce1_len = 0;
    memset(mjob->extranonce1, 0, sizeof(mjob->extranonce1));
    mjob->extranonce2_len = 4; // 4-byte rolled extranonce2

    size_t bc = (job.merkle_path_count > MAX_MERKLE_BRANCHES) ? MAX_MERKLE_BRANCHES : job.merkle_path_count;
    mjob->merkle_path_count = (uint8_t)bc;
    for (size_t i = 0; i < bc; i++) {
        memcpy(mjob->merkle_path[i], job.merkle_path[i], 32);
    }

    // Build coinbase_prefix:
    // [4B nVersion=2] || [1B vinCount=1] || [32B prevout null hash] || [4B prevout 0xFFFFFFFF] ||
    // [CompactSize scriptSig_len] || [bip34 scriptSigPrefix] || [assigned_prefix] || [custom_scriptsig]
    if (mjob->coinbase_prefix) {
        uint8_t *pfx = mjob->coinbase_prefix;
        size_t pfx_off = 0;
        uint32_t nVer = 2;
        memcpy(pfx + pfx_off, &nVer, 4);
        pfx_off += 4;
        pfx[pfx_off++] = 0x01; // vinCount = 1
        memset(pfx + pfx_off, 0x00, 32); // null prevout.hash
        pfx_off += 32;
        uint32_t prevout_n = 0xFFFFFFFF;
        memcpy(pfx + pfx_off, &prevout_n, 4);
        pfx_off += 4;
        pfx_off += write_compact_size(pfx + pfx_off, total_ss_len);
        if (b34_len > 0) {
            memcpy(pfx + pfx_off, job.script_sig_prefix, b34_len);
            pfx_off += b34_len;
        }
        if (pfx_len > 0) {
            memcpy(pfx + pfx_off, s_assigned_prefix, pfx_len);
            pfx_off += pfx_len;
        }
        if (custom_ss_len > 0) {
            memcpy(pfx + pfx_off, custom_ss, custom_ss_len);
            pfx_off += custom_ss_len;
        }
        mjob->coinbase_prefix_len = (uint16_t)pfx_off;
    } else {
        mjob->coinbase_prefix_len = 0;
    }

    // Build coinbase_suffix:
    // [4B nSequence=0xFFFFFFFF] || [CompactSize voutCount] || [payout_outputs] || [required_outputs] || [4B nLockTime=0]
    if (mjob->coinbase_suffix) {
        uint8_t *sfx = mjob->coinbase_suffix;
        size_t sfx_off = 0;
        uint32_t nSeq = 0xFFFFFFFF;
        memcpy(sfx + sfx_off, &nSeq, 4);
        sfx_off += 4;

        size_t total_outs = payout_count + job.required_outputs_count;
        sfx_off += write_compact_size(sfx + sfx_off, total_outs);

        if (payout_count > 0 && payout_len > 0) {
            memcpy(sfx + sfx_off, payout_buf, payout_len);
            sfx_off += payout_len;
        }
        for (size_t i = 0; i < job.required_outputs_count; i++) {
            memcpy(sfx + sfx_off, job.required_outputs[i].data, job.required_outputs[i].len);
            sfx_off += job.required_outputs[i].len;
        }

        uint32_t nLock = 0;
        memcpy(sfx + sfx_off, &nLock, 4);
        sfx_off += 4;

        mjob->coinbase_suffix_len = (uint16_t)sfx_off;
    } else {
        mjob->coinbase_suffix_len = 0;
    }

    GLOBAL_STATE->SYSTEM_MODULE.work_received++;
    if (job.height > 0) {
        GLOBAL_STATE->block_height = (int)job.height;
    }
    SYSTEM_notify_new_ntime(GLOBAL_STATE, job.min_ntime);
    xTaskNotify(GLOBAL_STATE->create_jobs_task_handle, s_job_slot_idx, eSetValueWithOverwrite);

    ESP_LOGI(TAG, "Activated Local Job %s (diff: %.2f, clean: %d, height: %" PRIu32 ", outs: %zu)",
             mjob->job_id, mjob->pool_diff, mjob->clean_jobs, job.height,
             payout_count + job.required_outputs_count);

    s_job_slot_idx = (s_job_slot_idx + 1) % MINER_JOB_POOL_SIZE;
    s_last_job_time_us = esp_timer_get_time();
    return ESP_OK;
}

static esp_err_t handle_share_response(GlobalState *GLOBAL_STATE, const uint8_t *rx_buf, size_t rx_len)
{
    stratum_local_share_resp_t resp;
    esp_err_t err = stratum_local_decode_share_response(rx_buf, rx_len, &resp);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to decode ShareResponse: %s", esp_err_to_name(err));
        return ESP_FAIL;
    }

    uint64_t now_us = esp_timer_get_time();
    uint32_t slot = resp.share_id % STRATUM_LOCAL_TIMING_SLOTS;
    uint64_t submit_time_us = s_submit_timings[slot];
    float response_time_ms = -1.0f;
    if (submit_time_us > 0 && now_us > submit_time_us) {
        response_time_ms = (float)(now_us - submit_time_us) / 1000.0f;
        GLOBAL_STATE->SYSTEM_MODULE.response_time = response_time_ms;
        s_submit_timings[slot] = 0;
    }
    if (GLOBAL_STATE->SYSTEM_MODULE.shares_pending > 0) {
        GLOBAL_STATE->SYSTEM_MODULE.shares_pending--;
    }

    if (resp.status == STRATUM_LOCAL_SHARE_ACCEPTED) {
        SYSTEM_notify_accepted_share(GLOBAL_STATE);
        if (response_time_ms >= 0) {
            ESP_LOGI(TAG, "Share ACCEPTED (share: %" PRIu32 ", job: %" PRIu64 ", %.1f ms)",
                     resp.share_id, resp.job_id, response_time_ms);
        } else {
            ESP_LOGI(TAG, "Share ACCEPTED (share: %" PRIu32 ", job: %" PRIu64 ")",
                     resp.share_id, resp.job_id);
        }
        if (resp.block_found) {
            GLOBAL_STATE->SYSTEM_MODULE.block_found++;
            GLOBAL_STATE->SYSTEM_MODULE.show_new_block = true;
            ESP_LOGI(TAG, "SERVER CONFIRMED BLOCK FOUND! (count: %d)", GLOBAL_STATE->SYSTEM_MODULE.block_found);
        }
    } else {
        char reason[64];
        if (resp.reason[0] != '\0') {
            strlcpy(reason, resp.reason, sizeof(reason));
        } else {
            strlcpy(reason, "Share rejected", sizeof(reason));
        }
        SYSTEM_notify_rejected_share(GLOBAL_STATE, reason);
        if (response_time_ms >= 0) {
            ESP_LOGW(TAG, "Share REJECTED (share: %" PRIu32 ", status: %u, reason: %s, %.1f ms)",
                     resp.share_id, resp.status, reason, response_time_ms);
        } else {
            ESP_LOGW(TAG, "Share REJECTED (share: %" PRIu32 ", status: %u, reason: %s)",
                     resp.share_id, resp.status, reason);
        }
    }
    return ESP_OK;
}

static esp_err_t handle_set_target(GlobalState *GLOBAL_STATE, const uint8_t *rx_buf, size_t rx_len)
{
    stratum_local_set_target_t target_msg;
    esp_err_t err = stratum_local_decode_set_target(rx_buf, rx_len, &target_msg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to decode SetTarget: %s", esp_err_to_name(err));
        return ESP_FAIL;
    }

    double diff = hash_to_pdiff(target_msg.target);
    if (diff > 0.0 && diff != (double)UINT32_MAX) {
        s_assigned_share_diff = diff;
        GLOBAL_STATE->SYSTEM_MODULE.pool_difficulty = diff;
        ESP_LOGI(TAG, "Updated share target difficulty to %.4f", diff);
    }
    return ESP_OK;
}

int stratum_local_submit_share(GlobalState *GLOBAL_STATE, const bm_job *active_job,
                               uint32_t nonce, uint32_t rolled_version, uint64_t *sent_time_us)
{
    if (!GLOBAL_STATE || !active_job || !active_job->jobid || !active_job->extranonce2) {
        return -1;
    }

    pthread_mutex_lock(&GLOBAL_STATE->transport_mutex);
    esp_transport_handle_t transport = GLOBAL_STATE->transport;
    if (!transport || !s_registered) {
        pthread_mutex_unlock(&GLOBAL_STATE->transport_mutex);
        return -1;
    }

    uint64_t job_id = strtoull(active_job->jobid, NULL, 10);
    uint8_t extranonce_bin[32] = {0};
    size_t e2_hex_len = strlen(active_job->extranonce2);
    size_t e2_bin_len = e2_hex_len / 2;
    if (e2_bin_len > sizeof(extranonce_bin)) e2_bin_len = sizeof(extranonce_bin);
    hex2bin(active_job->extranonce2, extranonce_bin, e2_bin_len);

    const local_job_payout_t *payout = find_job_payout(job_id);

    // Assemble extranonce payload for SubmitShare:
    // Per Stratum Local spec (Sections 3.1 & 6.3), coinbase scriptSig is:
    // [scriptSigPrefix] || [extranoncePrefix] || [SubmitShare.extranonce]
    // Miner-controlled scriptSig content (graffiti + rolled extranonce) must be sent in SubmitShare.extranonce.
    uint8_t full_extranonce[128] = {0};
    size_t full_extranonce_len = 0;
    if (payout && payout->custom_scriptsig_len > 0) {
        size_t css_len = payout->custom_scriptsig_len;
        if (css_len > sizeof(full_extranonce) - e2_bin_len) {
            css_len = sizeof(full_extranonce) - e2_bin_len;
        }
        memcpy(full_extranonce, payout->custom_scriptsig, css_len);
        full_extranonce_len += css_len;
    }
    memcpy(full_extranonce + full_extranonce_len, extranonce_bin, e2_bin_len);
    full_extranonce_len += e2_bin_len;

    stratum_local_submit_share_t share = {
        .share_id = ++s_share_id,
        .job_id = job_id,
        .nonce = nonce,
        .ntime = active_job->ntime,
        .version = rolled_version,
        .extranonce = full_extranonce,
        .extranonce_len = full_extranonce_len,
        .payout_outputs = payout ? payout->payout_outputs : NULL,
        .payout_outputs_len = payout ? payout->payout_outputs_len : 0,
        .payout_outputs_count = payout ? payout->payout_outputs_count : 0
    };

    uint8_t tx_buf[512] __attribute__((aligned(8)));
    size_t enc_len = stratum_local_encode_submit_share(&share, tx_buf, sizeof(tx_buf));
    if (enc_len == 0) {
        pthread_mutex_unlock(&GLOBAL_STATE->transport_mutex);
        ESP_LOGE(TAG, "Failed to encode SubmitShare");
        return -1;
    }

    ESP_LOGI(TAG, "Submitting share %" PRIu32 " for job %" PRIu64 " (payout outs: %zu, %zu bytes, extranonce: %zu bytes)",
             share.share_id, share.job_id, share.payout_outputs_count, share.payout_outputs_len, share.extranonce_len);

    esp_err_t err = capnp_write_frame(transport, tx_buf, enc_len, 2000);
    if (err != ESP_OK) {
        pthread_mutex_unlock(&GLOBAL_STATE->transport_mutex);
        ESP_LOGW(TAG, "Failed to write SubmitShare frame: %s", esp_err_to_name(err));
        return -1;
    }

    uint64_t now_us = esp_timer_get_time();
    s_submit_timings[share.share_id % STRATUM_LOCAL_TIMING_SLOTS] = now_us;
    if (sent_time_us) *sent_time_us = now_us;

    if (GLOBAL_STATE->SYSTEM_MODULE.shares_pending < UINT16_MAX) {
        GLOBAL_STATE->SYSTEM_MODULE.shares_pending++;
    }
    pthread_mutex_unlock(&GLOBAL_STATE->transport_mutex);
    return 0;
}

bool stratum_local_probe_pool(GlobalState *GLOBAL_STATE, uint16_t pool_idx)
{
    if (!GLOBAL_STATE || pool_idx >= MAX_POOLS) return false;
    const PoolConfig *pool = &GLOBAL_STATE->SYSTEM_MODULE.pools[pool_idx];
    if (!pool->url || pool->url[0] == '\0' || pool->port == 0) return false;

    stratum_connection_info_t conn_info;
    if (stratum_socket_resolve(pool->url, pool->port, &conn_info) != ESP_OK) {
        return false;
    }

    tls_mode tls = (tls_mode)pool->tls;
    esp_transport_handle_t transport = stratum_local_transport_init(tls, pool->cert);
    if (!transport) return false;

    if (tls != DISABLED) {
        esp_transport_ssl_set_common_name(transport, pool->url);
    }

    if (esp_transport_connect(transport, conn_info.host_ip, pool->port, 3000) != ESP_OK) {
        esp_transport_close(transport);
        esp_transport_destroy(transport);
        return false;
    }
    stratum_socket_set_options(transport);

    if (send_registration(transport, GLOBAL_STATE, pool) != ESP_OK) {
        esp_transport_close(transport);
        esp_transport_destroy(transport);
        return false;
    }

    uint8_t rx_buf[256] __attribute__((aligned(8)));
    size_t rx_len = 0;
    esp_err_t err = capnp_read_frame(transport, rx_buf, sizeof(rx_buf), 3000, &rx_len);
    esp_transport_close(transport);
    esp_transport_destroy(transport);

    if (err != ESP_OK) return false;
    if (stratum_local_get_msg_type(rx_buf, rx_len) != STRATUM_LOCAL_MSG_REGISTER_RESPONSE) return false;

    stratum_local_register_resp_t resp;
    if (stratum_local_decode_register_response(rx_buf, rx_len, &resp) != ESP_OK) return false;
    return (resp.status == STRATUM_LOCAL_REG_ACCEPTED);
}

esp_err_t stratum_local_run(GlobalState *GLOBAL_STATE, uint16_t pool_idx)
{
    if (!GLOBAL_STATE || pool_idx >= MAX_POOLS) return ESP_ERR_INVALID_ARG;
    PoolConfig *pool = &GLOBAL_STATE->SYSTEM_MODULE.pools[pool_idx];
    if (!pool->url || pool->url[0] == '\0' || pool->port == 0) return ESP_ERR_INVALID_ARG;

    ESP_LOGI(TAG, "Starting Stratum Local client for pool %u (%s:%u)", pool_idx, pool->url, pool->port);

    stratum_local_close_connection(GLOBAL_STATE);

    stratum_connection_info_t conn_info;
    esp_err_t err = stratum_socket_resolve(pool->url, pool->port, &conn_info);
    if (err != ESP_OK) {
        snprintf(GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info,
                 sizeof(GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info), "DNS failed");
        return err;
    }

    tls_mode tls = (tls_mode)pool->tls;
    esp_transport_handle_t transport = stratum_local_transport_init(tls, pool->cert);
    if (!transport) {
        snprintf(GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info,
                 sizeof(GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info), "Transport init failed");
        return ESP_ERR_NO_MEM;
    }

    if (tls != DISABLED) {
        esp_transport_ssl_set_common_name(transport, pool->url);
    }

    snprintf(GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info,
             sizeof(GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info), "Connecting...");

    if (esp_transport_connect(transport, conn_info.host_ip, pool->port, 5000) != ESP_OK) {
        snprintf(GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info,
                 sizeof(GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info), "Connection failed");
        esp_transport_close(transport);
        esp_transport_destroy(transport);
        return ESP_FAIL;
    }

    stratum_socket_set_options(transport);

    pthread_mutex_lock(&GLOBAL_STATE->transport_mutex);
    GLOBAL_STATE->transport = transport;
    pthread_mutex_unlock(&GLOBAL_STATE->transport_mutex);

    size_t rx_buf_size = STRATUM_LOCAL_MAX_FRAME_SIZE;
    uint8_t *rx_buf = NULL;
    if (esp_psram_is_initialized()) {
        rx_buf = heap_caps_aligned_alloc(8, rx_buf_size, MALLOC_CAP_SPIRAM);
    }
    if (!rx_buf) {
        rx_buf = heap_caps_aligned_alloc(8, rx_buf_size, MALLOC_CAP_8BIT);
    }
    if (!rx_buf) {
        ESP_LOGE(TAG, "Failed to allocate frame RX buffer");
        stratum_local_close_connection(GLOBAL_STATE);
        return ESP_ERR_NO_MEM;
    }

    snprintf(GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info,
             sizeof(GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info), "Registering...");

    err = send_registration(transport, GLOBAL_STATE, pool);
    if (err != ESP_OK) {
        free(rx_buf);
        stratum_local_close_connection(GLOBAL_STATE);
        return err;
    }

    // Await RegisterResponse
    size_t rx_len = 0;
    err = capnp_read_frame(transport, rx_buf, rx_buf_size, 5000, &rx_len);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to receive RegisterResponse: %s", esp_err_to_name(err));
        snprintf(GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info,
                 sizeof(GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info), "Reg timeout");
        free(rx_buf);
        stratum_local_close_connection(GLOBAL_STATE);
        return err;
    }

    if (stratum_local_get_msg_type(rx_buf, rx_len) != STRATUM_LOCAL_MSG_REGISTER_RESPONSE) {
        ESP_LOGE(TAG, "Unexpected message type %d while awaiting RegisterResponse",
                 stratum_local_get_msg_type(rx_buf, rx_len));
        snprintf(GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info,
                 sizeof(GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info), "Protocol mismatch");
        free(rx_buf);
        stratum_local_close_connection(GLOBAL_STATE);
        return ESP_FAIL;
    }

    stratum_local_register_resp_t reg_resp;
    err = stratum_local_decode_register_response(rx_buf, rx_len, &reg_resp);
    if (err != ESP_OK || reg_resp.status != STRATUM_LOCAL_REG_ACCEPTED) {
        const char *reason = reg_resp.reason[0] ? reg_resp.reason : "Admission rejected";
        ESP_LOGE(TAG, "Registration rejected: status %u (%s)", reg_resp.status, reason);
        snprintf(GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info,
                 sizeof(GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info), "Reg rejected");
        free(rx_buf);
        stratum_local_close_connection(GLOBAL_STATE);
        return ESP_FAIL;
    }

    s_session_id = reg_resp.session_id;
    s_max_scriptsig_len = (reg_resp.max_scriptsig_len > 0) ? reg_resp.max_scriptsig_len : 100;
    s_assigned_prefix_len = reg_resp.extranonce_prefix_len;
    if (s_assigned_prefix_len > 0) {
        memcpy(s_assigned_prefix, reg_resp.extranonce_prefix, s_assigned_prefix_len);
    }
    double initial_diff = hash_to_pdiff(reg_resp.initial_target);
    if (initial_diff > 0.0 && initial_diff != (double)UINT32_MAX) {
        s_assigned_share_diff = initial_diff;
        GLOBAL_STATE->SYSTEM_MODULE.pool_difficulty = initial_diff;
    }

    s_registered = true;
    s_last_job_time_us = esp_timer_get_time();
    snprintf(GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info,
             sizeof(GLOBAL_STATE->SYSTEM_MODULE.pool_connection_info), "Connected");
    ESP_LOGI(TAG, "Registered successfully! Session: %" PRIu32 ", prefix len: %zu, max scriptSig: %u, diff: %.4f",
             s_session_id, s_assigned_prefix_len, s_max_scriptsig_len, s_assigned_share_diff);

    // Main frame loop
    esp_err_t run_result = ESP_OK;
    while (1) {
        if (stratum_reconnect_requested() ||
            GLOBAL_STATE->SYSTEM_MODULE.mining_paused ||
            GLOBAL_STATE->SYSTEM_MODULE.hardware_fault ||
            !wifi_is_connected()) {
            ESP_LOGI(TAG, "Exiting Stratum Local loop (reconnect/paused/wifi)");
            run_result = ESP_OK;
            break;
        }

        rx_len = 0;
        err = capnp_read_frame(transport, rx_buf, rx_buf_size, 5000, &rx_len);
        if (err == ESP_ERR_TIMEOUT) {
            if (s_last_job_time_us > 0 &&
                (esp_timer_get_time() - s_last_job_time_us) > STRATUM_LOCAL_JOB_WATCHDOG_TIMEOUT_US) {
                ESP_LOGW(TAG, "Job watchdog timeout (no new jobs in 60s), reconnecting...");
                run_result = ESP_FAIL;
                break;
            }
            continue;
        }

        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Connection lost or read error: %s", esp_err_to_name(err));
            run_result = ESP_FAIL;
            break;
        }

        stratum_local_msg_type_t msg_type = stratum_local_get_msg_type(rx_buf, rx_len);
        switch (msg_type) {
            case STRATUM_LOCAL_MSG_MINING_JOB:
                err = handle_mining_job(GLOBAL_STATE, pool_idx, rx_buf, rx_len);
                if (err != ESP_OK) run_result = err;
                break;

            case STRATUM_LOCAL_MSG_SHARE_RESPONSE:
                handle_share_response(GLOBAL_STATE, rx_buf, rx_len);
                break;

            case STRATUM_LOCAL_MSG_SET_TARGET:
                handle_set_target(GLOBAL_STATE, rx_buf, rx_len);
                break;

            case STRATUM_LOCAL_MSG_UNSUPPORTED:
                ESP_LOGW(TAG, "Received message with unsupported discriminant; ignoring");
                break;

            default:
                ESP_LOGD(TAG, "Unhandled message type %d (len=%zu)", msg_type, rx_len);
                break;
        }

        if (run_result != ESP_OK) break;
    }

    free(rx_buf);
    stratum_local_close_connection(GLOBAL_STATE);
    return run_result;
}
