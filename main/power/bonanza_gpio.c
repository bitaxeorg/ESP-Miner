#include "bonanza_gpio.h"
#include <math.h>
#include <pthread.h>
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

#define TACH_WINDOW_US 500000LL
#define TACH_STALE_US 2000000LL
#define FAN_MODE LEDC_LOW_SPEED_MODE
#define FAN_CHANNEL LEDC_CHANNEL_0
#define FAN_TIMER LEDC_TIMER_0
#define FAN_PWM_STEPS 1024U

static const char *TAG = "bonanza_gpio";
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static pthread_mutex_t fan_lock = PTHREAD_MUTEX_INITIALIZER;
static bool ready, pwm_ready, pins_bound, fan_stop_pending;
static BonanzaPins pins;
static bzm_control_fault_t fault;
static int64_t tach_window_start_us, tach_sample_us;
static uint32_t tach_edges;
static uint16_t fan_rpm;
static uint8_t fan_percent = 100;
static uint8_t requested_fan_percent = 100;
static esp_timer_handle_t monitor_timer;

/* Called with lock held, including from the trip ISR. No PMBus transaction,
 * LEDC driver call, or board mutex is allowed here. */
static void safe_outputs_locked(void)
{
    gpio_set_level(pins.core_enable, 0);
    gpio_set_level(pins.asic_reset, 0);
    gpio_set_level(pins.enable_5v, 0);
    if (pwm_ready) fan_stop_pending = true;
    fan_percent = 100; /* Q1 inverts: a low gate releases the fan PWM high. */
}

static void flush_fan_stop_locked(void)
{
    bool stop = false;
    portENTER_CRITICAL(&lock);
    if (fan_stop_pending) {
        fan_stop_pending = false;
        stop = pwm_ready && (fault != BZM_CONTROL_FAULT_NONE || !gpio_get_level(pins.asic_reset));
    }
    portEXIT_CRITICAL(&lock);
    if (stop && ledc_stop(FAN_MODE, FAN_CHANNEL, 0) != ESP_OK) {
        portENTER_CRITICAL(&lock);
        if (pwm_ready && (fault != BZM_CONTROL_FAULT_NONE || !gpio_get_level(pins.asic_reset))) {
            fan_stop_pending = true;
        }
        portEXIT_CRITICAL(&lock);
    }
}

static void flush_fan_stop(void)
{
    bool pending = false;
    portENTER_CRITICAL(&lock);
    pending = fan_stop_pending;
    portEXIT_CRITICAL(&lock);
    if (!pending) return;
    pthread_mutex_lock(&fan_lock);
    flush_fan_stop_locked();
    pthread_mutex_unlock(&fan_lock);
}

static void try_flush_fan_stop(void)
{
    bool pending = false;
    portENTER_CRITICAL(&lock);
    pending = fan_stop_pending;
    portEXIT_CRITICAL(&lock);
    if (!pending) return;
    if (pthread_mutex_trylock(&fan_lock) == 0) {
        flush_fan_stop_locked();
        pthread_mutex_unlock(&fan_lock);
    }
}

static void check_locked(void)
{
    if (gpio_get_level(pins.asic_trip)) {
        fault = BZM_CONTROL_FAULT_ASIC_TRIP;
        safe_outputs_locked();
    }
}

static void trip_isr(void *arg)
{
    (void)arg;
    portENTER_CRITICAL_ISR(&lock);
    /* Power-up can produce a trip edge while the ASICs are held in reset.
     * A sustained trip still fails check_locked(), including before reset
     * release. Once released, latch even a pulse that has already ended. */
    if (gpio_get_level(pins.asic_reset)) {
        fault = BZM_CONTROL_FAULT_ASIC_TRIP;
        safe_outputs_locked();
    }
    portEXIT_CRITICAL_ISR(&lock);
}

static void tach_isr(void *arg)
{
    (void)arg;
    portENTER_CRITICAL_ISR(&lock);
    ++tach_edges;
    portEXIT_CRITICAL_ISR(&lock);
}

