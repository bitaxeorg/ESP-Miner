#include <stdlib.h>
#include <string.h>

#include "unity.h"
#include "cJSON.h"
#include "test_nvs_helper.h"
#include "../../main/nvs_config.h"
#include "../../main/display.h"

TEST_CASE("empty NVS returns defaults and reports keys as unset", "[nvs_config]")
{
    nvs_handle_t h = nvs_test_begin();
    nvs_test_load(h);

    char * display = nvs_config_get_string(NVS_CONFIG_DISPLAY);
    char * board_version = nvs_config_get_string(NVS_CONFIG_BOARD_VERSION);
    char * board_model = nvs_config_get_string(NVS_CONFIG_BOARD_MODEL);

    TEST_ASSERT_NOT_NULL(display);
    TEST_ASSERT_EQUAL_STRING(DEFAULT_DISPLAY, display);
    TEST_ASSERT_EQUAL_STRING("000", board_version);
    TEST_ASSERT_EQUAL_STRING("", board_model);
    TEST_ASSERT_FALSE(nvs_config_has_key(NVS_CONFIG_DISPLAY));
    TEST_ASSERT_FALSE(nvs_config_has_key(NVS_CONFIG_BOARD_VERSION));
    TEST_ASSERT_FALSE(nvs_config_has_key(NVS_CONFIG_BOARD_MODEL));

    TEST_ASSERT_TRUE(nvs_config_get_bool(NVS_CONFIG_OTA_BUTTON_REQUIRED));
    TEST_ASSERT_TRUE(nvs_config_get_bool(NVS_CONFIG_AUTO_FAN_SPEED));
    TEST_ASSERT_EQUAL_INT32(-1, nvs_config_get_i32(NVS_CONFIG_DISPLAY_TIMEOUT));
    TEST_ASSERT_EQUAL_UINT16(60, nvs_config_get_u16(NVS_CONFIG_TEMP_TARGET));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, (float)CONFIG_ASIC_FREQUENCY, nvs_config_get_float(NVS_CONFIG_ASIC_FREQUENCY));

    free(display);
    free(board_version);
    free(board_model);
    nvs_test_end();
}

TEST_CASE("typed getters and setters round-trip values and reject invalid keys", "[nvs_config]")
{
    nvs_handle_t h = nvs_test_begin();
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "hostname", "bitaxe-lab"));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_u16(h, "asicvoltage", 1225));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_i32(h, "temp_offset", -4));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_u64(h, "bestdiff", 0x123456789abcdef0ULL));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "asicfrequency_f", "575.5"));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_u16(h, "oc_enabled", 1));
    nvs_test_load(h);

    char * hostname = nvs_config_get_string(NVS_CONFIG_HOSTNAME);
    TEST_ASSERT_EQUAL_STRING("bitaxe-lab", hostname);
    free(hostname);
    TEST_ASSERT_TRUE(nvs_config_has_key(NVS_CONFIG_HOSTNAME));
    TEST_ASSERT_EQUAL_UINT16(1225, nvs_config_get_u16(NVS_CONFIG_ASIC_VOLTAGE));
    TEST_ASSERT_EQUAL_INT32(-4, nvs_config_get_i32(NVS_CONFIG_TEMP_OFFSET));
    TEST_ASSERT_TRUE(nvs_config_get_u64(NVS_CONFIG_BEST_DIFF) == 0x123456789abcdef0ULL);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 575.5f, nvs_config_get_float(NVS_CONFIG_ASIC_FREQUENCY));
    TEST_ASSERT_TRUE(nvs_config_get_bool(NVS_CONFIG_OVERCLOCK_ENABLED));

    nvs_config_set_string(NVS_CONFIG_HOSTNAME, "bitaxe-updated");
    nvs_config_set_string_indexed(NVS_CONFIG_POOL, 0, "{\"stratumURL\":\"pool-a.local\"}");
    nvs_config_set_u16(NVS_CONFIG_ASIC_VOLTAGE, 1180);
    nvs_config_set_i32(NVS_CONFIG_TEMP_OFFSET, 3);
    nvs_config_set_u64(NVS_CONFIG_BEST_DIFF, 424242424242ULL);
    nvs_config_set_float(NVS_CONFIG_ASIC_FREQUENCY, 612.25f);
    nvs_config_set_bool(NVS_CONFIG_OVERCLOCK_ENABLED, false);

    hostname = nvs_config_get_string(NVS_CONFIG_HOSTNAME);
    char * pool0 = nvs_config_get_string_indexed(NVS_CONFIG_POOL, 0);
    TEST_ASSERT_EQUAL_STRING("bitaxe-updated", hostname);
    TEST_ASSERT_EQUAL_STRING("{\"stratumURL\":\"pool-a.local\"}", pool0);
    free(hostname);
    free(pool0);
    TEST_ASSERT_EQUAL_UINT16(1180, nvs_config_get_u16(NVS_CONFIG_ASIC_VOLTAGE));
    TEST_ASSERT_EQUAL_INT32(3, nvs_config_get_i32(NVS_CONFIG_TEMP_OFFSET));
    TEST_ASSERT_TRUE(nvs_config_get_u64(NVS_CONFIG_BEST_DIFF) == 424242424242ULL);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 612.25f, nvs_config_get_float(NVS_CONFIG_ASIC_FREQUENCY));
    TEST_ASSERT_FALSE(nvs_config_get_bool(NVS_CONFIG_OVERCLOCK_ENABLED));

    TEST_ASSERT_NULL(nvs_config_get_string(NVS_CONFIG_COUNT));
    TEST_ASSERT_NULL(nvs_config_get_string(NVS_CONFIG_ASIC_VOLTAGE));
    TEST_ASSERT_NULL(nvs_config_get_string_indexed(NVS_CONFIG_POOL, -1));
    TEST_ASSERT_NULL(nvs_config_get_string_indexed(NVS_CONFIG_POOL, 99));
    TEST_ASSERT_FALSE(nvs_config_has_key(NVS_CONFIG_COUNT));
    nvs_test_end();
}

