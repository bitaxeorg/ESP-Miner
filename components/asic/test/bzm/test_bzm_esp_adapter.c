#include "bzm_test_state.h"
#include "unity.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define BZM_init adapter_test_init
#define BZM_set_frequency adapter_test_set_frequency
#define BZM_set_difficulty adapter_test_set_difficulty
#define BZM_driver_state_init adapter_test_state_init
#define BZM_set_max_baud adapter_test_set_max_baud
#define BZM_submit_job adapter_test_submit_job
#define BZM_clear_work adapter_test_clear_work
#define BZM_job_frequency_ms adapter_test_job_frequency_ms
#define BZM_process_work adapter_test_process_work
#define BZM_read_temperature adapter_test_read_temperature
#define BZM_sample_hashrate adapter_test_sample_hashrate
#define BZM_get_hashrate_measurement adapter_test_hashrate_measurement
#define BZM_get_state adapter_test_get_state
#define BZM_hold_reset adapter_test_hold_reset
#define BZM_publish_hardware_fault adapter_test_publish_fault

#define bzm_platform_esp_init adapter_mock_platform_init
#define BZM_SERIAL_set_pins adapter_mock_uart_pins
#define bzm_driver_state_init adapter_mock_state_init
#define bzm_driver_init adapter_mock_init
#define bzm_driver_set_frequency adapter_mock_set_frequency
#define bzm_driver_set_difficulty adapter_mock_set_difficulty
#define bzm_driver_hold_reset adapter_mock_hold_reset
#define bzm_driver_process_result adapter_mock_process_result
static BaseType_t adapter_mock_notify(TaskHandle_t task, uint32_t value, eNotifyAction action);
#undef xTaskNotify
#define xTaskNotify(task, value, action) adapter_mock_notify(task, value, action)
static BaseType_t adapter_create_task(TaskFunction_t task, const char *name, void *context, TaskHandle_t *handle);
#define xTaskCreate(task, name, stack, context, priority, handle) adapter_create_task(task, name, context, handle)
#include "components/asic/bzm/port/esp/driver.c"

static bool platform_ok, allocation_ok, task_ok, difficulty_ok;
static uint8_t applied_difficulty;
static uint8_t startup_count;
static unsigned task_calls, reset_calls, frequency_calls;
static bzm_device_t last_device;
static bzm_result_t share;
static TaskHandle_t notified_task;
static uint32_t notified_value;
static eNotifyAction notified_action;
static const UartPins *bound_uart_pins;
static esp_err_t uart_bind_result;
static unsigned uart_bind_calls;

esp_err_t adapter_mock_uart_pins(const UartPins *pins)
{
    ++uart_bind_calls;
    bound_uart_pins = pins;
    return pins ? uart_bind_result : ESP_ERR_INVALID_ARG;
}

static BaseType_t adapter_mock_notify(TaskHandle_t task, uint32_t value, eNotifyAction action)
{
    notified_task = task;
    notified_value = value;
    notified_action = action;
    return pdPASS;
}

bool adapter_mock_platform_init(void) { return platform_ok; }
bool adapter_mock_state_init(bzm_device_t *device) { last_device = *device; return allocation_ok; }
uint8_t adapter_mock_init(bzm_device_t *device)
{
    bzm_device_record_frequency(device, 800);
    device->difficulty_power = 4;
    return startup_count;
}
void adapter_mock_set_frequency(bzm_device_t *device)
{
    last_device = *device;
    ++frequency_calls;
}
bool adapter_mock_set_difficulty(bzm_device_t *device, uint8_t power)
{
    last_device = *device;
    applied_difficulty = power;
    device->difficulty_power = power;
    return difficulty_ok;
}
bool adapter_mock_hold_reset(void) { ++reset_calls; return true; }
const bzm_result_t *adapter_mock_process_result(bzm_device_t *device) { (void)device; return &share; }
static BaseType_t adapter_create_task(TaskFunction_t task, const char *name, void *context, TaskHandle_t *handle)
{
    TEST_ASSERT_NOT_NULL(task);
    TEST_ASSERT_EQUAL_STRING("bzm io", name);
    TEST_ASSERT_EQUAL_PTR(last_device.context, context);
    ++task_calls;
    if (!task_ok) return pdFAIL;
    *handle = (TaskHandle_t)(uintptr_t)1;
    return pdPASS;
}