static void monitor(void *arg)
{
    (void)arg;
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&lock);
    check_locked();
    int64_t elapsed = now - tach_window_start_us;
    if (elapsed >= TACH_WINDOW_US) {
        uint64_t rpm = (uint64_t)tach_edges * 30000000ULL / elapsed; /* 2 pulses/rev */
        fan_rpm = rpm > UINT16_MAX ? UINT16_MAX : rpm;
        tach_edges = 0;
        tach_window_start_us = tach_sample_us = now;
    }
    portEXIT_CRITICAL(&lock);
    try_flush_fan_stop();
}

esp_err_t bonanza_gpio_init(const BonanzaPins *pin_config)
{
    if (pin_config == NULL) return ESP_ERR_INVALID_ARG;
    const gpio_num_t required[] = {pin_config->asic_reset, pin_config->asic_trip, pin_config->fan_pwm,
        pin_config->fan_tach, pin_config->core_enable, pin_config->core_power_good, pin_config->enable_5v};
    uint64_t allocated = 0;
    for (unsigned i = 0; i < sizeof(required) / sizeof(required[0]); ++i) {
        if (!GPIO_IS_VALID_GPIO(required[i]) || (allocated & (1ULL << required[i]))) return ESP_ERR_INVALID_ARG;
        allocated |= 1ULL << required[i];
    }
    if (!GPIO_IS_VALID_OUTPUT_GPIO(pin_config->asic_reset) || !GPIO_IS_VALID_OUTPUT_GPIO(pin_config->fan_pwm) ||
        !GPIO_IS_VALID_OUTPUT_GPIO(pin_config->core_enable) || !GPIO_IS_VALID_OUTPUT_GPIO(pin_config->enable_5v))
        return ESP_ERR_INVALID_ARG;
    if (pins_bound && (pins.asic_reset != pin_config->asic_reset || pins.asic_trip != pin_config->asic_trip ||
        pins.fan_pwm != pin_config->fan_pwm || pins.fan_tach != pin_config->fan_tach ||
        pins.core_enable != pin_config->core_enable || pins.core_power_good != pin_config->core_power_good ||
        pins.enable_5v != pin_config->enable_5v)) return ESP_ERR_INVALID_STATE;
    if (ready) return ESP_OK;
    // Retain the map even after partial initialization; registered ISRs must not be retargeted.
    pins = *pin_config;
    pins_bound = true;
    const uint64_t outputs = (1ULL << pins.asic_reset) | (1ULL << pins.enable_5v) |
                             (1ULL << pins.core_enable) | (1ULL << pins.fan_pwm);
    gpio_set_level(pins.asic_reset, 0);
    gpio_set_level(pins.enable_5v, 0);
    gpio_set_level(pins.core_enable, 0);
    gpio_set_level(pins.fan_pwm, 0);
    gpio_config_t config = {.pin_bit_mask = outputs, .mode = GPIO_MODE_INPUT_OUTPUT};
    ESP_RETURN_ON_ERROR(gpio_config(&config), TAG, "safe output configuration failed");
    config = (gpio_config_t){.pin_bit_mask = (1ULL << pins.fan_tach) |
                                           (1ULL << pins.core_power_good), .mode = GPIO_MODE_INPUT};
    ESP_RETURN_ON_ERROR(gpio_config(&config), TAG, "input configuration failed");
    /* The level shifter is high impedance while its ASIC-side rail is off. */
    config = (gpio_config_t){.pin_bit_mask = 1ULL << pins.asic_trip, .mode = GPIO_MODE_INPUT,
                            .pull_down_en = GPIO_PULLDOWN_ENABLE};
    ESP_RETURN_ON_ERROR(gpio_config(&config), TAG, "trip pull-down configuration failed");
    ledc_timer_config_t timer = {.speed_mode = FAN_MODE, .timer_num = FAN_TIMER,
        .duty_resolution = LEDC_TIMER_10_BIT, .freq_hz = 25000, .clk_cfg = LEDC_AUTO_CLK};
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), TAG, "fan timer configuration failed");
    ledc_channel_config_t channel = {.gpio_num = pins.fan_pwm, .speed_mode = FAN_MODE,
        .channel = FAN_CHANNEL, .timer_sel = FAN_TIMER, .duty = 0};
    ESP_RETURN_ON_ERROR(ledc_channel_config(&channel), TAG, "fan PWM configuration failed");
    pwm_ready = true;
    ESP_RETURN_ON_ERROR(ledc_stop(FAN_MODE, FAN_CHANNEL, 0), TAG, "full fan speed failed");
    fan_stop_pending = false;
    esp_err_t err = ESP_OK;
    bool trip_intr_set = false;
    bool trip_isr_added = false;
    bool tach_intr_set = false;
    bool tach_isr_added = false;
    bool timer_created = false;
    /* Keep the trip rising-edge interrupt disabled while reset is held low so
     * power-up glitches cannot pend an edge across reset release. */
    err = gpio_set_intr_type(pins.asic_trip, GPIO_INTR_DISABLE);
    if (err != ESP_OK) goto fail;
    trip_intr_set = true;
    err = gpio_isr_handler_add(pins.asic_trip, trip_isr, NULL);
    if (err != ESP_OK) goto fail;
    trip_isr_added = true;
    err = gpio_set_intr_type(pins.fan_tach, GPIO_INTR_NEGEDGE);
    if (err != ESP_OK) goto fail;
    tach_intr_set = true;
    err = gpio_isr_handler_add(pins.fan_tach, tach_isr, NULL);
    if (err != ESP_OK) goto fail;
    tach_isr_added = true;
    tach_window_start_us = esp_timer_get_time();
    esp_timer_create_args_t args = {.callback = monitor, .name = "bonanza_io"};
    err = esp_timer_create(&args, &monitor_timer);
    if (err != ESP_OK) goto fail;
    timer_created = true;
    err = esp_timer_start_periodic(monitor_timer, 100000);
    if (err != ESP_OK) goto fail;
    ready = true;
    return ESP_OK;

