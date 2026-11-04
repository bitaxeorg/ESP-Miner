#include <inttypes.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include "cJSON.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_check.h"
#include "esp_attr.h"
#include "esp_partition.h"
#include "esp_image_format.h"
#include "esp_ota_ops.h"

#include "driver/gpio.h"
#include "esp_app_desc.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"

#include "global_state.h"
#include "system.h"
#include "connect.h"
#include "nvs_config.h"
#include "display.h"
#include "input.h"
#include "screen.h"
#include "vcore.h"
#include "thermal.h"
#include "utils.h"
#include "self_test.h"
#include "filesystem.h"
#include "embedded_web_ui.h"
#include "hashrate_monitor_task.h"
#include "coinbase_decoder.h"
#include "sv2_protocol.h"
#include "asic.h"

#define NVS_COUNTER_UPDATE_INTERVAL_MS 60 * 60 * 1000  // Update NVS once per hour
#define NOINIT_SENTINEL_VALUE 0x4C4F4732       // "LOG2" in hex

typedef struct
{
    uint64_t total_uptime;            // Total uptime in seconds
    uint64_t cumulative_hashes_high;  // High 64 bits of 128-bit cumulative hash count
    uint64_t cumulative_hashes_low;   // Low 64 bits of 128-bit cumulative hash count
    uint32_t sentinel;                // Magic value to detect valid noinit data
} NoinitState;    

__NOINIT_ATTR static NoinitState noinit_state; // Noinit state survives soft reboots but is lost on power cycle
static uint64_t last_update_time_ms;
static uint64_t last_nvs_write_time_ms;
static uint64_t total_uptime_at_system_start;

static const char * TAG = "system";

//local function prototypes
static esp_err_t ensure_overheat_mode_config();

static void parse_pool_config_json(const char *json_str, PoolConfig *cfg, int index) {
    // Set default values first
    cfg->protocol = STRATUM_PROTOCOL_V1;
    cfg->url = strdup(index == 0 ? CONFIG_STRATUM_URL : "");
    cfg->port = index == 0 ? CONFIG_STRATUM_PORT : 3333;
    cfg->user = strdup(index == 0 ? CONFIG_STRATUM_USER : "");
    cfg->pass = strdup(index == 0 ? CONFIG_STRATUM_PW : "x");
    cfg->difficulty = index == 0 ? CONFIG_STRATUM_DIFFICULTY : 0;
#ifdef CONFIG_STRATUM_EXTRANONCE_SUBSCRIBE
    cfg->extranonce_subscribe = true;
#else
    cfg->extranonce_subscribe = false;
#endif
    cfg->tls = index == 0 ? CONFIG_STRATUM_TLS : 0;
    cfg->cert = strdup("");
    cfg->decode_coinbase_tx = true;
    cfg->share_warning = true;
    cfg->sv2_channel_type = SV2_CHANNEL_EXTENDED;
    cfg->sv2_authority_pubkey = strdup("");
    cfg->sv2_require_auth = false;
    cfg->graffiti = strdup("");
    cfg->payout_address = strdup("");

    if (!json_str || strlen(json_str) == 0) {
        return;
    }

    cJSON *root = cJSON_Parse(json_str);
    if (!root) {
        return;
    }

    cJSON *item;

    item = cJSON_GetObjectItem(root, "stratumProtocol");
    if (item && cJSON_IsString(item)) {
        stratum_protocol_t p = stratum_protocol_from_string(item->valuestring);
        if (p != STRATUM_PROTOCOL_UNKNOWN) cfg->protocol = p;
    }

    item = cJSON_GetObjectItem(root, "stratumURL");
    if (item && cJSON_IsString(item)) {
        const char *u = item->valuestring;
        const char *local_tls = "stratum-local+tls://";
        const char *local_tcp = "stratum-local://";
        const char *s_tcp = "stratum+tcp://";
        const char *s_tls = "stratum+tls://";
        if (strncasecmp(u, local_tls, strlen(local_tls)) == 0) {
            u += strlen(local_tls);
            cfg->protocol = STRATUM_PROTOCOL_LOCAL;
            if (cfg->tls == DISABLED) cfg->tls = BUNDLED_CRT;
        } else if (strncasecmp(u, local_tcp, strlen(local_tcp)) == 0) {
            u += strlen(local_tcp);
            cfg->protocol = STRATUM_PROTOCOL_LOCAL;
        } else if (strncasecmp(u, s_tcp, strlen(s_tcp)) == 0) {
            u += strlen(s_tcp);
            cfg->protocol = STRATUM_PROTOCOL_V1;
        } else if (strncasecmp(u, s_tls, strlen(s_tls)) == 0) {
            u += strlen(s_tls);
            cfg->protocol = STRATUM_PROTOCOL_V1;
            if (cfg->tls == DISABLED) cfg->tls = BUNDLED_CRT;
        }
        free(cfg->url);
        cfg->url = strdup(u);
    }

    item = cJSON_GetObjectItem(root, "stratumPort");
    if (item && cJSON_IsNumber(item)) {
        cfg->port = item->valueint;
    }
    if (cfg->port == 0) {
        if (cfg->protocol == STRATUM_PROTOCOL_LOCAL) {
            cfg->port = (cfg->tls != DISABLED) ? 4332 : 3332;
        } else {
            cfg->port = 3333;
        }
    }

    item = cJSON_GetObjectItem(root, "stratumUser");
    if (item && cJSON_IsString(item)) {
        free(cfg->user);
        cfg->user = strdup(item->valuestring);
    }

    item = cJSON_GetObjectItem(root, "stratumPassword");
    if (item && cJSON_IsString(item)) {
        free(cfg->pass);
        cfg->pass = strdup(item->valuestring);
    }

    item = cJSON_GetObjectItem(root, "stratumSuggestedDifficulty");
    if (item && cJSON_IsNumber(item)) {
        cfg->difficulty = item->valueint;
    }

    item = cJSON_GetObjectItem(root, "stratumExtranonceSubscribe");
    if (item && (cJSON_IsBool(item) || cJSON_IsNumber(item))) {
        cfg->extranonce_subscribe = cJSON_IsTrue(item) || (cJSON_IsNumber(item) && item->valueint != 0);
    }

    item = cJSON_GetObjectItem(root, "stratumTLS");
    if (item && cJSON_IsNumber(item)) {
        cfg->tls = item->valueint;
    }

    item = cJSON_GetObjectItem(root, "stratumCert");
    if (item && cJSON_IsString(item)) {
        free(cfg->cert);
        cfg->cert = strdup(item->valuestring);
    }

    item = cJSON_GetObjectItem(root, "stratumDecodeCoinbase");
    if (item && (cJSON_IsBool(item) || cJSON_IsNumber(item))) {
        cfg->decode_coinbase_tx = cJSON_IsTrue(item) || (cJSON_IsNumber(item) && item->valueint != 0);
    }

    item = cJSON_GetObjectItem(root, "stratumShareWarning");
    if (item && (cJSON_IsBool(item) || cJSON_IsNumber(item))) {
        cfg->share_warning = cJSON_IsTrue(item) || (cJSON_IsNumber(item) && item->valueint != 0);
    }

    item = cJSON_GetObjectItem(root, "stratumV2ChannelType");
    if (item && cJSON_IsString(item)) {
        sv2_channel_type_t t = sv2_channel_type_from_string(item->valuestring);
        if (t != SV2_CHANNEL_UNKNOWN) cfg->sv2_channel_type = t;
    }

    item = cJSON_GetObjectItem(root, "stratumV2AuthorityPubkey");
    if (item && cJSON_IsString(item)) {
        free(cfg->sv2_authority_pubkey);
        cfg->sv2_authority_pubkey = strdup(item->valuestring);
    }

    item = cJSON_GetObjectItem(root, "stratumV2RequireAuth");
    if (item && (cJSON_IsBool(item) || cJSON_IsNumber(item))) {
        cfg->sv2_require_auth = cJSON_IsTrue(item) || (cJSON_IsNumber(item) && item->valueint != 0);
    }

    item = cJSON_GetObjectItem(root, "graffiti");
    if (item && cJSON_IsString(item)) {
        free(cfg->graffiti);
        cfg->graffiti = strdup(item->valuestring);
    }

    item = cJSON_GetObjectItem(root, "payoutAddress");
    if (item && cJSON_IsString(item)) {
        free(cfg->payout_address);
        cfg->payout_address = strdup(item->valuestring);
    }

    cJSON_Delete(root);
}

