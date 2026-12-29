#ifndef OTA_SECURITY_H_
#define OTA_SECURITY_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define OTA_PIN_LENGTH 6
#define OTA_PIN_BUF_SIZE (OTA_PIN_LENGTH + 1)
#define OTA_PIN_PENDING_DURATION_S 120
#define OTA_PIN_VALID_DURATION_S 300
#define OTA_PIN_MAX_ATTEMPTS 3

typedef enum {
    OTA_PIN_REQ_OK = 0,
    OTA_PIN_REQ_ALREADY_PENDING,
    OTA_PIN_REQ_ALREADY_ACTIVE,
    OTA_PIN_REQ_ALREADY_UNLOCKED,
    OTA_PIN_REQ_NO_DISPLAY,
    OTA_PIN_REQ_STORAGE_ERROR,
} ota_pin_request_result_t;

typedef enum {
    OTA_PIN_VERIFY_OK = 0,
    OTA_PIN_VERIFY_INVALID,
    OTA_PIN_VERIFY_EXHAUSTED,
    OTA_PIN_VERIFY_INACTIVE,
} ota_pin_verify_result_t;

typedef struct {
    uint32_t pending_remaining_s;
    uint32_t active_remaining_s;
    uint32_t attempts_left;
    uint32_t unlock_remaining_s;
} ota_security_status_t;

void ota_security_init(bool has_display);
void ota_security_check_expiry(void);
void ota_security_unlock_from_button(void);
void ota_security_lock(void);
uint32_t ota_security_remaining_seconds(void);
bool ota_security_is_update_allowed(void);
void ota_security_get_status(ota_security_status_t *out);

ota_pin_request_result_t ota_security_request_pin(bool has_display, uint32_t *pending_remaining_s);
uint32_t ota_security_pin_pending_remaining_seconds(void);
bool ota_security_get_active_pin(char *out_pin, size_t out_len, uint32_t *remaining_s);
uint32_t ota_security_pin_active_remaining_seconds(void);
uint32_t ota_security_pin_attempts_left(void);
ota_pin_verify_result_t ota_security_verify_pin(const char *pin, uint32_t *attempts_left);

#endif
