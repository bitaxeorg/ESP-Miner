#include "bzm_test_state.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "unity.h"

static void vcore_delay(TickType_t ticks) { (void)ticks; }
static int vcore_gpio_level(gpio_num_t pin);
#define vTaskDelay vcore_delay
#define gpio_get_level vcore_gpio_level
#define BONANZA_VCORE_init test_vcore_init
#define BONANZA_VCORE_set_voltage test_vcore_set_voltage
#define BONANZA_control_init vcore_control_init
#define BONANZA_control_set_5v_enabled vcore_set_5v
#define BONANZA_control_set_core_enabled vcore_set_core
#define BONANZA_control_safe_off vcore_safe_off
#define BONANZA_control_get_safety_status vcore_safety_status
#define BONANZA_control_clear_safety_fault vcore_clear_fault
#define ASIC_hold_reset vcore_hold_reset
#define ASIC_is_running vcore_asic_running
#define VCORE_get_tps546_config vcore_tps_config
#define TPS546_init vcore_tps_init
#define TPS546_set_vout vcore_tps_set
#define TPS546_clear_faults vcore_tps_clear_faults
#define TPS546_snapshot_status vcore_tps_status
#define TPS546_log_snapshot vcore_tps_log
#include "main/power/bonanza_vcore.c"

static bool core_enabled, five_volt_enabled, asic_running, fail_pgood;
static bool trip_latched;
static bool fail_reset, fail_5v_off, fail_vout_off, fail_core_off, fail_fault_clear, fail_runtime_write;
static uint16_t latched_status_word;
static uint8_t snapshot_operation;
static float snapshot_vout_cmd_offset, snapshot_read_vout_offset, snapshot_vin;
static int snapshot_temp1;
static esp_err_t snapshot_error;
static unsigned pgood_sticky_polls;
static float rail_voltage;
static unsigned rail_starts, voltage_writes, fault_clears, tps_fault_clears;
static char operations[64];
static unsigned operation_count;
static GlobalState state;
static BonanzaPins configured_pins;

static void record_operation(char operation)
{
    TEST_ASSERT_LESS_THAN_UINT32(sizeof(operations) - 1, operation_count);
    operations[operation_count++] = operation;
    operations[operation_count] = '\0';
}