void SYSTEM_check_firmware_migration(void)
{
    const esp_app_desc_t *app_desc = esp_app_get_description();
    char current_fp[80];
    snprintf(current_fp, sizeof(current_fp), "%s_%s_%s", app_desc->version, app_desc->date, app_desc->time);

    char *last_fw_fp = nvs_config_get_string(NVS_CONFIG_LAST_FW_FINGERPRINT);
    if (!last_fw_fp || strcmp(last_fw_fp, current_fp) != 0) {
        if (nvs_config_get_bool(NVS_CONFIG_USE_CUSTOM_WWW)) {
            ESP_LOGI(TAG, "Firmware build changed (%s -> %s). Resetting custom WWW to default (false).⁠​‌‌​​​‌​​‌‌​‌​​‌​‌‌‌​‌​​​‌‌​​​​‌​‌‌‌‌​​​​‌‌​​‌​‌⁠",
                     (last_fw_fp && strlen(last_fw_fp) > 0) ? last_fw_fp : "none", current_fp);
            nvs_config_set_bool(NVS_CONFIG_USE_CUSTOM_WWW, false);
        }
        nvs_config_set_string(NVS_CONFIG_LAST_FW_FINGERPRINT, current_fp);
    }
    free(last_fw_fp);
}

void SYSTEM_reset_custom_www(void)
{
    nvs_config_set_bool(NVS_CONFIG_USE_CUSTOM_WWW, false);
    nvs_config_set_string(NVS_CONFIG_LAST_FW_FINGERPRINT, "");
}

