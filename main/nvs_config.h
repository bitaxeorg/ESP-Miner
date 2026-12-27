#ifndef MAIN_NVS_CONFIG_H
#define MAIN_NVS_CONFIG_H

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

typedef enum {
    NVS_CONFIG_WIFI_SSID,
    NVS_CONFIG_WIFI_PASS,
    NVS_CONFIG_HOSTNAME,
    NVS_CONFIG_USE_NTP,
    NVS_CONFIG_AXEOS_PASSWORD,
    NVS_CONFIG_AUTH_READ_REQUIRED,

    NVS_CONFIG_POOL,
    NVS_CONFIG_USE_FALLBACK_STRATUM,
    
    NVS_CONFIG_ASIC_FREQUENCY,
    NVS_CONFIG_ASIC_VOLTAGE,
    NVS_CONFIG_OVERCLOCK_ENABLED,
    
    NVS_CONFIG_DISPLAY,
    NVS_CONFIG_ROTATION,
    NVS_CONFIG_INVERT_SCREEN,
    NVS_CONFIG_DISPLAY_TIMEOUT,
    NVS_CONFIG_DISPLAY_OFFSET,
    
    NVS_CONFIG_AUTO_FAN_SPEED,
    NVS_CONFIG_MANUAL_FAN_SPEED,
    NVS_CONFIG_MIN_FAN_SPEED,
    NVS_CONFIG_TEMP_TARGET,
    NVS_CONFIG_OVERHEAT_MODE,

    NVS_CONFIG_USE_CUSTOM_WWW,    
    NVS_CONFIG_OTA_BUTTON_REQUIRED,
    NVS_CONFIG_LAST_FW_FINGERPRINT,
    NVS_CONFIG_FAN_SCALE_V2,
    
    NVS_CONFIG_STATISTICS_FREQUENCY,
    
    NVS_CONFIG_BEST_DIFF,
    NVS_CONFIG_SELF_TEST,
    NVS_CONFIG_SWARM,
    NVS_CONFIG_THEME_SCHEME,
    NVS_CONFIG_THEME_COLOR,
    NVS_CONFIG_SCOREBOARD,
    
    NVS_CONFIG_BOARD_VERSION,
    NVS_CONFIG_BOARD_MODEL,
    NVS_CONFIG_DEVICE_MODEL,
    NVS_CONFIG_ASIC_MODEL,

    NVS_CONFIG_PLUG_SENSE,
    NVS_CONFIG_ASIC_ENABLE,
    NVS_CONFIG_EMC2101,
    NVS_CONFIG_EMC2103,
    NVS_CONFIG_EMC2302,
    NVS_CONFIG_EMC_INTERNAL_TEMP,
    NVS_CONFIG_EMC_IDEALITY_FACTOR,
    NVS_CONFIG_EMC_BETA_COMPENSATION,
    NVS_CONFIG_TEMP_OFFSET,
    NVS_CONFIG_DS4432U,
    NVS_CONFIG_INA260,
    NVS_CONFIG_TPS546,
    NVS_CONFIG_TMP1075,
    NVS_CONFIG_POWER_CONSUMPTION_TARGET,
    NVS_CONFIG_TOTAL_UPTIME,
    NVS_CONFIG_CUMULATIVE_HASHES_HIGH,
    NVS_CONFIG_CUMULATIVE_HASHES_LOW,

    NVS_CONFIG_SELF_TEST_TEMP_TARGET,
    NVS_CONFIG_SELF_TEST_TEMP_WARMUP,
    NVS_CONFIG_SELF_TEST_TEMP_MAX,
    NVS_CONFIG_SELF_TEST_FAN_SPEED,
    NVS_CONFIG_TPS546_PHASE,
    NVS_CONFIG_TPS546_VIN_ON,
    NVS_CONFIG_TPS546_VIN_OFF,
    NVS_CONFIG_TPS546_VIN_UV_WARN,
    NVS_CONFIG_TPS546_VIN_OV_FAULT,
    NVS_CONFIG_TPS546_SCALE_LOOP,
    NVS_CONFIG_TPS546_VOUT_MIN,
    NVS_CONFIG_TPS546_VOUT_MAX,
    NVS_CONFIG_TPS546_VOUT_COMMAND,
    NVS_CONFIG_TPS546_IOUT_OC_WARN,
    NVS_CONFIG_TPS546_IOUT_OC_FAULT,
    NVS_CONFIG_TPS546_STACK_CONFIG,
    NVS_CONFIG_TPS546_SYNC_CONFIG,
    NVS_CONFIG_TPS546_FREQUENCY,
    NVS_CONFIG_NOMINAL_VOLTAGE,

    // Configuracao definida pelo usuario ANTES de uma reducao por overheat.
    // Permite restaurar frequencia/tensao depois que o aparelho estabiliza.
    // Sem isso, um unico disparo de overheat rebaixa a placa para sempre
    // (650->550 MHz, 1246->1146 mV) e o usuario so percebe pela queda de hashrate.
    NVS_CONFIG_USER_FREQUENCY,
    NVS_CONFIG_USER_VOLTAGE,

    NVS_CONFIG_COUNT
} NvsConfigKey;

typedef enum {
    TYPE_STR,
    TYPE_U16,
    TYPE_I32,
    TYPE_U64,
    TYPE_FLOAT,
    TYPE_BOOL
} ConfigType;

typedef union {
    char *str;
    uint16_t u16;
    int32_t i32;
    uint64_t u64;
    float f;
    bool b;
} ConfigValue;

typedef struct {
    const char *nvs_key_name;
    ConfigType type;
    ConfigValue *value;
    int array_size; // Numbered entries
    ConfigValue default_value;
    const char *rest_name;
    int min;
    int max;
    bool is_set;
} Settings;

esp_err_t nvs_config_init(void);

char *nvs_config_get_string(NvsConfigKey key);
char *nvs_config_get_string_indexed(NvsConfigKey key, int index);
bool nvs_config_set_string(NvsConfigKey key, const char * value);
void nvs_config_set_string_indexed(NvsConfigKey key, int index, const char *value);
uint16_t nvs_config_get_u16(NvsConfigKey key);
void nvs_config_set_u16(NvsConfigKey key, uint16_t value);
int32_t nvs_config_get_i32(NvsConfigKey key);
void nvs_config_set_i32(NvsConfigKey key, int32_t value);
uint64_t nvs_config_get_u64(NvsConfigKey key);
void nvs_config_set_u64(NvsConfigKey key, uint64_t value);
float nvs_config_get_float(NvsConfigKey key);
void nvs_config_set_float(NvsConfigKey key, float value);
bool nvs_config_get_bool(NvsConfigKey key);
void nvs_config_set_bool(NvsConfigKey key, bool value);
bool nvs_config_has_key(NvsConfigKey key);
Settings *nvs_config_get_settings(NvsConfigKey key);

#endif // MAIN_NVS_CONFIG_H
