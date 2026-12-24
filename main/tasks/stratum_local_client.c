#include "stratum_local_client.h"
#include "stratum_driver.h"
#include "stratum_local_protocol.h"
#include "capnp_wire.h"
#include "coinbase_decoder.h"
#include "global_state.h"
#include "miner_job.h"
#include "pool.h"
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
#include "power_management_task.h"
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <inttypes.h>
#include <sys/socket.h>

static const char *TAG = "stratum_local";

#define STRATUM_LOCAL_REGISTRATION_TIMEOUT_US (10ULL * 1000000ULL)
#define STRATUM_LOCAL_JOB_WATCHDOG_TIMEOUT_US (60ULL * 1000000ULL)
// A share is rebuilt from the job's ring slot, so a job is usable only until
// its slot is reused. Keep the stale check within that same window.
#define STRATUM_LOCAL_MAX_ACTIVE_JOB_IDS MINER_JOB_POOL_SIZE

typedef struct stratum_local_conn {
    esp_transport_handle_t transport;
    bool registered;
    bool has_target;
    bool has_received_job;
    uint8_t pool_target[32];
    uint8_t target_id;
    uint8_t session_extranonce[32];
    size_t session_extranonce_len;
    uint8_t share_id;
    size_t job_slot_idx;
    uint8_t last_notified_slot;
    bool has_notified_slot;
    int64_t last_job_time_us;
    uint8_t last_prev_hash[32];
    uint8_t *last_job_frame;
    size_t last_job_frame_len;
    size_t last_job_frame_cap;
    uint32_t active_job_ids[STRATUM_LOCAL_MAX_ACTIVE_JOB_IDS];
    int active_job_ids_count;
} stratum_local_conn_t;

static stratum_local_conn_t *s_local_conns[MAX_POOLS] = {0};
static pthread_mutex_t s_local_conn_mutex = PTHREAD_MUTEX_INITIALIZER;

static bool add_active_job_id(uint32_t *active_job_ids, int *count, uint32_t job_id)
{
    for (int i = 0; i < *count; i++) {
        if (active_job_ids[i] == job_id) {
            return false;
        }
    }
    if (*count < STRATUM_LOCAL_MAX_ACTIVE_JOB_IDS) {
        active_job_ids[*count] = job_id;
        (*count)++;
    } else {
        for (int i = 1; i < STRATUM_LOCAL_MAX_ACTIVE_JOB_IDS; i++) {
            active_job_ids[i - 1] = active_job_ids[i];
        }
        active_job_ids[STRATUM_LOCAL_MAX_ACTIVE_JOB_IDS - 1] = job_id;
    }
    return true;
}

static void clear_active_job_ids(uint32_t *active_job_ids, int *count)
{
    memset(active_job_ids, 0, sizeof(uint32_t) * STRATUM_LOCAL_MAX_ACTIVE_JOB_IDS);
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

static size_t compact_size_len(uint64_t val)
{
    if (val < 253) return 1;
    if (val <= 0xFFFF) return 3;
    if (val <= 0xFFFFFFFF) return 5;
    return 9;
}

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

static size_t build_miner_payout_output(const PoolConfig *pool, uint64_t unallocated_sats,
                                        uint8_t *payout_buf, size_t buf_cap)
{
    if (unallocated_sats == 0 || !pool || !pool->payout_address || pool->payout_address[0] == '\0') {
        return 0;
    }

    uint8_t script[MAX_SCRIPTPUBKEY_LEN];
    size_t script_len = coinbase_address_to_scriptpubkey(pool->payout_address, script, sizeof(script));
    if (script_len == 0) {
        ESP_LOGW(TAG, "No valid payout address found for %" PRIu64 " unallocated sats", unallocated_sats);
        return 0;
    }

    size_t total_len = 8 + 1 + script_len;
    if (buf_cap < total_len) {
        ESP_LOGE(TAG, "Payout buffer too small (%zu < %zu)", buf_cap, total_len);
        return 0;
    }

    for (int i = 0; i < 8; i++) {
        payout_buf[i] = (uint8_t)(unallocated_sats >> (i * 8));
    }
    payout_buf[8] = (uint8_t)script_len;
    memcpy(payout_buf + 9, script, script_len);
    return total_len;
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
        } else {
            esp_transport_destroy(transport);
            return NULL;
        }
    }
    return transport;
}

void stratum_local_abort_connection(uint16_t pool_idx)
{
    if (pool_idx >= MAX_POOLS) return;
    pthread_mutex_lock(&s_local_conn_mutex);
    stratum_local_conn_t *conn = s_local_conns[pool_idx];
    if (conn != NULL && conn->transport != NULL) {
        int sock = esp_transport_get_socket(conn->transport);
        if (sock >= 0) {
            shutdown(sock, SHUT_RDWR);
        }
    }
    pthread_mutex_unlock(&s_local_conn_mutex);
}

void stratum_local_close_connection(GlobalState *GLOBAL_STATE, uint16_t pool_idx)
{
    (void)GLOBAL_STATE;
    if (pool_idx >= MAX_POOLS) return;
    pthread_mutex_lock(&s_local_conn_mutex);
    stratum_local_conn_t *conn = s_local_conns[pool_idx];
    s_local_conns[pool_idx] = NULL;
    pthread_mutex_unlock(&s_local_conn_mutex);

    if (conn != NULL) {
        if (conn->transport != NULL) {
            esp_transport_close(conn->transport);
            esp_transport_destroy(conn->transport);
            conn->transport = NULL;
        }
        if (conn->last_job_frame) {
            free(conn->last_job_frame);
            conn->last_job_frame = NULL;
            conn->last_job_frame_len = 0;
            conn->last_job_frame_cap = 0;
        }
        clear_active_job_ids(conn->active_job_ids, &conn->active_job_ids_count);
        free(conn);
    }
}