TEST_CASE("BZM ESP adapter binds board UART pins and rejects configuration failures", "[asic][bzm][adapter]")
{
    GlobalState state = {0};
    uart_bind_calls = 0;
    uart_bind_result = ESP_OK;
    platform_ok = allocation_ok = true;
    state.DEVICE_CONFIG.family.asic.id = BM1370;
    TEST_ASSERT_FALSE(BZM_driver_state_init(&state));
    TEST_ASSERT_EQUAL_UINT32(0, uart_bind_calls);
    state.DEVICE_CONFIG.family.asic.id = BZM;
    TEST_ASSERT_FALSE(BZM_driver_state_init(&state));
    TEST_ASSERT_NULL(bound_uart_pins);
    const UartPins custom = {.tx = GPIO_NUM_14, .rx = GPIO_NUM_15};
    state.DEVICE_CONFIG.pins.asic_uart = &custom;
    uart_bind_result = ESP_ERR_INVALID_ARG;
    TEST_ASSERT_FALSE(BZM_driver_state_init(&state));
    uart_bind_result = ESP_OK;
    TEST_ASSERT_TRUE(BZM_driver_state_init(&state));
    TEST_ASSERT_EQUAL_PTR(&custom, bound_uart_pins);
}

TEST_CASE("BZM ESP adapter owns task retry, application callbacks and result conversion", "[asic][bzm][adapter]")
{
    GlobalState state = {0};
    state.DEVICE_CONFIG.family.asic.id = BZM;
    state.DEVICE_CONFIG.family.asic.core_count = 236;
    state.DEVICE_CONFIG.family.asic_count = 4;
    state.DEVICE_CONFIG.pins.asic_uart = &BONANZA_1004_UART_PINS;
    uart_bind_result = ESP_OK;
    state.ASIC_initalized = true;
    TEST_ASSERT_EQUAL_UINT8(0, BZM_init(NULL));
    platform_ok = false;
    TEST_ASSERT_EQUAL_UINT8(0, BZM_init(&state));
    platform_ok = true;
    allocation_ok = false;
    TEST_ASSERT_EQUAL_UINT8(0, BZM_init(&state));
    allocation_ok = true;
    startup_count = 0;
    TEST_ASSERT_EQUAL_UINT8(0, BZM_init(&state));
    TEST_ASSERT_EQUAL_UINT32(0, task_calls);
    startup_count = 4;
    task_ok = false;
    TEST_ASSERT_EQUAL_UINT8(0, BZM_init(&state));
    TEST_ASSERT_EQUAL_UINT32(1, reset_calls);
    task_ok = true;
    TEST_ASSERT_EQUAL_UINT8(4, BZM_init(&state));
    TEST_ASSERT_EQUAL_PTR(state.DEVICE_CONFIG.pins.asic_uart, bound_uart_pins);
    TEST_ASSERT_EQUAL_UINT8(4, BZM_init(&state));
    TEST_ASSERT_EQUAL_UINT32(2, task_calls);
    TEST_ASSERT_EQUAL_FLOAT(800, state.POWER_MANAGEMENT_MODULE.actual_frequency);
    TEST_ASSERT_EQUAL_UINT8(4, state.SYSTEM_MODULE.current_difficulty_power);
    difficulty_ok = true;
    BZM_set_difficulty(&state, 9);
    TEST_ASSERT_EQUAL_UINT8(9, applied_difficulty);
    TEST_ASSERT_EQUAL_PTR(&state, last_device.context);
    TEST_ASSERT_FALSE(state.SYSTEM_MODULE.hardware_fault);
    TEST_ASSERT_TRUE(last_device.can_submit(last_device.context));
    TEST_ASSERT_NOT_NULL(last_device.request_work);
    state.create_jobs_task_handle = (void *)0x1234;
    last_device.request_work(last_device.context);
    TEST_ASSERT_EQUAL_PTR(state.create_jobs_task_handle, notified_task);
    TEST_ASSERT_EQUAL_UINT32(CREATE_JOBS_NOTIFY_REFRESH, notified_value);
    TEST_ASSERT_EQUAL(eSetValueWithoutOverwrite, notified_action);
    state.SYSTEM_MODULE.pools_unavailable = true;
    TEST_ASSERT_FALSE(last_device.can_submit(last_device.context));
    state.SYSTEM_MODULE.pools_unavailable = false;
    last_device.report_fault(last_device.context, "fixture fault");
    TEST_ASSERT_TRUE(state.SYSTEM_MODULE.hardware_fault);
    TEST_ASSERT_EQUAL_STRING("fixture fault", state.SYSTEM_MODULE.hardware_fault_msg);
    TEST_ASSERT_FALSE(last_device.can_submit(last_device.context));
    /* Subsequent fault reports must preserve the initial root-cause message. */
    last_device.report_fault(last_device.context, "secondary fault");
    TEST_ASSERT_EQUAL_STRING("fixture fault", state.SYSTEM_MODULE.hardware_fault_msg);
    share = (bzm_result_t){
        .job_valid = true, .job = {.ntime = 100, .version = 0x20000000},
        .final_ntime = 101, .final_version = 0x20002000, .nonce = 42, .engine_id = 0x0123,
    };
    task_result *result = BZM_process_work(&state);
    TEST_ASSERT_NOT_NULL(result);
    TEST_ASSERT_EQUAL_UINT32(101, result->job.ntime);
    TEST_ASSERT_EQUAL_UINT32(100, share.job.ntime);
    TEST_ASSERT_EQUAL_HEX32(0x20002000, result->rolled_version);
    TEST_ASSERT_EQUAL_UINT16(0x0123, result->core_id);
    state.SYSTEM_MODULE.hardware_fault = false;
    state.ASIC_initalized = false;
    difficulty_ok = false;
    BZM_set_difficulty(&state, 10);
    TEST_ASSERT_FALSE(state.SYSTEM_MODULE.hardware_fault);
    state.ASIC_initalized = true;
    BZM_set_difficulty(&state, 10);
    TEST_ASSERT_TRUE(state.SYSTEM_MODULE.hardware_fault);
    TEST_ASSERT_EQUAL_STRING("BZM difficulty update failed", state.SYSTEM_MODULE.hardware_fault_msg);
    share.job_valid = false;
    TEST_ASSERT_NULL(BZM_process_work(&state));
}

