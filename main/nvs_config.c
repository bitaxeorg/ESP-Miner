#include "nvs_config.h"
#include "sv2_protocol.h"
#include "global_state.h"
#include "cJSON.h"
#include <esp_err.h>
#include "esp_log.h"
#include <nvs_flash.h>
#include <nvs.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>
#include "display.h"
#include "theme_api.h"
#include "scoreboard.h"
#include "cJSON.h"
#include "utils.h"

#define NVS_CONFIG_NAMESPACE "main"
#define NVS_STR_LIMIT (4000 - 1) // See nvs_set_str

#ifdef CONFIG_STRATUM_EXTRANONCE_SUBSCRIBE
    #define STRATUM_EXTRANONCE_SUBSCRIBE 1
#else
    #define STRATUM_EXTRANONCE_SUBSCRIBE 0
#endif

#ifdef CONFIG_FALLBACK_STRATUM_EXTRANONCE_SUBSCRIBE
    #define FALLBACK_STRATUM_EXTRANONCE_SUBSCRIBE 1
#else
    #define FALLBACK_STRATUM_EXTRANONCE_SUBSCRIBE 0
#endif

#define FALLBACK_KEY_ASICFREQUENCY "asicfrequency"  // Since v2.10.0 (https://github.com/bitaxeorg/ESP-Miner/pull/1051)
#define FALLBACK_KEY_FANSPEED "fanspeed"            // Since v2.11.0 (https://github.com/bitaxeorg/ESP-Miner/pull/1331)
#define FALLBACK_KEY_PRIMARY_POOL_INDEX "prim_idx"  // Since v2.16.0 (https://github.com/bitaxeorg/ESP-Miner/pull/2062)
#define FALLBACK_KEY_SECONDARY_POOL_INDEX "sec_idx"
#define FALLBACK_KEY_BEST_DIFF "bestdiff"

typedef struct {
    NvsConfigKey key;
    ConfigType type;
    ConfigValue value;
    int index;
    SemaphoreHandle_t done_sem;
    esp_err_t *result_out;
} ConfigUpdate;

static const char * TAG = "nvs_config";

static QueueHandle_t nvs_save_queue = NULL;
static nvs_handle_t handle;
static SemaphoreHandle_t nvs_cache_mutex = NULL;
static SemaphoreHandle_t nvs_update_mutex = NULL;