static esp_err_t send_registration(esp_transport_handle_t transport, const GlobalState *GLOBAL_STATE, const char *user)
{
    char ident[65];
    if (user && user[0] != '\0') {
        strlcpy(ident, user, sizeof(ident));
    } else {
        uint8_t mac[6] = {0};
        esp_read_mac(mac, ESP_MAC_WIFI_STA);
        snprintf(ident, sizeof(ident), "miner_%02X%02X", mac[4], mac[5]);
    }

    float nominal_gh = POWER_MANAGEMENT_get_nominal_hashrate(GLOBAL_STATE);
    uint64_t hashrate = (uint64_t)(nominal_gh * 1e9f);

    char user_agent[96];
    uint8_t asic_count = GLOBAL_STATE->DEVICE_CONFIG.family.asic_count;
    if (asic_count > 1) {
        snprintf(user_agent, sizeof(user_agent), "ESP-Miner/%s (Bitaxe %s %s; %ux %s)",
                 GLOBAL_STATE->SYSTEM_MODULE.version,
                 GLOBAL_STATE->DEVICE_CONFIG.family.name,
                 GLOBAL_STATE->DEVICE_CONFIG.board_version,
                 asic_count,
                 GLOBAL_STATE->DEVICE_CONFIG.family.asic.name);
    } else {
        snprintf(user_agent, sizeof(user_agent), "ESP-Miner/%s (Bitaxe %s %s; %s)",
                 GLOBAL_STATE->SYSTEM_MODULE.version,
                 GLOBAL_STATE->DEVICE_CONFIG.family.name,
                 GLOBAL_STATE->DEVICE_CONFIG.board_version,
                 GLOBAL_STATE->DEVICE_CONFIG.family.asic.name);
    }

    stratum_local_register_req_t req = {
        .user_identity = ident,
        .user_agent = user_agent,
        .nominal_hash_rate = hashrate
    };

    uint8_t tx_buf[256] __attribute__((aligned(8)));
    size_t enc_len = stratum_local_encode_register_request(&req, tx_buf, sizeof(tx_buf));
    if (enc_len == 0) {
        ESP_LOGE(TAG, "Failed to encode RegisterRequest");
        return ESP_FAIL;
    }

    esp_err_t err = capnp_write_frame(transport, tx_buf, enc_len);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to write RegisterRequest frame: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "Sent Stratum Local Registration (identity: %s, hashrate: %" PRIu64 " H/s, userAgent: %s)",
             ident, hashrate, user_agent);
    return ESP_OK;
}