esp_err_t vcore_control_init(const char *version, const BonanzaPins *pins, bool release_uart0_pins)
{
    TEST_ASSERT_EQUAL_STRING("1004", version);
    TEST_ASSERT_EQUAL_PTR(state.DEVICE_CONFIG.pins.bonanza, pins);
    TEST_ASSERT_EQUAL(state.DEVICE_CONFIG.pins.release_uart0_pins, release_uart0_pins);
    return pins != NULL ? ESP_OK : ESP_ERR_INVALID_ARG;
}
esp_err_t vcore_set_5v(bool enabled)
{
    record_operation(enabled ? 'F' : '5');
    if (enabled) { TEST_ASSERT_TRUE(core_enabled); TEST_ASSERT_EQUAL_FLOAT(2.8f, rail_voltage); }
    if (!enabled && fail_5v_off) return ESP_ERR_TIMEOUT;
    five_volt_enabled = enabled;
    return ESP_OK;
}
esp_err_t vcore_set_core(bool enabled)
{
    record_operation(enabled ? 'E' : 'D');
    if (!enabled && fail_core_off) return ESP_ERR_TIMEOUT;
    core_enabled = enabled;
    if (enabled) ++rail_starts;
    return ESP_OK;
}
esp_err_t vcore_safe_off(bzm_control_status_t *status)
{
    record_operation('S');
    core_enabled = five_volt_enabled = asic_running = false;
    *status = (bzm_control_status_t){.valid = true};
    return ESP_OK;
}
esp_err_t vcore_safety_status(bzm_control_status_t *status)
{
    *status = (bzm_control_status_t){
        .valid = true, .core_enabled = core_enabled, .five_volt_enabled = five_volt_enabled,
        .fault = trip_latched ? BZM_CONTROL_FAULT_ASIC_TRIP : BZM_CONTROL_FAULT_NONE,
    };
    return ESP_OK;
}
esp_err_t vcore_clear_fault(bzm_control_status_t *status)
{
    (void)status;
    record_operation('C');
    ++fault_clears;
    return fail_fault_clear ? ESP_ERR_TIMEOUT : ESP_OK;
}
bool vcore_hold_reset(GlobalState *s)
{
    (void)s;
    record_operation('R');
    if (fail_reset) return false;
    asic_running = false;
    return true;
}
bool vcore_asic_running(GlobalState *s) { (void)s; return asic_running; }
TPS546_CONFIG vcore_tps_config(const FamilyConfig *family)
{
    return family && family->tps546_config ? *family->tps546_config : TPS546_CONFIG_BONANZA_1004;
}
static int vcore_gpio_level(gpio_num_t pin)
{
    TEST_ASSERT_EQUAL_INT(configured_pins.core_power_good, pin);
    if (pgood_sticky_polls > 0) {
        --pgood_sticky_polls;
        return 1;
    }
    return !fail_pgood && core_enabled && rail_voltage > 0;
}
esp_err_t vcore_tps_init(TPS546_CONFIG value) { (void)value; return ESP_OK; }
esp_err_t vcore_tps_set(float voltage)
{
    record_operation('V');
    ++voltage_writes;
    if ((voltage == 0 && fail_vout_off) || (voltage != 0 && fail_runtime_write)) return ESP_ERR_TIMEOUT;
    rail_voltage = voltage;
    return ESP_OK;
}
esp_err_t vcore_tps_clear_faults(void)
{
    record_operation('L');
    ++tps_fault_clears;
    latched_status_word = 0;
    return ESP_OK;
}
esp_err_t vcore_tps_status(TPS546_StatusSnapshot *snapshot)
{
    if (snapshot_error != ESP_OK) return snapshot_error;
    *snapshot = (TPS546_StatusSnapshot){.status_word = latched_status_word, .operation = snapshot_operation,
        .vout_command = rail_voltage + snapshot_vout_cmd_offset,
        .read_vout = rail_voltage + snapshot_read_vout_offset,
        .read_vin = snapshot_vin, .read_temp1 = snapshot_temp1};
    return ESP_OK;
}
void vcore_tps_log(const TPS546_StatusSnapshot *snapshot) { (void)snapshot; }
static void fixture(void)
{
    state = (GlobalState){0};
    state.DEVICE_CONFIG.family = FAMILY_BONANZA;
    state.DEVICE_CONFIG.board_model = "1004";
    state.DEVICE_CONFIG.board_version = "1004x";
    configured_pins = BONANZA_1004_CONTROL_PINS;
    state.DEVICE_CONFIG.pins.bonanza = &configured_pins;
    state.DEVICE_CONFIG.pins.release_uart0_pins = true;
    state.DEVICE_CONFIG.TPS546 = true;
    core_enabled = five_volt_enabled = asic_running = fail_pgood = false;
    trip_latched = false;
    fail_reset = fail_5v_off = fail_vout_off = fail_core_off = fail_fault_clear = fail_runtime_write = false;
    latched_status_word = 0;
    snapshot_operation = 0x80;
    snapshot_vout_cmd_offset = snapshot_read_vout_offset = 0.0f;
    snapshot_vin = 12.0f;
    snapshot_temp1 = 40;
    snapshot_error = ESP_OK;
    pgood_sticky_polls = 0;
    rail_voltage = 0;
    rail_starts = voltage_writes = fault_clears = tps_fault_clears = operation_count = 0;
    TEST_ASSERT_EQUAL(ESP_OK, test_vcore_init(&state));
    operation_count = 0;
    operations[0] = '\0';
}