static Settings settings[NVS_CONFIG_COUNT] = {
    [NVS_CONFIG_OTA_BUTTON_REQUIRED]                   = {.nvs_key_name = "otabtnreq",       .type = TYPE_BOOL,  .default_value = {.b = true},                                          .rest_name = "otaButtonRequired",                  .min = 0,  .max = 1},
    [NVS_CONFIG_OTA_PIN_PENDING]                       = {.nvs_key_name = "otapinreq",       .type = TYPE_BOOL,  .default_value = {.b = false},                                         .min = 0,  .max = 1},
    [NVS_CONFIG_WIFI_SSID]                             = {.nvs_key_name = "wifissid",        .type = TYPE_STR,   .default_value = {.str = (char *)CONFIG_ESP_WIFI_SSID},                .rest_name = "ssid",                               .min = 1,  .max = 32},
    [NVS_CONFIG_WIFI_PASS]                             = {.nvs_key_name = "wifipass",        .type = TYPE_STR,   .default_value = {.str = (char *)CONFIG_ESP_WIFI_PASSWORD},            .rest_name = "wifiPass",                           .min = 0,  .max = 63},
    [NVS_CONFIG_HOSTNAME]                              = {.nvs_key_name = "hostname",        .type = TYPE_STR,   .default_value = {.str = (char *)CONFIG_LWIP_LOCAL_HOSTNAME},          .rest_name = "hostname",                           .min = 1,  .max = 32},
    [NVS_CONFIG_USE_NTP]                               = {.nvs_key_name = "usentp",          .type = TYPE_BOOL,  .default_value = {.b = false},                                         .rest_name = "useNTP",                             .min = 0,  .max = 1},
    [NVS_CONFIG_AXEOS_PASSWORD]                        = {.nvs_key_name = "axeospassword",   .type = TYPE_STR,   .default_value = {.str = ""},                                          .rest_name = "axeosPassword",                      .min = 0,  .max = 64},
    [NVS_CONFIG_AUTH_READ_REQUIRED]                    = {.nvs_key_name = "authreadreq",     .type = TYPE_BOOL,  .default_value = {.b = false},                                         .rest_name = "authReadRequired",                   .min = 0,  .max = 1},

    [NVS_CONFIG_POOL]                                  = {.nvs_key_name = "pool",            .type = TYPE_STR,   .default_value = {.str = ""},                                          .rest_name = "pools",                              .min = 0,  .max = NVS_STR_LIMIT, .array_size = MAX_POOLS},
    [NVS_CONFIG_USE_FALLBACK_STRATUM]                  = {.nvs_key_name = "usefbstartum",    .type = TYPE_BOOL,                                                                         .rest_name = "useFallbackStratum",                 .min = 0,  .max = 1},

    [NVS_CONFIG_ASIC_FREQUENCY]                        = {.nvs_key_name = "asicfrequency_f", .type = TYPE_FLOAT, .default_value = {.f   = CONFIG_ASIC_FREQUENCY},                       .rest_name = "frequency",                          .min = 1,  .max = UINT16_MAX},
    [NVS_CONFIG_ASIC_VOLTAGE]                          = {.nvs_key_name = "asicvoltage",     .type = TYPE_U16,   .default_value = {.u16 = CONFIG_ASIC_VOLTAGE},                         .rest_name = "coreVoltage",                        .min = 1,  .max = UINT16_MAX},
    [NVS_CONFIG_OVERCLOCK_ENABLED]                     = {.nvs_key_name = "oc_enabled",      .type = TYPE_BOOL,                                                                         .rest_name = "overclockEnabled",                   .min = 0,  .max = 1},
    
    [NVS_CONFIG_DISPLAY]                               = {.nvs_key_name = "display",         .type = TYPE_STR,   .default_value = {.str = DEFAULT_DISPLAY},                             .rest_name = "display",                            .min = 0,  .max = NVS_STR_LIMIT},
    [NVS_CONFIG_ROTATION]                              = {.nvs_key_name = "rotation",        .type = TYPE_U16,                                                                          .rest_name = "rotation",                           .min = 0,  .max = 270},
    [NVS_CONFIG_INVERT_SCREEN]                         = {.nvs_key_name = "invertscreen",    .type = TYPE_BOOL,                                                                         .rest_name = "invertscreen",                       .min = 0,  .max = 1},
    [NVS_CONFIG_DISPLAY_OFFSET]                        = {.nvs_key_name = "displayOffset",   .type = TYPE_U16,                                                                          .rest_name = "displayOffset",                      .min = 0,  .max = UINT8_MAX},
    [NVS_CONFIG_DISPLAY_TIMEOUT]                       = {.nvs_key_name = "displayTimeout",  .type = TYPE_I32,   .default_value = {.i32 = -1},                                          .rest_name = "displayTimeout",                     .min = -1, .max = UINT16_MAX},

    [NVS_CONFIG_AUTO_FAN_SPEED]                        = {.nvs_key_name = "autofanspeed",    .type = TYPE_BOOL,  .default_value = {.b   = true},                                        .rest_name = "autofanspeed",                       .min = 0,  .max = 1},
    [NVS_CONFIG_MANUAL_FAN_SPEED]                      = {.nvs_key_name = "manualfanspeed",  .type = TYPE_U16,   .default_value = {.u16 = 100},                                         .rest_name = "manualFanSpeed",                     .min = 0,  .max = 100},
    [NVS_CONFIG_MIN_FAN_SPEED]                         = {.nvs_key_name = "minfanspeed",     .type = TYPE_U16,   .default_value = {.u16 = 25},                                          .rest_name = "minFanSpeed",                        .min = 0,  .max = 99},
    [NVS_CONFIG_TEMP_TARGET]                           = {.nvs_key_name = "temptarget",      .type = TYPE_U16,   .default_value = {.u16 = 60},                                          .rest_name = "temptarget",                         .min = 35, .max = 66},
    [NVS_CONFIG_OVERHEAT_MODE]                         = {.nvs_key_name = "overheat_mode",   .type = TYPE_BOOL,                                                                         .rest_name = "overheat_mode",                      .min = 0,  .max = 0},

    [NVS_CONFIG_USE_CUSTOM_WWW]                        = {.nvs_key_name = "use_custom_www",  .type = TYPE_BOOL,  .default_value = {.b = false},                                         .rest_name = "useCustomWWW",                       .min = 0,  .max = 1},
    [NVS_CONFIG_LAST_FW_FINGERPRINT]                   = {.nvs_key_name = "last_fw_fp",      .type = TYPE_STR,   .default_value = {.str = ""}},

    [NVS_CONFIG_STATISTICS_FREQUENCY]                  = {.nvs_key_name = "statsFrequency",  .type = TYPE_U16,                                                                          .rest_name = "statsFrequency",                     .min = 0,  .max = UINT16_MAX},

    [NVS_CONFIG_BEST_DIFF]                             = {.nvs_key_name = "bestdiff_d",      .type = TYPE_DOUBLE},
    [NVS_CONFIG_SELF_TEST]                             = {.nvs_key_name = "selftest",        .type = TYPE_BOOL},
    [NVS_CONFIG_SWARM]                                 = {.nvs_key_name = "swarmconfig",     .type = TYPE_STR},
    [NVS_CONFIG_THEME_SCHEME]                          = {.nvs_key_name = "themescheme",     .type = TYPE_STR,   .default_value = {.str = DEFAULT_THEME}},
    [NVS_CONFIG_THEME_COLOR]                           = {.nvs_key_name = "themecolor",      .type = TYPE_STR,   .default_value = {.str = DEFAULT_COLOR}},
    [NVS_CONFIG_SCOREBOARD]                            = {.nvs_key_name = "scoreboard",      .type = TYPE_STR,   .array_size = MAX_SCOREBOARD},
    
    [NVS_CONFIG_BOARD_VERSION]                         = {.nvs_key_name = "boardversion",    .type = TYPE_STR,   .default_value = {.str = "000"}},
    [NVS_CONFIG_BOARD_MODEL]                           = {.nvs_key_name = "boardmodel",      .type = TYPE_STR,   .default_value = {.str = ""}},
    [NVS_CONFIG_DEVICE_MODEL]                          = {.nvs_key_name = "devicemodel",     .type = TYPE_STR,   .default_value = {.str = "unknown"}},
    [NVS_CONFIG_ASIC_MODEL]                            = {.nvs_key_name = "asicmodel",       .type = TYPE_STR,   .default_value = {.str = "unknown"}},
    [NVS_CONFIG_PLUG_SENSE]                            = {.nvs_key_name = "plug_sense",      .type = TYPE_BOOL},
    [NVS_CONFIG_ASIC_ENABLE]                           = {.nvs_key_name = "asic_enable",     .type = TYPE_BOOL},
    [NVS_CONFIG_EMC2101]                               = {.nvs_key_name = "EMC2101",         .type = TYPE_BOOL},
    [NVS_CONFIG_EMC2103]                               = {.nvs_key_name = "EMC2103",         .type = TYPE_BOOL},
    [NVS_CONFIG_EMC2302]                               = {.nvs_key_name = "EMC2302",         .type = TYPE_BOOL},
    [NVS_CONFIG_EMC_INTERNAL_TEMP]                     = {.nvs_key_name = "emc_int_temp",    .type = TYPE_BOOL},
    [NVS_CONFIG_EMC_IDEALITY_FACTOR]                   = {.nvs_key_name = "emc_ideality_f",  .type = TYPE_U16},
    [NVS_CONFIG_EMC_BETA_COMPENSATION]                 = {.nvs_key_name = "emc_beta_comp",   .type = TYPE_U16},
    [NVS_CONFIG_TEMP_OFFSET]                           = {.nvs_key_name = "temp_offset",     .type = TYPE_I32},
    [NVS_CONFIG_DS4432U]                               = {.nvs_key_name = "DS4432U",         .type = TYPE_BOOL},
    [NVS_CONFIG_INA260]                                = {.nvs_key_name = "INA260",          .type = TYPE_BOOL},
    [NVS_CONFIG_TPS546]                                = {.nvs_key_name = "TPS546",          .type = TYPE_BOOL},
    [NVS_CONFIG_TMP1075]                               = {.nvs_key_name = "TMP1075",         .type = TYPE_BOOL},
    [NVS_CONFIG_POWER_CONSUMPTION_TARGET]              = {.nvs_key_name = "power_cons_tgt",  .type = TYPE_U16},
    [NVS_CONFIG_TOTAL_UPTIME]                          = {.nvs_key_name = "total_uptime",    .type = TYPE_U64},
    [NVS_CONFIG_CUMULATIVE_HASHES_HIGH]                = {.nvs_key_name = "cum_hashes_hi",   .type = TYPE_U64},
    [NVS_CONFIG_CUMULATIVE_HASHES_LOW]                 = {.nvs_key_name = "cum_hashes_lo",   .type = TYPE_U64},
    [NVS_CONFIG_SELF_TEST_TEMP_TARGET]                 = {.nvs_key_name = "selftest_temp",   .type = TYPE_U16,   .default_value = {.u16 = 65}},
    [NVS_CONFIG_SELF_TEST_TEMP_WARMUP]                 = {.nvs_key_name = "selftest_warm",   .type = TYPE_U16,   .default_value = {.u16 = 55}},
    [NVS_CONFIG_SELF_TEST_TEMP_MAX]                    = {.nvs_key_name = "selftest_max",    .type = TYPE_U16,   .default_value = {.u16 = 70}},
    [NVS_CONFIG_SELF_TEST_FAN_SPEED]                   = {.nvs_key_name = "selftest_fan",    .type = TYPE_U16,   .default_value = {.u16 = 1000}},
    [NVS_CONFIG_TPS546_PHASE]                          = {.nvs_key_name = "tps546_phase",    .type = TYPE_U16},
    [NVS_CONFIG_TPS546_VIN_ON]                         = {.nvs_key_name = "tps546_vin_on",   .type = TYPE_FLOAT},
    [NVS_CONFIG_TPS546_VIN_OFF]                        = {.nvs_key_name = "tps546_vin_off",  .type = TYPE_FLOAT},
    [NVS_CONFIG_TPS546_VIN_UV_WARN]                    = {.nvs_key_name = "tps546_vin_uvw",  .type = TYPE_FLOAT},
    [NVS_CONFIG_TPS546_VIN_OV_FAULT]                   = {.nvs_key_name = "tps546_vin_ovf",  .type = TYPE_FLOAT},
    [NVS_CONFIG_TPS546_SCALE_LOOP]                     = {.nvs_key_name = "tps546_scale",    .type = TYPE_FLOAT},
    [NVS_CONFIG_TPS546_VOUT_MIN]                       = {.nvs_key_name = "tps546_vout_min", .type = TYPE_FLOAT},
    [NVS_CONFIG_TPS546_VOUT_MAX]                       = {.nvs_key_name = "tps546_vout_max", .type = TYPE_FLOAT},
    [NVS_CONFIG_TPS546_VOUT_COMMAND]                   = {.nvs_key_name = "tps546_vout_cmd", .type = TYPE_FLOAT},
    [NVS_CONFIG_TPS546_IOUT_OC_WARN]                   = {.nvs_key_name = "tps546_oc_warn",  .type = TYPE_FLOAT},
    [NVS_CONFIG_TPS546_IOUT_OC_FAULT]                  = {.nvs_key_name = "tps546_oc_fault", .type = TYPE_FLOAT},
    [NVS_CONFIG_TPS546_STACK_CONFIG]                   = {.nvs_key_name = "tps546_stack",   .type = TYPE_U16},
    [NVS_CONFIG_TPS546_SYNC_CONFIG]                    = {.nvs_key_name = "tps546_sync",    .type = TYPE_U16},
    [NVS_CONFIG_TPS546_FREQUENCY]                      = {.nvs_key_name = "tps546_freq",    .type = TYPE_U16},
    [NVS_CONFIG_NOMINAL_VOLTAGE]                       = {.nvs_key_name = "nominal_voltage", .type = TYPE_U16},
};