TEST_CASE("empty string in NVS falls back to default string", "[nvs_config]")
{
    nvs_handle_t h = nvs_test_begin();
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "display", ""));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "boardmodel", ""));
    nvs_test_load(h);

    char * display = nvs_config_get_string(NVS_CONFIG_DISPLAY);
    char * board_model = nvs_config_get_string(NVS_CONFIG_BOARD_MODEL);
    TEST_ASSERT_NOT_NULL(display);
    TEST_ASSERT_EQUAL_STRING(DEFAULT_DISPLAY, display);
    TEST_ASSERT_EQUAL_STRING("", board_model);
    TEST_ASSERT_FALSE(nvs_config_has_key(NVS_CONFIG_DISPLAY));
    TEST_ASSERT_FALSE(nvs_config_has_key(NVS_CONFIG_BOARD_MODEL));

    free(display);
    free(board_model);
    nvs_test_end();
}

TEST_CASE("corrupt float string in NVS falls back to default frequency", "[nvs_config]")
{
    nvs_handle_t h = nvs_test_begin();
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "asicfrequency_f", "not-a-float"));
    nvs_test_load(h);

    TEST_ASSERT_FLOAT_WITHIN(0.01f, (float)CONFIG_ASIC_FREQUENCY, nvs_config_get_float(NVS_CONFIG_ASIC_FREQUENCY));
    TEST_ASSERT_FALSE(nvs_config_has_key(NVS_CONFIG_ASIC_FREQUENCY));
    nvs_test_end();

    h = nvs_test_begin();
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "asicfrequency_f", "500mhz"));
    nvs_test_load(h);

    TEST_ASSERT_FLOAT_WITHIN(0.01f, (float)CONFIG_ASIC_FREQUENCY, nvs_config_get_float(NVS_CONFIG_ASIC_FREQUENCY));
    TEST_ASSERT_FALSE(nvs_config_has_key(NVS_CONFIG_ASIC_FREQUENCY));
    nvs_test_end();
}

