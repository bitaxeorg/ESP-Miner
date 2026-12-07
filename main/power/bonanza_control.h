#ifndef BONANZA_CONTROL_H
#define BONANZA_CONTROL_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "soc/gpio_num.h"

#include "bzm/controls.h"

typedef struct BonanzaPins {
    gpio_num_t asic_reset;
    gpio_num_t asic_trip;
    gpio_num_t fan_pwm;
    gpio_num_t fan_tach;
    gpio_num_t core_enable;
    gpio_num_t core_power_good;
    gpio_num_t enable_5v;
    gpio_num_t bridge_swclk;
    gpio_num_t bridge_swdio;
} BonanzaPins;

// NULL pins reuse controls already initialized from device configuration.
esp_err_t BONANZA_control_init(const char *board_version, const BonanzaPins *pins, bool release_uart0_pins);
esp_err_t BONANZA_control_get_safety_status(bzm_control_status_t *status);
esp_err_t BONANZA_control_clear_safety_fault(bzm_control_status_t *status);
esp_err_t BONANZA_control_safe_off(bzm_control_status_t *status);
esp_err_t BONANZA_control_set_5v_enabled(bool enabled);
esp_err_t BONANZA_control_set_asic_reset(bool high);
esp_err_t BONANZA_control_set_fan_percent(float percent);
esp_err_t BONANZA_control_get_fan_rpm(uint16_t *rpm);
esp_err_t BONANZA_control_set_core_enabled(bool enabled);
esp_err_t BONANZA_control_reset_bridge(void);

static inline bzm_status_t bzm_esp_err_to_status(esp_err_t err)
{
    switch (err) {
    case ESP_OK: return BZM_OK;
    case ESP_ERR_INVALID_ARG: return BZM_ERR_INVALID_ARG;
    case ESP_ERR_INVALID_STATE: return BZM_ERR_INVALID_STATE;
    case ESP_ERR_NOT_SUPPORTED: return BZM_ERR_NOT_SUPPORTED;
    case ESP_ERR_NO_MEM: return BZM_ERR_NO_MEM;
    case ESP_ERR_TIMEOUT: return BZM_ERR_TIMEOUT;
    default: return BZM_ERR_IO;
    }
}

#endif