static void cache_last_job_frame(stratum_local_conn_t *conn, const uint8_t *rx_buf, size_t rx_len)
{
    if (!conn || rx_buf == conn->last_job_frame || rx_len == 0 || rx_len > CAPNP_MAX_FRAME_SIZE) {
        return;
    }

    if (!conn->last_job_frame || conn->last_job_frame_cap < rx_len) {
        uint8_t *new_frame = NULL;
        if (esp_psram_is_initialized()) {
            new_frame = heap_caps_aligned_alloc(8, rx_len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        }
        if (!new_frame) {
            new_frame = heap_caps_aligned_alloc(8, rx_len, MALLOC_CAP_8BIT);
        }
        if (new_frame) {
            free(conn->last_job_frame);
            conn->last_job_frame = new_frame;
            conn->last_job_frame_cap = rx_len;
        }
    }
    if (conn->last_job_frame && conn->last_job_frame_cap >= rx_len) {
        memcpy(conn->last_job_frame, rx_buf, rx_len);
        conn->last_job_frame_len = rx_len;
    } else {
        conn->last_job_frame_len = 0;
    }
}

static uint8_t pick_free_job_slot(GlobalState *GLOBAL_STATE, const stratum_local_conn_t *conn, uint16_t pool_idx)
{
    uint8_t active_slot = GLOBAL_STATE->SYSTEM_MODULE.pool_sessions[pool_idx].active_job_slot_idx;
    uint8_t slot = (uint8_t)(conn->job_slot_idx % MINER_JOB_POOL_SIZE);
    for (uint8_t i = 0; i < MINER_JOB_POOL_SIZE; i++) {
        bool in_use = (slot == active_slot) || (conn->has_notified_slot && slot == conn->last_notified_slot);
        if (!in_use) {
            break;
        }
        slot = (uint8_t)((slot + 1U) % MINER_JOB_POOL_SIZE);
    }
    return slot;
}

static esp_err_t handle_mining_job(GlobalState *GLOBAL_STATE, stratum_local_conn_t *conn, uint16_t pool_idx,
                                   const uint8_t *rx_buf, size_t rx_len)
{
    if (!conn || !conn->registered) {
        ESP_LOGW(TAG, "Ignoring MiningJob: miner not yet registered");
        return ESP_OK;
    }

    stratum_local_job_t job;
    esp_err_t err = stratum_local_decode_job(rx_buf, rx_len, &job);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to decode MiningJob: %s", esp_err_to_name(err));
        return ESP_FAIL;
    }

    if (job.nbits == 0) {
        ESP_LOGW(TAG, "Rejecting MiningJob with zero nbits");
        return ESP_OK;
    }

    if (!conn->has_target) {
        cache_last_job_frame(conn, rx_buf, rx_len);
        ESP_LOGI(TAG, "Caching MiningJob %" PRIu32 " until SetTarget arrives", job.job_id);
        return ESP_OK;
    }

    const PoolConfig *pool = &GLOBAL_STATE->SYSTEM_MODULE.pools[pool_idx];
    uint8_t payout_buf[128];
    char graffiti_buf[128];
    graffiti_buf[0] = '\0';
    SYSTEM_pool_config_lock();
    size_t payout_len = build_miner_payout_output(pool, job.unallocated_sats, payout_buf, sizeof(payout_buf));
    if (pool && pool->graffiti) {
        strlcpy(graffiti_buf, pool->graffiti, sizeof(graffiti_buf));
    }
    SYSTEM_pool_config_unlock();
    size_t payout_count = (payout_len > 0) ? 1 : 0;

    const char *graffiti = graffiti_buf;
    size_t graffiti_len = strlen(graffiti);
    if (graffiti_len > job.graffiti_budget) {
        graffiti_len = 0;
    }

    size_t head_len = job.scriptsig_head_len;
    size_t session_en_len = conn->session_extranonce_len;
    size_t tmpl_graf_len = job.template_graffiti_len;
    size_t tail_len = job.scriptsig_tail_len;
    size_t en2_len = 0;
    size_t total_ss_len = 0;

    if (job.script_sig_len > 0) {
        // Closed Mode: exact scriptSig length dictated by upstream pool (e.g. SV1 bridge).
        // Firmware MUST NOT append miner vanity graffiti.
        graffiti_len = 0;
        size_t fixed_len = head_len + session_en_len + tmpl_graf_len + tail_len;
        if (job.script_sig_len <= fixed_len) {
            ESP_LOGE(TAG, "Closed mode script_sig_len %u <= fixed_len %zu; dropping job",
                     job.script_sig_len, fixed_len);
            return ESP_OK;
        }
        en2_len = job.script_sig_len - fixed_len;
        if (en2_len > MAX_EXTRANONCE_2_LEN) {
            ESP_LOGE(TAG, "Derived extraNonce2 len %zu exceeds max (%d); dropping job",
                     en2_len, MAX_EXTRANONCE_2_LEN);
            return ESP_OK;
        }
        total_ss_len = job.script_sig_len;
    } else {
        // Open Mode: dynamic scriptSig length bounded by consensus [2..100].
        // Use standard 4-byte rolling extraNonce2 floor.
        en2_len = 4;
        total_ss_len = head_len + session_en_len + en2_len + tmpl_graf_len + graffiti_len + tail_len;
        if (total_ss_len < 2 || total_ss_len > STRATUM_LOCAL_MAX_SCRIPTSIG_LEN) {
            ESP_LOGE(TAG, "Candidate scriptSig length %zu outside [2..%d]; dropping job",
                     total_ss_len, STRATUM_LOCAL_MAX_SCRIPTSIG_LEN);
            return ESP_OK;
        }
    }

    // Safeguard candidate coinbase additions against coinbase_weight_budget (BIP Stratum Local Section 4.3):
    // Invariant: added_wu = (len(minerExtranonce) + len(minerGraffiti) + len(minerVouts) + deltaCompactSize) * BIP141_WITNESS_SCALE_FACTOR <= coinbaseWeightBudget
    size_t miner_en_len = session_en_len + en2_len;
    if (miner_en_len == 0 || miner_en_len > STRATUM_LOCAL_MAX_MINER_EXTRANONCE_LEN) {
        ESP_LOGE(TAG, "Candidate minerExtranonce len %zu outside [1..%d]; dropping job",
                 miner_en_len, STRATUM_LOCAL_MAX_MINER_EXTRANONCE_LEN);
        return ESP_OK;
    }
    size_t total_outs = payout_count + job.template_vout_count;
    if (total_outs == 0) {
        ESP_LOGE(TAG, "MiningJob has template_vout_count == 0 and no miner payout output; dropping job");
        return ESP_OK;
    }
    size_t delta_compact_size = compact_size_len(total_outs) - compact_size_len(job.template_vout_count);
    size_t added_wu = (miner_en_len + graffiti_len + (payout_count ? payout_len : 0) + delta_compact_size) * BIP141_WITNESS_SCALE_FACTOR;

    if (added_wu > job.coinbase_weight_budget) {
        ESP_LOGE(TAG, "Coinbase additions weight %zu exceeds budget %" PRIu32 "; rejecting job",
                 added_wu, job.coinbase_weight_budget);
        return ESP_OK;
    }

    size_t pfx_len = 4 + 1 + 32 + 4 + compact_size_len(total_ss_len) + head_len;
    if (pfx_len > MAX_COINBASE_PREFIX_LEN) {
        ESP_LOGE(TAG, "Coinbase prefix length %zu exceeds max (%d); dropping job",
                 pfx_len, MAX_COINBASE_PREFIX_LEN);
        return ESP_OK;
    }

    size_t sfx_len = tmpl_graf_len + graffiti_len + tail_len + 4 +
                     compact_size_len(total_outs) +
                     (payout_count ? payout_len : 0) +
                     job.template_vouts_len + 4;
    if (sfx_len > MAX_COINBASE_SUFFIX_LEN) {
        ESP_LOGE(TAG, "Coinbase suffix length %zu exceeds max (%d); dropping job",
                 sfx_len, MAX_COINBASE_SUFFIX_LEN);
        return ESP_OK;
    }

    bool is_initial_activation = !conn->has_received_job;
    bool is_clean = is_initial_activation || (memcmp(conn->last_prev_hash, job.prev_hash, 32) != 0);

    pthread_mutex_lock(&s_local_conn_mutex);
    if (!is_clean && is_active_job_id(conn->active_job_ids, conn->active_job_ids_count, job.job_id)) {
        pthread_mutex_unlock(&s_local_conn_mutex);
        ESP_LOGW(TAG, "Ignoring duplicate Local Job %" PRIu32, job.job_id);
        return ESP_OK;
    }

    uint8_t slot = pick_free_job_slot(GLOBAL_STATE, conn, pool_idx);
    miner_job_t *mjob = POOL_get_job_slot(GLOBAL_STATE, pool_idx, slot);
    if (!mjob) {
        pthread_mutex_unlock(&s_local_conn_mutex);
        ESP_LOGE(TAG, "Failed to allocate job slot for pool %u", pool_idx);
        return ESP_FAIL;
    }
    if (!miner_job_resize_coinbase_suffix(mjob, sfx_len)) {
        pthread_mutex_unlock(&s_local_conn_mutex);
        ESP_LOGE(TAG, "Failed to resize coinbase suffix to %zu bytes; dropping job", sfx_len);
        return ESP_OK;
    }

    uint8_t *p_buf = mjob->coinbase_prefix;
    uint8_t *s_buf = mjob->coinbase_suffix;
    memset(mjob, 0, sizeof(*mjob));
    mjob->coinbase_prefix = p_buf;
    mjob->coinbase_suffix = s_buf;

    mjob->type = JOB_TYPE_LOCAL;
    mjob->pool_id = (uint8_t)pool_idx;
    mjob->target_id = conn->target_id;
    snprintf(mjob->job_id, sizeof(mjob->job_id), "%" PRIu32, job.job_id);
    mjob->clean_jobs = is_clean;
    mjob->version = job.version;
    mjob->version_mask = job.version_rolling_mask;
    mjob->ntime = job.ntime;
    mjob->nbits = job.nbits;
    memcpy(mjob->pool_target, conn->pool_target, 32);
    mjob->unallocated_reward_sats = (payout_count > 0) ? job.unallocated_sats : 0;
    memcpy(mjob->prev_hash, job.prev_hash, 32);

    mjob->extranonce1_len = (uint8_t)session_en_len;
    memcpy(mjob->extranonce1, conn->session_extranonce, session_en_len);
    mjob->extranonce2_len = (uint8_t)en2_len;
    mjob->miner_graffiti_off = (uint16_t)tmpl_graf_len;
    mjob->miner_graffiti_len = (uint8_t)graffiti_len;

    mjob->merkle_path_count = (uint8_t)job.merkle_path_count;
    if (job.merkle_path && job.merkle_path_count > 0) {
        memcpy(mjob->merkle_path, job.merkle_path, job.merkle_path_count * 32);
    }

    // Build coinbase_prefix:
    // [4B nVersion=coinbaseVersion] || [1B vinCount=1] || [32B prevout null hash] || [4B prevout 0xFFFFFFFF] ||
    // [CompactSize scriptSig_len] || [scriptSigHead]
    if (mjob->coinbase_prefix) {
        uint8_t *pfx = mjob->coinbase_prefix;
        size_t pfx_off = 0;
        uint32_t nVer = job.coinbase_version;
        memcpy(pfx + pfx_off, &nVer, 4);
        pfx_off += 4;
        pfx[pfx_off++] = 0x01; // vinCount = 1
        memset(pfx + pfx_off, 0x00, 32); // null prevout.hash
        pfx_off += 32;
        uint32_t prevout_n = 0xFFFFFFFF;
        memcpy(pfx + pfx_off, &prevout_n, 4);
        pfx_off += 4;
        pfx_off += write_compact_size(pfx + pfx_off, total_ss_len);
        if (head_len > 0 && job.scriptsig_head) {
            memcpy(pfx + pfx_off, job.scriptsig_head, head_len);
            pfx_off += head_len;
        }
        mjob->coinbase_prefix_len = (uint16_t)pfx_off;
    } else {
        mjob->coinbase_prefix_len = 0;
    }

    // Build coinbase_suffix:
    // [template_graffiti] || [miner_graffiti] || [scriptSigTail] || [4B coinbaseSequence] || [CompactSize voutCount] || [miner_vouts] || [template_vouts] || [4B coinbaseLockTime]
    if (mjob->coinbase_suffix) {
        uint8_t *sfx = mjob->coinbase_suffix;
        size_t sfx_off = 0;
        if (tmpl_graf_len > 0 && job.template_graffiti) {
            memcpy(sfx + sfx_off, job.template_graffiti, tmpl_graf_len);
            sfx_off += tmpl_graf_len;
        }
        if (graffiti_len > 0) {
            memcpy(sfx + sfx_off, graffiti, graffiti_len);
            sfx_off += graffiti_len;
        }
        if (tail_len > 0 && job.scriptsig_tail) {
            memcpy(sfx + sfx_off, job.scriptsig_tail, tail_len);
            sfx_off += tail_len;
        }
        uint32_t nSeq = job.coinbase_sequence;
        memcpy(sfx + sfx_off, &nSeq, 4);
        sfx_off += 4;

        size_t total_outs = payout_count + job.template_vout_count;
        sfx_off += write_compact_size(sfx + sfx_off, total_outs);

        size_t vouts_off = sfx_off;
        if (payout_count > 0 && payout_len > 0) {
            memcpy(sfx + sfx_off, payout_buf, payout_len);
            sfx_off += payout_len;
        }
        mjob->miner_vouts_off = (uint16_t)vouts_off;
        mjob->miner_vouts_len = (uint16_t)(payout_count > 0 ? payout_len : 0);
        mjob->miner_vout_count = (uint16_t)payout_count;

        if (job.template_vouts && job.template_vouts_len > 0) {
            memcpy(sfx + sfx_off, job.template_vouts, job.template_vouts_len);
            sfx_off += job.template_vouts_len;
        }

        uint32_t nLock = job.coinbase_locktime;
        memcpy(sfx + sfx_off, &nLock, 4);
        sfx_off += 4;

        mjob->coinbase_suffix_len = (uint32_t)sfx_off;
    } else {
        mjob->coinbase_suffix_len = 0;
    }

    if (is_clean) {
        clear_active_job_ids(conn->active_job_ids, &conn->active_job_ids_count);
    }
    (void)add_active_job_id(conn->active_job_ids, &conn->active_job_ids_count, job.job_id);
    conn->job_slot_idx = (slot + 1) % MINER_JOB_POOL_SIZE;
    pthread_mutex_unlock(&s_local_conn_mutex);

    conn->last_job_frame_len = 0;
    memcpy(conn->last_prev_hash, job.prev_hash, 32);
    conn->has_received_job = true;

    POOL_notify_work_received(GLOBAL_STATE, pool_idx);
    bool is_active_pool = stratum_check_primary_handover(GLOBAL_STATE, pool_idx);
    if (GLOBAL_STATE->SYSTEM_MODULE.pool_sessions[pool_idx].pool_difficulty == 0.0) {
        POOL_set_difficulty(GLOBAL_STATE, pool_idx, target_to_diff(conn->pool_target));
    }
    if (is_active_pool) {
        conn->last_notified_slot = slot;
        conn->has_notified_slot = true;
        if (job.height > 0) {
            GLOBAL_STATE->block_height = (int)job.height;
        }
        SYSTEM_notify_new_ntime(GLOBAL_STATE, job.ntime);
        if (GLOBAL_STATE->create_jobs_task_handle) {
            xTaskNotify(GLOBAL_STATE->create_jobs_task_handle,
                        POOL_encode_job_notification(pool_idx, slot),
                        eSetValueWithOverwrite);
        }
    }

    ESP_LOGI(TAG, "Activated Local Job %s (targetId: %" PRIu8 ", diff: %.2f, clean: %d, height: %" PRIu32 ", outs: %zu)",
             mjob->job_id, mjob->target_id, target_to_diff(mjob->pool_target), mjob->clean_jobs, job.height,
             payout_count + job.template_vout_count);

    conn->last_job_time_us = esp_timer_get_time();
    return ESP_OK;
}

