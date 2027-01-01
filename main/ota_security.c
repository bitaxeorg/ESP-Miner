#include "ota_security.h"
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs_config.h"

#define OTA_UNLOCK_DURATION_US (120LL * 1000000)
#define OTA_PIN_PENDING_DURATION_US ((int64_t)OTA_PIN_PENDING_DURATION_S * 1000000)
#define OTA_PIN_VALID_DURATION_US ((int64_t)OTA_PIN_VALID_DURATION_S * 1000000)

static pthread_mutex_t ota_mutex = PTHREAD_MUTEX_INITIALIZER;
static int64_t unlock_deadline_us;
static int64_t pending_deadline_us;
static int64_t pin_deadline_us;
static uint32_t pin_attempts_left;
static char active_pin[OTA_PIN_BUF_SIZE];

static uint32_t remaining_seconds_from_deadline(int64_t deadline_us, int64_t now_us)
{
    int64_t remaining_us = deadline_us - now_us;
    return remaining_us > 0 ? (uint32_t)((remaining_us + 999999) / 1000000) : 0;
}

static void clear_active_pin_locked(void)
{
    memset(active_pin, 0, sizeof(active_pin));
    pin_deadline_us = 0;
    pin_attempts_left = 0;
}

static void expire_state_locked(int64_t now_us)
{
    if (pending_deadline_us != 0 && now_us >= pending_deadline_us) {
        nvs_config_set_bool(NVS_CONFIG_OTA_PIN_PENDING, false);
        if (nvs_config_flush() == ESP_OK) {
            pending_deadline_us = 0;
        }
    }
    if (pin_deadline_us != 0 && now_us >= pin_deadline_us) {
        clear_active_pin_locked();
    }
}

void ota_security_check_expiry(void)
{
    pthread_mutex_lock(&ota_mutex);
    expire_state_locked(esp_timer_get_time());
    pthread_mutex_unlock(&ota_mutex);
}

void ota_security_init(bool has_display)
{
    pthread_mutex_lock(&ota_mutex);
    pending_deadline_us = 0;
    clear_active_pin_locked();

    bool pending = nvs_config_get_bool(NVS_CONFIG_OTA_PIN_PENDING);
    if (pending) {
        nvs_config_set_bool(NVS_CONFIG_OTA_PIN_PENDING, false);
        if (nvs_config_flush() == ESP_OK &&
            has_display && esp_reset_reason() == ESP_RST_POWERON) {
            uint32_t code = esp_random() % 1000000;
            snprintf(active_pin, sizeof(active_pin), "%06" PRIu32, code);
            pin_deadline_us = esp_timer_get_time() + OTA_PIN_VALID_DURATION_US;
            pin_attempts_left = OTA_PIN_MAX_ATTEMPTS;
        }
    }
    pthread_mutex_unlock(&ota_mutex);
}

void ota_security_unlock_from_button(void)
{
    pthread_mutex_lock(&ota_mutex);
    unlock_deadline_us = esp_timer_get_time() + OTA_UNLOCK_DURATION_US;
    clear_active_pin_locked();
    if (pending_deadline_us != 0) {
        nvs_config_set_bool(NVS_CONFIG_OTA_PIN_PENDING, false);
        if (nvs_config_flush() == ESP_OK) {
            pending_deadline_us = 0;
        }
    }
    pthread_mutex_unlock(&ota_mutex);
}

void ota_security_lock(void)
{
    pthread_mutex_lock(&ota_mutex);
    unlock_deadline_us = 0;
    pthread_mutex_unlock(&ota_mutex);
}

uint32_t ota_security_remaining_seconds(void)
{
    pthread_mutex_lock(&ota_mutex);
    uint32_t remaining = remaining_seconds_from_deadline(unlock_deadline_us, esp_timer_get_time());
    pthread_mutex_unlock(&ota_mutex);
    return remaining;
}

bool ota_security_is_update_allowed(void)
{
    return !nvs_config_get_bool(NVS_CONFIG_OTA_BUTTON_REQUIRED) || ota_security_remaining_seconds() > 0;
}

void ota_security_get_status(ota_security_status_t *out)
{
    if (!out) {
        return;
    }

    pthread_mutex_lock(&ota_mutex);
    int64_t now_us = esp_timer_get_time();
    expire_state_locked(now_us);
    out->pending_remaining_s = remaining_seconds_from_deadline(pending_deadline_us, now_us);
    out->active_remaining_s = remaining_seconds_from_deadline(pin_deadline_us, now_us);
    out->attempts_left = out->active_remaining_s > 0 ? pin_attempts_left : 0;
    out->unlock_remaining_s = remaining_seconds_from_deadline(unlock_deadline_us, now_us);
    pthread_mutex_unlock(&ota_mutex);
}

