#include "unity.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "../../main/nvs_config.h"

static int64_t test_time_us;
static bool button_required;
static bool pin_pending_nvs;
static int pin_pending_writes;
static esp_err_t test_flush_err;
static esp_reset_reason_t test_reset_reason;
static uint32_t test_random_value;

static int64_t test_get_time(void)
{
    return test_time_us;
}

static bool test_get_bool(NvsConfigKey key)
{
    if (key == NVS_CONFIG_OTA_BUTTON_REQUIRED) {
        return button_required;
    }
    TEST_ASSERT_EQUAL(NVS_CONFIG_OTA_PIN_PENDING, key);
    return pin_pending_nvs;
}

static void test_set_bool(NvsConfigKey key, bool value)
{
    TEST_ASSERT_EQUAL(NVS_CONFIG_OTA_PIN_PENDING, key);
    pin_pending_nvs = value;
    pin_pending_writes++;
}

static esp_err_t test_nvs_flush(void)
{
    return test_flush_err;
}

static esp_reset_reason_t test_get_reset_reason(void)
{
    return test_reset_reason;
}

static uint32_t test_esp_random(void)
{
    return test_random_value;
}

#define esp_timer_get_time test_get_time
#define nvs_config_get_bool test_get_bool
#define nvs_config_set_bool test_set_bool
#define nvs_config_flush test_nvs_flush
#define esp_reset_reason test_get_reset_reason
#define esp_random test_esp_random
#include "../../main/ota_security.c"
#undef esp_timer_get_time
#undef nvs_config_get_bool
#undef nvs_config_set_bool
#undef nvs_config_flush
#undef esp_reset_reason
#undef esp_random

static void reset_security(void)
{
    test_time_us = 0;
    button_required = true;
    pin_pending_nvs = false;
    pin_pending_writes = 0;
    test_flush_err = ESP_OK;
    test_reset_reason = ESP_RST_POWERON;
    test_random_value = 42069;
    ota_security_init(true);
    ota_security_lock();
}

TEST_CASE("OTA is locked until a physical button press", "[ota_security]")
{
    reset_security();
    TEST_ASSERT_FALSE(ota_security_is_update_allowed());
    TEST_ASSERT_EQUAL_UINT32(0, ota_security_remaining_seconds());
    ota_security_unlock_from_button();
    TEST_ASSERT_TRUE(ota_security_is_update_allowed());
    TEST_ASSERT_EQUAL_UINT32(120, ota_security_remaining_seconds());
}

TEST_CASE("OTA unlock expires exactly after two minutes", "[ota_security]")
{
    reset_security();
    ota_security_unlock_from_button();
    test_time_us = 120LL * 1000000 - 1;
    TEST_ASSERT_TRUE(ota_security_is_update_allowed());
    TEST_ASSERT_EQUAL_UINT32(1, ota_security_remaining_seconds());
    test_time_us++;
    TEST_ASSERT_FALSE(ota_security_is_update_allowed());
    TEST_ASSERT_EQUAL_UINT32(0, ota_security_remaining_seconds());
}

TEST_CASE("Another button press renews the OTA window after long uptime", "[ota_security]")
{
    reset_security();
    test_time_us = 5000000000LL;
    ota_security_unlock_from_button();
    test_time_us += 119LL * 1000000;
    ota_security_unlock_from_button();
    test_time_us += 2LL * 1000000;
    TEST_ASSERT_TRUE(ota_security_is_update_allowed());
    TEST_ASSERT_EQUAL_UINT32(118, ota_security_remaining_seconds());
}

TEST_CASE("OTA protection opt-out allows remote updates without a press", "[ota_security]")
{
    reset_security();
    button_required = false;
    TEST_ASSERT_TRUE(ota_security_is_update_allowed());
    TEST_ASSERT_EQUAL_UINT32(0, ota_security_remaining_seconds());
    button_required = true;
    TEST_ASSERT_FALSE(ota_security_is_update_allowed());
}