Settings *nvs_config_get_settings(NvsConfigKey key)
{
    if (key < 0 || key >= NVS_CONFIG_COUNT) {
        ESP_LOGE(TAG, "Invalid key enum %d", key);
        return NULL;
    }
    return &settings[key];
}

static int get_array_size(const Settings * setting)
{
    return (setting->array_size > 0) ? setting->array_size : 1;
}

static void get_nvs_key_name(const Settings * setting, const int index, char dest[static NVS_KEY_NAME_MAX_SIZE])
{
    if (setting->array_size > 0) {
        int width = 1;
        for (int t = setting->array_size - 1; t >= 10 && width < 5; t /= 10) width++;
        snprintf(dest, NVS_KEY_NAME_MAX_SIZE, "%s_%0*d", setting->nvs_key_name, width, index + 1);
    } else {
        snprintf(dest, NVS_KEY_NAME_MAX_SIZE, "%s", setting->nvs_key_name);
    }
}

static char* read_legacy_str(nvs_handle_t h, const char *key, const char *def) {
    size_t len = 0;
    if (nvs_get_str(h, key, NULL, &len) == ESP_OK && len > 0) {
        char *buf = malloc(len);
        if (buf) {
            if (nvs_get_str(h, key, buf, &len) == ESP_OK) {
                return buf;
            }
            free(buf);
        }
    }
    return strdup(def ? def : "");
}

static uint16_t read_legacy_u16(nvs_handle_t h, const char *key, uint16_t def) {
    uint16_t val;
    if (nvs_get_u16(h, key, &val) == ESP_OK) {
        return val;
    }
    return def;
}

static bool read_legacy_bool(nvs_handle_t h, const char *key, bool def) {
    uint16_t val;
    if (nvs_get_u16(h, key, &val) == ESP_OK) {
        return val != 0;
    }
    return def;
}