fail:
    if (timer_created && monitor_timer != NULL) {
        (void)esp_timer_delete(monitor_timer);
        monitor_timer = NULL;
    }
    if (tach_isr_added) {
        (void)gpio_isr_handler_remove(pins.fan_tach);
    }
    if (tach_intr_set) {
        (void)gpio_set_intr_type(pins.fan_tach, GPIO_INTR_DISABLE);
    }
    if (trip_isr_added) {
        (void)gpio_isr_handler_remove(pins.asic_trip);
    }
    if (trip_intr_set) {
        (void)gpio_set_intr_type(pins.asic_trip, GPIO_INTR_DISABLE);
    }
    ESP_LOGE(TAG, "Bonanza GPIO initialization failed: %s", esp_err_to_name(err));
    return err;
}

static void status_locked(bzm_control_status_t *status)
{
    bool five_volt = gpio_get_level(pins.enable_5v) != 0;
    bool reset = gpio_get_level(pins.asic_reset) == 0;
    bool trip = gpio_get_level(pins.asic_trip) != 0;
    bool core_enabled = gpio_get_level(pins.core_enable) != 0;
    bool outputs_safe = !five_volt && reset && fan_percent == 100 && !core_enabled;
    *status = (bzm_control_status_t){
        .valid = ready,
        .state = fault != BZM_CONTROL_FAULT_NONE ? BZM_CONTROL_STATE_FAULT_LATCHED :
                 outputs_safe ? BZM_CONTROL_STATE_SAFE_OFF : BZM_CONTROL_STATE_CONTROLLED,
        .fault = fault, .core_enabled = core_enabled,
        .five_volt_enabled = five_volt, .asic_reset_asserted = reset,
        .fan_full = fan_percent == 100, .fan_percent = fan_percent, .trip_input_asserted = trip,
    };
}