TEST_CASE("Bonanza shared voltage setter preserves startup rail then applies live settings", "[asic][bonanza][vcore]")
{
    fixture();
    TEST_ASSERT_EQUAL(ESP_OK, test_vcore_set_voltage(&state, 2.5f));
    TEST_ASSERT_EQUAL_FLOAT(2.8f, rail_voltage);
    TEST_ASSERT_TRUE(five_volt_enabled);
    TEST_ASSERT_EQUAL_STRING("SVCL5EVF", operations);
    TEST_ASSERT_EQUAL(ESP_OK, test_vcore_set_voltage(&state, 3.0f));
    TEST_ASSERT_EQUAL_FLOAT(2.8f, rail_voltage);
    TEST_ASSERT_EQUAL_UINT32(1, rail_starts);
    TEST_ASSERT_EQUAL_UINT32(2, voltage_writes);
    TEST_ASSERT_EQUAL_UINT32(1, fault_clears);
    asic_running = true;
    TEST_ASSERT_EQUAL(ESP_OK, test_vcore_set_voltage(&state, 2.5f));
    TEST_ASSERT_EQUAL_FLOAT(2.5f, rail_voltage);
    TEST_ASSERT_EQUAL(ESP_OK, test_vcore_set_voltage(&state, 3.0f));
    TEST_ASSERT_EQUAL_FLOAT(3.0f, rail_voltage);
    TEST_ASSERT_EQUAL_UINT32(1, rail_starts);
    TEST_ASSERT_EQUAL_UINT32(4, voltage_writes);
    TEST_ASSERT_EQUAL_UINT32(1, fault_clears);
}

TEST_CASE("Bonanza pause powers down both rails and resume repeats electrical startup", "[asic][bonanza][vcore]")
{
    fixture();
    TEST_ASSERT_EQUAL(ESP_OK, test_vcore_set_voltage(&state, 2.9f));
    asic_running = true;
    TEST_ASSERT_EQUAL(ESP_OK, test_vcore_set_voltage(&state, 0));
    TEST_ASSERT_FALSE(asic_running);
    TEST_ASSERT_FALSE(core_enabled);
    TEST_ASSERT_FALSE(five_volt_enabled);
    TEST_ASSERT_EQUAL_FLOAT(0, rail_voltage);
    TEST_ASSERT_EQUAL(ESP_OK, test_vcore_set_voltage(&state, 2.9f));
    TEST_ASSERT_EQUAL_UINT32(2, rail_starts);
    TEST_ASSERT_EQUAL_FLOAT(2.8f, rail_voltage);
}

TEST_CASE("Bonanza startup rereads rail state after an independent safe-off", "[asic][bonanza][vcore]")
{
    fixture();
    TEST_ASSERT_EQUAL(ESP_OK, test_vcore_set_voltage(&state, 2.9f));
    bzm_control_status_t status;
    TEST_ASSERT_EQUAL(ESP_OK, vcore_safe_off(&status));
    TEST_ASSERT_EQUAL(ESP_OK, test_vcore_set_voltage(&state, 2.9f));
    TEST_ASSERT_TRUE(core_enabled);
    TEST_ASSERT_TRUE(five_volt_enabled);
    TEST_ASSERT_EQUAL_UINT32(2, rail_starts);
    TEST_ASSERT_EQUAL_FLOAT(2.8f, rail_voltage);
}

TEST_CASE("Bonanza voltage requests cannot rearm a stopped active chain or latched trip", "[asic][bonanza][vcore]")
{
    for (unsigned failure = 0; failure < 3; ++failure) {
        fixture();
        TEST_ASSERT_EQUAL(ESP_OK, test_vcore_set_voltage(&state, 2.9f));
        bzm_control_status_t status;
        TEST_ASSERT_EQUAL(ESP_OK, vcore_safe_off(&status));
        trip_latched = failure == 1;
        state.ASIC_initalized = failure == 0;
        if (failure == 2) {
            state.SYSTEM_MODULE.hardware_fault = true;
            strcpy(state.SYSTEM_MODULE.hardware_fault_msg, "temperature telemetry lost");
        }
        TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, test_vcore_set_voltage(&state, 2.9f));
        TEST_ASSERT_FALSE(core_enabled);
        TEST_ASSERT_FALSE(five_volt_enabled);
        TEST_ASSERT_EQUAL_UINT32(1, rail_starts);
        TEST_ASSERT_EQUAL_UINT32(1, fault_clears);
        TEST_ASSERT_TRUE(state.SYSTEM_MODULE.hardware_fault);
        if (failure == 2) TEST_ASSERT_EQUAL_STRING("temperature telemetry lost", state.SYSTEM_MODULE.hardware_fault_msg);
    }
}