TEST_CASE("Relocking OTA clears a previous physical unlock", "[ota_security]")
{
    reset_security();
    ota_security_unlock_from_button();
    ota_security_lock();
    TEST_ASSERT_FALSE(ota_security_is_update_allowed());
    TEST_ASSERT_EQUAL_UINT32(0, ota_security_remaining_seconds());
}

TEST_CASE("Recovery PIN request validates prerequisites and deduplicates writes", "[ota_security]")
{
    reset_security();
    uint32_t remaining = 99;
    TEST_ASSERT_EQUAL(OTA_PIN_REQ_NO_DISPLAY, ota_security_request_pin(false, &remaining));
    TEST_ASSERT_EQUAL_UINT32(0, remaining);
    TEST_ASSERT_FALSE(pin_pending_nvs);

    ota_security_unlock_from_button();
    TEST_ASSERT_EQUAL(OTA_PIN_REQ_ALREADY_UNLOCKED, ota_security_request_pin(true, &remaining));
    ota_security_lock();

    TEST_ASSERT_EQUAL(OTA_PIN_REQ_OK, ota_security_request_pin(true, &remaining));
    TEST_ASSERT_EQUAL_UINT32(OTA_PIN_PENDING_DURATION_S, remaining);
    TEST_ASSERT_TRUE(pin_pending_nvs);
    TEST_ASSERT_EQUAL(1, pin_pending_writes);

    test_time_us = 30LL * 1000000;
    TEST_ASSERT_EQUAL(OTA_PIN_REQ_ALREADY_PENDING, ota_security_request_pin(true, &remaining));
    TEST_ASSERT_EQUAL_UINT32(90, remaining);
    TEST_ASSERT_EQUAL(1, pin_pending_writes);

    test_time_us = 120LL * 1000000;
    TEST_ASSERT_EQUAL_UINT32(0, ota_security_pin_pending_remaining_seconds());
    TEST_ASSERT_FALSE(pin_pending_nvs);
    TEST_ASSERT_EQUAL(2, pin_pending_writes);
}

TEST_CASE("Recovery PIN activates only on cold boot with an active display", "[ota_security]")
{
    reset_security();
    pin_pending_nvs = true;
    test_reset_reason = ESP_RST_SW;
    ota_security_init(true);
    TEST_ASSERT_FALSE(pin_pending_nvs);
    TEST_ASSERT_EQUAL_UINT32(0, ota_security_pin_active_remaining_seconds());

    reset_security();
    pin_pending_nvs = true;
    test_reset_reason = ESP_RST_POWERON;
    ota_security_init(false);
    TEST_ASSERT_FALSE(pin_pending_nvs);
    TEST_ASSERT_EQUAL_UINT32(0, ota_security_pin_active_remaining_seconds());

    reset_security();
    pin_pending_nvs = true;
    test_reset_reason = ESP_RST_POWERON;
    test_random_value = 7042;
    ota_security_init(true);
    TEST_ASSERT_FALSE(pin_pending_nvs);

    char pin[OTA_PIN_BUF_SIZE];
    uint32_t remaining = 0;
    TEST_ASSERT_TRUE(ota_security_get_active_pin(pin, sizeof(pin), &remaining));
    TEST_ASSERT_EQUAL_STRING("007042", pin);
    TEST_ASSERT_EQUAL_UINT32(OTA_PIN_VALID_DURATION_S, remaining);
    TEST_ASSERT_EQUAL_UINT32(OTA_PIN_MAX_ATTEMPTS, ota_security_pin_attempts_left());
    ota_security_status_t status = {0};
    ota_security_get_status(&status);
    TEST_ASSERT_EQUAL_UINT32(0, status.pending_remaining_s);
    TEST_ASSERT_EQUAL_UINT32(OTA_PIN_VALID_DURATION_S, status.active_remaining_s);
    TEST_ASSERT_EQUAL_UINT32(OTA_PIN_MAX_ATTEMPTS, status.attempts_left);
    TEST_ASSERT_EQUAL_UINT32(0, status.unlock_remaining_s);
    TEST_ASSERT_EQUAL(OTA_PIN_REQ_ALREADY_ACTIVE, ota_security_request_pin(true, NULL));
}