static void migrate_legacy_pools(void) {
    size_t len = 0;
    // Check if new configuration already exists
    if (nvs_get_str(handle, "pool_1", NULL, &len) == ESP_OK) {
        return; // Already migrated
    }

    ESP_LOGI(TAG, "Migrating legacy NVS pool configurations...");

    // Migrate Primary Pool -> pool_1
    char *p_proto = read_legacy_str(handle, "stratumprot", STRATUM_V1);
    char *p_url = read_legacy_str(handle, "stratumurl", CONFIG_STRATUM_URL);
    uint16_t p_port = read_legacy_u16(handle, "stratumport", CONFIG_STRATUM_PORT);
    char *p_user = read_legacy_str(handle, "stratumuser", CONFIG_STRATUM_USER);
    char *p_pass = read_legacy_str(handle, "stratumpass", CONFIG_STRATUM_PW);
    uint16_t p_diff = read_legacy_u16(handle, "stratumdiff", CONFIG_STRATUM_DIFFICULTY);
    bool p_xnsub = read_legacy_bool(handle, "stratumxnsub", STRATUM_EXTRANONCE_SUBSCRIBE);
    uint16_t p_tls = read_legacy_u16(handle, "stratumtls", CONFIG_STRATUM_TLS);
    char *p_cert = read_legacy_str(handle, "stratumcert", CONFIG_STRATUM_CERT);
    char *p_sv2chan = read_legacy_str(handle, "sv2chantype", sv2_channel_type_to_string(SV2_CHANNEL_EXTENDED));
    char *p_sv2pubkey = read_legacy_str(handle, "sv2authpubkey", "");
    bool p_decode = read_legacy_bool(handle, "stratumdecode", true);

    cJSON *p_json = cJSON_CreateObject();
    cJSON_AddStringToObject(p_json, "stratumProtocol", p_proto);
    cJSON_AddStringToObject(p_json, "stratumURL", p_url);
    cJSON_AddNumberToObject(p_json, "stratumPort", p_port);
    cJSON_AddStringToObject(p_json, "stratumUser", p_user);
    cJSON_AddStringToObject(p_json, "stratumPassword", p_pass);
    cJSON_AddNumberToObject(p_json, "stratumSuggestedDifficulty", p_diff);
    cJSON_AddBoolToObject(p_json, "stratumExtranonceSubscribe", p_xnsub);
    cJSON_AddNumberToObject(p_json, "stratumTLS", p_tls);
    cJSON_AddStringToObject(p_json, "stratumCert", p_cert);
    cJSON_AddStringToObject(p_json, "stratumV2ChannelType", p_sv2chan);
    cJSON_AddStringToObject(p_json, "stratumV2AuthorityPubkey", p_sv2pubkey);
    cJSON_AddBoolToObject(p_json, "stratumDecodeCoinbase", p_decode);

    char *p_str = cJSON_PrintUnformatted(p_json);
    if (p_str) {
        nvs_set_str(handle, "pool_1", p_str);
        free(p_str);
    }
    cJSON_Delete(p_json);
    free(p_proto); free(p_url); free(p_user); free(p_pass); free(p_cert); free(p_sv2chan); free(p_sv2pubkey);

    // Migrate Fallback Pool -> pool_2
    char *f_proto = read_legacy_str(handle, "fbstratumprot", STRATUM_V1);
    char *f_url = read_legacy_str(handle, "fbstratumurl", CONFIG_FALLBACK_STRATUM_URL);
    uint16_t f_port = read_legacy_u16(handle, "fbstratumport", CONFIG_FALLBACK_STRATUM_PORT);
    char *f_user = read_legacy_str(handle, "fbstratumuser", CONFIG_FALLBACK_STRATUM_USER);
    char *f_pass = read_legacy_str(handle, "fbstratumpass", CONFIG_FALLBACK_STRATUM_PW);
    uint16_t f_diff = read_legacy_u16(handle, "fbstratumdiff", CONFIG_FALLBACK_STRATUM_DIFFICULTY);
    bool f_xnsub = read_legacy_bool(handle, "stratumfbxnsub", FALLBACK_STRATUM_EXTRANONCE_SUBSCRIBE);
    uint16_t f_tls = read_legacy_u16(handle, "fbstratumtls", CONFIG_FALLBACK_STRATUM_TLS);
    char *f_cert = read_legacy_str(handle, "fbstratumcert", CONFIG_FALLBACK_STRATUM_CERT);
    char *f_sv2chan = read_legacy_str(handle, "fbsv2chantype", sv2_channel_type_to_string(SV2_CHANNEL_EXTENDED));
    char *f_sv2pubkey = read_legacy_str(handle, "fbsv2authpubk", "");
    bool f_decode = read_legacy_bool(handle, "fbstratumdecode", true);

    cJSON *f_json = cJSON_CreateObject();
    cJSON_AddStringToObject(f_json, "stratumProtocol", f_proto);
    cJSON_AddStringToObject(f_json, "stratumURL", f_url);
    cJSON_AddNumberToObject(f_json, "stratumPort", f_port);
    cJSON_AddStringToObject(f_json, "stratumUser", f_user);
    cJSON_AddStringToObject(f_json, "stratumPassword", f_pass);
    cJSON_AddNumberToObject(f_json, "stratumSuggestedDifficulty", f_diff);
    cJSON_AddBoolToObject(f_json, "stratumExtranonceSubscribe", f_xnsub);
    cJSON_AddNumberToObject(f_json, "stratumTLS", f_tls);
    cJSON_AddStringToObject(f_json, "stratumCert", f_cert);
    cJSON_AddStringToObject(f_json, "stratumV2ChannelType", f_sv2chan);
    cJSON_AddStringToObject(f_json, "stratumV2AuthorityPubkey", f_sv2pubkey);
    cJSON_AddBoolToObject(f_json, "stratumDecodeCoinbase", f_decode);

    char *f_str = cJSON_PrintUnformatted(f_json);
    if (f_str) {
        nvs_set_str(handle, "pool_2", f_str);
        free(f_str);
    }
    cJSON_Delete(f_json);
    free(f_proto); free(f_url); free(f_user); free(f_pass); free(f_cert); free(f_sv2chan); free(f_sv2pubkey);

    nvs_commit(handle);

    ESP_LOGI(TAG, "Legacy pool migration completed successfully");
}

static void migrate_pool_order(void)
{
    uint16_t prim = 0;
    uint16_t sec = 1;
    bool has_prim = (nvs_get_u16(handle, FALLBACK_KEY_PRIMARY_POOL_INDEX, &prim) == ESP_OK);
    bool has_sec = (nvs_get_u16(handle, FALLBACK_KEY_SECONDARY_POOL_INDEX, &sec) == ESP_OK);

    if (!has_prim && !has_sec) {
        return;
    }

    if (prim >= MAX_POOLS) prim = 0;
    if (sec >= MAX_POOLS) sec = (prim == 0) ? 1 : 0;

    // If primary was already at slot 0 and secondary at slot 1 (or 0), just erase legacy keys
    if (prim == 0 && (sec == 1 || sec == 0)) {
        nvs_erase_key(handle, FALLBACK_KEY_PRIMARY_POOL_INDEX);
        nvs_erase_key(handle, FALLBACK_KEY_SECONDARY_POOL_INDEX);
        nvs_commit(handle);
        return;
    }

    ESP_LOGI(TAG, "Migrating NVS pool ordering to position-as-priority (prim=%d, sec=%d)...", prim, sec);

    Settings *setting_pool = &settings[NVS_CONFIG_POOL];
    char *old_strs[MAX_POOLS] = {0};
    for (int i = 0; i < MAX_POOLS; i++) {
        char nvs_key[NVS_KEY_NAME_MAX_SIZE];
        get_nvs_key_name(setting_pool, i, nvs_key);
        old_strs[i] = read_legacy_str(handle, nvs_key, "");
    }

    const char *new_strs[MAX_POOLS] = {0};
    int new_idx = 0;

    // 1. Primary pool goes to slot 0
    if (old_strs[prim] && strlen(old_strs[prim]) > 0) {
        new_strs[new_idx++] = old_strs[prim];
    }

    // 2. Secondary pool goes to slot 1
    if (sec != prim && old_strs[sec] && strlen(old_strs[sec]) > 0) {
        new_strs[new_idx++] = old_strs[sec];
    }

    // 3. Remaining pools follow in order
    for (int i = 0; i < MAX_POOLS; i++) {
        if (i == prim || i == sec) continue;
        if (old_strs[i] && strlen(old_strs[i]) > 0) {
            new_strs[new_idx++] = old_strs[i];
        }
    }

    // Write back to NVS
    for (int i = 0; i < MAX_POOLS; i++) {
        char nvs_key[NVS_KEY_NAME_MAX_SIZE];
        get_nvs_key_name(setting_pool, i, nvs_key);
        nvs_set_str(handle, nvs_key, new_strs[i] ? new_strs[i] : "");
    }

    for (int i = 0; i < MAX_POOLS; i++) {
        if (old_strs[i]) {
            free(old_strs[i]);
        }
    }

    // Clean up legacy selector keys from NVS
    nvs_erase_key(handle, FALLBACK_KEY_PRIMARY_POOL_INDEX);
    nvs_erase_key(handle, FALLBACK_KEY_SECONDARY_POOL_INDEX);
    nvs_commit(handle);

    ESP_LOGI(TAG, "Pool migration completed successfully (primary=slot 0, secondary=slot %d, total=%d)", (new_idx > 1) ? 1 : 0, new_idx);
}