void SYSTEM_init_system(GlobalState * GLOBAL_STATE)
{
    SystemModule * module = &GLOBAL_STATE->SYSTEM_MODULE;

    module->screen_page = 0;
    module->shares_submitted = 0;
    module->shares_accepted = 0;
    module->shares_rejected = 0;
    module->shares_pending = 0;
    module->best_nonce_diff = nvs_config_get_u64(NVS_CONFIG_BEST_DIFF);
    module->best_session_nonce_diff = 0;
    module->start_time_us = esp_timer_get_time();
    module->lastClockSync = 0;
    module->block_found = 0;
    module->show_new_block = false;

    if (noinit_state.sentinel != NOINIT_SENTINEL_VALUE) {
        noinit_state.sentinel = NOINIT_SENTINEL_VALUE;
        noinit_state.total_uptime = 0;
        noinit_state.cumulative_hashes_high = 0;
        noinit_state.cumulative_hashes_low = 0;
    }

    // Load values from NVS (persist across power cycle)
    uint64_t nvs_total_uptime = nvs_config_get_u64(NVS_CONFIG_TOTAL_UPTIME);
    if (nvs_total_uptime > noinit_state.total_uptime) {
        noinit_state.total_uptime = nvs_total_uptime;
    }
    total_uptime_at_system_start = noinit_state.total_uptime;

    uint64_t nvs_hashes_high = nvs_config_get_u64(NVS_CONFIG_CUMULATIVE_HASHES_HIGH);
    uint64_t nvs_hashes_low = nvs_config_get_u64(NVS_CONFIG_CUMULATIVE_HASHES_LOW);
    if (nvs_hashes_high > noinit_state.cumulative_hashes_high) {
        noinit_state.cumulative_hashes_high = nvs_hashes_high;
        noinit_state.cumulative_hashes_low = nvs_hashes_low;
    } else if (nvs_hashes_high == noinit_state.cumulative_hashes_high &&
               nvs_hashes_low > noinit_state.cumulative_hashes_low) {
        noinit_state.cumulative_hashes_low = nvs_hashes_low;
    }

    // Initialize network address strings
    strcpy(module->ip_addr_str, "");
    strcpy(module->ipv6_addr_str, "");
    strcpy(module->wifi_status, "Initializing...");
    
    // set the pool configurations
    for (int i = 0; i < MAX_POOLS; i++) {
        module->pools[i].url = NULL;
        module->pools[i].user = NULL;
        module->pools[i].pass = NULL;
        module->pools[i].cert = NULL;
        module->pools[i].sv2_authority_pubkey = NULL;
        module->pools[i].graffiti = NULL;
        module->pools[i].payout_address = NULL;
        SYSTEM_load_pool_from_nvs(GLOBAL_STATE, i);
    }

    // load primary and secondary pool index selectors and fallback preference
    SYSTEM_reload_pool_config(GLOBAL_STATE);

    // Initialize pool connection info
    strcpy(module->pool_connection_info, "Not Connected");
    module->primary_pool_error[0] = '\0';
    module->pool_banner[0] = '\0';

    // Initialize overheat_mode
    module->overheat_mode = nvs_config_get_bool(NVS_CONFIG_OVERHEAT_MODE);
    ESP_LOGI(TAG, "Initial overheat_mode value: %d", module->overheat_mode);

    module->mining_paused = false;
    module->pools_unavailable = false;

    //Initialize power_fault fault mode
    module->power_fault = 0;

    // set the best diff string
    suffixString(module->best_nonce_diff, module->best_diff_string, DIFF_STRING_SIZE, 0);
    suffixString(module->best_session_nonce_diff, module->best_session_diff_string, DIFF_STRING_SIZE, 0);

    // Initialize mutexes and job slots
    ASIC_init_job_slots(GLOBAL_STATE);
    pthread_mutex_init(&GLOBAL_STATE->transport_mutex, NULL);
    GLOBAL_STATE->has_work = false;
}

void SYSTEM_init_versions(GlobalState * GLOBAL_STATE)
{
    const esp_app_desc_t *app_desc = esp_app_get_description();
    
    // Store the firmware version
    GLOBAL_STATE->SYSTEM_MODULE.version = strdup(app_desc->version);
    if (GLOBAL_STATE->SYSTEM_MODULE.version == NULL) {
        ESP_LOGE(TAG, "Failed to allocate memory for version");
        GLOBAL_STATE->SYSTEM_MODULE.version = strdup("Unknown");
    }
    
    bool use_custom = nvs_config_get_bool(NVS_CONFIG_USE_CUSTOM_WWW) && GLOBAL_STATE->filesystem_is_available;
    char version[64] = "Unified";

    if (use_custom) {
        // Read AxeOS version from SPIFFS
        FILE *f = fopen("/version.txt", "r");
        if (f != NULL) {
            if (fgets(version, sizeof(version), f) != NULL) {
                // Remove trailing newline if present
                size_t len = strlen(version);
                if (len > 0 && version[len - 1] == '\n') {
                    version[len - 1] = '\0';
                }
            }
            fclose(f);
        } else {
            strlcpy(version, "Unknown", sizeof(version));
            ESP_LOGW(TAG, "Failed to open /version.txt from SPIFFS");
        }
    }

    GLOBAL_STATE->SYSTEM_MODULE.axeOSVersion = strdup(version);
    if (GLOBAL_STATE->SYSTEM_MODULE.axeOSVersion == NULL) {
        GLOBAL_STATE->SYSTEM_MODULE.axeOSVersion = strdup("Unknown");
    }
    
    ESP_LOGI(TAG, "Firmware Version: %s", GLOBAL_STATE->SYSTEM_MODULE.version);
    ESP_LOGI(TAG, "AxeOS Version: %s", GLOBAL_STATE->SYSTEM_MODULE.axeOSVersion);
}