static esp_err_t handle_share_response(GlobalState *GLOBAL_STATE, uint16_t pool_idx, const uint8_t *rx_buf, size_t rx_len)
{
    stratum_local_share_resp_t resp;
    esp_err_t err = stratum_local_decode_share_response(rx_buf, rx_len, &resp);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to decode ShareResponse: %s", esp_err_to_name(err));
        return ESP_FAIL;
    }

    float response_time_ms = POOL_timing_calculate_ms(GLOBAL_STATE, pool_idx, resp.share_id, esp_timer_get_time());

    if (resp.status == STRATUM_LOCAL_SHARE_ACCEPTED) {
        if (response_time_ms >= 0) {
            POOL_record_response_time(GLOBAL_STATE, pool_idx, response_time_ms, 1);
            ESP_LOGI(TAG, "Share ACCEPTED (share: %" PRIu8 ", job: %" PRIu32 ", %.1f ms)",
                     resp.share_id, resp.job_id, response_time_ms);
        } else {
            ESP_LOGI(TAG, "Share ACCEPTED (share: %" PRIu8 ", job: %" PRIu32 ")",
                     resp.share_id, resp.job_id);
        }
        POOL_notify_accepted_share(GLOBAL_STATE, pool_idx);
        if (resp.block_found) {
            GLOBAL_STATE->SYSTEM_MODULE.block_found++;
            GLOBAL_STATE->SYSTEM_MODULE.show_new_block = true;
            ESP_LOGI(TAG, "SERVER CONFIRMED BLOCK FOUND! (count: %d)", GLOBAL_STATE->SYSTEM_MODULE.block_found);
        }
    } else {
        char reason[129];
        if (resp.reason[0] != '\0') {
            strlcpy(reason, resp.reason, sizeof(reason));
        } else {
            strlcpy(reason, (resp.status == STRATUM_LOCAL_SHARE_STALE) ? "stale-share" : "Share rejected", sizeof(reason));
        }
        const char *status_str = (resp.status == STRATUM_LOCAL_SHARE_STALE) ? "STALE" : "REJECTED";
        if (response_time_ms >= 0) {
            POOL_record_response_time(GLOBAL_STATE, pool_idx, response_time_ms, 1);
            ESP_LOGW(TAG, "Share %s (share: %" PRIu8 ", status: %u, reason: %s, %.1f ms)",
                     status_str, resp.share_id, resp.status, reason, response_time_ms);
        } else {
            ESP_LOGW(TAG, "Share %s (share: %" PRIu8 ", status: %u, reason: %s)",
                     status_str, resp.share_id, resp.status, reason);
        }
        POOL_notify_rejected_share(GLOBAL_STATE, pool_idx, reason);
    }
    return ESP_OK;
}