static void nvs_config_init_fallback(NvsConfigKey key, Settings * setting)
{
    if (key == NVS_CONFIG_POOL) {
        migrate_legacy_pools();
        migrate_pool_order();
    }
    if (key == NVS_CONFIG_ASIC_FREQUENCY) {
        if (nvs_find_key(handle, setting->nvs_key_name, NULL) == ESP_ERR_NVS_NOT_FOUND) {
            uint16_t val = read_legacy_u16(handle, FALLBACK_KEY_ASICFREQUENCY, 0);
            if (val > 0) {
                ESP_LOGI(TAG, "Migrating NVS config %s to %s (%d)", FALLBACK_KEY_ASICFREQUENCY, setting->nvs_key_name, val);
                char buf[32];
                snprintf(buf, sizeof(buf), "%d", val);
                nvs_set_str(handle, setting->nvs_key_name, buf);
            }
        }
    }
    if (key == NVS_CONFIG_MANUAL_FAN_SPEED) {
        if (nvs_find_key(handle, setting->nvs_key_name, NULL) == ESP_ERR_NVS_NOT_FOUND) {
            uint16_t val = read_legacy_u16(handle, FALLBACK_KEY_FANSPEED, 0);
            if (val > 0) {
                ESP_LOGI(TAG, "Migrating NVS config %s to %s (%d)", FALLBACK_KEY_FANSPEED, setting->nvs_key_name, val);
                nvs_set_u16(handle, setting->nvs_key_name, val);
            }
        }
    }
    if (key == NVS_CONFIG_BEST_DIFF) {
        if (nvs_find_key(handle, setting->nvs_key_name, NULL) == ESP_ERR_NVS_NOT_FOUND) {
            uint64_t val = 0;
            if (nvs_get_u64(handle, FALLBACK_KEY_BEST_DIFF, &val) == ESP_OK && val > 0) {
                ESP_LOGI(TAG, "Migrating NVS config %s to %s (%llu)", FALLBACK_KEY_BEST_DIFF, setting->nvs_key_name, (unsigned long long) val);
                char buf[32];
                snprintf(buf, sizeof(buf), "%.17g", (double) val);
                if (nvs_set_str(handle, setting->nvs_key_name, buf) == ESP_OK) {
                    nvs_commit(handle);
                }
            }
        }
    }
    if (key == NVS_CONFIG_THEME_COLOR) {
        if (nvs_find_key(handle, setting->nvs_key_name, NULL) == ESP_ERR_NVS_NOT_FOUND) {
            size_t len = 0;
            esp_err_t ret = nvs_get_str(handle, "themecolors", NULL, &len);
            if (ret == ESP_OK && len > 1) {
                char *buf = malloc(len);
                if (buf) {
                    ret = nvs_get_str(handle, "themecolors", buf, &len);
                    if (ret == ESP_OK) {
                        cJSON *root = cJSON_Parse(buf);
                        if (root) {
                            cJSON *primary = cJSON_GetObjectItem(root, "--primary-color");
                            if (primary && primary->valuestring) {
                                ESP_LOGI(TAG, "Migrating NVS config themecolors to %s (%s)", setting->nvs_key_name, primary->valuestring);
                                nvs_set_str(handle, setting->nvs_key_name, primary->valuestring);
                            }
                            cJSON_Delete(root);
                        }
                    }
                    free(buf);
                }
            }
        }
    }
}

static void nvs_config_apply_fallback(const ConfigUpdate *update)
{
    if (!update) return;

    if (update->key == NVS_CONFIG_ASIC_FREQUENCY && update->type == TYPE_FLOAT) {
        nvs_set_u16(handle, FALLBACK_KEY_ASICFREQUENCY, (uint16_t) update->value.f);
    }
    if (update->key == NVS_CONFIG_MANUAL_FAN_SPEED && update->type == TYPE_U16) {
        nvs_set_u16(handle, FALLBACK_KEY_FANSPEED, update->value.u16);
    }
    if (update->key == NVS_CONFIG_BEST_DIFF && update->type == TYPE_DOUBLE) {
        uint64_t legacy_val = 0;
        if (update->value.d >= (double) UINT64_MAX) {
            legacy_val = UINT64_MAX;
        } else if (update->value.d > 0.0) {
            legacy_val = (uint64_t) update->value.d;
        }
        nvs_set_u64(handle, FALLBACK_KEY_BEST_DIFF, legacy_val);
    }
}

static void nvs_task(void *pvParameters)
{
    esp_err_t last_err = ESP_OK;
    while (1) {
        ConfigUpdate update;
        if (xQueueReceive(nvs_save_queue, &update, portMAX_DELAY) == pdTRUE) {
            if (update.done_sem) {
                if (update.result_out) {
                    *update.result_out = last_err;
                }
                last_err = ESP_OK;
                xSemaphoreGive(update.done_sem);
                continue;
            }

            Settings *setting = nvs_config_get_settings(update.key);
            if (setting && setting->type == update.type) {
                esp_err_t ret = ESP_OK;

                char key[NVS_KEY_NAME_MAX_SIZE];
                get_nvs_key_name(setting, update.index, key);

                char nvs_str_buf[32]; // for TYPE_FLOAT serialisation

                switch (update.type) {
                    case TYPE_STR:
                        ret = nvs_set_str(handle, key, update.value.str);
                        break;
                    case TYPE_U16:
                        ret = nvs_set_u16(handle, key, update.value.u16);
                        break;
                    case TYPE_I32:
                        ret = nvs_set_i32(handle, key, update.value.i32);
                        break;
                    case TYPE_U64:
                        ret = nvs_set_u64(handle, key, update.value.u64);
                        break;
                    case TYPE_FLOAT:
                        snprintf(nvs_str_buf, sizeof(nvs_str_buf), "%f", update.value.f);
                        ret = nvs_set_str(handle, key, nvs_str_buf);
                        break;
                    case TYPE_DOUBLE:
                        snprintf(nvs_str_buf, sizeof(nvs_str_buf), "%.17g", update.value.d);
                        ret = nvs_set_str(handle, key, nvs_str_buf);
                        break;
                    case TYPE_BOOL:
                        ret = nvs_set_u16(handle, key, update.value.b ? 1 : 0);
                        break;
                }

                nvs_config_apply_fallback(&update);

                if (ret == ESP_OK) {
                    ret = nvs_commit(handle);
                    if (ret != ESP_OK) {
                        ESP_LOGE(TAG, "Failed to commit data to NVS");
                    }
                }
                if (ret != ESP_OK) {
                    last_err = ret;
                }
                if (update.type == TYPE_STR) {
                    free(update.value.str);
                }
            } 
            else if (update.type == TYPE_STR) {
                free(update.value.str);
            }
        }
    }
}