esp_err_t SYSTEM_init_peripherals(GlobalState * GLOBAL_STATE) {
    esp_err_t ret = gpio_install_isr_service(0);
    if (ret != ESP_OK) {
        self_test_show_message(GLOBAL_STATE, "ISR:FAIL");
        ESP_LOGE(TAG, "Error installing ISR service");
        return ret;
    }

    ret = display_init(GLOBAL_STATE);
    if (ret != ESP_OK) {
        self_test_show_message(GLOBAL_STATE, "DISPLAY:FAIL");
        ESP_LOGE(TAG, "Display init failed");
        return ret;
    }

    if (!GLOBAL_STATE->SELF_TEST_MODULE.is_active) {
        ret = input_init(screen_button_press, toggle_wifi_softap);
    } else {
        ret = input_init(NULL, self_test_reset);
    }
    if (ret != ESP_OK) {
        self_test_show_message(GLOBAL_STATE, "INPUT:FAIL");
        ESP_LOGE(TAG, "Input init failed");
        return ret;
    }

    ret = screen_start(GLOBAL_STATE);
    if (ret != ESP_OK) {
        self_test_show_message(GLOBAL_STATE, "SCREEN:FAIL");
        ESP_LOGE(TAG, "Screen start failed");
        return ret;
    }

    ret = ensure_overheat_mode_config();
    if (ret != ESP_OK) {
        self_test_show_message(GLOBAL_STATE, "CONFIG:FAIL");
        ESP_LOGE(TAG, "Failed to ensure overheat_mode config");
        return ret;
    }

    if (nvs_config_get_bool(NVS_CONFIG_USE_CUSTOM_WWW)) {
        ret = filesystem_init(GLOBAL_STATE);
        if (ret != ESP_OK) {
            self_test_show_message(GLOBAL_STATE, "FILESYS:FAIL");
            ESP_LOGE(TAG, "Filesystem init failed");
            if (GLOBAL_STATE->SELF_TEST_MODULE.is_active) {
                return ret;
            }
        }
    } else {
        GLOBAL_STATE->filesystem_is_available = false;
        ESP_LOGI(TAG, "Custom WWW disabled; skipping SPIFFS filesystem initialization");
    }

    // Initialize the core voltage regulator
    ret = VCORE_init(GLOBAL_STATE);
    if (ret != ESP_OK) {
        self_test_show_message(GLOBAL_STATE, "VCORE:FAIL");
        ESP_LOGE(TAG, "VCORE init failed");
        return ret;
    }

    // For self-test, we set a stable known voltage before ASIC initialization
    if (GLOBAL_STATE->SELF_TEST_MODULE.is_active) {
        vTaskDelay(500 / portTICK_PERIOD_MS);

        ret = VCORE_set_voltage(GLOBAL_STATE, (float)GLOBAL_STATE->DEVICE_CONFIG.family.asic.default_voltage_mv / 1000.0f);
        if (ret != ESP_OK) {
            self_test_show_message(GLOBAL_STATE, "VCORE:FAIL");
            ESP_LOGE(TAG, "VCORE set failed");
            return ret;
        }
    }

    ret = Thermal_init(&GLOBAL_STATE->DEVICE_CONFIG);
    if (ret != ESP_OK) {
        self_test_show_message(GLOBAL_STATE, "THERMAL:FAIL");
        ESP_LOGE(TAG, "Thermal init failed");
        return ret;
    }

    return ESP_OK;
}

static void clean_jobs_queue(GlobalState * GLOBAL_STATE)
{
    ESP_LOGI(TAG, "Clean Jobs: invalidating active jobs");

    ASIC_clear_work(GLOBAL_STATE);
    GLOBAL_STATE->has_work = false;

    // Reset hashrate measurements to prevent a spike on reconnection
    hashrate_monitor_reset_measurements(GLOBAL_STATE);
}

static inline void update_pending_shares(SystemModule *module)
{
    uint64_t resolved = module->shares_accepted + module->shares_rejected;
    uint64_t pending = (module->shares_submitted > resolved) ? (module->shares_submitted - resolved) : 0;
    module->shares_pending = (uint16_t)(pending > UINT16_MAX ? UINT16_MAX : pending);
}

void SYSTEM_notify_submitted_share(GlobalState * GLOBAL_STATE)
{
    if (!GLOBAL_STATE) return;

    SystemModule * module = &GLOBAL_STATE->SYSTEM_MODULE;
    module->shares_submitted++;
    update_pending_shares(module);
}

void SYSTEM_notify_accepted_share(GlobalState * GLOBAL_STATE)
{
    if (!GLOBAL_STATE) return;

    SystemModule * module = &GLOBAL_STATE->SYSTEM_MODULE;
    module->shares_accepted++;
    update_pending_shares(module);
}

static int compare_rejected_reason_stats(const void *a, const void *b) {
    const RejectedReasonStat *ea = a;
    const RejectedReasonStat *eb = b;
    return (eb->count > ea->count) - (ea->count > eb->count);
}