enum command { STATUS, SAFE_OFF, CLEAR };
static esp_err_t safety_command(enum command command, bzm_control_status_t *status)
{
    if (status == NULL) return ESP_ERR_INVALID_ARG;
    *status = (bzm_control_status_t){.fault = BZM_CONTROL_FAULT_STATUS_INVALID};
    if (!ready) return ESP_ERR_INVALID_STATE;
    esp_err_t err = ESP_OK;
    portENTER_CRITICAL(&lock);
    check_locked();
    if (command == SAFE_OFF) safe_outputs_locked();
    if (command == CLEAR) {
        if (gpio_get_level(pins.asic_trip) || gpio_get_level(pins.core_enable) ||
            gpio_get_level(pins.core_power_good) || gpio_get_level(pins.enable_5v) ||
            gpio_get_level(pins.asic_reset) || fan_percent != 100) err = ESP_ERR_INVALID_STATE;
        else fault = BZM_CONTROL_FAULT_NONE;
    }
    status_locked(status);
    portEXIT_CRITICAL(&lock);
    if (command == SAFE_OFF || status->asic_reset_asserted) {
        (void)gpio_set_intr_type(pins.asic_trip, GPIO_INTR_DISABLE);
    }
    flush_fan_stop();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Control command %u rejected: fault=%u trip=%u reset=%u 5v=%u",
                 (unsigned)command, (unsigned)status->fault, status->trip_input_asserted,
                 status->asic_reset_asserted, status->five_volt_enabled);
    }
    return err;
}

esp_err_t bonanza_gpio_get_safety_status(bzm_control_status_t *s) { return safety_command(STATUS, s); }
esp_err_t bonanza_gpio_safe_off(bzm_control_status_t *s) { return safety_command(SAFE_OFF, s); }
esp_err_t bonanza_gpio_clear_safety_fault(bzm_control_status_t *s) { return safety_command(CLEAR, s); }

static esp_err_t set_output(gpio_num_t pin, bool enabled)
{
    if (!ready) return ESP_ERR_INVALID_STATE;
    esp_err_t err;
    bool arm_trip_intr = false;
    bool disarm_trip_intr = false;
    portENTER_CRITICAL(&lock);
    check_locked();
    if (enabled && (fault != BZM_CONTROL_FAULT_NONE ||
        (pin == pins.asic_reset && !gpio_get_level(pins.enable_5v)) ||
        (pin == pins.enable_5v && (!gpio_get_level(pins.core_enable) ||
         gpio_get_level(pins.asic_reset) || fan_percent != 100)))) err = ESP_ERR_INVALID_STATE;
    else if (pin == pins.core_enable && !enabled) {
        safe_outputs_locked();
        disarm_trip_intr = true;
        err = ESP_OK;
    } else {
        err = ESP_OK;
        if (pin == pins.enable_5v && !enabled) err = gpio_set_level(pins.asic_reset, 0);
        if (err == ESP_OK) err = gpio_set_level(pin, enabled);
        if (err == ESP_OK && !enabled && (pin == pins.asic_reset || pin == pins.enable_5v)) {
            if (pwm_ready) fan_stop_pending = true;
            fan_percent = 100;
            disarm_trip_intr = true;
        } else if (err == ESP_OK && enabled && pin == pins.asic_reset) {
            arm_trip_intr = true;
        }
    }
    portEXIT_CRITICAL(&lock);
    if (disarm_trip_intr) {
        (void)gpio_set_intr_type(pins.asic_trip, GPIO_INTR_DISABLE);
    } else if (arm_trip_intr) {
        esp_err_t intr_err = gpio_set_intr_type(pins.asic_trip, GPIO_INTR_POSEDGE);
        portENTER_CRITICAL(&lock);
        check_locked();
        if (intr_err != ESP_OK) {
            safe_outputs_locked();
            err = intr_err;
        } else if (fault != BZM_CONTROL_FAULT_NONE) {
            err = ESP_ERR_INVALID_STATE;
        }
        bool tripped = fault != BZM_CONTROL_FAULT_NONE || !gpio_get_level(pins.asic_reset);
        portEXIT_CRITICAL(&lock);
        if (tripped) {
            (void)gpio_set_intr_type(pins.asic_trip, GPIO_INTR_DISABLE);
            flush_fan_stop();
        }
    }
    return err;
}