TEST_CASE("legacy scalar keys migrate once without overwriting newer keys", "[nvs_config]")
{
    nvs_handle_t h = nvs_test_begin();
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_u16(h, "asicfrequency", 525));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_u16(h, "fanspeed", 75));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "themecolors", "{\"--primary-color\":\"#ff00aa\"}"));
    nvs_test_load(h);

    TEST_ASSERT_FLOAT_WITHIN(0.01f, 525.0f, nvs_config_get_float(NVS_CONFIG_ASIC_FREQUENCY));
    TEST_ASSERT_EQUAL_UINT16(75, nvs_config_get_u16(NVS_CONFIG_MANUAL_FAN_SPEED));
    char * theme_color = nvs_config_get_string(NVS_CONFIG_THEME_COLOR);
    TEST_ASSERT_EQUAL_STRING("#ff00aa", theme_color);
    free(theme_color);
    nvs_test_end();

    h = nvs_test_begin();
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_u16(h, "asicfrequency", 400));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "asicfrequency_f", "600"));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_u16(h, "fanspeed", 50));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_u16(h, "manualfanspeed", 90));
    nvs_test_load(h);

    TEST_ASSERT_FLOAT_WITHIN(0.01f, 600.0f, nvs_config_get_float(NVS_CONFIG_ASIC_FREQUENCY));
    TEST_ASSERT_EQUAL_UINT16(90, nvs_config_get_u16(NVS_CONFIG_MANUAL_FAN_SPEED));
    nvs_test_end();
}

TEST_CASE("legacy stratum keys migrate into pool_1 and pool_2 JSON slots", "[nvs_config]")
{
    nvs_handle_t h = nvs_test_begin();
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "stratumurl", "solo.ckpool.org"));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_u16(h, "stratumport", 3333));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "stratumuser", "bc1qprimary.worker"));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "fbstratumurl", "public-pool.io"));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_u16(h, "fbstratumport", 21496));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "fbstratumuser", "bc1qfallback.worker"));
    nvs_test_load(h);

    char * pool1_str = nvs_config_get_string_indexed(NVS_CONFIG_POOL, 0);
    char * pool2_str = nvs_config_get_string_indexed(NVS_CONFIG_POOL, 1);
    TEST_ASSERT_NOT_NULL(pool1_str);
    TEST_ASSERT_NOT_NULL(pool2_str);

    cJSON * pool1 = cJSON_Parse(pool1_str);
    cJSON * pool2 = cJSON_Parse(pool2_str);
    TEST_ASSERT_NOT_NULL(pool1);
    TEST_ASSERT_NOT_NULL(pool2);

    TEST_ASSERT_EQUAL_STRING("solo.ckpool.org", cJSON_GetObjectItem(pool1, "stratumURL")->valuestring);
    TEST_ASSERT_EQUAL_INT(3333, cJSON_GetObjectItem(pool1, "stratumPort")->valueint);
    TEST_ASSERT_EQUAL_STRING("bc1qprimary.worker", cJSON_GetObjectItem(pool1, "stratumUser")->valuestring);

    TEST_ASSERT_EQUAL_STRING("public-pool.io", cJSON_GetObjectItem(pool2, "stratumURL")->valuestring);
    TEST_ASSERT_EQUAL_INT(21496, cJSON_GetObjectItem(pool2, "stratumPort")->valueint);
    TEST_ASSERT_EQUAL_STRING("bc1qfallback.worker", cJSON_GetObjectItem(pool2, "stratumUser")->valuestring);

    cJSON_Delete(pool1);
    cJSON_Delete(pool2);
    free(pool1_str);
    free(pool2_str);
    nvs_test_end();
}

TEST_CASE("legacy pool order migration reorders pools by prim_idx and sec_idx", "[nvs_config]")
{
    nvs_handle_t h = nvs_test_begin();
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "pool_1", "{\"stratumURL\":\"slot0\"}"));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "pool_2", "{\"stratumURL\":\"slot1\"}"));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "pool_3", "{\"stratumURL\":\"slot2\"}"));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_u16(h, "prim_idx", 2));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_u16(h, "sec_idx", 0));
    nvs_test_load(h);

    char * p0 = nvs_config_get_string_indexed(NVS_CONFIG_POOL, 0);
    char * p1 = nvs_config_get_string_indexed(NVS_CONFIG_POOL, 1);
    char * p2 = nvs_config_get_string_indexed(NVS_CONFIG_POOL, 2);

    TEST_ASSERT_EQUAL_STRING("{\"stratumURL\":\"slot2\"}", p0);
    TEST_ASSERT_EQUAL_STRING("{\"stratumURL\":\"slot0\"}", p1);
    TEST_ASSERT_EQUAL_STRING("{\"stratumURL\":\"slot1\"}", p2);

    free(p0);
    free(p1);
    free(p2);
    nvs_test_end();
}
