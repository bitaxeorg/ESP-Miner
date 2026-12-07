#include "bzm/driver.h"
#include "bzm/controls.h"
#include "bzm/runtime.h"
#include "bzm/esp.h"
#include "bzm/result.h"
#include "bzm/serial.h"
#include "serial.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "global_state.h"
#include "create_jobs_task.h"

static bool can_submit(void *context)
{
    GlobalState *state = context;
    return state->ASIC_initalized && !state->SYSTEM_MODULE.mining_paused &&
           !state->SYSTEM_MODULE.hardware_fault && !state->SYSTEM_MODULE.pools_unavailable;
}
static void report_fault(void *context, const char *reason)
{
    GlobalState *state = context;
    if (state == NULL) return;
    ASIC_publish_hardware_fault(&state->SYSTEM_MODULE.hardware_fault,
                                state->SYSTEM_MODULE.hardware_fault_msg,
                                sizeof(state->SYSTEM_MODULE.hardware_fault_msg),
                                &state->SYSTEM_MODULE.asic_status,
                                reason != NULL ? reason : "BZM hardware fault");
}
static void frequency_changed(void *context, float actual_mhz)
{
    GlobalState *state = context;
    state->POWER_MANAGEMENT_MODULE.actual_frequency = actual_mhz;
}
static void request_work(void *context)
{
    GlobalState *state = context;
    if (state && state->create_jobs_task_handle) {
        // Keep any pending pool job or clear-work notification.
        xTaskNotify(state->create_jobs_task_handle, CREATE_JOBS_NOTIFY_REFRESH, eSetValueWithoutOverwrite);
    }
}
static bzm_device_t device_view(GlobalState *state)
{
    return (bzm_device_t){
        .asic_count = state->DEVICE_CONFIG.family.asic_count,
        .core_count = state->DEVICE_CONFIG.family.asic.core_count,
        .target_frequency_mhz = state->POWER_MANAGEMENT_MODULE.frequency_value,
        .actual_frequency_mhz = state->POWER_MANAGEMENT_MODULE.actual_frequency,
        .difficulty_power = state->SYSTEM_MODULE.current_difficulty_power,
        .initialized = state->ASIC_initalized, .context = state,
        .can_submit = can_submit, .report_fault = report_fault,
        .frequency_changed = frequency_changed,
        .request_work = request_work,
    };
}
bool BZM_driver_state_init(GlobalState *state)
{
    if (!state || state->DEVICE_CONFIG.family.asic.id != BZM ||
        BZM_SERIAL_set_pins(state->DEVICE_CONFIG.pins.asic_uart) != ESP_OK ||
        !bzm_platform_esp_init()) return false;
    bzm_device_t device = device_view(state);
    return bzm_driver_state_init(&device);
}
static void device_io_task(void *context)
{
    GlobalState *state = context;
    for (;;) {
        bzm_device_t device = device_view(state);
        bzm_driver_service(&device);
        vTaskDelay(pdMS_TO_TICKS(BZM_SERIAL_SERVICE_INTERVAL_MS));
    }
}
uint8_t BZM_init(GlobalState *state)
{
    if (!BZM_driver_state_init(state)) return 0;
    bzm_device_t device = device_view(state);
    uint8_t count = bzm_driver_init(&device);
    if (!count) return 0;
    static TaskHandle_t io_task;
    if (!io_task && xTaskCreate(device_io_task, "bzm io", 4096, state, 18, &io_task) != pdPASS) {
        bzm_driver_hold_reset();
        return 0;
    }
    state->POWER_MANAGEMENT_MODULE.actual_frequency = device.actual_frequency_mhz;
    state->SYSTEM_MODULE.current_difficulty_power = device.difficulty_power;
    return count;
}
void BZM_set_frequency(GlobalState *state)
{
    if (!state) return;
    // Skip wind-down while startup has not completed and a stop/fault is active so
    // mining_stop() does not block behind bringup before asserting BZM_hold_reset().
    if (!state->ASIC_initalized &&
        (state->SYSTEM_MODULE.mining_paused ||
         state->SYSTEM_MODULE.pools_unavailable ||
         __atomic_load_n(&state->SYSTEM_MODULE.hardware_fault, __ATOMIC_ACQUIRE))) {
        return;
    }
    bzm_device_t device = device_view(state);
    bzm_driver_set_frequency(&device);
}
void BZM_set_difficulty(GlobalState *state, uint8_t difficulty_power)
{
    if (!state || !state->ASIC_initalized) return;
    bzm_device_t device = device_view(state);
    if (!bzm_driver_set_difficulty(&device, difficulty_power)) {
        bzm_bringup_state_t asic;
        bzm_control_status_t safety = {0};
        bool clean_stop = !bzm_driver_has_io_fault() &&
            (!bzm_driver_get_state(&asic) || !asic.running) &&
            bzm_control_get_safety_status(&safety) == BZM_OK &&
            safety.valid && safety.fault == BZM_CONTROL_FAULT_NONE;
        if (!clean_stop) {
            report_fault(state, "BZM difficulty update failed");
        }
    }
}
void BZM_submit_job(GlobalState *state, const asic_job_t *job)
{
    if (!state) return;
    bzm_device_t device = device_view(state);
    bzm_driver_submit_job(&device, job);
}
bool BZM_clear_work(GlobalState *state)
{
    (void)state;
    return bzm_driver_clear_work(NULL);
}
double BZM_job_frequency_ms(GlobalState *state)
{
    if (!state) return bzm_driver_job_frequency_ms(NULL);
    bzm_device_t device = device_view(state);
    return bzm_driver_job_frequency_ms(&device);
}
task_result *BZM_process_work(GlobalState *state)
{
    if (!state) return NULL;
    bzm_device_t device = device_view(state);
    const bzm_result_t *share = bzm_driver_process_result(&device);
    static task_result result;
    return bzm_result_to_task(share, &result) ? &result : NULL;
}
float BZM_read_temperature(GlobalState *state)
{
    (void)state;
    return bzm_driver_read_temperature(NULL);
}
bool BZM_sample_hashrate(GlobalState *state, float *interval_hashrate, float *current_hashrate)
{
    if (!state) return false;
    bzm_device_t device = device_view(state);
    return bzm_driver_sample_hashrate(&device, esp_timer_get_time(), interval_hashrate, current_hashrate);
}
bool BZM_get_hashrate_measurement(GlobalState *state, uint8_t asic_nr,
                                  uint64_t *time_us, float *hashrate)
{
    if (!state) return false;
    bzm_device_t device = device_view(state);
    return bzm_driver_get_hashrate_measurement(&device, asic_nr, time_us, hashrate);
}