/* fan_lock serializes the retained request and PWM programming. */
static esp_err_t apply_fan_percent(uint8_t requested)
{
    uint32_t duty = (100U - requested) * FAN_PWM_STEPS / 100U;
    esp_err_t err = ledc_set_duty(FAN_MODE, FAN_CHANNEL, duty);
    portENTER_CRITICAL(&lock);
    check_locked();
    if (fault != BZM_CONTROL_FAULT_NONE || !gpio_get_level(pins.asic_reset)) requested = 100;
    portEXIT_CRITICAL(&lock);
    if (err == ESP_OK) {
        err = requested == 100 ? ledc_stop(FAN_MODE, FAN_CHANNEL, 0) : ledc_update_duty(FAN_MODE, FAN_CHANNEL);
        if (err == ESP_OK) {
            bool stop_after = false;
            portENTER_CRITICAL(&lock);
            if (fault == BZM_CONTROL_FAULT_NONE && gpio_get_level(pins.asic_reset)) {
                fan_percent = requested;
                fan_stop_pending = false;
            } else {
                fan_percent = 100;
                if (requested == 100) {
                    fan_stop_pending = false;
                } else if (pwm_ready) {
                    fan_stop_pending = true;
                    stop_after = true;
                }
            }
            portEXIT_CRITICAL(&lock);
            if (stop_after) flush_fan_stop_locked();
        }
    }
    return err;
}

esp_err_t bonanza_gpio_set_5v_enabled(bool enabled)
{
    esp_err_t err = set_output(pins.enable_5v, enabled);
    flush_fan_stop();
    return err;
}
esp_err_t bonanza_gpio_set_asic_reset(bool high)
{
    if (!ready) return ESP_ERR_INVALID_STATE;
    pthread_mutex_lock(&fan_lock);
    esp_err_t err = gpio_set_direction(pins.asic_reset, GPIO_MODE_INPUT_OUTPUT);
    if (err == ESP_OK) err = set_output(pins.asic_reset, high);
    if (err == ESP_OK && high) {
        err = apply_fan_percent(requested_fan_percent);
        if (err != ESP_OK) {
            portENTER_CRITICAL(&lock);
            safe_outputs_locked();
            portEXIT_CRITICAL(&lock);
        }
    }
    flush_fan_stop_locked();
    pthread_mutex_unlock(&fan_lock);
    return err;
}
esp_err_t bonanza_gpio_set_core_enabled(bool enabled)
{
    esp_err_t err = set_output(pins.core_enable, enabled);
    flush_fan_stop();
    return err;
}

esp_err_t bonanza_gpio_set_fan_percent(float percent)
{
    if (!isfinite(percent) || percent < 0 || percent > 1) return ESP_ERR_INVALID_ARG;
    if (!ready) return ESP_ERR_INVALID_STATE;
    uint8_t requested = lroundf(percent * 100);
    pthread_mutex_lock(&fan_lock);
    esp_err_t err = apply_fan_percent(requested);
    if (err == ESP_OK) requested_fan_percent = requested;
    pthread_mutex_unlock(&fan_lock);
    return err;
}

esp_err_t bonanza_gpio_get_fan_rpm(uint16_t *rpm)
{
    if (rpm == NULL) return ESP_ERR_INVALID_ARG;
    *rpm = 0;
    if (!ready) return ESP_ERR_INVALID_STATE;
    portENTER_CRITICAL(&lock);
    bool fresh = tach_sample_us != 0 && esp_timer_get_time() - tach_sample_us <= TACH_STALE_US;
    if (fresh) *rpm = fan_rpm;
    portEXIT_CRITICAL(&lock);
    return fresh ? ESP_OK : ESP_ERR_TIMEOUT;
}