void SYSTEM_notify_rejected_share(GlobalState * GLOBAL_STATE, char * error_msg)
{
    if (!GLOBAL_STATE) return;

    SystemModule * module = &GLOBAL_STATE->SYSTEM_MODULE;
    module->shares_rejected++;
    update_pending_shares(module);

    for (int i = 0; i < module->rejected_reason_stats_count; i++) {
        if (strncmp(module->rejected_reason_stats[i].message, error_msg, sizeof(module->rejected_reason_stats[i].message) - 1) == 0) {
            module->rejected_reason_stats[i].count++;
            return;
        }
    }

    if (module->rejected_reason_stats_count < (int)(sizeof(module->rejected_reason_stats) / sizeof(module->rejected_reason_stats[0]))) {
        strncpy(module->rejected_reason_stats[module->rejected_reason_stats_count].message, 
                error_msg, 
                sizeof(module->rejected_reason_stats[module->rejected_reason_stats_count].message) - 1);
        module->rejected_reason_stats[module->rejected_reason_stats_count].message[sizeof(module->rejected_reason_stats[module->rejected_reason_stats_count].message) - 1] = '\0'; // Ensure null termination
        module->rejected_reason_stats[module->rejected_reason_stats_count].count = 1;
        module->rejected_reason_stats_count++;
    }

    if (module->rejected_reason_stats_count > 1) {
        qsort(module->rejected_reason_stats, module->rejected_reason_stats_count, 
            sizeof(module->rejected_reason_stats[0]), compare_rejected_reason_stats);
    }    
}
void SYSTEM_notify_new_ntime(GlobalState * GLOBAL_STATE, uint32_t ntime)
{
    SystemModule * module = &GLOBAL_STATE->SYSTEM_MODULE;

    // NTP handles sync itself
    if (nvs_config_get_bool(NVS_CONFIG_USE_NTP)) {
        return;
    }

    // Hourly clock sync
    if (module->lastClockSync + (60 * 60) > ntime) {
        return;
    }
    ESP_LOGI(TAG, "Syncing clock");
    module->lastClockSync = ntime;
    struct timeval tv;
    tv.tv_sec = ntime;
    tv.tv_usec = 0;
    settimeofday(&tv, NULL);
}

// Reset decoded coinbase UI fields (scriptsig, coinbase values, outputs, block signals).
// Note: block_height is intentionally NOT reset here; it is preserved as the "last known good"
// network height so the UI, screen, and BAP do not flicker or lose context on transient disconnects.
void SYSTEM_reset_coinbase_ui_state(GlobalState * GLOBAL_STATE)
{
    if (!GLOBAL_STATE) return;

    memset(&GLOBAL_STATE->coinbase, 0, sizeof(GLOBAL_STATE->coinbase));
    GLOBAL_STATE->block_signals_count = 0;
}

void SYSTEM_reset_pool_session(GlobalState * GLOBAL_STATE)
{
    if (!GLOBAL_STATE) return;

    SystemModule *module = &GLOBAL_STATE->SYSTEM_MODULE;
    for (int i = 0; i < module->rejected_reason_stats_count; i++) {
        module->rejected_reason_stats[i].count = 0;
        module->rejected_reason_stats[i].message[0] = '\0';
    }
    module->rejected_reason_stats_count = 0;
    module->shares_submitted = 0;
    module->shares_accepted = 0;
    module->shares_rejected = 0;
    module->shares_pending = 0;
    module->response_time = 0.0f;
    module->response_time_min = 0.0f;
    module->response_time_max = 0.0f;
    module->last_response_time_min = 0.0f;
    module->last_response_time_max = 0.0f;
    module->response_share_batch = 0;
    module->pool_difficulty = 0.0;
    module->pool_banner[0] = '\0';

    clean_jobs_queue(GLOBAL_STATE);
    SYSTEM_reset_coinbase_ui_state(GLOBAL_STATE);
}

void SYSTEM_record_response_time(GlobalState * GLOBAL_STATE, float response_time_ms, uint16_t batch_count)
{
    if (!GLOBAL_STATE || response_time_ms <= 0.0f) return;
    SystemModule *module = &GLOBAL_STATE->SYSTEM_MODULE;
    module->response_time = response_time_ms;
    module->response_share_batch = batch_count;
    if (module->response_time_min <= 0.0f || response_time_ms < module->response_time_min) {
        module->response_time_min = response_time_ms;
    }
    if (module->response_time_max <= 0.0f || response_time_ms > module->response_time_max) {
        module->response_time_max = response_time_ms;
    }
}

