#include <string.h>
#include "unity.h"
#include "device_config.h"
#include "sdkconfig.h"
#undef CONFIG_ENABLE_BAP
#define CONFIG_ENABLE_BAP 1
#undef CONFIG_GPIO_I2C_SDA
#define CONFIG_GPIO_I2C_SDA 12
#undef CONFIG_GPIO_I2C_SCL
#define CONFIG_GPIO_I2C_SCL 13
#include "main/device_pins.c"

TEST_CASE("Bonanza control pins cannot conflict with the configured I2C bus", "[asic][bonanza][pins]")
{
    BonanzaPins conflicting = BONANZA_1004_CONTROL_PINS;
    conflicting.asic_trip = CONFIG_GPIO_I2C_SDA;
    DevicePins config = {.i2c = &DEFAULT_I2C_PINS, .bonanza = &conflicting};
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, device_pins_init(&config));
}

TEST_CASE("Explicit UART0 console release flag participates in pin conflict validation", "[asic][bonanza][pins]")
{
    const I2cPins uart0_conflict = {.sda = GPIO_NUM_44, .scl = GPIO_NUM_43};
    DevicePins without_release = {.i2c = &uart0_conflict, .bonanza = &BONANZA_1004_CONTROL_PINS, .release_uart0_pins = false};
    DevicePins with_release = {.i2c = &uart0_conflict, .bonanza = &BONANZA_1004_CONTROL_PINS, .release_uart0_pins = true};
    /* Note: apply_kconfig_pin_overrides overrides I2C to 12/13; test device_pins_validate directly for 43/44. */
    TEST_ASSERT_EQUAL(ESP_OK, device_pins_validate(&without_release));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, device_pins_validate(&with_release));
}

TEST_CASE("Bonanza 1004 supplies its control pin map through device configuration", "[asic][bonanza][pins]")
{
    DeviceConfig config = {0};
    for (unsigned i = 0; i < (sizeof(default_configs) / sizeof(default_configs[0])); ++i) {
        if (strcmp(default_configs[i].board_model, "1004") == 0) config = default_configs[i];
    }
    TEST_ASSERT_EQUAL_PTR(&DEFAULT_BAP_PINS, config.pins.bap);
    TEST_ASSERT_EQUAL_PTR(&BONANZA_1004_CONTROL_PINS, config.pins.bonanza);
    TEST_ASSERT_EQUAL_PTR(&BONANZA_1004_UART_PINS, config.pins.asic_uart);
    TEST_ASSERT_TRUE(config.pins.release_uart0_pins);
    TEST_ASSERT_EQUAL_PTR(&BONANZA_FAN_DRIVER, config.fan_driver);
    TEST_ASSERT_EQUAL_PTR(&BONANZA_VCORE_DRIVER, config.vcore_driver);
    TEST_ASSERT_EQUAL(GPIO_NUM_39, config.pins.bap->tx);
    TEST_ASSERT_EQUAL(GPIO_NUM_40, config.pins.bap->rx);
    TEST_ASSERT_EQUAL(GPIO_NUM_17, config.pins.asic_uart->tx);
    TEST_ASSERT_EQUAL(GPIO_NUM_18, config.pins.asic_uart->rx);
    const BonanzaPins *pins = config.pins.bonanza;
    TEST_ASSERT_EQUAL_INT(1, pins->asic_reset);
    TEST_ASSERT_EQUAL_INT(2, pins->asic_trip);
    TEST_ASSERT_EQUAL_INT(8, pins->fan_pwm);
    TEST_ASSERT_EQUAL_INT(9, pins->fan_tach);
    TEST_ASSERT_EQUAL_INT(10, pins->core_enable);
    TEST_ASSERT_EQUAL_INT(11, pins->core_power_good);
    TEST_ASSERT_EQUAL_INT(21, pins->enable_5v);
    TEST_ASSERT_EQUAL_INT(14, pins->bridge_swclk);
    TEST_ASSERT_EQUAL_INT(15, pins->bridge_swdio);
    TEST_ASSERT_EQUAL(ESP_OK, device_pins_init(&config.pins));
    for (unsigned i = 0; i < (sizeof(default_configs) / sizeof(default_configs[0])); ++i) {
        if (default_configs[i].family.id != BONANZA) {
            TEST_ASSERT_NULL(default_configs[i].pins.bonanza);
            TEST_ASSERT_FALSE(default_configs[i].pins.release_uart0_pins);
            TEST_ASSERT_NULL(default_configs[i].fan_driver);
            TEST_ASSERT_NULL(default_configs[i].vcore_driver);
        }
    }
}

TEST_CASE("Configured ASIC UART pins participate in board conflict validation", "[asic][bonanza][pins]")
{
    const UartPins invalid[] = {
        {.tx = GPIO_NUM_17, .rx = CONFIG_GPIO_I2C_SDA},
        {.tx = GPIO_NUM_17, .rx = GPIO_NUM_2},
        {.tx = GPIO_NUM_17, .rx = GPIO_NUM_17},
        {.tx = GPIO_NUM_NC, .rx = GPIO_NUM_18},
        {.tx = GPIO_NUM_17, .rx = GPIO_NUM_NC},
        {.tx = GPIO_NUM_MAX, .rx = GPIO_NUM_18},
        {.tx = GPIO_NUM_17, .rx = GPIO_NUM_MAX},
    };
    for (unsigned i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        DevicePins config = {.i2c = &DEFAULT_I2C_PINS, .bonanza = &BONANZA_1004_CONTROL_PINS, .asic_uart = &invalid[i]};
        TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, device_pins_init(&config));
    }
}

TEST_CASE("Bridge SWD pins participate in board conflict validation", "[asic][bonanza][pins]")
{
    for (unsigned invalid = 0; invalid < 3; ++invalid) {
        BonanzaPins pins = BONANZA_1004_CONTROL_PINS;
        if (invalid == 0) pins.bridge_swclk = pins.asic_reset;
        if (invalid == 1) pins.bridge_swdio = pins.bridge_swclk;
        if (invalid == 2) pins.bridge_swdio = CONFIG_GPIO_I2C_SDA;
        DevicePins config = {.i2c = &DEFAULT_I2C_PINS, .bonanza = &pins};
        TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, device_pins_init(&config));
    }
}

TEST_CASE("Existing Bitmain boards retain their legacy UART configuration", "[asic][pins]")
{
    for (unsigned i = 0; i < sizeof(default_configs) / sizeof(default_configs[0]); ++i) {
        DeviceConfig config = default_configs[i];
        if (config.family.asic.id == BZM) continue;
        TEST_ASSERT_NULL(config.pins.asic_uart);
        TEST_ASSERT_EQUAL(ESP_OK, device_pins_init(&config.pins));
    }
}