TEST_CASE("BZM ESP adapter skips pre-init frequency wind-down while stop or fault is active", "[asic][bzm][adapter]")
{
    GlobalState state = {0};
    state.DEVICE_CONFIG.family.asic.id = BZM;
    frequency_calls = 0;

    /* Normal startup ramp before ASIC_initalized is set still reaches the driver. */
    BZM_set_frequency(&state);
    TEST_ASSERT_EQUAL_UINT32(1, frequency_calls);

    /* Stop or fault before init completes must skip frequency ramp so mining_stop
     * does not block behind bringup before asserting BZM_hold_reset(). */
    state.SYSTEM_MODULE.mining_paused = true;
    BZM_set_frequency(&state);
    TEST_ASSERT_EQUAL_UINT32(1, frequency_calls);

    state.SYSTEM_MODULE.mining_paused = false;
    state.SYSTEM_MODULE.pools_unavailable = true;
    BZM_set_frequency(&state);
    TEST_ASSERT_EQUAL_UINT32(1, frequency_calls);

    state.SYSTEM_MODULE.pools_unavailable = false;
    state.SYSTEM_MODULE.hardware_fault = true;
    BZM_set_frequency(&state);
    TEST_ASSERT_EQUAL_UINT32(1, frequency_calls);

    /* Once initialized, pausing still winds frequency down before cutting power. */
    state.SYSTEM_MODULE.hardware_fault = false;
    state.SYSTEM_MODULE.mining_paused = true;
    state.ASIC_initalized = true;
    BZM_set_frequency(&state);
    TEST_ASSERT_EQUAL_UINT32(2, frequency_calls);
}