ota_pin_request_result_t ota_security_request_pin(bool has_display, uint32_t *pending_remaining_s)
{
    if (pending_remaining_s) {
        *pending_remaining_s = 0;
    }

    pthread_mutex_lock(&ota_mutex);
    int64_t now_us = esp_timer_get_time();
    expire_state_locked(now_us);

    ota_pin_request_result_t result = OTA_PIN_REQ_OK;
    if (!has_display) {
        result = OTA_PIN_REQ_NO_DISPLAY;
    } else if (unlock_deadline_us != 0 && now_us < unlock_deadline_us) {
        result = OTA_PIN_REQ_ALREADY_UNLOCKED;
    } else if (pin_deadline_us != 0 && now_us < pin_deadline_us && pin_attempts_left > 0) {
        result = OTA_PIN_REQ_ALREADY_ACTIVE;
    } else if (pending_deadline_us != 0 && now_us < pending_deadline_us) {
        result = OTA_PIN_REQ_ALREADY_PENDING;
        if (pending_remaining_s) {
            *pending_remaining_s = remaining_seconds_from_deadline(pending_deadline_us, now_us);
        }
    } else {
        nvs_config_set_bool(NVS_CONFIG_OTA_PIN_PENDING, true);
        if (nvs_config_flush() != ESP_OK) {
            nvs_config_set_bool(NVS_CONFIG_OTA_PIN_PENDING, false);
            result = OTA_PIN_REQ_STORAGE_ERROR;
        } else {
            pending_deadline_us = esp_timer_get_time() + OTA_PIN_PENDING_DURATION_US;
            if (pending_remaining_s) {
                *pending_remaining_s = OTA_PIN_PENDING_DURATION_S;
            }
        }
    }
    pthread_mutex_unlock(&ota_mutex);
    return result;
}

uint32_t ota_security_pin_pending_remaining_seconds(void)
{
    pthread_mutex_lock(&ota_mutex);
    int64_t now_us = esp_timer_get_time();
    expire_state_locked(now_us);
    uint32_t remaining = remaining_seconds_from_deadline(pending_deadline_us, now_us);
    pthread_mutex_unlock(&ota_mutex);
    return remaining;
}

bool ota_security_get_active_pin(char *out_pin, size_t out_len, uint32_t *remaining_s)
{
    pthread_mutex_lock(&ota_mutex);
    int64_t now_us = esp_timer_get_time();
    expire_state_locked(now_us);

    bool active = (pin_deadline_us != 0 && now_us < pin_deadline_us && pin_attempts_left > 0);
    if (active) {
        if (out_pin && out_len >= OTA_PIN_BUF_SIZE) {
            memcpy(out_pin, active_pin, OTA_PIN_BUF_SIZE);
        }
        if (remaining_s) {
            *remaining_s = remaining_seconds_from_deadline(pin_deadline_us, now_us);
        }
    } else {
        if (out_pin && out_len > 0) {
            out_pin[0] = '\0';
        }
        if (remaining_s) {
            *remaining_s = 0;
        }
    }
    pthread_mutex_unlock(&ota_mutex);
    return active;
}

uint32_t ota_security_pin_active_remaining_seconds(void)
{
    uint32_t remaining = 0;
    ota_security_get_active_pin(NULL, 0, &remaining);
    return remaining;
}

uint32_t ota_security_pin_attempts_left(void)
{
    pthread_mutex_lock(&ota_mutex);
    int64_t now_us = esp_timer_get_time();
    expire_state_locked(now_us);
    uint32_t left = (pin_deadline_us != 0 && now_us < pin_deadline_us) ? pin_attempts_left : 0;
    pthread_mutex_unlock(&ota_mutex);
    return left;
}

ota_pin_verify_result_t ota_security_verify_pin(const char *pin, uint32_t *attempts_left)
{
    bool well_formed = (pin != NULL && strlen(pin) == OTA_PIN_LENGTH);
    ota_pin_verify_result_t result = OTA_PIN_VERIFY_INACTIVE;
    uint32_t left = 0;

    pthread_mutex_lock(&ota_mutex);
    int64_t now_us = esp_timer_get_time();
    expire_state_locked(now_us);

    if (pin_deadline_us != 0 && now_us < pin_deadline_us && pin_attempts_left > 0) {
        uint8_t diff = 0;
        if (well_formed) {
            for (size_t i = 0; i < OTA_PIN_LENGTH; i++) {
                diff |= (uint8_t)(pin[i] ^ active_pin[i]);
            }
        }
        if (well_formed && diff == 0) {
            clear_active_pin_locked();
            unlock_deadline_us = now_us + OTA_UNLOCK_DURATION_US;
            result = OTA_PIN_VERIFY_OK;
        } else {
            pin_attempts_left--;
            left = pin_attempts_left;
            if (pin_attempts_left == 0) {
                clear_active_pin_locked();
                result = OTA_PIN_VERIFY_EXHAUSTED;
            } else {
                result = OTA_PIN_VERIFY_INVALID;
            }
        }
    }
    pthread_mutex_unlock(&ota_mutex);

    if (attempts_left) {
        *attempts_left = left;
    }
    return result;
}