void SYSTEM_decode_and_apply_coinbase(GlobalState * GLOBAL_STATE, const miner_job_t * job)
{
    if (!GLOBAL_STATE || !job) return;

    // Update network difficulty from nbits (available on all job types, including SV2 Standard)
    if (job->nbits != 0) {
        uint8_t network_target[32];
        nbits_to_target(job->nbits, network_target);
        double net_diff = target_to_diff(network_target);
        if (net_diff > 0.0 && net_diff != (double)UINT32_MAX) {
            GLOBAL_STATE->network_nonce_diff = (uint64_t) net_diff;
            suffixString(net_diff, GLOBAL_STATE->network_diff_string, DIFF_STRING_SIZE, 0);
        }
    }

    // Direct Merkle Root jobs (e.g. SV2 Standard) don't carry coinbase parts
    if (job->type == JOB_TYPE_SV2_STANDARD) {
        GLOBAL_STATE->block_height = 0;
        SYSTEM_reset_coinbase_ui_state(GLOBAL_STATE);
        return;
    }

    mining_notification_result_t *result = &GLOBAL_STATE->coinbase_staging;
    memset(result, 0, sizeof(*result));

    uint16_t pool_idx = (job->pool_id < MAX_POOLS) ? job->pool_id : 0;
    const PoolConfig *pool = &GLOBAL_STATE->SYSTEM_MODULE.pools[pool_idx];
    const char *user = (job->type == JOB_TYPE_LOCAL)
                     ? pool->payout_address
                     : ((pool->payout_address && pool->payout_address[0] != '\0') ? pool->payout_address : pool->user);
    bool decode_coinbase_tx = pool->decode_coinbase_tx;

    if (coinbase_process_miner_job(job, user, decode_coinbase_tx, result) != ESP_OK) {
        ESP_LOGW(TAG, "Failed to decode coinbase for job %s", job->job_id);
        SYSTEM_reset_coinbase_ui_state(GLOBAL_STATE);
        snprintf(GLOBAL_STATE->coinbase.scriptsig, sizeof(GLOBAL_STATE->coinbase.scriptsig), "[decode error]");
        return;
    }

    // Update block height
    if (result->block_height != 0 && (uint32_t)GLOBAL_STATE->block_height != result->block_height) {
        ESP_LOGI(TAG, "Block height %d", result->block_height);
        GLOBAL_STATE->block_height = result->block_height;
    } else if (result->block_height == 0 && GLOBAL_STATE->block_height > 0) {
        result->block_height = (uint32_t)GLOBAL_STATE->block_height;
    }

    // Update block signals (BIP-110, BIP-54, etc.)
    GLOBAL_STATE->block_signals_count = 0;
    if (result->bip54_signaling) {
        strncpy(GLOBAL_STATE->block_signals[GLOBAL_STATE->block_signals_count], "BIP-54", MAX_BLOCK_SIGNAL_LEN - 1);
        GLOBAL_STATE->block_signals[GLOBAL_STATE->block_signals_count][MAX_BLOCK_SIGNAL_LEN - 1] = '\0';
        GLOBAL_STATE->block_signals_count++;
        ESP_LOGI(TAG, "BIP-54 signaling detected");
    }
    if (result->bip110_signaling) {
        strncpy(GLOBAL_STATE->block_signals[GLOBAL_STATE->block_signals_count], "BIP-110", MAX_BLOCK_SIGNAL_LEN - 1);
        GLOBAL_STATE->block_signals[GLOBAL_STATE->block_signals_count][MAX_BLOCK_SIGNAL_LEN - 1] = '\0';
        GLOBAL_STATE->block_signals_count++;
        ESP_LOGI(TAG, "BIP-110 signaling detected");
    }

    // Log scriptsig if changed
    if (result->scriptsig[0] != '\0' && strcmp(result->scriptsig, GLOBAL_STATE->coinbase.scriptsig) != 0) {
        ESP_LOGI(TAG, "Scriptsig: %s", result->scriptsig);
    }

    // Update coinbase outputs
    if (result->output_count > MAX_COINBASE_TX_OUTPUTS) {
        result->output_count = MAX_COINBASE_TX_OUTPUTS;
    }


    ESP_LOGI(TAG, "Coinbase outputs: %d, total value: %llu%s",
             result->output_count, result->total_value_satoshis,
             result->decode_coinbase_tx ? " sats" : "");

    if (result->output_count != GLOBAL_STATE->coinbase.output_count ||
        result->others_count != GLOBAL_STATE->coinbase.others_count ||
        result->others_value_satoshis != GLOBAL_STATE->coinbase.others_value_satoshis ||
        memcmp(result->outputs, GLOBAL_STATE->coinbase.outputs, sizeof(coinbase_output_t) * result->output_count) != 0) {

        for (int i = 0; i < result->output_count; i++) {
            if (result->outputs[i].value_satoshis > 0) {
                if (result->outputs[i].is_user_output) {
                    ESP_LOGI(TAG, "  Output %d: %s (%llu sat) (Your payout address)",
                             i, result->outputs[i].address, result->outputs[i].value_satoshis);
                } else {
                    ESP_LOGI(TAG, "  Output %d: %s (%llu sat)",
                             i, result->outputs[i].address, result->outputs[i].value_satoshis);
                }
            } else {
                ESP_LOGI(TAG, "  Output %d: %s", i, result->outputs[i].address);
            }
        }
        if (result->others_count > 0) {
            ESP_LOGI(TAG, "  + %d other output(s) aggregated (%llu sat)", result->others_count, result->others_value_satoshis);
        }
    }

    // Atomically commit verified result to published coinbase state
    GLOBAL_STATE->coinbase = *result;
}

void SYSTEM_notify_found_nonce(GlobalState * GLOBAL_STATE, double diff, bool is_block)
{
    SystemModule * module = &GLOBAL_STATE->SYSTEM_MODULE;

    if (is_block) {
        module->block_found++;
        module->show_new_block = true;
        ESP_LOGI(TAG, "FOUND BLOCK!!!!!!!!!!!!!!!!!!!!!! diff: %f (count: %d)", diff, module->block_found);
    }

    if ((uint64_t) diff > module->best_session_nonce_diff) {
        module->best_session_nonce_diff = (uint64_t) diff;
        suffixString((uint64_t) diff, module->best_session_diff_string, DIFF_STRING_SIZE, 0);
    }

    if ((uint64_t) diff <= module->best_nonce_diff) {
        return;
    }
    module->best_nonce_diff = (uint64_t) diff;

    nvs_config_set_u64(NVS_CONFIG_BEST_DIFF, module->best_nonce_diff);

    // make the best_nonce_diff into a string
    suffixString((uint64_t) diff, module->best_diff_string, DIFF_STRING_SIZE, 0);

    ESP_LOGI(TAG, "New best difficulty: %s", module->best_diff_string);
}

