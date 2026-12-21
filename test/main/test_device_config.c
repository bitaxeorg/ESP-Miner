#include <stdlib.h>
#include <string.h>

#include "unity.h"
#include "test_nvs_helper.h"
#include "../../main/global_state.h"
#include "../../main/nvs_config.h"
#include "../../main/power/TPS546.h"

const TPS546_CONFIG TPS546_CONFIG_DEFAULT = {0};
const TPS546_CONFIG TPS546_CONFIG_HEX = {0};
const TPS546_CONFIG TPS546_CONFIG_GAMMA_TURBO = {0};
const TPS546_CONFIG TPS546_CONFIG_NAJA_DUO = {0};
const TPS546_CONFIG TPS546_CONFIG_GAMMA_HEX = {0};

#define TAG test_device_pins_tag
#include "../../main/device_pins.c"
#undef TAG

#define TAG test_device_config_tag
#include "../../main/device_config.c"
#undef TAG

static GlobalState *state = NULL;

static nvs_handle_t device_config_test_begin(void)
{
    state = calloc(1, sizeof(GlobalState));
    TEST_ASSERT_NOT_NULL(state);
    return nvs_test_begin();
}

static void device_config_test_end(bool custom_model_allocated)
{
    if (state) {
        free((void *)state->DEVICE_CONFIG.board_version);
        if (custom_model_allocated) {
            free((void *)state->DEVICE_CONFIG.board_model);
        }
        free(state);
        state = NULL;
    }
    nvs_test_end();
}

TEST_CASE("missing or empty boardmodel falls back to supported boardversion", "[device_config]")
{
    nvs_handle_t h = device_config_test_begin();
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "boardversion", "601"));
    nvs_test_load(h);

    TEST_ASSERT_EQUAL(ESP_OK, device_config_init(state));
    TEST_ASSERT_EQUAL_STRING("601", state->DEVICE_CONFIG.board_model);
    TEST_ASSERT_EQUAL_STRING("601", state->DEVICE_CONFIG.board_version);
    TEST_ASSERT_EQUAL(GAMMA, state->DEVICE_CONFIG.family.id);
    TEST_ASSERT_EQUAL(BM1370, state->DEVICE_CONFIG.family.asic.id);
    TEST_ASSERT_NOT_NULL(state->DEVICE_CONFIG.pins.i2c);
    TEST_ASSERT_EQUAL(DEFAULT_I2C_PINS.sda, state->DEVICE_CONFIG.pins.i2c->sda);
    TEST_ASSERT_EQUAL(DEFAULT_I2C_PINS.scl, state->DEVICE_CONFIG.pins.i2c->scl);
    TEST_ASSERT_NOT_NULL(state->DEVICE_CONFIG.pins.bap);
    TEST_ASSERT_EQUAL(DEFAULT_BAP_PINS.tx, state->DEVICE_CONFIG.pins.bap->tx);
    TEST_ASSERT_EQUAL(DEFAULT_BAP_PINS.rx, state->DEVICE_CONFIG.pins.bap->rx);
    TEST_ASSERT_TRUE(state->DEVICE_CONFIG.EMC2101);
    TEST_ASSERT_TRUE(state->DEVICE_CONFIG.TPS546);
    TEST_ASSERT_EQUAL_UINT16(5, state->DEVICE_CONFIG.family.nominal_voltage);
    device_config_test_end(false);

    h = device_config_test_begin();
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "boardversion", "601"));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "boardmodel", ""));
    nvs_test_load(h);

    TEST_ASSERT_EQUAL(ESP_OK, device_config_init(state));
    TEST_ASSERT_EQUAL_STRING("601", state->DEVICE_CONFIG.board_model);
    TEST_ASSERT_EQUAL_STRING("601", state->DEVICE_CONFIG.board_version);
    TEST_ASSERT_EQUAL(GAMMA, state->DEVICE_CONFIG.family.id);
    device_config_test_end(false);
}

