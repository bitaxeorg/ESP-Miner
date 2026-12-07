#include "esp_fan.h"

#include <math.h>
#include <stdatomic.h>
#include "driver/ledc.h"
#include "driver/pulse_cnt.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"

#define FAN_PWM_FREQ_HZ 25000 // 4-wire fan PWM specification
#define FAN_PWM_RESOLUTION LEDC_TIMER_10_BIT
#define FAN_PWM_MAX_DUTY ((1U << 10) - 1)
#define FAN_PWM_MODE LEDC_LOW_SPEED_MODE
#define FAN_PWM_TIMER LEDC_TIMER_0
#define FAN_PWM_CHANNEL LEDC_CHANNEL_0

#define FAN_TACH_PULSES_PER_REV 2
#define FAN_TACH_GLITCH_NS 10000
#define FAN_TACH_COUNT_LIMIT 30000
#define FAN_TACH_SAMPLE_US 1000000

static const char * TAG = "esp_fan";

static bool pwm_ready;
static pcnt_unit_handle_t tach_unit;
static int64_t tach_window_start_us;
static _Atomic uint16_t tach_rpm;

// Runs in the esp_timer task once per sample period, so the reading is always a recent one-second average.
static void tach_sample(void * arg)
{
    int64_t now_us = esp_timer_get_time();
    int64_t window_us = now_us - tach_window_start_us;
    int pulses = 0;
    uint16_t rpm = 0;
    if (window_us > 0 && pcnt_unit_get_count(tach_unit, &pulses) == ESP_OK &&
        pcnt_unit_clear_count(tach_unit) == ESP_OK) {
        double value = (double)pulses * 60e6 / ((double)window_us * FAN_TACH_PULSES_PER_REV);
        rpm = value > UINT16_MAX ? UINT16_MAX : (uint16_t)lround(value);
    }
    tach_window_start_us = now_us;
    atomic_store(&tach_rpm, rpm);
}

esp_err_t ESP_FAN_init(const FanPins * pins)
{
    ESP_RETURN_ON_FALSE(pins && pins->pwm != GPIO_NUM_NC, ESP_ERR_INVALID_ARG, TAG, "No fan PWM pin");

    ledc_timer_config_t timer = {
        .speed_mode = FAN_PWM_MODE,
        .timer_num = FAN_PWM_TIMER,
        .duty_resolution = FAN_PWM_RESOLUTION,
        .freq_hz = FAN_PWM_FREQ_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), TAG, "Failed to configure fan PWM timer");

    // Start at full speed, which is also what the board does while the pin is still floating in reset.
    ledc_channel_config_t channel = {
        .gpio_num = pins->pwm,
        .speed_mode = FAN_PWM_MODE,
        .channel = FAN_PWM_CHANNEL,
        .timer_sel = FAN_PWM_TIMER,
        .duty = FAN_PWM_MAX_DUTY + 1,
        .hpoint = 0,
        .flags.output_invert = pins->pwm_inverted,
    };
    ESP_RETURN_ON_ERROR(ledc_channel_config(&channel), TAG, "Failed to configure fan PWM channel");
    pwm_ready = true;

    if (pins->tach == GPIO_NUM_NC) {
        return ESP_OK;
    }

    pcnt_unit_config_t unit_config = {
        .low_limit = -1,
        .high_limit = FAN_TACH_COUNT_LIMIT,
    };
    ESP_RETURN_ON_ERROR(pcnt_new_unit(&unit_config, &tach_unit), TAG, "Failed to create tach counter");

    pcnt_glitch_filter_config_t filter_config = { .max_glitch_ns = FAN_TACH_GLITCH_NS };
    ESP_RETURN_ON_ERROR(pcnt_unit_set_glitch_filter(tach_unit, &filter_config), TAG, "Failed to set tach filter");

    // The tach output is open-drain with an external pull-up; count one edge per pulse.
    pcnt_chan_config_t chan_config = {
        .edge_gpio_num = pins->tach,
        .level_gpio_num = -1,
    };
    pcnt_channel_handle_t tach_channel = NULL;
    ESP_RETURN_ON_ERROR(pcnt_new_channel(tach_unit, &chan_config, &tach_channel), TAG, "Failed to create tach channel");
    ESP_RETURN_ON_ERROR(pcnt_channel_set_edge_action(tach_channel, PCNT_CHANNEL_EDGE_ACTION_HOLD,
                                                     PCNT_CHANNEL_EDGE_ACTION_INCREASE),
                        TAG, "Failed to set tach edge action");

    ESP_RETURN_ON_ERROR(pcnt_unit_enable(tach_unit), TAG, "Failed to enable tach counter");
    ESP_RETURN_ON_ERROR(pcnt_unit_clear_count(tach_unit), TAG, "Failed to clear tach counter");
    ESP_RETURN_ON_ERROR(pcnt_unit_start(tach_unit), TAG, "Failed to start tach counter");
    tach_window_start_us = esp_timer_get_time();

    esp_timer_handle_t tach_timer = NULL;
    const esp_timer_create_args_t timer_args = { .callback = tach_sample, .name = "fan_tach" };
    ESP_RETURN_ON_ERROR(esp_timer_create(&timer_args, &tach_timer), TAG, "Failed to create tach timer");
    ESP_RETURN_ON_ERROR(esp_timer_start_periodic(tach_timer, FAN_TACH_SAMPLE_US), TAG, "Failed to start tach timer");

    ESP_LOGI(TAG, "Fan PWM on GPIO%d%s, tach on GPIO%d", pins->pwm, pins->pwm_inverted ? " (inverted)" : "", pins->tach);
    return ESP_OK;
}

esp_err_t ESP_FAN_set_fan_speed(float percent)
{
    ESP_RETURN_ON_FALSE(pwm_ready, ESP_ERR_INVALID_STATE, TAG, "Fan PWM not initialised");
    if (!(percent >= 0.0f)) percent = 0.0f;
    if (percent > 1.0f) percent = 1.0f;

    // A duty of 2^resolution holds the output on continuously, with no one-count gap at 100%.
    uint32_t duty = percent >= 1.0f ? FAN_PWM_MAX_DUTY + 1 : (uint32_t)lroundf(percent * FAN_PWM_MAX_DUTY);
    ESP_RETURN_ON_ERROR(ledc_set_duty(FAN_PWM_MODE, FAN_PWM_CHANNEL, duty), TAG, "Failed to set fan duty");
    return ledc_update_duty(FAN_PWM_MODE, FAN_PWM_CHANNEL);
}

uint16_t ESP_FAN_get_fan_speed(void)
{
    return atomic_load(&tach_rpm);
}