TEST_CASE("Recovery PIN unlocks OTA on match and clears after exhaustion or expiry", "[ota_security]")
{
    reset_security();
    pin_pending_nvs = true;
    test_random_value = 123456;
    ota_security_init(true);

    uint32_t left = 0;
    TEST_ASSERT_EQUAL(OTA_PIN_VERIFY_INVALID, ota_security_verify_pin("000000", &left));
    TEST_ASSERT_EQUAL_UINT32(2, left);
    TEST_ASSERT_FALSE(ota_security_is_update_allowed());

    TEST_ASSERT_EQUAL(OTA_PIN_VERIFY_OK, ota_security_verify_pin("123456", &left));
    TEST_ASSERT_TRUE(ota_security_is_update_allowed());
    TEST_ASSERT_EQUAL_UINT32(120, ota_security_remaining_seconds());
    TEST_ASSERT_EQUAL_UINT32(0, ota_security_pin_active_remaining_seconds());
    TEST_ASSERT_EQUAL(OTA_PIN_VERIFY_INACTIVE, ota_security_verify_pin("123456", &left));

    reset_security();
    pin_pending_nvs = true;
    test_random_value = 654321;
    ota_security_init(true);
    TEST_ASSERT_EQUAL(OTA_PIN_VERIFY_INVALID, ota_security_verify_pin("111111", &left));
    TEST_ASSERT_EQUAL(OTA_PIN_VERIFY_INVALID, ota_security_verify_pin("222222", &left));
    TEST_ASSERT_EQUAL(OTA_PIN_VERIFY_EXHAUSTED, ota_security_verify_pin("333333", &left));
    TEST_ASSERT_EQUAL_UINT32(0, left);
    TEST_ASSERT_EQUAL(OTA_PIN_VERIFY_INACTIVE, ota_security_verify_pin("654321", &left));

    reset_security();
    pin_pending_nvs = true;
    test_random_value = 999999;
    ota_security_init(true);
    test_time_us = (int64_t)OTA_PIN_VALID_DURATION_S * 1000000;
    TEST_ASSERT_EQUAL(OTA_PIN_VERIFY_INACTIVE, ota_security_verify_pin("999999", &left));
}

TEST_CASE("Button unlock clears pending request and active recovery PIN", "[ota_security]")
{
    reset_security();
    TEST_ASSERT_EQUAL(OTA_PIN_REQ_OK, ota_security_request_pin(true, NULL));
    TEST_ASSERT_TRUE(pin_pending_nvs);
    ota_security_unlock_from_button();
    TEST_ASSERT_FALSE(pin_pending_nvs);
    TEST_ASSERT_EQUAL_UINT32(0, ota_security_pin_pending_remaining_seconds());

    reset_security();
    pin_pending_nvs = true;
    ota_security_init(true);
    TEST_ASSERT_TRUE(ota_security_get_active_pin(NULL, 0, NULL));
    ota_security_unlock_from_button();
    TEST_ASSERT_FALSE(ota_security_get_active_pin(NULL, 0, NULL));
}

TEST_CASE("Recovery PIN request propagates NVS storage errors", "[ota_security]")
{
    reset_security();
    test_flush_err = ESP_FAIL;
    uint32_t remaining = 99;
    TEST_ASSERT_EQUAL(OTA_PIN_REQ_STORAGE_ERROR, ota_security_request_pin(true, &remaining));
    TEST_ASSERT_EQUAL_UINT32(0, remaining);
    TEST_ASSERT_FALSE(pin_pending_nvs);

    pin_pending_nvs = true;
    ota_security_init(true);
    TEST_ASSERT_EQUAL_UINT32(0, ota_security_pin_active_remaining_seconds());
}