static esp_err_t handle_set_target(GlobalState *GLOBAL_STATE, stratum_local_conn_t *conn, uint16_t pool_idx,
                                   const uint8_t *rx_buf, size_t rx_len)
{
    stratum_local_set_target_t target_msg;
    esp_err_t err = stratum_local_decode_set_target(rx_buf, rx_len, &target_msg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to decode SetTarget: %s", esp_err_to_name(err));
        return ESP_FAIL;
    }

    double pdiff = target_to_diff(target_msg.target);
    if (pdiff < MIN_POOL_DIFFICULTY || pdiff > MAX_POOL_DIFFICULTY) {
        ESP_LOGW(TAG, "Ignoring out-of-range Stratum Local target diff: %g", pdiff);
        return ESP_OK;
    }

    if (conn) {
        bool target_changed = !conn->has_target ||
                              conn->target_id != target_msg.target_id ||
                              memcmp(conn->pool_target, target_msg.target, 32) != 0;
        memcpy(conn->pool_target, target_msg.target, 32);
        conn->target_id = target_msg.target_id;
        conn->has_target = true;
        POOL_set_difficulty(GLOBAL_STATE, pool_idx, pdiff);
        ESP_LOGI(TAG, "Set pool difficulty: %g (targetId: %" PRIu8 ")", pdiff, target_msg.target_id);

        if (!conn->has_received_job) {
            if (conn->registered && conn->last_job_frame && conn->last_job_frame_len > 0) {
                return handle_mining_job(GLOBAL_STATE, conn, pool_idx,
                                         conn->last_job_frame, conn->last_job_frame_len);
            }
            return ESP_OK;
        }

        if (target_changed && conn->registered) {
            pthread_mutex_lock(&s_local_conn_mutex);
            uint8_t prev_slot = (uint8_t)((conn->job_slot_idx + MINER_JOB_POOL_SIZE - 1) % MINER_JOB_POOL_SIZE);
            const miner_job_t *prev = POOL_get_job_slot(GLOBAL_STATE, pool_idx, prev_slot);
            if (!prev || prev->coinbase_prefix_len == 0) {
                pthread_mutex_unlock(&s_local_conn_mutex);
                return ESP_OK;
            }

            uint8_t slot = pick_free_job_slot(GLOBAL_STATE, conn, pool_idx);
            miner_job_t *mjob = POOL_get_job_slot(GLOBAL_STATE, pool_idx, slot);
            if (!mjob || mjob == prev) {
                pthread_mutex_unlock(&s_local_conn_mutex);
                return ESP_OK;
            }
            if (!miner_job_resize_coinbase_suffix(mjob, prev->coinbase_suffix_len)) {
                pthread_mutex_unlock(&s_local_conn_mutex);
                ESP_LOGE(TAG, "Failed to resize coinbase suffix to %" PRIu32 " bytes on retarget", prev->coinbase_suffix_len);
                return ESP_ERR_NO_MEM;
            }

            uint8_t *p_buf = mjob->coinbase_prefix;
            uint8_t *s_buf = mjob->coinbase_suffix;
            *mjob = *prev;
            mjob->coinbase_prefix = p_buf;
            mjob->coinbase_suffix = s_buf;
            if (p_buf && prev->coinbase_prefix && prev->coinbase_prefix_len > 0) {
                memcpy(p_buf, prev->coinbase_prefix, prev->coinbase_prefix_len);
            }
            if (s_buf && prev->coinbase_suffix && prev->coinbase_suffix_len > 0) {
                memcpy(s_buf, prev->coinbase_suffix, prev->coinbase_suffix_len);
            }
            mjob->target_id = conn->target_id;
            memcpy(mjob->pool_target, conn->pool_target, 32);
            mjob->clean_jobs = false;

            conn->job_slot_idx = (slot + 1) % MINER_JOB_POOL_SIZE;
            pthread_mutex_unlock(&s_local_conn_mutex);

            bool is_active_pool = stratum_check_primary_handover(GLOBAL_STATE, pool_idx);
            if (is_active_pool) {
                conn->last_notified_slot = slot;
                conn->has_notified_slot = true;
                if (GLOBAL_STATE->create_jobs_task_handle) {
                    xTaskNotify(GLOBAL_STATE->create_jobs_task_handle,
                                POOL_encode_job_notification(pool_idx, slot),
                                eSetValueWithOverwrite);
                }
            }
            ESP_LOGI(TAG, "Retargeted Local Job %s (targetId: %" PRIu8 ", diff: %.2f)",
                     mjob->job_id, mjob->target_id, pdiff);
        }
    }
    return ESP_OK;
}