esp_err_t nvs_config_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    err = nvs_open(NVS_CONFIG_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not open nvs");
        return err;
    }
        
    nvs_stats_t stats;
    err = nvs_get_stats(NULL, &stats);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Used entries: %lu", stats.used_entries);
        ESP_LOGI(TAG, "Free entries: %lu", stats.free_entries);
        ESP_LOGI(TAG, "Available entries: %lu", stats.available_entries);
        ESP_LOGI(TAG, "Total entries: %lu", stats.total_entries);
    } else {
        ESP_LOGE(TAG, "Error getting NVS stats: %s\n", esp_err_to_name(err));
    }

    // Load all
    for (NvsConfigKey key = 0; key < NVS_CONFIG_COUNT; key++) {
        Settings *setting = &settings[key];

        nvs_config_init_fallback(key, setting);

        int count = get_array_size(setting);
        setting->value = calloc(count, sizeof(ConfigValue));

        for (int idx = 0; idx < count; idx++) {
            char nvs_key[NVS_KEY_NAME_MAX_SIZE];
            get_nvs_key_name(setting, idx, nvs_key);

            switch (setting->type) {
                case TYPE_STR: {
                    size_t len = 0;
                    esp_err_t ret = nvs_get_str(handle, nvs_key, NULL, &len);
                    if (ret == ESP_OK && len > 1) {
                        char *buf = malloc(len);
                        if (buf) {
                            ret = nvs_get_str(handle, nvs_key, buf, &len);
                            if (ret == ESP_OK) {
                                setting->value[idx].str = buf;
                                setting->is_set = true;
                                break;
                            }
                            free(buf);
                        } else {
                            ret = ESP_ERR_NO_MEM;
                        }
                    }

                    if (key == NVS_CONFIG_AXEOS_PASSWORD &&
                        ret != ESP_ERR_NVS_NOT_FOUND &&
                        !(ret == ESP_OK && len <= 1)) {
                        ESP_LOGE(TAG, "Failed to load AxeOS password from NVS: %s", esp_err_to_name(ret));
                        setting->value[idx].str = NULL;
                        break;
                    }

                    const char *def = setting->default_value.str ? setting->default_value.str : "";
                    setting->value[idx].str = strdup(def);
                    break;
                }
                case TYPE_U16: {
                    uint16_t val;
                    esp_err_t ret = nvs_get_u16(handle, nvs_key, &val);
                    if (ret == ESP_OK) {
                        setting->value[idx].u16 = val;
                        setting->is_set = true;
                    } else {
                        setting->value[idx].u16 = setting->default_value.u16;
                    }
                    break;
                }
                case TYPE_I32: {
                    int32_t val;
                    esp_err_t ret = nvs_get_i32(handle, nvs_key, &val);
                    if (ret == ESP_OK) {
                        setting->value[idx].i32 = val;
                        setting->is_set = true;
                    } else {
                        setting->value[idx].i32 = setting->default_value.i32;
                    }
                    break;
                }
                case TYPE_U64: {
                    uint64_t val;
                    esp_err_t ret = nvs_get_u64(handle, nvs_key, &val);
                    if (ret == ESP_OK) {
                        setting->value[idx].u64 = val;
                        setting->is_set = true;
                    } else {
                        setting->value[idx].u64 = setting->default_value.u64;
                    }
                    break;
                }
                case TYPE_FLOAT: {
                    char buf[32];
                    size_t len = sizeof(buf);
                    esp_err_t ret = nvs_get_str(handle, nvs_key, buf, &len);
                    if (ret == ESP_OK) {
                        char *end;
                        float parsed = strtof(buf, &end);
                        if (end != buf && *end == '\0') {
                            setting->value[idx].f = parsed;
                            setting->is_set = true;
                        } else {
                            ESP_LOGW(TAG, "Corrupt float in NVS for %s ('%s'), using default", setting->nvs_key_name, buf);
                            setting->value[idx].f = setting->default_value.f;
                        }
                    } else {
                        setting->value[idx].f = setting->default_value.f;
                    }
                    break;
                }
                case TYPE_DOUBLE: {
                    char buf[32];
                    size_t len = sizeof(buf);
                    esp_err_t ret = nvs_get_str(handle, nvs_key, buf, &len);
                    if (ret == ESP_OK) {
                        char *end;
                        double parsed = strtod(buf, &end);
                        if (end != buf && *end == '\0' && isfinite(parsed)) {
                            setting->value[idx].d = parsed;
                            setting->is_set = true;
                        } else {
                            ESP_LOGW(TAG, "Corrupt double in NVS for %s ('%s'), using default", setting->nvs_key_name, buf);
                            setting->value[idx].d = setting->default_value.d;
                        }
                    } else {
                        setting->value[idx].d = setting->default_value.d;
                    }
                    break;
                }
                case TYPE_BOOL: {
                    uint16_t val;
                    esp_err_t ret = nvs_get_u16(handle, nvs_key, &val);
                    if (ret == ESP_OK) {
                        setting->value[idx].b = (val != 0);
                        setting->is_set = true;
                    } else {
                        setting->value[idx].b = setting->default_value.b;
                    }
                    break;
                }
            }
        }
    }

    nvs_save_queue = xQueueCreate(50, sizeof(ConfigUpdate));

    nvs_cache_mutex = xSemaphoreCreateMutex();
    if (!nvs_cache_mutex) {
        ESP_LOGE(TAG, "Failed to create nvs_cache_mutex");
        return ESP_FAIL;
    }

    nvs_update_mutex = xSemaphoreCreateMutex();
    if (!nvs_update_mutex) {
        ESP_LOGE(TAG, "Failed to create nvs_update_mutex");
        return ESP_FAIL;
    }

    TaskHandle_t task_handle;

    // nvs_task heap _must_ be internal memory
    BaseType_t task_result = xTaskCreate(nvs_task, "nvs_task", 8192, NULL, 4, &task_handle); 
    if (task_result != pdPASS) {
        ESP_LOGE(TAG, "Failed to create nvs_task");

        return ESP_FAIL;
    }
    return ESP_OK;
}

char *nvs_config_get_string(NvsConfigKey key)
{
    Settings *setting = nvs_config_get_settings(key);
    if (!setting) {
        ESP_LOGE(TAG, "Invalid key %d", key);
        return NULL;
    }
    if (setting->type != TYPE_STR || setting->array_size > 1) {
        ESP_LOGE(TAG, "Wrong type for %s (str)", setting->nvs_key_name);
        return NULL;
    }
    xSemaphoreTake(nvs_cache_mutex, portMAX_DELAY);
    char *result = strdup_psram(setting->value[0].str);
    xSemaphoreGive(nvs_cache_mutex);
    return result;
}

char *nvs_config_get_string_indexed(NvsConfigKey key, int index)
{
    Settings *setting = nvs_config_get_settings(key);
    if (!setting) {
        ESP_LOGE(TAG, "Invalid key %d", key);
        return NULL;
    }
    if (setting->type != TYPE_STR || setting->array_size < 1) {
        ESP_LOGE(TAG, "Wrong type for %s (indexed str)", setting->nvs_key_name);
        return NULL;
    }
    if (index < 0 || index >= setting->array_size) {
        ESP_LOGE(TAG, "Index out of bounds for key %s (%d)", setting->nvs_key_name, index);
        return NULL;
    }
    xSemaphoreTake(nvs_cache_mutex, portMAX_DELAY);
    char *result = strdup_psram(setting->value[index].str);
    xSemaphoreGive(nvs_cache_mutex);
    return result;
}