static esp_err_t ensure_overheat_mode_config() {
    bool overheat_mode = nvs_config_get_bool(NVS_CONFIG_OVERHEAT_MODE);

    ESP_LOGI(TAG, "Existing overheat_mode value: %d", overheat_mode);

    return ESP_OK;
}

void SYSTEM_noinit_update(SystemModule * SYSTEM_MODULE)
{
    uint64_t current_time_ms = esp_timer_get_time() / 1000;
    
    // Initialize last_update_time on first call
    if (last_update_time_ms == 0) {
        last_update_time_ms = current_time_ms;
        last_nvs_write_time_ms = current_time_ms;
        return;
    }

    uint64_t elapsed_ms = current_time_ms - last_update_time_ms;
    last_update_time_ms = current_time_ms;
    
    // Only update if at least 1 second has passed
    if (elapsed_ms < 1000) {
        return;
    }
    
    SYSTEM_MODULE->uptime_seconds = (esp_timer_get_time() - SYSTEM_MODULE->start_time_us) / 1000000;
    noinit_state.total_uptime = total_uptime_at_system_start + SYSTEM_MODULE->uptime_seconds;
    
    // Update cumulative hashes: hashrate (GH/s) × milliseconds × 1e6 = raw hashes
    uint64_t hashes_done = elapsed_ms * 1e6 * SYSTEM_MODULE->current_hashrate;
    uint64_t new_low = noinit_state.cumulative_hashes_low + hashes_done;
    if (new_low < noinit_state.cumulative_hashes_low) {
        noinit_state.cumulative_hashes_high++;
    }
    noinit_state.cumulative_hashes_low = new_low;

    // Persist to NVS once per hour to reduce wear
    if (current_time_ms - last_nvs_write_time_ms >= NVS_COUNTER_UPDATE_INTERVAL_MS) {
        nvs_config_set_u64(NVS_CONFIG_TOTAL_UPTIME, noinit_state.total_uptime);
        nvs_config_set_u64(NVS_CONFIG_CUMULATIVE_HASHES_HIGH, noinit_state.cumulative_hashes_high);
        nvs_config_set_u64(NVS_CONFIG_CUMULATIVE_HASHES_LOW, noinit_state.cumulative_hashes_low);
        last_nvs_write_time_ms = current_time_ms;
    }
}

uint64_t SYSTEM_noinit_get_total_uptime_seconds()
{
    return noinit_state.total_uptime;
}

// Convert 128-bit to double: high * 2^64 + low. Loses precision for very large values, but sufficient for display
double SYSTEM_noinit_get_total_hashes()
{
    return (double)noinit_state.cumulative_hashes_high * BITS64 + (double)noinit_state.cumulative_hashes_low;
}

double SYSTEM_noinit_get_total_log2_work()
{
    // If high part is 0, just compute log2 of low part
    if (noinit_state.cumulative_hashes_high == 0) {
        if (noinit_state.cumulative_hashes_low == 0) {
            return 0.0;
        }
        return log2((double)noinit_state.cumulative_hashes_low);
    }
    
    // For 128-bit value: log2(high * 2^64 + low) = 64 + log2(high + low/2^64)
    // Since low/2^64 is very small compared to high, we approximate:
    // log2(high * 2^64 + low) ≈ 64 + log2(high) for large values
    // More precise: 64 + log2(high + low/2^64)
    double high_plus_fraction = (double)noinit_state.cumulative_hashes_high + 
                                (double)noinit_state.cumulative_hashes_low / BITS64;
    return 64.0 + log2(high_plus_fraction);
}

void SYSTEM_init_partitions(GlobalState * GLOBAL_STATE) {
    if (!GLOBAL_STATE) return;
    SystemModule *module = &GLOBAL_STATE->SYSTEM_MODULE;
    module->cached_partitions_count = 0;
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_partition_iterator_t it = esp_partition_find(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, NULL);
    while (it != NULL && module->cached_partitions_count < 3) {
        const esp_partition_t *p = esp_partition_get(it);

        // We only care about factory, ota_0, ota_1
        if (strcmp(p->label, "factory") == 0 || strcmp(p->label, "ota_0") == 0 || strcmp(p->label, "ota_1") == 0) {
            cached_partition_t *cp = &module->cached_partitions[module->cached_partitions_count];
            cp->part = p;
            cp->isCurrent = (p == running);
            cp->version[0] = '\0';
            cp->compileDate[0] = '\0';
            cp->compileTime[0] = '\0';
            cp->usagePercent = -1;

            esp_app_desc_t app_desc;
            if (esp_ota_get_partition_description(p, &app_desc) == ESP_OK) {
                snprintf(cp->version, sizeof(cp->version), "%s", app_desc.version);
                snprintf(cp->compileDate, sizeof(cp->compileDate), "%s", app_desc.date);
                snprintf(cp->compileTime, sizeof(cp->compileTime), "%s", app_desc.time);
                
                esp_partition_pos_t part_pos = {
                    .offset = p->address,
                    .size = p->size,
                };
                esp_image_metadata_t metadata;
                if (esp_image_get_metadata(&part_pos, &metadata) == ESP_OK) {
                    cp->usagePercent = (metadata.image_len * 100) / p->size;
                }
            }
            module->cached_partitions_count++;
        }
        it = esp_partition_next(it);
    }
    if (it != NULL) {
        esp_partition_iterator_release(it);
    }
}

