#include "thermal.h"
#include "bonanza_control.h"
#include "device_config.h"

static esp_err_t bonanza_fan_init(const DeviceConfig *config)
{
    if (config == NULL) return ESP_ERR_INVALID_ARG;
    return BONANZA_control_init(config->board_model, config->pins.bonanza, config->pins.release_uart0_pins);
}

static uint16_t bonanza_fan_rpm(void)
{
    uint16_t rpm = 0;
    (void)BONANZA_control_get_fan_rpm(&rpm);
    return rpm;
}

const FanDriver BONANZA_FAN_DRIVER = {
    .init = bonanza_fan_init,
    .set_percent = BONANZA_control_set_fan_percent,
    .get_rpm = bonanza_fan_rpm,
};