bool nvs_config_set_string(NvsConfigKey key, const char *value)
{
    Settings *setting = nvs_config_get_settings(key);
    if (!setting || setting->type != TYPE_STR || !value) return false;

    const char *final_val = value;
    char hashed_hex[65] = {0};

    if (key == NVS_CONFIG_AXEOS_PASSWORD && strlen(value) > 0) {
        unsigned char hash[32];
        if (!sha256_bin((const uint8_t *)value, strlen(value), hash)) {
            ESP_LOGE(TAG, "Failed to hash AxeOS password; retaining existing credentials");
            return false;
        }
        bin2hex(hash, 32, hashed_hex, sizeof(hashed_hex));
        final_val = hashed_hex;
    }

    xSemaphoreTake(nvs_update_mutex, portMAX_DELAY);

    xSemaphoreTake(nvs_cache_mutex, portMAX_DELAY);
    if (setting->value[0].str && strcmp(setting->value[0].str, final_val) == 0 && setting->is_set) {
        xSemaphoreGive(nvs_cache_mutex);
        xSemaphoreGive(nvs_update_mutex);
        return true;
    }
    xSemaphoreGive(nvs_cache_mutex);

    char *new_str = strdup(final_val);
    if (!new_str) {
        ESP_LOGE(TAG, "Failed to allocate memory for string cache update");
        xSemaphoreGive(nvs_update_mutex);
        return false;
    }

    char *queue_str = strdup(final_val);
    if (!queue_str) {
        ESP_LOGE(TAG, "Failed to allocate memory for string queue update");
        free(new_str);
        xSemaphoreGive(nvs_update_mutex);
        return false;
    }

    xSemaphoreTake(nvs_cache_mutex, portMAX_DELAY);
    char *old_str = setting->value[0].str;
    setting->value[0].str = new_str;
    setting->is_set = true;
    xSemaphoreGive(nvs_cache_mutex);
    if (old_str) free(old_str);

    ConfigUpdate update = { .key = key, .type = TYPE_STR, .value.str = queue_str };
    xQueueSend(nvs_save_queue, &update, portMAX_DELAY);

    xSemaphoreGive(nvs_update_mutex);
    return true;
}

void nvs_config_set_string_indexed(NvsConfigKey key, int index, const char *value)
{
    Settings *setting = nvs_config_get_settings(key);
    if (!setting || setting->type != TYPE_STR || setting->array_size < 1 || !value) return;
    if (index < 0 || index >= setting->array_size) return;

    xSemaphoreTake(nvs_update_mutex, portMAX_DELAY);

    xSemaphoreTake(nvs_cache_mutex, portMAX_DELAY);
    if (setting->value[index].str && strcmp(setting->value[index].str, value) == 0 && setting->is_set) {
        xSemaphoreGive(nvs_cache_mutex);
        xSemaphoreGive(nvs_update_mutex);
        return;
    }
    xSemaphoreGive(nvs_cache_mutex);

    char *new_str = strdup(value);
    if (!new_str) {
        ESP_LOGE(TAG, "Failed to allocate memory for string cache update");
        xSemaphoreGive(nvs_update_mutex);
        return;
    }

    char *queue_str = strdup(value);
    if (!queue_str) {
        ESP_LOGE(TAG, "Failed to allocate memory for string queue update");
        free(new_str);
        xSemaphoreGive(nvs_update_mutex);
        return;
    }

    xSemaphoreTake(nvs_cache_mutex, portMAX_DELAY);
    char *old_str = setting->value[index].str;
    setting->value[index].str = new_str;
    setting->is_set = true;
    xSemaphoreGive(nvs_cache_mutex);
    if (old_str) free(old_str);

    ConfigUpdate update = { .key = key, .type = TYPE_STR, .value.str = queue_str, .index = index };
    xQueueSend(nvs_save_queue, &update, portMAX_DELAY);

    xSemaphoreGive(nvs_update_mutex);
}

uint16_t nvs_config_get_u16(NvsConfigKey key)
{
    Settings *setting = nvs_config_get_settings(key);
    if (!setting) {
        ESP_LOGE(TAG, "Invalid key %d", key);
        return 0;
    }
    if (setting->type != TYPE_U16) {
        ESP_LOGE(TAG, "Wrong type for %s (u16)", setting->nvs_key_name);
        return 0;
    }
    xSemaphoreTake(nvs_cache_mutex, portMAX_DELAY);
    uint16_t result = setting->value[0].u16;
    xSemaphoreGive(nvs_cache_mutex);
    return result;
}

void nvs_config_set_u16(NvsConfigKey key, uint16_t value)
{
    Settings *setting = nvs_config_get_settings(key);
    if (!setting || setting->type != TYPE_U16) return;

    xSemaphoreTake(nvs_update_mutex, portMAX_DELAY);

    xSemaphoreTake(nvs_cache_mutex, portMAX_DELAY);
    if (setting->value[0].u16 == value && setting->is_set) {
        xSemaphoreGive(nvs_cache_mutex);
        xSemaphoreGive(nvs_update_mutex);
        return;
    }
    setting->value[0].u16 = value;
    setting->is_set = true;
    xSemaphoreGive(nvs_cache_mutex);

    ConfigUpdate update = { .key = key, .type = TYPE_U16, .value.u16 = value };
    xQueueSend(nvs_save_queue, &update, portMAX_DELAY);

    xSemaphoreGive(nvs_update_mutex);
}

int32_t nvs_config_get_i32(NvsConfigKey key)
{
    Settings *setting = nvs_config_get_settings(key);
    if (!setting) {
        ESP_LOGE(TAG, "Invalid key %d", key);
        return 0;
    }
    if (setting->type != TYPE_I32) {
        ESP_LOGE(TAG, "Wrong type for %s (i32)", setting->nvs_key_name);
        return 0;
    }
    xSemaphoreTake(nvs_cache_mutex, portMAX_DELAY);
    int32_t result = setting->value[0].i32;
    xSemaphoreGive(nvs_cache_mutex);
    return result;
}

void nvs_config_set_i32(NvsConfigKey key, int32_t value)
{
    Settings *setting = nvs_config_get_settings(key);
    if (!setting || setting->type != TYPE_I32) return;

    xSemaphoreTake(nvs_update_mutex, portMAX_DELAY);

    xSemaphoreTake(nvs_cache_mutex, portMAX_DELAY);
    if (setting->value[0].i32 == value && setting->is_set) {
        xSemaphoreGive(nvs_cache_mutex);
        xSemaphoreGive(nvs_update_mutex);
        return;
    }
    setting->value[0].i32 = value;
    setting->is_set = true;
    xSemaphoreGive(nvs_cache_mutex);

    ConfigUpdate update = { .key = key, .type = TYPE_I32, .value.i32 = value };
    xQueueSend(nvs_save_queue, &update, portMAX_DELAY);

    xSemaphoreGive(nvs_update_mutex);
}