TEST_CASE("Bonanza invalid voltage and failed PGOOD cannot leave the rail enabled", "[asic][bonanza][vcore]")
{
    fixture();
    TEST_ASSERT_NOT_EQUAL(ESP_OK, test_vcore_set_voltage(&state, 1.0f));
    TEST_ASSERT_FALSE(core_enabled);
    fail_pgood = true;
    TEST_ASSERT_NOT_EQUAL(ESP_OK, test_vcore_set_voltage(&state, 2.8f));
    TEST_ASSERT_FALSE(core_enabled);
    TEST_ASSERT_FALSE(five_volt_enabled);
    TEST_ASSERT_EQUAL_FLOAT(0, rail_voltage);
}

TEST_CASE("Bonanza shutdown attempts every step and reports reset or rail errors", "[asic][bonanza][vcore]")
{
    for (unsigned failure = 0; failure < 5; ++failure) {
        fixture();
        TEST_ASSERT_EQUAL(ESP_OK, test_vcore_set_voltage(&state, 2.9f));
        asic_running = true;
        fail_reset = failure == 0 || failure == 4;
        fail_5v_off = failure == 1 || failure == 4;
        fail_vout_off = failure == 2;
        fail_core_off = failure == 3;
        operation_count = 0;
        TEST_ASSERT_EQUAL(failure == 0 ? ESP_FAIL : ESP_ERR_TIMEOUT, test_vcore_set_voltage(&state, 0));
        TEST_ASSERT_EQUAL_STRING("R5VD", operations);
        TEST_ASSERT_EQUAL_UINT32(1, fault_clears);
    }
}

TEST_CASE("Bonanza runtime voltage failures hold reset and disable both rails", "[asic][bonanza][vcore]")
{
    for (unsigned failure = 0; failure < 2; ++failure) {
        fixture();
        TEST_ASSERT_EQUAL(ESP_OK, test_vcore_set_voltage(&state, 2.9f));
        asic_running = true;
        fail_runtime_write = failure == 0;
        fail_pgood = failure == 1;
        TEST_ASSERT_EQUAL(failure == 0 ? ESP_ERR_TIMEOUT : ESP_FAIL, test_vcore_set_voltage(&state, 2.9f));
        TEST_ASSERT_FALSE(asic_running);
        TEST_ASSERT_FALSE(core_enabled);
        TEST_ASSERT_FALSE(five_volt_enabled);
        TEST_ASSERT_EQUAL_FLOAT(0, rail_voltage);
        TEST_ASSERT_TRUE(state.SYSTEM_MODULE.hardware_fault);
        TEST_ASSERT_EQUAL_STRING("BZM rail configuration failed", state.SYSTEM_MODULE.hardware_fault_msg);
        TEST_ASSERT_EQUAL_PTR(state.SYSTEM_MODULE.hardware_fault_msg, state.SYSTEM_MODULE.asic_status);
        TEST_ASSERT_EQUAL_UINT32(1, fault_clears);
    }
}

TEST_CASE("Bonanza startup cannot enable the rail when fault clearing fails", "[asic][bonanza][vcore]")
{
    fixture();
    fail_fault_clear = true;
    TEST_ASSERT_EQUAL(ESP_ERR_TIMEOUT, test_vcore_set_voltage(&state, 2.9f));
    TEST_ASSERT_EQUAL_STRING("SVCR5VD", operations);
    TEST_ASSERT_EQUAL_UINT32(0, rail_starts);
    TEST_ASSERT_FALSE(core_enabled);
    TEST_ASSERT_FALSE(five_volt_enabled);
    TEST_ASSERT_TRUE(state.SYSTEM_MODULE.hardware_fault);
}