int stratum_local_submit_share(GlobalState *GLOBAL_STATE, const asic_job_t *active_job,
                               uint32_t nonce, uint32_t rolled_version, uint64_t *sent_time_us)
{
    if (!GLOBAL_STATE || !active_job || active_job->pool_id >= MAX_POOLS ||
        !active_job->job_id[0] || !active_job->extranonce2[0]) {
        return -1;
    }

    pthread_mutex_lock(&s_local_conn_mutex);
    stratum_local_conn_t *conn = s_local_conns[active_job->pool_id];
    if (!conn || !conn->transport || !conn->registered) {
        pthread_mutex_unlock(&s_local_conn_mutex);
        return -1;
    }

    uint32_t job_id = (uint32_t)strtoul(active_job->job_id, NULL, 10);
    if (!is_active_job_id(conn->active_job_ids, conn->active_job_ids_count, job_id)) {
        pthread_mutex_unlock(&s_local_conn_mutex);
        ESP_LOGW(TAG, "Dropping stale share for job %" PRIu32 " (not in active jobs)", job_id);
        return -1;
    }
    uint8_t en2_bin[ASIC_JOB_EXTRANONCE2_SIZE];
    size_t en2_len = strlen(active_job->extranonce2) / 2;
    if (en2_len > sizeof(en2_bin)) {
        pthread_mutex_unlock(&s_local_conn_mutex);
        return -1;
    }
    hex2bin(active_job->extranonce2, en2_bin, en2_len);

    const miner_job_t *job_slot = NULL;
    for (size_t step = 0; step < MINER_JOB_POOL_SIZE; step++) {
        size_t idx = (conn->job_slot_idx + MINER_JOB_POOL_SIZE - 1 - step) % MINER_JOB_POOL_SIZE;
        const miner_job_t *slot = POOL_get_job_slot(GLOBAL_STATE, active_job->pool_id, idx);
        if (slot && strcmp(slot->job_id, active_job->job_id) == 0) {
            job_slot = slot;
            break;
        }
    }
    if (!job_slot || job_slot->coinbase_prefix_len == 0) {
        pthread_mutex_unlock(&s_local_conn_mutex);
        ESP_LOGW(TAG, "Dropping share for job %" PRIu32 " (coinbase no longer reconstructible)", job_id);
        return -1;
    }

    size_t graffiti_len = job_slot->miner_graffiti_len;
    const uint8_t *miner_graffiti = NULL;
    if (graffiti_len > 0) {
        if (!job_slot->coinbase_suffix ||
            (size_t)job_slot->miner_graffiti_off + graffiti_len > job_slot->coinbase_suffix_len) {
            pthread_mutex_unlock(&s_local_conn_mutex);
            ESP_LOGW(TAG, "Dropping share for job %" PRIu32 " (invalid graffiti slice)", job_id);
            return -1;
        }
        miner_graffiti = job_slot->coinbase_suffix + job_slot->miner_graffiti_off;
    }

    uint16_t payout_count = job_slot->miner_vout_count;
    size_t payout_len = job_slot->miner_vouts_len;
    const uint8_t *miner_vouts = NULL;
    if (payout_count > 0 && payout_len > 0) {
        if (!job_slot->coinbase_suffix ||
            (size_t)job_slot->miner_vouts_off + payout_len > job_slot->coinbase_suffix_len) {
            pthread_mutex_unlock(&s_local_conn_mutex);
            ESP_LOGW(TAG, "Dropping share for job %" PRIu32 " (invalid payout slice)", job_id);
            return -1;
        }
        miner_vouts = job_slot->coinbase_suffix + job_slot->miner_vouts_off;
    }

    uint8_t miner_en[ASIC_JOB_EXTRANONCE2_SIZE + 32];
    size_t session_en_len = conn->session_extranonce_len;
    if (session_en_len + en2_len > sizeof(miner_en)) {
        pthread_mutex_unlock(&s_local_conn_mutex);
        return -1;
    }
    memcpy(miner_en, conn->session_extranonce, session_en_len);
    memcpy(miner_en + session_en_len, en2_bin, en2_len);
    size_t miner_en_len = session_en_len + en2_len;

    // Restate the exact weight of the coinbase this share builds, including the
    // base coinbase the server published and the 32-byte witness reserved value.
    // The job suffix carries a payout output only when the job left
    // unallocatedSats for it, so this never counts a vout the share omits.
    const uint32_t coinbase_weight_need = stratum_local_coinbase_weight(
        (size_t)job_slot->coinbase_prefix_len + miner_en_len + job_slot->coinbase_suffix_len);

    stratum_local_submit_share_t share = {
        .share_id = ++conn->share_id,
        .target_id = active_job->target_id,
        .job_id = job_id,
        .nonce = nonce,
        .ntime = active_job->ntime,
        .version = rolled_version,
        .miner_extranonce = miner_en,
        .miner_extranonce_len = miner_en_len,
        .miner_vout_count = payout_count,
        .miner_graffiti = miner_graffiti,
        .miner_graffiti_len = graffiti_len,
        .miner_vouts = miner_vouts,
        .miner_vouts_len = payout_len,
        .coinbase_weight_need = coinbase_weight_need
    };

    uint8_t tx_buf[512] __attribute__((aligned(8)));
    size_t enc_len = stratum_local_encode_submit_share(&share, tx_buf, sizeof(tx_buf));
    if (enc_len == 0) {
        pthread_mutex_unlock(&s_local_conn_mutex);
        ESP_LOGE(TAG, "Failed to encode SubmitShare");
        return -1;
    }

    ESP_LOGI(TAG, "Submitting share %" PRIu8 " for job %" PRIu32 " (targetId: %" PRIu8 ", minerExtranonce len: %zu [session: %zu + en2: %zu], reward: %" PRIu64 " sats, miner vouts: %" PRIu16 ", %zu bytes, graffiti: %zu bytes, need: %" PRIu32 " WU)",
             share.share_id, share.job_id, share.target_id, share.miner_extranonce_len, session_en_len, en2_len,
             active_job->unallocated_reward_sats, share.miner_vout_count, share.miner_vouts_len,
             share.miner_graffiti_len, share.coinbase_weight_need);

    uint64_t now_us = esp_timer_get_time();
    POOL_timing_record(GLOBAL_STATE, active_job->pool_id, share.share_id, now_us);

    esp_err_t err = capnp_write_frame(conn->transport, tx_buf, enc_len);
    if (err != ESP_OK) {
        POOL_timing_record(GLOBAL_STATE, active_job->pool_id, share.share_id, 0);
        pthread_mutex_unlock(&s_local_conn_mutex);
        ESP_LOGW(TAG, "Failed to write SubmitShare frame: %s", esp_err_to_name(err));
        return -1;
    }

    if (sent_time_us) *sent_time_us = now_us;

    POOL_notify_submitted_share(GLOBAL_STATE, active_job->pool_id);
    pthread_mutex_unlock(&s_local_conn_mutex);
    return 0;
}