uint64_t nvs_config_get_u64(NvsConfigKey key)
{
    Settings *setting = nvs_config_get_settings(key);
    if (!setting) {
        ESP_LOGE(TAG, "Invalid key %d", key);
        return 0;
    }
    if (setting->type != TYPE_U64) {
        ESP_LOGE(TAG, "Wrong type for %s (u64)", setting->nvs_key_name);
        return 0;
    }
    xSemaphoreTake(nvs_cache_mutex, portMAX_DELAY);
    uint64_t result = setting->value[0].u64;
    xSemaphoreGive(nvs_cache_mutex);
    return result;
}

void nvs_config_set_u64(NvsConfigKey key, uint64_t value)
{
    Settings *setting = nvs_config_get_settings(key);
    if (!setting || setting->type != TYPE_U64) return;

    xSemaphoreTake(nvs_update_mutex, portMAX_DELAY);

    xSemaphoreTake(nvs_cache_mutex, portMAX_DELAY);
    if (setting->value[0].u64 == value && setting->is_set) {
        xSemaphoreGive(nvs_cache_mutex);
        xSemaphoreGive(nvs_update_mutex);
        return;
    }
    setting->value[0].u64 = value;
    setting->is_set = true;
    xSemaphoreGive(nvs_cache_mutex);

    ConfigUpdate update = { .key = key, .type = TYPE_U64, .value.u64 = value };
    xQueueSend(nvs_save_queue, &update, portMAX_DELAY);

    xSemaphoreGive(nvs_update_mutex);
}

float nvs_config_get_float(NvsConfigKey key)
{
    Settings *setting = nvs_config_get_settings(key);
    if (!setting) {
        ESP_LOGE(TAG, "Invalid key %d", key);
        return 0;
    }
    if (setting->type != TYPE_FLOAT) {
        ESP_LOGE(TAG, "Wrong type for %s (float)", setting->nvs_key_name);
        return 0;
    }
    xSemaphoreTake(nvs_cache_mutex, portMAX_DELAY);
    float result = setting->value[0].f;
    xSemaphoreGive(nvs_cache_mutex);
    return result;
}

void nvs_config_set_float(NvsConfigKey key, float value)
{
    Settings *setting = nvs_config_get_settings(key);
    if (!setting || setting->type != TYPE_FLOAT) return;

    xSemaphoreTake(nvs_update_mutex, portMAX_DELAY);

    xSemaphoreTake(nvs_cache_mutex, portMAX_DELAY);
    if (fabsf(setting->value[0].f - value) < 0.001f && setting->is_set) {
        xSemaphoreGive(nvs_cache_mutex);
        xSemaphoreGive(nvs_update_mutex);
        return;
    }
    setting->value[0].f = value;
    setting->is_set = true;
    xSemaphoreGive(nvs_cache_mutex);

    ConfigUpdate update = { .key = key, .type = TYPE_FLOAT, .value.f = value };
    xQueueSend(nvs_save_queue, &update, portMAX_DELAY);

    xSemaphoreGive(nvs_update_mutex);
}

double nvs_config_get_double(NvsConfigKey key)
{
    Settings *setting = nvs_config_get_settings(key);
    if (!setting) {
        ESP_LOGE(TAG, "Invalid key %d", key);
        return 0.0;
    }
    if (setting->type != TYPE_DOUBLE) {
        ESP_LOGE(TAG, "Wrong type for %s (double)", setting->nvs_key_name);
        return 0.0;
    }
    xSemaphoreTake(nvs_cache_mutex, portMAX_DELAY);
    double result = setting->value[0].d;
    xSemaphoreGive(nvs_cache_mutex);
    return result;
}

void nvs_config_set_double(NvsConfigKey key, double value)
{
    Settings *setting = nvs_config_get_settings(key);
    if (!setting || setting->type != TYPE_DOUBLE || !isfinite(value)) return;

    xSemaphoreTake(nvs_update_mutex, portMAX_DELAY);

    xSemaphoreTake(nvs_cache_mutex, portMAX_DELAY);
    if (setting->value[0].d == value && setting->is_set) {
        xSemaphoreGive(nvs_cache_mutex);
        xSemaphoreGive(nvs_update_mutex);
        return;
    }
    setting->value[0].d = value;
    setting->is_set = true;
    xSemaphoreGive(nvs_cache_mutex);

    ConfigUpdate update = { .key = key, .type = TYPE_DOUBLE, .value.d = value };
    xQueueSend(nvs_save_queue, &update, portMAX_DELAY);

    xSemaphoreGive(nvs_update_mutex);
}

bool nvs_config_get_bool(NvsConfigKey key)
{
    Settings *setting = nvs_config_get_settings(key);
    if (!setting) {
        ESP_LOGE(TAG, "Invalid key %d", key);
        return false;
    }
    if (setting->type != TYPE_BOOL) {
        ESP_LOGE(TAG, "Wrong type for %s (bool)", setting->nvs_key_name);
        return false;
    }
    xSemaphoreTake(nvs_cache_mutex, portMAX_DELAY);
    bool result = setting->value[0].b;
    xSemaphoreGive(nvs_cache_mutex);
    return result;
}

void nvs_config_set_bool(NvsConfigKey key, bool value)
{
    Settings *setting = nvs_config_get_settings(key);
    if (!setting || setting->type != TYPE_BOOL) return;

    xSemaphoreTake(nvs_update_mutex, portMAX_DELAY);

    xSemaphoreTake(nvs_cache_mutex, portMAX_DELAY);
    if (setting->value[0].b == value && setting->is_set) {
        xSemaphoreGive(nvs_cache_mutex);
        xSemaphoreGive(nvs_update_mutex);
        return;
    }
    setting->value[0].b = value;
    setting->is_set = true;
    xSemaphoreGive(nvs_cache_mutex);

    ConfigUpdate update = { .key = key, .type = TYPE_BOOL, .value.b = value };
    xQueueSend(nvs_save_queue, &update, portMAX_DELAY);

    xSemaphoreGive(nvs_update_mutex);
}

esp_err_t nvs_config_flush(void)
{
    if (!nvs_save_queue) {
        return ESP_ERR_INVALID_STATE;
    }

    SemaphoreHandle_t done_sem = xSemaphoreCreateBinary();
    if (!done_sem) {
        return ESP_ERR_NO_MEM;
    }

    esp_err_t result = ESP_FAIL;
    ConfigUpdate flush = {
        .done_sem = done_sem,
        .result_out = &result,
    };
    xQueueSend(nvs_save_queue, &flush, portMAX_DELAY);
    xSemaphoreTake(done_sem, portMAX_DELAY);
    vSemaphoreDelete(done_sem);
    return result;
}

bool nvs_config_has_key(NvsConfigKey key)
{
    Settings *setting = nvs_config_get_settings(key);
    if (!setting) {
        ESP_LOGE(TAG, "Invalid key enum %d", key);
        return false;
    }
    xSemaphoreTake(nvs_cache_mutex, portMAX_DELAY);
    bool result = setting->is_set;
    xSemaphoreGive(nvs_cache_mutex);
    return result;
}