int BZM_set_max_baud(void) { return bzm_driver_set_max_baud(); }
bool BZM_get_state(bzm_bringup_state_t *state) { return bzm_driver_get_state(state); }
bool BZM_hold_reset(void) { return bzm_driver_hold_reset(); }

static int bzm_ops_set_max_baud(GlobalState *state) { (void)state; return BZM_set_max_baud(); }
static float bzm_ops_job_frequency_ms(GlobalState *state, uint32_t version_mask)
{
    (void)version_mask;
    return (float)BZM_job_frequency_ms(state);
}
static bool bzm_ops_get_domain_measurement(GlobalState *state, uint8_t asic_nr, uint8_t domain_nr,
                                           uint64_t *time_us, float *hashrate)
{
    (void)domain_nr;
    return BZM_get_hashrate_measurement(state, asic_nr, time_us, hashrate);
}
static void bzm_ops_clear_work(GlobalState *state) { (void)BZM_clear_work(state); }
static void bzm_ops_clear_transport(GlobalState *state)
{
    (void)state;
    if (SERIAL_is_initialized()) SERIAL_clear_buffer();
}
static bool bzm_ops_is_running(GlobalState *state)
{
    (void)state;
    bzm_bringup_state_t asic;
    return BZM_get_state(&asic) && asic.running;
}
static bool bzm_ops_hold_reset(GlobalState *state) { (void)state; return BZM_hold_reset(); }

const AsicDriverOps BZM_DRIVER_OPS = {
    .init = BZM_init,
    .process_work = BZM_process_work,
    .set_max_baud = bzm_ops_set_max_baud,
    .send_work = BZM_submit_job,
    .set_frequency = BZM_set_frequency,
    .get_job_frequency_ms = bzm_ops_job_frequency_ms,
    .sample_hashrate = BZM_sample_hashrate,
    .get_asic_measurement = BZM_get_hashrate_measurement,
    .get_domain_measurement = bzm_ops_get_domain_measurement,
    .read_temperature = BZM_read_temperature,
    .set_difficulty = BZM_set_difficulty,
    .clear_work = bzm_ops_clear_work,
    .clear_transport = bzm_ops_clear_transport,
    .is_running = bzm_ops_is_running,
    .hold_reset = bzm_ops_hold_reset,
};