TEST_CASE("Bonanza power validation uses the configured PGOOD pin", "[asic][bonanza][vcore]")
{
    fixture();
    configured_pins.core_power_good = GPIO_NUM_12;
    TEST_ASSERT_EQUAL(ESP_OK, test_vcore_set_voltage(&state, 2.8f));
    asic_running = true;
    TEST_ASSERT_EQUAL(ESP_OK, test_vcore_set_voltage(&state, 2.9f));
}

TEST_CASE("Bonanza power initialization rejects absent control pins before enabling rails", "[asic][bonanza][vcore]")
{
    fixture();
    state.DEVICE_CONFIG.pins.bonanza = NULL;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, test_vcore_init(&state));
    TEST_ASSERT_EQUAL_UINT32(0, operation_count);
    TEST_ASSERT_EQUAL_UINT32(0, rail_starts);
    TEST_ASSERT_EQUAL_UINT32(0, voltage_writes);
}

TEST_CASE("Bonanza startup clears latched PMBus warnings and waits for PGOOD discharge", "[asic][bonanza][vcore]")
{
    fixture();
    latched_status_word = TPS546_STATUS_TEMP;
    pgood_sticky_polls = 3;
    TEST_ASSERT_EQUAL(ESP_OK, test_vcore_set_voltage(&state, 2.9f));
    TEST_ASSERT_EQUAL_UINT32(1, tps_fault_clears);
    TEST_ASSERT_EQUAL_HEX16(0, latched_status_word);
    TEST_ASSERT_FALSE(state.SYSTEM_MODULE.hardware_fault);

    asic_running = true;
    latched_status_word = TPS546_STATUS_INPUT;
    TEST_ASSERT_EQUAL(ESP_OK, test_vcore_set_voltage(&state, 3.0f));
    TEST_ASSERT_EQUAL_UINT32(2, tps_fault_clears);
    TEST_ASSERT_EQUAL_FLOAT(3.0f, rail_voltage);

    /* If PGOOD stays stuck HIGH after safe-off, startup must fail before enabling the rail. */
    fixture();
    pgood_sticky_polls = 100;
    TEST_ASSERT_EQUAL(ESP_ERR_TIMEOUT, test_vcore_set_voltage(&state, 2.8f));
    TEST_ASSERT_EQUAL_UINT32(0, rail_starts);
    TEST_ASSERT_TRUE(state.SYSTEM_MODULE.hardware_fault);

    /* Latched brownout (GPIO enables HIGH but PGOOD LOW) must not short-circuit startup. */
    fixture();
    core_enabled = five_volt_enabled = true;
    fail_pgood = true;
    TEST_ASSERT_NOT_EQUAL(ESP_OK, test_vcore_set_voltage(&state, 2.8f));
    TEST_ASSERT_FALSE(core_enabled);
    TEST_ASSERT_TRUE(state.SYSTEM_MODULE.hardware_fault);
}

TEST_CASE("Bonanza power validation rejects bad TPS546 telemetry and status snapshots", "[asic][bonanza][vcore]")
{
    for (int fault_case = 0; fault_case < 7; ++fault_case) {
        fixture();
        switch (fault_case) {
        case 0: snapshot_error = ESP_ERR_TIMEOUT; break;
        case 1: snapshot_operation = 0x00; break;
        case 2: snapshot_vout_cmd_offset = 0.05f; break;
        case 3: snapshot_vin = 10.0f; break;
        case 4: snapshot_read_vout_offset = -0.20f; break;
        case 5: snapshot_read_vout_offset = 0.20f; break;
        case 6: snapshot_temp1 = TPS546_INIT_OT_FAULT_LIMIT; break;
        }
        TEST_ASSERT_NOT_EQUAL(ESP_OK, test_vcore_set_voltage(&state, 2.8f));
        TEST_ASSERT_FALSE(core_enabled);
        TEST_ASSERT_FALSE(five_volt_enabled);
        TEST_ASSERT_TRUE(state.SYSTEM_MODULE.hardware_fault);
    }
}