TEST_CASE("explicit boardmodel takes precedence over boardversion for hardware lookup", "[device_config]")
{
    nvs_handle_t h = device_config_test_begin();
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "boardmodel", "601"));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "boardversion", "401"));
    nvs_test_load(h);

    TEST_ASSERT_EQUAL(ESP_OK, device_config_init(state));
    TEST_ASSERT_EQUAL_STRING("601", state->DEVICE_CONFIG.board_model);
    TEST_ASSERT_EQUAL_STRING("401", state->DEVICE_CONFIG.board_version);
    TEST_ASSERT_EQUAL(GAMMA, state->DEVICE_CONFIG.family.id);
    TEST_ASSERT_EQUAL(BM1370, state->DEVICE_CONFIG.family.asic.id);
    TEST_ASSERT_TRUE(state->DEVICE_CONFIG.TPS546);
    TEST_ASSERT_FALSE(state->DEVICE_CONFIG.DS4432U);
    TEST_ASSERT_FALSE(state->DEVICE_CONFIG.INA260);
    device_config_test_end(false);
}

TEST_CASE("601/601a alias loads 601 hardware with 601a display name and 12V override", "[device_config]")
{
    nvs_handle_t h = device_config_test_begin();
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "boardmodel", "601"));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "boardversion", "601a"));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_u16(h, "nominal_voltage", 12));
    nvs_test_load(h);

    TEST_ASSERT_EQUAL(ESP_OK, device_config_init(state));
    TEST_ASSERT_EQUAL_STRING("601", state->DEVICE_CONFIG.board_model);
    TEST_ASSERT_EQUAL_STRING("601a", state->DEVICE_CONFIG.board_version);
    TEST_ASSERT_EQUAL(GAMMA, state->DEVICE_CONFIG.family.id);
    TEST_ASSERT_NOT_NULL(state->DEVICE_CONFIG.pins.i2c);
    TEST_ASSERT_EQUAL(GPIO_NUM_47, state->DEVICE_CONFIG.pins.i2c->sda);
    TEST_ASSERT_EQUAL(GPIO_NUM_48, state->DEVICE_CONFIG.pins.i2c->scl);
    TEST_ASSERT_TRUE(state->DEVICE_CONFIG.TPS546);
    TEST_ASSERT_TRUE(state->DEVICE_CONFIG.EMC2101);
    TEST_ASSERT_EQUAL_UINT16(12, state->DEVICE_CONFIG.family.nominal_voltage);
    device_config_test_end(false);
}

TEST_CASE("model-only configuration uses boardmodel as display name when boardversion is unset", "[device_config]")
{
    nvs_handle_t h = device_config_test_begin();
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "boardmodel", "601"));
    nvs_test_load(h);

    TEST_ASSERT_EQUAL(ESP_OK, device_config_init(state));
    TEST_ASSERT_EQUAL_STRING("601", state->DEVICE_CONFIG.board_model);
    TEST_ASSERT_EQUAL_STRING("601", state->DEVICE_CONFIG.board_version);
    TEST_ASSERT_EQUAL(GAMMA, state->DEVICE_CONFIG.family.id);
    device_config_test_end(false);
}

TEST_CASE("color-board model loads color I2C and I80 pins with custom boardversion", "[device_config]")
{
    nvs_handle_t h = device_config_test_begin();
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "boardmodel", "1201"));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "boardversion", "1201a"));
    nvs_test_load(h);

    TEST_ASSERT_EQUAL(ESP_OK, device_config_init(state));
    TEST_ASSERT_EQUAL_STRING("1201", state->DEVICE_CONFIG.board_model);
    TEST_ASSERT_EQUAL_STRING("1201a", state->DEVICE_CONFIG.board_version);
    TEST_ASSERT_EQUAL(NAJA_DUO, state->DEVICE_CONFIG.family.id);
    TEST_ASSERT_NOT_NULL(state->DEVICE_CONFIG.pins.i2c);
    TEST_ASSERT_EQUAL(BITAXE_COLOR_I2C_PINS.sda, state->DEVICE_CONFIG.pins.i2c->sda);
    TEST_ASSERT_EQUAL(BITAXE_COLOR_I2C_PINS.scl, state->DEVICE_CONFIG.pins.i2c->scl);
    TEST_ASSERT_EQUAL_PTR(&ST7789_I80_PINS, state->DEVICE_CONFIG.pins.i80);
    TEST_ASSERT_NULL(state->DEVICE_CONFIG.pins.bap);
    TEST_ASSERT_TRUE(state->DEVICE_CONFIG.EMC2103);
    TEST_ASSERT_TRUE(state->DEVICE_CONFIG.asic_enable);
    TEST_ASSERT_TRUE(state->DEVICE_CONFIG.asic_enable_active_high);
    device_config_test_end(false);
}