esp_err_t stratum_local_run(GlobalState *GLOBAL_STATE, uint16_t pool_idx, const stratum_connection_info_t *addr)
{
    if (!GLOBAL_STATE || !addr || pool_idx >= MAX_POOLS) return ESP_ERR_INVALID_ARG;
    PoolConfig *pool = &GLOBAL_STATE->SYSTEM_MODULE.pools[pool_idx];

    char stratum_url[256] = {0};
    char username[256] = {0};
    SYSTEM_pool_config_lock();
    if (pool->url) strlcpy(stratum_url, pool->url, sizeof(stratum_url));
    if (pool->user) strlcpy(username, pool->user, sizeof(username));
    uint16_t port = pool->port;
    tls_mode tls = (tls_mode)pool->tls;
    char *cert_copy = (tls == CUSTOM_CRT && pool->cert) ? strdup(pool->cert) : NULL;
    SYSTEM_pool_config_unlock();

    if (stratum_url[0] == '\0' || port == 0) {
        free(cert_copy);
        return ESP_ERR_INVALID_ARG;
    }

    if (tls == CUSTOM_CRT && (!cert_copy || cert_copy[0] == '\0')) {
        free(cert_copy);
        stratum_set_pool_error(GLOBAL_STATE, pool_idx, "No TLS cert");
        return ESP_ERR_INVALID_ARG;
    }

    bool bare_ipv6 = strchr(stratum_url, ':') && stratum_url[0] != '[';
    ESP_LOGI(TAG, "Starting Stratum Local client for pool %u (%s%s%s:%u)",
             pool_idx, bare_ipv6 ? "[" : "", stratum_url, bare_ipv6 ? "]" : "", port);

    if (s_local_conns[pool_idx] != NULL) {
        stratum_local_close_connection(GLOBAL_STATE, pool_idx);
    }

    esp_err_t run_result = ESP_OK;
    uint8_t *rx_buf = NULL;
    esp_transport_handle_t transport = NULL;

    stratum_local_conn_t *conn = calloc(1, sizeof(stratum_local_conn_t));
    if (!conn) {
        ESP_LOGE(TAG, "Failed to allocate stratum_local_conn");
        stratum_set_pool_error(GLOBAL_STATE, pool_idx, "No memory");
        run_result = ESP_ERR_NO_MEM;
        goto cleanup;
    }

    pthread_mutex_lock(&s_local_conn_mutex);
    s_local_conns[pool_idx] = conn;
    pthread_mutex_unlock(&s_local_conn_mutex);

    stratum_connection_info_t conn_info = *addr;

    transport = stratum_local_transport_init(tls, cert_copy);
    if (!transport) {
        stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Transport init failed");
        run_result = ESP_ERR_NO_MEM;
        goto cleanup;
    }

    char tls_host[INET6_ADDRSTRLEN + 16];
    if (tls != DISABLED) {
        esp_transport_ssl_set_common_name(transport, stratum_socket_strip_brackets(stratum_url, tls_host, sizeof(tls_host)));
    }

    POOL_set_connection_info(GLOBAL_STATE, pool_idx, "Connecting...");

    esp_err_t conn_ret = stratum_socket_connect_async(transport, conn_info.host_ip, port,
                                                      TRANSPORT_TIMEOUT_MS, stratum_reconnect_requested);
    if (conn_ret != ESP_OK) {
        if (conn_ret == ESP_ERR_INVALID_STATE) {
            ESP_LOGI(TAG, "Reconnect requested during connection attempt, aborting");
            run_result = ESP_ERR_INVALID_STATE;
        } else {
            stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Connection failed");
            run_result = ESP_FAIL;
        }
        esp_transport_close(transport);
        esp_transport_destroy(transport);
        goto cleanup;
    }

    stratum_socket_set_options(transport);

    pthread_mutex_lock(&s_local_conn_mutex);
    conn->transport = transport;
    pthread_mutex_unlock(&s_local_conn_mutex);

    size_t rx_buf_cap = 0;

    POOL_set_connection_info(GLOBAL_STATE, pool_idx, "Registering...");

    esp_err_t err = send_registration(transport, GLOBAL_STATE, username);
    if (err != ESP_OK) {
        stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Connection lost");
        run_result = ESP_FAIL;
        goto cleanup;
    }

    // Await RegisterResponse
    size_t rx_len = 0;
    err = capnp_read_frame_dynamic(transport, &rx_buf, &rx_buf_cap, CAPNP_MAX_FRAME_SIZE, TRANSPORT_TIMEOUT_MS, &rx_len);
    if (err != ESP_OK) {
        if (stratum_reconnect_requested()) {
            ESP_LOGI(TAG, "Reconnect requested while awaiting RegisterResponse");
            run_result = ESP_OK;
        } else {
            ESP_LOGE(TAG, "Failed to receive RegisterResponse: %s", esp_err_to_name(err));
            stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Reg timeout");
            run_result = ESP_FAIL;
        }
        goto cleanup;
    }

    if (stratum_local_get_msg_type(rx_buf, rx_len) != STRATUM_LOCAL_MSG_REGISTER_RESPONSE) {
        ESP_LOGE(TAG, "Unexpected message type %d while awaiting RegisterResponse",
                 stratum_local_get_msg_type(rx_buf, rx_len));
        stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Protocol mismatch");
        run_result = ESP_FAIL;
        goto cleanup;
    }

    stratum_local_register_resp_t reg_resp = {0};
    err = stratum_local_decode_register_response(rx_buf, rx_len, &reg_resp);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to decode RegisterResponse: %s", esp_err_to_name(err));
        stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Reg decode error");
        run_result = ESP_FAIL;
        goto cleanup;
    }
    if (reg_resp.status != STRATUM_LOCAL_REG_ACCEPTED) {
        const char *reason = reg_resp.reject_reason[0] ? reg_resp.reject_reason : "Admission rejected";
        ESP_LOGE(TAG, "Registration rejected: status %u (%s)", reg_resp.status, reason);
        stratum_set_pool_error(GLOBAL_STATE, pool_idx,
                               (reg_resp.status == STRATUM_LOCAL_REG_UNAUTHORIZED)
                                   ? "Unauthorized" : "Reg rejected");
        run_result = ESP_FAIL;
        goto cleanup;
    }

    memcpy(conn->session_extranonce, reg_resp.session_extranonce, reg_resp.session_extranonce_len);
    conn->session_extranonce_len = reg_resp.session_extranonce_len;
    conn->registered = true;
    conn->last_job_time_us = esp_timer_get_time();

    const char *protocol = (conn_info.addr_family == AF_INET6) ? "IPv6" : "IPv4";
    const char *tls_status = (tls == BUNDLED_CRT) ? " (TLS)" : (tls == CUSTOM_CRT) ? " (TLS Cert)" : "";
    char conn_str[64];
    snprintf(conn_str, sizeof(conn_str), "%s%s", protocol, tls_status);
    POOL_set_connection_info(GLOBAL_STATE, pool_idx, conn_str);

    if (reg_resp.server_identity[0] != '\0') {
        POOL_set_banner(GLOBAL_STATE, pool_idx, reg_resp.server_identity);
    } else if (reg_resp.server_agent[0] != '\0') {
        POOL_set_banner(GLOBAL_STATE, pool_idx, reg_resp.server_agent);
    } else {
        POOL_set_banner(GLOBAL_STATE, pool_idx, "");
    }
    POOL_set_network_magic(GLOBAL_STATE, pool_idx, reg_resp.network_magic);
    ESP_LOGI(TAG, "Registered successfully! serverIdentity: %s, serverAgent: %s, magic: 0x%08" PRIx32 ", sessionExtranonce len: %zu",
             reg_resp.server_identity[0] ? reg_resp.server_identity : "none",
             reg_resp.server_agent[0] ? reg_resp.server_agent : "unknown",
             reg_resp.network_magic, conn->session_extranonce_len);

    // Main frame loop
    while (1) {
        if (stratum_reconnect_requested()) {
            ESP_LOGI(TAG, "Reconnect requested");
            run_result = ESP_OK;
            break;
        }

        if (GLOBAL_STATE->SYSTEM_MODULE.mining_paused || GLOBAL_STATE->SYSTEM_MODULE.hardware_fault) {
            ESP_LOGI(TAG, "Mining paused, disconnecting from Stratum Local pool");
            run_result = ESP_OK;
            break;
        }

        if (!wifi_is_connected()) {
            ESP_LOGI(TAG, "WiFi disconnected");
            run_result = ESP_FAIL;
            break;
        }

        if (conn->last_job_time_us > 0 &&
            (esp_timer_get_time() - conn->last_job_time_us) > STRATUM_LOCAL_JOB_WATCHDOG_TIMEOUT_US) {
            ESP_LOGW(TAG, "Job watchdog timeout (no new jobs in 60s), reconnecting...");
            stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Job timeout");
            run_result = ESP_FAIL;
            break;
        }

        rx_len = 0;
        err = capnp_read_frame_dynamic(transport, &rx_buf, &rx_buf_cap, CAPNP_MAX_FRAME_SIZE, TRANSPORT_TIMEOUT_MS, &rx_len);
        if (err == ESP_ERR_TIMEOUT) {
            if (stratum_reconnect_requested()) {
                ESP_LOGI(TAG, "Reconnect requested");
                run_result = ESP_OK;
                break;
            }
            continue;
        }

        if (err != ESP_OK) {
            if (stratum_reconnect_requested()) {
                ESP_LOGI(TAG, "Reconnect requested during read");
                run_result = ESP_OK;
            } else {
                ESP_LOGW(TAG, "Connection lost or read error: %s", esp_err_to_name(err));
                stratum_set_pool_error(GLOBAL_STATE, pool_idx, "Connection lost");
                run_result = ESP_FAIL;
            }
            break;
        }

        stratum_local_msg_type_t msg_type = stratum_local_get_msg_type(rx_buf, rx_len);
        switch (msg_type) {
            case STRATUM_LOCAL_MSG_MINING_JOB:
                err = handle_mining_job(GLOBAL_STATE, conn, pool_idx, rx_buf, rx_len);
                if (err != ESP_OK) run_result = err;
                break;

            case STRATUM_LOCAL_MSG_SHARE_RESPONSE:
                handle_share_response(GLOBAL_STATE, pool_idx, rx_buf, rx_len);
                break;

            case STRATUM_LOCAL_MSG_SET_TARGET:
                err = handle_set_target(GLOBAL_STATE, conn, pool_idx, rx_buf, rx_len);
                if (err != ESP_OK) run_result = err;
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

cleanup:
    free(rx_buf);
    stratum_local_close_connection(GLOBAL_STATE, pool_idx);
    free(cert_copy);
    return run_result;
}

const stratum_driver_t g_stratum_local_driver = {
    .protocol = STRATUM_PROTOCOL_LOCAL,
    .name = "Stratum Local",
    .run = stratum_local_run,
    .close_connection = stratum_local_close_connection,
    .abort_connection = stratum_local_abort_connection,
    .submit_share = stratum_local_submit_share,
};