static inline bool pool_str_equal(const char *a, const char *b) {
    return strcmp(a ? a : "", b ? b : "") == 0;
}

static pool_change_type_t pool_config_classify_change(const PoolConfig *old_cfg, const PoolConfig *new_cfg)
{
    if (!old_cfg || !new_cfg) {
        return POOL_CHANGE_RECONNECT;
    }

    if (old_cfg->protocol != new_cfg->protocol ||
        old_cfg->port != new_cfg->port ||
        !pool_str_equal(old_cfg->url, new_cfg->url)) {
        return POOL_CHANGE_RECONNECT;
    }

    switch (new_cfg->protocol) {
        case STRATUM_PROTOCOL_LOCAL:
            if (old_cfg->tls != new_cfg->tls ||
                old_cfg->difficulty != new_cfg->difficulty ||
                old_cfg->extranonce_subscribe != new_cfg->extranonce_subscribe ||
                !pool_str_equal(old_cfg->user, new_cfg->user) ||
                !pool_str_equal(old_cfg->pass, new_cfg->pass) ||
                !pool_str_equal(old_cfg->cert, new_cfg->cert)) {
                return POOL_CHANGE_RECONNECT;
            }
            if (!pool_str_equal(old_cfg->payout_address, new_cfg->payout_address) ||
                !pool_str_equal(old_cfg->graffiti, new_cfg->graffiti)) {
                return POOL_CHANGE_LOCAL_INBAND;
            }
            return POOL_CHANGE_NONE;

        case STRATUM_PROTOCOL_V1:
            if (old_cfg->tls != new_cfg->tls ||
                old_cfg->difficulty != new_cfg->difficulty ||
                old_cfg->extranonce_subscribe != new_cfg->extranonce_subscribe ||
                !pool_str_equal(old_cfg->user, new_cfg->user) ||
                !pool_str_equal(old_cfg->pass, new_cfg->pass) ||
                !pool_str_equal(old_cfg->cert, new_cfg->cert)) {
                return POOL_CHANGE_RECONNECT;
            }
            return POOL_CHANGE_NONE;

        case STRATUM_PROTOCOL_V2:
            if (old_cfg->sv2_channel_type != new_cfg->sv2_channel_type ||
                old_cfg->sv2_require_auth != new_cfg->sv2_require_auth ||
                !pool_str_equal(old_cfg->user, new_cfg->user) ||
                !pool_str_equal(old_cfg->sv2_authority_pubkey, new_cfg->sv2_authority_pubkey)) {
                return POOL_CHANGE_RECONNECT;
            }
            return POOL_CHANGE_NONE;

        default:
            return POOL_CHANGE_RECONNECT;
    }
}

void SYSTEM_free_pool_config(PoolConfig *cfg) {
    if (!cfg) return;
    free(cfg->url);
    free(cfg->user);
    free(cfg->pass);
    free(cfg->cert);
    free(cfg->sv2_authority_pubkey);
    free(cfg->graffiti);
    free(cfg->payout_address);
    memset(cfg, 0, sizeof(*cfg));
}

pool_change_type_t SYSTEM_load_pool_from_nvs(GlobalState * GLOBAL_STATE, int i) {
    if (i < 0 || i >= MAX_POOLS) return POOL_CHANGE_NONE;
    
    PoolConfig *cfg = &GLOBAL_STATE->SYSTEM_MODULE.pools[i];
    PoolConfig new_cfg;
    memset(&new_cfg, 0, sizeof(new_cfg));

    char *json_str = nvs_config_get_string_indexed(NVS_CONFIG_POOL, i);
    parse_pool_config_json(json_str, &new_cfg, i);
    free(json_str);

    pool_change_type_t change = pool_config_classify_change(cfg, &new_cfg);

    SYSTEM_free_pool_config(cfg);
    *cfg = new_cfg;

    return change;
}

void SYSTEM_reload_pool_config(GlobalState * GLOBAL_STATE)
{
    SystemModule * module = &GLOBAL_STATE->SYSTEM_MODULE;
    module->primary_pool_index = nvs_config_get_u16(NVS_CONFIG_PRIMARY_POOL_INDEX);
    module->secondary_pool_index = nvs_config_get_u16(NVS_CONFIG_SECONDARY_POOL_INDEX);

    if (module->primary_pool_index >= MAX_POOLS) {
        module->primary_pool_index = 0;
    }
    if (module->secondary_pool_index >= MAX_POOLS) {
        module->secondary_pool_index = 1;
    }

    module->use_fallback_stratum = nvs_config_get_bool(NVS_CONFIG_USE_FALLBACK_STRATUM);
}