TEST_CASE("peripheral and 12V NVS overrides apply on top of matched boardmodel", "[device_config]")
{
    nvs_handle_t h = device_config_test_begin();
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "boardmodel", "601"));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "boardversion", "601a"));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_u16(h, "EMC2101", 0));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_u16(h, "EMC2103", 1));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_u16(h, "TMP1075", 1));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_u16(h, "plug_sense", 1));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_u16(h, "asic_enable", 1));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_i32(h, "temp_offset", 7));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_u16(h, "power_cons_tgt", 25));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_u16(h, "nominal_voltage", 12));
    nvs_test_load(h);

    TEST_ASSERT_EQUAL(ESP_OK, device_config_init(state));
    TEST_ASSERT_EQUAL(GAMMA, state->DEVICE_CONFIG.family.id);
    TEST_ASSERT_NOT_NULL(state->DEVICE_CONFIG.pins.i2c);
    TEST_ASSERT_TRUE(state->DEVICE_CONFIG.TPS546);
    TEST_ASSERT_FALSE(state->DEVICE_CONFIG.EMC2101);
    TEST_ASSERT_TRUE(state->DEVICE_CONFIG.EMC2103);
    TEST_ASSERT_TRUE(state->DEVICE_CONFIG.TMP1075);
    TEST_ASSERT_TRUE(state->DEVICE_CONFIG.plug_sense);
    TEST_ASSERT_TRUE(state->DEVICE_CONFIG.asic_enable);
    TEST_ASSERT_EQUAL_INT8(7, state->DEVICE_CONFIG.temp_offset);
    TEST_ASSERT_EQUAL_UINT16(25, state->DEVICE_CONFIG.power_consumption_target);
    TEST_ASSERT_EQUAL_UINT16(12, state->DEVICE_CONFIG.family.nominal_voltage);
    device_config_test_end(false);
}

TEST_CASE("startup with retained legacy NVS settings preserves board compatibility", "[device_config]")
{
    nvs_handle_t h = device_config_test_begin();
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "boardversion", "401"));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "devicemodel", "supra"));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "asicmodel", "BM1368"));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_u16(h, "asicfrequency", 490));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_u16(h, "fanspeed", 80));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "stratumurl", "solo.ckpool.org"));
    nvs_test_load(h);

    TEST_ASSERT_EQUAL(ESP_OK, device_config_init(state));
    TEST_ASSERT_EQUAL_STRING("401", state->DEVICE_CONFIG.board_model);
    TEST_ASSERT_EQUAL_STRING("401", state->DEVICE_CONFIG.board_version);
    TEST_ASSERT_EQUAL(SUPRA, state->DEVICE_CONFIG.family.id);
    TEST_ASSERT_EQUAL(BM1368, state->DEVICE_CONFIG.family.asic.id);
    TEST_ASSERT_NOT_NULL(state->DEVICE_CONFIG.pins.i2c);
    TEST_ASSERT_EQUAL(DEFAULT_I2C_PINS.sda, state->DEVICE_CONFIG.pins.i2c->sda);
    TEST_ASSERT_EQUAL(DEFAULT_I2C_PINS.scl, state->DEVICE_CONFIG.pins.i2c->scl);
    TEST_ASSERT_TRUE(state->DEVICE_CONFIG.EMC2101);
    TEST_ASSERT_TRUE(state->DEVICE_CONFIG.emc_internal_temp);
    TEST_ASSERT_TRUE(state->DEVICE_CONFIG.DS4432U);
    TEST_ASSERT_TRUE(state->DEVICE_CONFIG.INA260);
    TEST_ASSERT_TRUE(state->DEVICE_CONFIG.plug_sense);
    TEST_ASSERT_TRUE(state->DEVICE_CONFIG.asic_enable);
    TEST_ASSERT_EQUAL_INT8(5, state->DEVICE_CONFIG.temp_offset);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 490.0f, nvs_config_get_float(NVS_CONFIG_ASIC_FREQUENCY));
    TEST_ASSERT_EQUAL_UINT16(80, nvs_config_get_u16(NVS_CONFIG_MANUAL_FAN_SPEED));
    device_config_test_end(false);
}
