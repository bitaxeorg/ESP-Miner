#include "esp_err.h"
#include "esp_timer.h"
#include "utils.h"
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"


#define bzm_driver_init test_driver_init
#define bzm_driver_set_difficulty test_bzm_set_difficulty
#define bzm_driver_set_frequency test_driver_set_frequency
#define bzm_driver_state_init test_driver_state_init
#define bzm_driver_set_max_baud test_driver_set_max_baud
#define bzm_driver_submit_job test_driver_submit_job
#define bzm_driver_clear_work test_driver_clear_work
#define bzm_driver_job_frequency_ms test_driver_job_frequency_ms
#define bzm_driver_process_result test_driver_process_work
#define bzm_driver_read_temperature test_driver_read_temperature
#define bzm_driver_hashrate_counter_snapshot test_driver_hashrate_snapshot
#define bzm_driver_sample_hashrate test_driver_sample_hashrate
#define bzm_driver_get_hashrate_measurement test_driver_hashrate_measurement
#define bzm_driver_has_io_fault test_driver_has_io_fault
#define bzm_driver_work_replacement_snapshot test_driver_replacement_snapshot
#define bzm_driver_get_telemetry_snapshot test_driver_telemetry_snapshot
#define bzm_driver_step_frequency_domains test_driver_step_frequency_domains
#define bzm_driver_start test_driver_start
#define bzm_driver_get_state test_driver_get_state
#define bzm_driver_hold_reset test_driver_hold_reset
#define bzm_driver_set_dispatch_authorizer test_driver_dispatch_authorizer
#define bzm_driver_set_operation_authorizer test_driver_operation_authorizer
#define bzm_driver_poll test_driver_poll
#define bzm_serial_read_result test_driver_read_result
#define bzm_nonce_hash test_driver_hash
#define bzm_serial_poll test_driver_serial_poll
#define bzm_serial_get_telemetry_snapshot test_driver_copy_telemetry

#define bzm_control_get_safety_status test_driver_control_status
#define bzm_control_safe_off test_driver_safe_off
#define bzm_driver_service test_driver_service
#define bzm_bringup_live_frequency_domains_step test_driver_clock_step
#define bzm_control_set_asic_reset test_driver_reset
#define bzm_control_pulse_asic_reset test_driver_pulse
#define bzm_control_reset_bridge test_driver_bridge_reset
#define bzm_port_serial_prepare_session test_driver_serial_prepare
#define bzm_port_serial_wait_tx_done test_driver_wait_tx
#define bzm_bringup_start test_driver_chip_start
#include "components/asic/bzm/bzm_driver.c"

static bool driver_send_work(bzm_device_t *state, const asic_job_t *template)
{
    return driver_send_work_for_epoch(state, template, false, 0) == DRIVER_WORK_SENT;
}
#include "job_pipeline_test_harness.h"
#include "miner_job.h"
#include "mining.h"
#include "unity.h"

static bool authorized, fail_write, cancel_write, fail_flush;
static double result_difficulty;
static bzm_work_t last_work;
static bzm_raw_result_t raw_result;
static bzm_device_t test_state;
static bool reported_fault;
static void report_fault(void *context, const char *reason) { (void)context; (void)reason; reported_fault = true; }
static unsigned startup_failure, startup_reset_calls, startup_chip_calls, startup_nonce_writes;
static bool startup_reset_asserted;
static unsigned missing_starts, bridge_reset_calls;
static bzm_status_t bridge_reset_result;
static unsigned telemetry_polls, clock_steps;
static bool fail_clock, fresh_on_copy;
static bool telemetry_missing;
static TaskHandle_t shutdown_result_task;

bzm_serial_poll_result_t test_driver_serial_poll(bzm_serial_transport_t *transport, uint16_t timeout_ms)
{
    (void)timeout_ms;
    vTaskDelay(pdMS_TO_TICKS(1));
    unsigned index = telemetry_polls++ % BZM_BRINGUP_ASIC_COUNT;
    if (telemetry_missing && index == BZM_BRINGUP_ASIC_COUNT - 1)
        return (bzm_serial_poll_result_t){.status = BZM_OK};
    transport->io.telemetry.samples[index] = (bzm_telemetry_sample_t){
        .asic_id = bzm_asic_wire_ids[index], .received = true,
        .timestamp_us = (uint64_t)esp_timer_get_time(),
    };
    return (bzm_serial_poll_result_t){.status = BZM_OK, .bytes_received = 10, .frames_emitted = 1};
}

esp_err_t test_driver_reset(bool released)
{
    ++startup_reset_calls;
    if (startup_failure == 2) return ESP_FAIL;
    startup_reset_asserted = !released;
    if (!released && shutdown_result_task != NULL) xTaskNotifyGive(shutdown_result_task);
    return ESP_OK;
}
esp_err_t test_driver_pulse(void)
{
    startup_reset_asserted = false;
    telemetry_polls = 0;
    telemetry_missing = false;
    return startup_failure == 4 ? ESP_FAIL : ESP_OK;
}
esp_err_t test_driver_serial_prepare(int baud)
{
    TEST_ASSERT_EQUAL_INT(BZM_BAUD_RATE, baud);
    return startup_failure == 3 ? ESP_FAIL : ESP_OK;
}
bzm_status_t test_driver_wait_tx(uint32_t timeout_ms)
{
    TEST_ASSERT_EQUAL_UINT32(100, timeout_ms);
    return BZM_OK;
}
static int test_startup_nonce_write(void *context, const uint8_t *data, size_t size)
{
    (void)context;
    TEST_ASSERT_TRUE(DRIVER_BRINGUP.running);
    TEST_ASSERT_FALSE(bzm_dispatch_gate_is_authorized(&DRIVER_DISPATCH_GATE));
    TEST_ASSERT_EQUAL_UINT(20, size);
    TEST_ASSERT_EQUAL_HEX8(0x20, data[2] & 0xf0);
    TEST_ASSERT_TRUE(data[6] == BZM_REG_START_NONCE || data[6] == BZM_REG_END_NONCE);
    ++startup_nonce_writes;
    return (int)size;
}

bzm_bringup_outcome_t test_driver_chip_start(bzm_bringup_state_t *state, const bzm_bringup_ops_t *ops,
                                             void *context, const bzm_bringup_telemetry_policy_t *policy,
                                             bzm_bringup_report_t *report)
{
    (void)ops; (void)context; (void)policy;
    ++startup_chip_calls;
    TEST_ASSERT_FALSE(bzm_dispatch_gate_is_authorized(&DRIVER_DISPATCH_GATE));
    if (missing_starts) {
        --missing_starts;
        *report = (bzm_bringup_report_t){.reason = BZM_BRINGUP_REASON_CHAIN_MISSING};
        return BZM_BRINGUP_BAD;
    }
    if (startup_failure == 5) {
        DRIVER_BALANCED_RAMP = (bzm_balanced_ramp_report_t){
            .failure = BZM_BALANCED_RAMP_FAILURE_CONFIG_READBACK, .failure_asic_id = 0x14,
            .failure_register_offset = BZM_ENGINE_REG_CONFIG, .failure_expected = 4, .failure_actual = 0,
        };
        *report = (bzm_bringup_report_t){.reason = BZM_BRINGUP_REASON_BALANCED_PAIR_COMMIT};
        return BZM_BRINGUP_BAD;
    }
    ((bzm_serial_transport_t *)context)->ops.write = test_startup_nonce_write;
    *state = (bzm_bringup_state_t){.running = true, .clock_mhz = 800};
    for (unsigned chip = 0; chip < BZM_BRINGUP_ASIC_COUNT; ++chip)
        for (unsigned pll = 0; pll < BZM_BRINGUP_PLL_COUNT; ++pll)
            state->domain_clock_mhz[chip][pll] = 800.0f;
    *report = (bzm_bringup_report_t){0};
    return BZM_BRINGUP_GOOD;
}

static bool allow_dispatch(void *context) { (void)context; return authorized; }
static bool write_work(void *context, const bzm_work_t *work)
{
    (void)context;
    last_work = *work;
    if (cancel_write) authorized = false;
    return !fail_write && !cancel_write;
}
static bool flush(void *context) { (void)context; return !fail_flush; }
bool test_driver_read_result(bzm_serial_transport_t *transport, bzm_raw_result_t *result, uint16_t timeout_ms)
{
    (void)transport; (void)timeout_ms;
    *result = raw_result;
    return true;
}
bool test_driver_hash(const asic_job_t *job, uint32_t nonce, uint32_t version, uint8_t hash[32])
{
    (void)job; (void)nonce; (void)version;
    if (!isfinite(result_difficulty) || result_difficulty <= 0) return false;
    diff_to_target(result_difficulty, hash);
    return true;
}

static void fixture_init(void)
{
    driver_state_store(calloc(1, sizeof(bzm_driver_state_t)));
    TEST_ASSERT_NOT_NULL(BZM_STATE);
    TEST_ASSERT_TRUE(bzm_job_store_init(&BZM_STATE->job_store));
    TEST_ASSERT_EQUAL_INT(0, pthread_mutex_init(&REACTOR_LOCK, NULL));
    TEST_ASSERT_EQUAL_INT(0, pthread_mutex_init(&BZM_STATE->hashrate_lock, NULL));
    atomic_init(&BZM_STATE->work_epoch, 0);
    atomic_init(&BZM_STATE->io_failed, false);
    atomic_init(&BZM_STATE->shutdown_waiters, 0);
    atomic_init(&WORK_REPLACEMENT_GENERATION, 0);
    for (size_t i = 0; i < BZM_MAX_ASIC_COUNT; ++i) atomic_init(&HASHRATE_DIFFICULTY_ONE_COUNTERS[i], 0);
    bzm_reactor_config_t config = {.engine_count = BZM_ENGINES_PER_ASIC, .timestamp_count = 16,
                                   .lead_zeros = 36, .nonce_offset = BZM_NONCE_GAP};
    bzm_transport_ops_t ops = {.write_work = write_work, .flush = flush};
    TEST_ASSERT_TRUE(bzm_reactor_init(&REACTOR, &BZM_STATE->job_store, &config, &ops, NULL));
    INITIALIZED = DRIVER_TRANSPORT_READY = DRIVER_BRINGUP.running = true;
    bzm_driver_set_dispatch_authorizer(allow_dispatch, NULL);
    authorized = true;
    fail_write = cancel_write = fail_flush = false;
    startup_failure = startup_reset_calls = startup_chip_calls = startup_nonce_writes = 0;
    startup_reset_asserted = false;
    missing_starts = bridge_reset_calls = 0;
    bridge_reset_result = BZM_OK;
    telemetry_polls = clock_steps = 0;
    telemetry_missing = false;
    reported_fault = false;
    fail_clock = fresh_on_copy = false;
    memset(&test_state, 0, sizeof(test_state));
    test_state.asic_count = 4;
    test_state.core_count = 236;
    test_state.report_fault = report_fault;
    test_state.initialized = true;
}
static void fixture_destroy(void)
{
    bzm_serial_transport_deinit(&TRANSPORT);
    bzm_job_store_destroy(&BZM_STATE->job_store);
    TEST_ASSERT_EQUAL_INT(0, pthread_mutex_destroy(&REACTOR_LOCK));
    TEST_ASSERT_EQUAL_INT(0, pthread_mutex_destroy(&BZM_STATE->hashrate_lock));
    free(BZM_STATE);
    driver_state_store(NULL);
}
static asic_job_t template(void)
{
    return (asic_job_t){.version = 0x20000000, .ntime = 1234, .nbits = 0x1702369d,
                        .version_mask = 0x6000};
}

TEST_CASE("BZM cached measurements do not consume work or wait for the reactor and stop immediately", "[asic][bzm][hashrate]")
{
    fixture_init();
    test_state.can_submit = allow_dispatch;
    float interval, current;
    TEST_ASSERT_FALSE(bzm_driver_sample_hashrate(&test_state, 1000000, &interval, &current));
    atomic_store(&HASHRATE_DIFFICULTY_ONE_COUNTERS[0], 512);
    uint64_t timestamp;
    float rate;
    pthread_mutex_lock(&REACTOR_LOCK);
    TEST_ASSERT_TRUE(bzm_driver_sample_hashrate(&test_state, 2000000, &interval, &current));
    for (unsigned i = 0; i < 100; ++i) {
        TEST_ASSERT_TRUE(bzm_driver_get_hashrate_measurement(&test_state, 0, &timestamp, &rate));
        TEST_ASSERT_FLOAT_WITHIN(0.001f, 2199.0233f, rate);
        TEST_ASSERT_TRUE((uint64_t)(2000000) == (uint64_t)(timestamp));
    }
    pthread_mutex_unlock(&REACTOR_LOCK);
    TEST_ASSERT_EQUAL_UINT(1, BZM_STATE->hashrate[0].count);
    TEST_ASSERT_TRUE((uint64_t)(512) == (uint64_t)(atomic_load(&HASHRATE_DIFFICULTY_ONE_COUNTERS[0])));
    TEST_ASSERT_TRUE(bzm_driver_clear_work(&test_state));
    uint32_t counters[BZM_MAX_ASIC_COUNT];
    TEST_ASSERT_TRUE(bzm_driver_hashrate_counter_snapshot(&test_state, counters, BZM_MAX_ASIC_COUNT));
    TEST_ASSERT_EQUAL_UINT32(512, counters[0]);
    TEST_ASSERT_TRUE(bzm_driver_get_hashrate_measurement(&test_state, 0, &timestamp, &rate));
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 2199.0233f, rate);
    TEST_ASSERT_EQUAL_UINT(1, BZM_STATE->hashrate[0].count);
    test_state.initialized = false;
    TEST_ASSERT_TRUE(bzm_driver_get_hashrate_measurement(&test_state, 0, &timestamp, &rate));
    TEST_ASSERT_EQUAL_FLOAT(0, rate);
    test_state.initialized = true;
    authorized = false;
    TEST_ASSERT_TRUE(bzm_driver_get_hashrate_measurement(&test_state, 0, &timestamp, &rate));
    TEST_ASSERT_EQUAL_FLOAT(0, rate);
    TEST_ASSERT_FALSE(bzm_driver_get_hashrate_measurement(&test_state, 4, &timestamp, &rate));
    TEST_ASSERT_FALSE(bzm_driver_get_hashrate_measurement(NULL, 0, &timestamp, &rate));
    fixture_destroy();
}

TEST_CASE("BZM driver holds history while inactive and measures only fresh intervals on resume", "[asic][bzm][hashrate]")
{
    fixture_init();
    test_state.can_submit = allow_dispatch;
    test_state.initialized = false;
    float interval, current;
    TEST_ASSERT_FALSE(bzm_driver_sample_hashrate(&test_state, 1000000, &interval, &current));
    TEST_ASSERT_EQUAL_FLOAT(0, interval);
    TEST_ASSERT_EQUAL_FLOAT(0, current);

    test_state.initialized = true;
    atomic_store(&HASHRATE_DIFFICULTY_ONE_COUNTERS[0], 10000);
    TEST_ASSERT_FALSE(bzm_driver_sample_hashrate(&test_state, 2000000, &interval, &current));
    TEST_ASSERT_EQUAL_FLOAT(0, interval);
    TEST_ASSERT_EQUAL_FLOAT(0, current);
    TEST_ASSERT_EQUAL_UINT(0, BZM_STATE->hashrate[0].count);

    atomic_fetch_add(&HASHRATE_DIFFICULTY_ONE_COUNTERS[0], 512);
    TEST_ASSERT_TRUE(bzm_driver_sample_hashrate(&test_state, 3000000, &interval, &current));
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 2199.0233f, interval);
    TEST_ASSERT_EQUAL_FLOAT(interval, current);
    TEST_ASSERT_TRUE(bzm_driver_sample_hashrate(&test_state, 4000000, &interval, &current));
    TEST_ASSERT_EQUAL_FLOAT(0, interval);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 1099.5116f, current);

    authorized = false;
    // The I/O task sees this pause between monitor polls.
    bzm_driver_service(&test_state);
    authorized = true;
    atomic_fetch_add(&HASHRATE_DIFFICULTY_ONE_COUNTERS[0], 1024);
    TEST_ASSERT_FALSE(bzm_driver_sample_hashrate(&test_state, 5000000, &interval, &current));
    TEST_ASSERT_EQUAL_FLOAT(0, interval);
    TEST_ASSERT_EQUAL_FLOAT(0, current);
    TEST_ASSERT_EQUAL_UINT(2, BZM_STATE->hashrate[0].count);

    authorized = false;
    for (unsigned second = 6; second <= 67; ++second) {
        TEST_ASSERT_FALSE(bzm_driver_sample_hashrate(&test_state, second * UINT64_C(1000000), &interval, &current));
        TEST_ASSERT_EQUAL_FLOAT(0, interval);
        TEST_ASSERT_EQUAL_FLOAT(0, current);
    }
    TEST_ASSERT_EQUAL_UINT(2, BZM_STATE->hashrate[0].count);

    authorized = true;
    atomic_fetch_add(&HASHRATE_DIFFICULTY_ONE_COUNTERS[0], 2048);
    TEST_ASSERT_FALSE(bzm_driver_sample_hashrate(&test_state, 68000000, &interval, &current));
    TEST_ASSERT_EQUAL_FLOAT(0, interval);
    TEST_ASSERT_EQUAL_FLOAT(0, current);
    atomic_fetch_add(&HASHRATE_DIFFICULTY_ONE_COUNTERS[0], 256);
    TEST_ASSERT_TRUE(bzm_driver_sample_hashrate(&test_state, 69000000, &interval, &current));
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 1099.5116f, interval);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 1099.5116f, current);
    TEST_ASSERT_EQUAL_UINT(3, BZM_STATE->hashrate[0].count);
    fixture_destroy();
}

typedef struct {
    atomic_bool shared_initialized, completed;
    atomic_uint receive_calls;
    bool reset_held;
} shutdown_schedule_t;

static void shutdown_result_worker(void *context)
{
    shutdown_schedule_t *schedule = context;
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    while (atomic_load(&schedule->shared_initialized)) {
        bzm_driver_process_result(&test_state);
        atomic_fetch_add(&schedule->receive_calls, 1);
    }
    vTaskSuspend(NULL);
}

static void shutdown_power_worker(void *context)
{
    shutdown_schedule_t *schedule = context;
    schedule->reset_held = bzm_driver_hold_reset();
    atomic_store(&schedule->shared_initialized, false);
    atomic_store(&schedule->completed, true);
    vTaskSuspend(NULL);
}

TEST_CASE("BZM stopped result worker lets lower priority shutdown complete", "[asic][bzm][driver][shutdown]")
{
    fixture_init();
    shutdown_schedule_t schedule;
    atomic_init(&schedule.shared_initialized, true);
    atomic_init(&schedule.completed, false);
    atomic_init(&schedule.receive_calls, 0);
    schedule.reset_held = false;
    UBaseType_t observer_priority = uxTaskPriorityGet(NULL);
    vTaskPrioritySet(NULL, configMAX_PRIORITIES - 1);
    BaseType_t core = xPortGetCoreID();
    TaskHandle_t power_task = NULL;
    BaseType_t receiver_created = xTaskCreatePinnedToCore(shutdown_result_worker,
        "stop result", 4096, &schedule, 15, &shutdown_result_task, core);
    BaseType_t power_created = receiver_created == pdPASS ?
        xTaskCreatePinnedToCore(shutdown_power_worker, "stop power", 4096,
            &schedule, 10, &power_task, core) : pdFAIL;
    vTaskDelay(pdMS_TO_TICKS(100));
    bool completed_in_time = atomic_load(&schedule.completed);
    unsigned receive_calls = atomic_load(&schedule.receive_calls);
    // Release a starving receiver before cleanup so even the negative control terminates.
    atomic_store(&schedule.shared_initialized, false);
    vTaskDelay(pdMS_TO_TICKS(20));
    if (shutdown_result_task != NULL) vTaskDelete(shutdown_result_task);
    shutdown_result_task = NULL;
    if (power_task != NULL) vTaskDelete(power_task);
    vTaskPrioritySet(NULL, observer_priority);
    bool reset_held = schedule.reset_held;
    fixture_destroy();
    printf("BZM shutdown: completed=%u result calls=%u reset=%u\n",
           completed_in_time, receive_calls, reset_held);
    TEST_ASSERT_EQUAL(pdPASS, receiver_created);
    TEST_ASSERT_EQUAL(pdPASS, power_created);
    TEST_ASSERT_GREATER_THAN_UINT32(0, receive_calls);
    TEST_ASSERT_TRUE(reset_held);
    TEST_ASSERT_TRUE_MESSAGE(completed_in_time, "stopped result polling starved lower-priority shutdown");
}

TEST_CASE("BZM telemetry acquisition collects separate ASIC slots within its window", "[asic][bzm][driver][startup]")
{
    fixture_init();
    TEST_ASSERT_TRUE(bzm_serial_transport_init(&TRANSPORT, &bzm_platform_serial_ops, NULL));
    bzm_driver_set_operation_authorizer(allow_dispatch, NULL);
    DRIVER_IO_OK = true;
    bzm_telemetry_store_t snapshot;
    TEST_ASSERT_TRUE(driver_telemetry_snapshot(&TRANSPORT, &snapshot, 100));
    TEST_ASSERT_EQUAL_UINT32(BZM_BRINGUP_ASIC_COUNT, telemetry_polls);
    for (unsigned i = 0; i < BZM_BRINGUP_ASIC_COUNT; ++i) TEST_ASSERT_TRUE(snapshot.samples[i].received);
    fixture_destroy();
}

TEST_CASE("BZM telemetry acquisition remains bounded when an ASIC does not report", "[asic][bzm][driver][startup]")
{
    fixture_init();
    TEST_ASSERT_TRUE(bzm_serial_transport_init(&TRANSPORT, &bzm_platform_serial_ops, NULL));
    bzm_driver_set_operation_authorizer(allow_dispatch, NULL);
    DRIVER_IO_OK = true;
    telemetry_missing = true;
    bzm_telemetry_store_t snapshot;
    int64_t started_us = esp_timer_get_time();
    TEST_ASSERT_TRUE(driver_telemetry_snapshot(&TRANSPORT, &snapshot, 20));
    TEST_ASSERT_GREATER_THAN_UINT32(1, telemetry_polls);
    TEST_ASSERT_FALSE(snapshot.samples[BZM_BRINGUP_ASIC_COUNT - 1].received);
    TEST_ASSERT_TRUE(esp_timer_get_time() - started_us < 100000);
    fixture_destroy();
}

TEST_CASE("BZM clean jobs restart a complete unpaced replacement rotation", "[asic][bzm][driver]")
{
    fixture_init();
    asic_job_t job = template();
    TEST_ASSERT_TRUE(bzm_driver_clear_work(&test_state));
    for (size_t i = 0; i < BZM_ENGINES_PER_ASIC - 1; ++i) TEST_ASSERT_TRUE(driver_send_work(&test_state, &job));
    TEST_ASSERT_TRUE(bzm_driver_clear_work(&test_state));
    uint32_t generation, completed;
    bool pending;
    for (size_t i = 0; i < BZM_ENGINES_PER_ASIC - 1; ++i) {
        TEST_ASSERT_TRUE(driver_send_work(&test_state, &job));
        TEST_ASSERT_EQUAL_DOUBLE(0.0, bzm_driver_job_frequency_ms(&test_state));
    }
    TEST_ASSERT_TRUE(driver_send_work(&test_state, &job));
    TEST_ASSERT_TRUE(bzm_driver_work_replacement_snapshot(&generation, &completed, &pending));
    TEST_ASSERT_FALSE(pending);
    TEST_ASSERT_EQUAL_UINT32(generation, completed);
    TEST_ASSERT_TRUE(bzm_driver_job_frequency_ms(&test_state) > 0);
    fixture_destroy();
}

TEST_CASE("BZM frequent clean jobs cannot starve clock-change synchronization", "[asic][bzm][driver]")
{
    fixture_init();
    asic_job_t job = template();
    start_work_replacement_locked(BZM_ENGINES_PER_ASIC);
    uint32_t generation, completed;
    bool pending;
    for (size_t i = 0; i < BZM_ENGINES_PER_ASIC; ++i) {
        if (i % 25 == 0) TEST_ASSERT_TRUE(bzm_driver_clear_work(&test_state));
        TEST_ASSERT_TRUE(bzm_driver_work_replacement_snapshot(&generation, &completed, &pending));
        TEST_ASSERT_TRUE(pending);
        TEST_ASSERT_TRUE(driver_send_work(&test_state, &job));
    }
    TEST_ASSERT_TRUE(bzm_driver_work_replacement_snapshot(&generation, &completed, &pending));
    TEST_ASSERT_FALSE(pending);
    TEST_ASSERT_EQUAL_UINT32(1, generation);
    TEST_ASSERT_EQUAL_UINT32(generation, completed);
    TEST_ASSERT_EQUAL_DOUBLE(0.0, bzm_driver_job_frequency_ms(&test_state));
    fixture_destroy();
}

TEST_CASE("BZM real transport errors latch but withdrawn dispatch does not", "[asic][bzm][driver]")
{
    for (unsigned failure = 0; failure < 3; ++failure) {
        fixture_init();
        asic_job_t job = template();
        fail_write = failure == 0;
        cancel_write = failure == 1;
        if (failure == 2) {
            REACTOR.next_engine_sequence[0] = 63;
            fail_flush = true;
        }
        TEST_ASSERT_FALSE(driver_send_work(&test_state, &job));
        TEST_ASSERT_EQUAL(failure != 1, bzm_driver_has_io_fault());
        fixture_destroy();
    }
}

TEST_CASE("BZM difficulty filtering rejects nonfinite results and credits only valid hashes", "[asic][bzm][driver]")
{
    const uint8_t powers[] = {4, 8, 9};
    for (size_t p = 0; p < sizeof(powers); ++p) {
        fixture_init();
        uint32_t difficulty = 1U << powers[p];
        TEST_ASSERT_TRUE(bzm_driver_set_difficulty(&test_state, powers[p]));
        asic_job_t job = template();
        TEST_ASSERT_TRUE(driver_send_work(&test_state, &job));
        raw_result = (bzm_raw_result_t){.asic_id = BZM_FIRST_ASIC_ID, .engine_id = last_work.engine_id,
                                       .status = 8, .time = 16, .sequence_id = 0};
        const double cases[] = {NAN, INFINITY, -INFINITY, 0.0, difficulty - 0.01, difficulty, difficulty * 2.0};
        uint32_t counters[BZM_MAX_ASIC_COUNT] = {0};
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
            result_difficulty = cases[i];
            ++raw_result.nonce;
            const bzm_result_t *result = bzm_driver_process_result(&test_state);
            TEST_ASSERT_EQUAL(i >= 5, result != NULL);
        }
        TEST_ASSERT_TRUE(bzm_driver_hashrate_counter_snapshot(&test_state, counters, BZM_MAX_ASIC_COUNT));
        TEST_ASSERT_EQUAL_UINT32(2 * difficulty, counters[0]);
        TEST_ASSERT_EQUAL_UINT32(0, counters[1]);
        // A lucky hash and a duplicate must not earn extra credit beyond the filter.
        TEST_ASSERT_NULL(bzm_driver_process_result(&test_state));
        TEST_ASSERT_TRUE(bzm_driver_hashrate_counter_snapshot(&test_state, counters, BZM_MAX_ASIC_COUNT));
        TEST_ASSERT_EQUAL_UINT32(2 * difficulty, counters[0]);
        fixture_destroy();
    }
}

TEST_CASE("BZM common jobs preserve version masks across updates and delayed results", "[asic][bzm][driver][version]")
{
    static const struct {
        uint32_t version, mask, versions[BZM_VERSION_VARIANTS];
    } cases[] = {
        {0x20000004, 0x00006000, {0x20000004, 0x20002004, 0x20004004, 0x20006004}},
        {0x3000a004, 0x00000000, {0x3000a004, 0x3000a004, 0x3000a004, 0x3000a004}},
        {0x3000a004, 0x1000a000, {0x3000a004, 0x20000004, 0x20002004, 0x20008004}},
        {0x20002004, 0x00002000, {0x20002004, 0x20000004, 0x20002004, 0x20000004}},
    };
    bzm_work_t sent[sizeof(cases) / sizeof(cases[0])];
    fixture_init();
    result_difficulty = 32;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        asic_job_t job = template();
        job.version = cases[i].version;
        job.version_mask = cases[i].mask;
        job.ntime += i;
        bzm_driver_submit_job(&test_state, &job);
        TEST_ASSERT_FALSE(bzm_driver_has_io_fault());
        sent[i] = last_work;
        TEST_ASSERT_EQUAL_HEX32_ARRAY(cases[i].versions, sent[i].versions, BZM_VERSION_VARIANTS);
        memset(&job, 0xa5, sizeof(job));
    }

    // Deliver newer and older work after all mask changes, with an ntime roll.
    for (size_t remaining = sizeof(cases) / sizeof(cases[0]); remaining > 0; --remaining) {
        size_t i = remaining - 1;
        for (unsigned variant = 0; variant < BZM_VERSION_VARIANTS; ++variant) {
            raw_result = (bzm_raw_result_t){
                .asic_id = BZM_FIRST_ASIC_ID, .engine_id = sent[i].engine_id,
                .status = 8, .time = 15, .nonce = 100 + variant,
                .sequence_id = (sent[i].logical_sequence << 2) | variant,
            };
            const bzm_result_t *result = bzm_driver_process_result(&test_state);
            TEST_ASSERT_NOT_NULL(result);
            TEST_ASSERT_EQUAL_HEX32(cases[i].version, result->job.version);
            TEST_ASSERT_EQUAL_HEX32(cases[i].mask, result->job.version_mask);
            TEST_ASSERT_EQUAL_HEX32(cases[i].versions[variant], result->final_version);
            TEST_ASSERT_EQUAL_HEX32(0, (result->final_version ^ result->job.version) & ~cases[i].mask);
            TEST_ASSERT_EQUAL_UINT32(1234 + i, result->job.ntime);
            TEST_ASSERT_EQUAL_UINT32(1235 + i, result->final_ntime);
        }
    }
    fixture_destroy();
}

TEST_CASE("BZM startup closes dispatch and attempts reset after transport or chip failure", "[asic][bzm][driver][startup]")
{
    for (unsigned failure = 1; failure <= 5; ++failure) {
        fixture_init();
        startup_failure = failure;
        authorized = failure != 1;
        bzm_driver_set_operation_authorizer(allow_dispatch, NULL);
        bzm_bringup_report_t report;
        bzm_bringup_telemetry_policy_t policy = {0};
        TEST_ASSERT_EQUAL(BZM_BRINGUP_BAD, bzm_driver_start(&test_state, &policy, &report));
        TEST_ASSERT_FALSE(INITIALIZED);
        TEST_ASSERT_FALSE(DRIVER_TRANSPORT_READY);
        TEST_ASSERT_FALSE(DRIVER_BRINGUP.running);
        TEST_ASSERT_FALSE(bzm_dispatch_gate_is_authorized(&DRIVER_DISPATCH_GATE));
        TEST_ASSERT_EQUAL_UINT32(failure == 1 ? 1 : 2, startup_reset_calls);
        TEST_ASSERT_EQUAL(failure != 2, startup_reset_asserted);
        TEST_ASSERT_EQUAL_UINT32(failure == 5 ? 1 : 0, startup_chip_calls);
        if (failure == 5) {
            TEST_ASSERT_EQUAL(BZM_BRINGUP_REASON_BALANCED_PAIR_COMMIT, report.reason);
            TEST_ASSERT_EQUAL_HEX8(0x14, report.asic_id);
            TEST_ASSERT_EQUAL_HEX8(BZM_ENGINE_REG_CONFIG, report.register_offset);
            TEST_ASSERT_EQUAL_UINT32(4, report.expected);
        }
        TEST_ASSERT_EQUAL_INT(0, pthread_mutex_trylock(&REACTOR_LOCK));
        pthread_mutex_unlock(&REACTOR_LOCK);
        fixture_destroy();
    }
}

TEST_CASE("BZM startup primes every engine and waits for board dispatch authorization", "[asic][bzm][driver][startup]")
{
    fixture_init();
    bzm_driver_set_operation_authorizer(allow_dispatch, NULL);
    bzm_bringup_report_t report;
    bzm_bringup_telemetry_policy_t policy = {0};
    TEST_ASSERT_EQUAL(BZM_BRINGUP_GOOD, bzm_driver_start(&test_state, &policy, &report));
    TEST_ASSERT_TRUE(INITIALIZED);
    TEST_ASSERT_TRUE(DRIVER_TRANSPORT_READY);
    TEST_ASSERT_TRUE(DRIVER_BRINGUP.running);
    TEST_ASSERT_FALSE(startup_reset_asserted);
    TEST_ASSERT_EQUAL_UINT32(1, startup_chip_calls);
    TEST_ASSERT_EQUAL_UINT8(REACTOR.config.lead_zeros - 32, test_state.difficulty_power);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(bzm_asic_wire_ids, TRANSPORT.asic_ids, BZM_MAX_ASIC_COUNT);
    TEST_ASSERT_EQUAL_UINT16(BZM_ENGINE_ROWS, REFILL_REMAINING);
    TEST_ASSERT_EQUAL_UINT16(BZM_ENGINE_ROWS, BZM_STATE->work_replacement_remaining);
    TEST_ASSERT_TRUE(REACTOR.config.multicast_rows);
    TEST_ASSERT_EQUAL_UINT32(2 * 4 * 236, startup_nonce_writes);
    TEST_ASSERT_FALSE(bzm_dispatch_gate_is_authorized(&DRIVER_DISPATCH_GATE));
    bzm_driver_set_dispatch_authorizer(allow_dispatch, NULL);
    TEST_ASSERT_TRUE(bzm_dispatch_gate_is_authorized(&DRIVER_DISPATCH_GATE));
    fixture_destroy();
}

TEST_CASE("BZM startup cancellation stays latched across subsequent I/O", "[asic][bzm][driver][startup]")
{
    fixture_init();
    bzm_driver_set_operation_authorizer(allow_dispatch, NULL);
    DRIVER_IO_OK = true;
    TEST_ASSERT_TRUE(driver_operation_check());
    authorized = false;
    driver_delay_ms(NULL, 1000);
    TEST_ASSERT_FALSE(DRIVER_IO_OK);
    authorized = true;
    TEST_ASSERT_FALSE(driver_operation_check());
    TEST_ASSERT_FALSE(driver_write_u32(&TRANSPORT, 0x10, 0, 0, 0));
    fixture_destroy();
}

esp_err_t test_driver_control_status(bzm_control_status_t *status)
{
    *status = (bzm_control_status_t){.valid = true, .core_enabled = true, .five_volt_enabled = true};
    return ESP_OK;
}
esp_err_t test_driver_safe_off(bzm_control_status_t *status)
{
    *status = (bzm_control_status_t){.valid = true};
    startup_reset_asserted = true;
    return ESP_OK;
}

bzm_bringup_outcome_t test_driver_clock_step(bzm_bringup_state_t *state, const bzm_bringup_ops_t *ops, void *ctx,
    const float targets[BZM_BRINGUP_ASIC_COUNT][BZM_BRINGUP_PLL_COUNT], bool jump, bzm_bringup_report_t *report)
{
    (void)ops; (void)ctx;
    ++clock_steps;
    TEST_ASSERT_FALSE(jump);
    *report = (bzm_bringup_report_t){.reason = fail_clock ? BZM_BRINGUP_REASON_IO : BZM_BRINGUP_REASON_NONE};
    if (fail_clock) return BZM_BRINGUP_BAD;
    float sum = 0;
    for (unsigned chip = 0; chip < BZM_BRINGUP_ASIC_COUNT; ++chip)
        for (unsigned pll = 0; pll < BZM_BRINGUP_PLL_COUNT; ++pll) {
            TEST_ASSERT_TRUE(fabsf(targets[chip][pll] - state->domain_clock_mhz[chip][pll]) <= 25.001f);
            state->domain_clock_mhz[chip][pll] = targets[chip][pll];
            sum += targets[chip][pll];
        }
    state->clock_mhz = sum / (float)(BZM_BRINGUP_ASIC_COUNT * BZM_BRINGUP_PLL_COUNT);
    return BZM_BRINGUP_GOOD;
}

TEST_CASE("BZM portable init starts at 800 MHz and can resume without owning a task", "[asic][bzm][driver][startup]")
{
    fixture_init();
    TEST_ASSERT_EQUAL_UINT8(4, bzm_driver_init(&test_state));
    TEST_ASSERT_EQUAL_FLOAT(800, test_state.actual_frequency_mhz);
    TEST_ASSERT_TRUE(bzm_dispatch_gate_is_authorized(&DRIVER_DISPATCH_GATE));
    TEST_ASSERT_TRUE(bzm_driver_hold_reset());
    TEST_ASSERT_FALSE(INITIALIZED);
    TEST_ASSERT_EQUAL_UINT8(4, bzm_driver_init(&test_state));
    bzm_driver_service(&test_state);
    TEST_ASSERT_FALSE(reported_fault);
    fixture_destroy();
}

bzm_status_t test_driver_bridge_reset(void)
{
    TEST_ASSERT_TRUE(startup_reset_asserted);
    TEST_ASSERT_FALSE(INITIALIZED);
    TEST_ASSERT_FALSE(DRIVER_BRINGUP.running);
    TEST_ASSERT_NOT_EQUAL(0, pthread_mutex_trylock(&REACTOR_LOCK));
    ++bridge_reset_calls;
    return bridge_reset_result;
}

TEST_CASE("BZM init retries a missing ASIC once after bridge reset", "[asic][bzm][driver][startup]")
{
    fixture_init();
    missing_starts = 1;
    TEST_ASSERT_EQUAL_UINT8(4, bzm_driver_init(&test_state));
    TEST_ASSERT_EQUAL_UINT32(1, bridge_reset_calls);
    TEST_ASSERT_EQUAL_UINT32(2, startup_chip_calls);
    TEST_ASSERT_TRUE(INITIALIZED);
    TEST_ASSERT_FALSE(startup_reset_asserted);
    fixture_destroy();
}

TEST_CASE("BZM init leaves reset asserted after a failed bridge recovery", "[asic][bzm][driver][startup]")
{
    for (unsigned failure = 0; failure < 3; ++failure) {
        fixture_init();
        missing_starts = 2;
        bridge_reset_result = failure == 0 ? BZM_OK :
            failure == 1 ? BZM_ERR_IO : BZM_ERR_NOT_SUPPORTED;
        TEST_ASSERT_EQUAL_UINT8(0, bzm_driver_init(&test_state));
        TEST_ASSERT_EQUAL_UINT32(1, bridge_reset_calls);
        TEST_ASSERT_EQUAL_UINT32(failure == 0 ? 2 : 1, startup_chip_calls);
        TEST_ASSERT_TRUE(startup_reset_asserted);
        TEST_ASSERT_FALSE(INITIALIZED);
        fixture_destroy();
    }
}

TEST_CASE("BZM init does not reset the bridge after other startup failures", "[asic][bzm][driver][startup]")
{
    fixture_init();
    startup_failure = 5;
    TEST_ASSERT_EQUAL_UINT8(0, bzm_driver_init(&test_state));
    TEST_ASSERT_EQUAL_UINT32(0, bridge_reset_calls);
    TEST_ASSERT_TRUE(startup_reset_asserted);
    fixture_destroy();
}

TEST_CASE("BZM shared frequency entry ramps all PLLs and replaces work", "[asic][bzm][driver]")
{
    fixture_init();
    TEST_ASSERT_EQUAL_UINT8(4, bzm_driver_init(&test_state));
    test_state.target_frequency_mhz = 856.25f;
    bzm_driver_set_frequency(&test_state);
    TEST_ASSERT_EQUAL_FLOAT(856.25f, test_state.actual_frequency_mhz);
    TEST_ASSERT_EQUAL_UINT32(3, clock_steps);
    TEST_ASSERT_EQUAL_UINT16(BZM_ENGINE_ROWS, BZM_STATE->work_replacement_remaining);
    TEST_ASSERT_TRUE(REACTOR.config.multicast_rows);
    TEST_ASSERT_EQUAL_UINT32(2 * 4 * 236, startup_nonce_writes);
    test_state.target_frequency_mhz = 800;
    bzm_driver_set_frequency(&test_state);
    TEST_ASSERT_EQUAL_FLOAT(800, test_state.actual_frequency_mhz);
    TEST_ASSERT_FALSE(reported_fault);
    /* Heterogeneous domains must converge per-domain without tripping off-grid/step limits. */
    DRIVER_BRINGUP.domain_clock_mhz[0][0] = 850.0f;
    DRIVER_BRINGUP.clock_mhz = 806.25f;
    test_state.target_frequency_mhz = 825.0f;
    bzm_driver_set_frequency(&test_state);
    TEST_ASSERT_EQUAL_FLOAT(825.0f, test_state.actual_frequency_mhz);
    TEST_ASSERT_FALSE(reported_fault);
    for (unsigned chip = 0; chip < BZM_BRINGUP_ASIC_COUNT; ++chip)
        for (unsigned pll = 0; pll < BZM_BRINGUP_PLL_COUNT; ++pll)
            TEST_ASSERT_EQUAL_FLOAT(825.0f, DRIVER_BRINGUP.domain_clock_mhz[chip][pll]);
    fixture_destroy();
}

TEST_CASE("BZM failed frequency change stops at the first failed step", "[asic][bzm][driver]")
{
    fixture_init();
    TEST_ASSERT_EQUAL_UINT8(4, bzm_driver_init(&test_state));
    fail_clock = true;
    test_state.target_frequency_mhz = 1000;
    bzm_driver_set_frequency(&test_state);
    TEST_ASSERT_EQUAL_UINT32(1, clock_steps);
    TEST_ASSERT_TRUE(reported_fault);
    TEST_ASSERT_TRUE(startup_reset_asserted);
    TEST_ASSERT_FALSE(INITIALIZED);
    fixture_destroy();
}

#undef bzm_serial_get_telemetry_snapshot
bool bzm_serial_get_telemetry_snapshot(bzm_serial_transport_t *transport, bzm_telemetry_store_t *snapshot);
bool test_driver_copy_telemetry(bzm_serial_transport_t *transport, bzm_telemetry_store_t *snapshot)
{
    bool available = bzm_serial_get_telemetry_snapshot(transport, snapshot);
    if (available && fresh_on_copy) {
        // Model telemetry arriving while the temperature reader waits for the driver lock.
        vTaskDelay(pdMS_TO_TICKS(1));
        for (size_t i = 0; i < BZM_MAX_ASIC_COUNT; ++i) {
            snapshot->samples[i] = (bzm_telemetry_sample_t){
                .asic_id = bzm_asic_wire_ids[i], .received = true, .thermal_valid = true,
                .temperature_c = 45.0f + i, .timestamp_us = (uint64_t)esp_timer_get_time(),
            };
        }
    }
    return available;
}

TEST_CASE("BZM temperature accepts telemetry received while waiting for the driver lock", "[asic][bzm][driver]")
{
    fixture_init();
    TEST_ASSERT_TRUE(bzm_serial_transport_init(&TRANSPORT, &bzm_platform_serial_ops, NULL));
    TRANSPORT.asic_count = BZM_MAX_ASIC_COUNT;
    fresh_on_copy = true;
    TEST_ASSERT_EQUAL_FLOAT(48.0f, bzm_driver_read_temperature(&test_state));
    fixture_destroy();
}

TEST_CASE("BZM temperature reader keeps a hot chip actionable when another reading is unavailable",
          "[asic][bzm][driver]")
{
    fixture_init();
    TEST_ASSERT_TRUE(bzm_serial_transport_init(&TRANSPORT, &bzm_platform_serial_ops, NULL));
    TRANSPORT.asic_count = BZM_MAX_ASIC_COUNT;
    TRANSPORT.io.telemetry.samples[1] = (bzm_telemetry_sample_t){
        .asic_id = bzm_asic_wire_ids[1], .received = true, .thermal_valid = true,
        .temperature_c = 100, .timestamp_us = (uint64_t)esp_timer_get_time(),
    };
    TEST_ASSERT_EQUAL_FLOAT(100, bzm_driver_read_temperature(&test_state));
    TEST_ASSERT_FALSE(reported_fault);
    fixture_destroy();
}

typedef struct {
    size_t send_count;
    size_t interrupt_after_send;
    uint32_t interrupt_slot;
    size_t revoke_after_send;
    bzm_raw_result_t results[JOB_PIPELINE_HARNESS_MAX_JOBS];
    uint16_t refill_after_send[JOB_PIPELINE_HARNESS_MAX_JOBS];
    bool written[JOB_PIPELINE_HARNESS_MAX_JOBS];
    /* Only the version words: the full bzm_work_t would overflow the Unity task stack. */
    uint32_t versions[JOB_PIPELINE_HARNESS_MAX_JOBS][BZM_VERSION_VARIANTS];
} scheduler_driver_ctx_t;

enum { SCHEDULER_DRIVER_ENGINES = 4 };

static void scheduler_driver_fixture_init(uint16_t engine_count)
{
    fixture_init();
    bzm_reactor_config_t config = {
        .engine_count = engine_count, .timestamp_count = 16,
        .lead_zeros = 36, .nonce_offset = BZM_NONCE_GAP,
    };
    bzm_transport_ops_t ops = {.write_work = write_work, .flush = flush};
    TEST_ASSERT_TRUE(bzm_reactor_init(&REACTOR, &BZM_STATE->job_store, &config, &ops, NULL));
    test_state.can_submit = allow_dispatch;
    miner_job_pool_init();
    for (size_t slot = 0; slot < 3; ++slot) {
        miner_job_t *job = miner_job_get_slot(slot);
        job->type = JOB_TYPE_SV2_STANDARD;
        job->version = (slot == 1) ? 0x20000004 : 0x20000000;
        job->version_mask = BIP320_VERSION_ROLLING_MASK;
        job->ntime = 0x65010203;
        job->nbits = 0x1705dd01;
        job->pool_id = (slot == 1) ? 1 : 0;
        job->clean_jobs = slot < 2;
        strcpy(job->job_id, slot == 0 ? "clean1" : slot == 1 ? "clean2" : "nonclean");
        memset(job->prev_hash, (int)(slot + 1), sizeof(job->prev_hash));
        memset(job->merkle_root, (int)(slot + 2), sizeof(job->merkle_root));
        diff_to_target(slot == 1 ? 4096 : 1000, job->pool_target);
    }
}

static float scheduler_driver_job_frequency_ms(void *context)
{
    (void)context;
    return (float)bzm_driver_job_frequency_ms(&test_state);
}

static uint32_t scheduler_driver_stagger_ticks(void)
{
    return pdMS_TO_TICKS((uint32_t)(int)bzm_driver_job_frequency_ms(&test_state));
}

static void scheduler_driver_on_send(void *context, const asic_job_t *job)
{
    scheduler_driver_ctx_t *ctx = context;
    last_work.handle = BZM_WORK_HANDLE_INVALID;
    bzm_driver_submit_job(&test_state, job);
    if (ctx->send_count < JOB_PIPELINE_HARNESS_MAX_JOBS) {
        ctx->written[ctx->send_count] = last_work.handle != BZM_WORK_HANDLE_INVALID;
        memcpy(ctx->versions[ctx->send_count], last_work.versions, sizeof(last_work.versions));
        ctx->results[ctx->send_count] = (bzm_raw_result_t){
            .asic_id = BZM_FIRST_ASIC_ID, .engine_id = last_work.engine_id,
            .sequence_id = last_work.logical_sequence << 2, .time = 16, .status = 8,
        };
        ctx->refill_after_send[ctx->send_count] = REFILL_REMAINING;
    }
    ctx->send_count++;
    if (ctx->interrupt_after_send != 0 && ctx->send_count == ctx->interrupt_after_send) {
        job_pipeline_harness_notify(ctx->interrupt_slot, true);
    }
    if (ctx->revoke_after_send != 0 && ctx->send_count == ctx->revoke_after_send) {
        authorized = false;
    }
}

static job_pipeline_harness_config_t scheduler_driver_config(scheduler_driver_ctx_t *ctx)
{
    return (job_pipeline_harness_config_t){
        .asic_initialized = true,
        .hw_version_mask = 0,
        .packet_midstates = 4,
        .on_send = scheduler_driver_on_send,
        .job_frequency_ms_fn = scheduler_driver_job_frequency_ms,
        .context = ctx,
    };
}

/* Every send and wait must be captured before a test indexes the captures. */
static void assert_scheduler_driver_run_complete(const job_pipeline_harness_result_t *result,
                                                 const scheduler_driver_ctx_t *ctx)
{
    TEST_ASSERT_FALSE(result->poll_limit_hit);
    TEST_ASSERT_FALSE(result->capture_overflow);
    TEST_ASSERT_EQUAL_UINT32(result->total_job_count, result->job_count);
    TEST_ASSERT_EQUAL_UINT32(result->total_job_count, ctx->send_count);
}

TEST_CASE("Production scheduler refills real BZM rows back to back and throttles non-clean work",
          "[asic][bzm][driver][scheduler]")
{
    enum { ENGINES = SCHEDULER_DRIVER_ENGINES };
    scheduler_driver_fixture_init(ENGINES);
    scheduler_driver_ctx_t ctx = {0};
    const job_pipeline_harness_event_t events[] = {
        {.type = JOB_PIPELINE_HARNESS_NOTIFY, .slot = 0},
        {.type = JOB_PIPELINE_HARNESS_NOTIFY, .slot = 2, .advance_ms = 200},
        {.type = JOB_PIPELINE_HARNESS_TIMEOUT, .advance_ms = 800},
    };
    job_pipeline_harness_result_t result;
    job_pipeline_harness_run(scheduler_driver_config(&ctx), events, 3, &result);
    assert_scheduler_driver_run_complete(&result, &ctx);
    TEST_ASSERT_EQUAL_UINT32(5, result.total_job_count);
    TEST_ASSERT_EQUAL_UINT32(1, atomic_load(&BZM_STATE->work_epoch));
    TEST_ASSERT_EQUAL_UINT16(0, REFILL_REMAINING);
    TEST_ASSERT_TRUE(result.jobs[0]->clean_jobs);
    for (size_t i = 1; i < 5; ++i) {
        TEST_ASSERT_FALSE(result.jobs[i]->clean_jobs);
    }
    for (size_t i = 0; i < ENGINES; ++i) {
        TEST_ASSERT_EQUAL_UINT16(ENGINES - 1 - i, ctx.refill_after_send[i]);
    }
    TEST_ASSERT_EQUAL_UINT32(portMAX_DELAY, result.wait_ticks[0]);
    for (size_t i = 1; i < ENGINES; ++i) {
        TEST_ASSERT_EQUAL_UINT32(0, result.wait_ticks[i]);
    }
    uint32_t expected_stagger = scheduler_driver_stagger_ticks();
    TEST_ASSERT_GREATER_THAN_UINT32(pdMS_TO_TICKS(1000), expected_stagger);
    TEST_ASSERT_EQUAL_UINT32(expected_stagger, result.wait_ticks[4]);
    TEST_ASSERT_EQUAL_UINT32(pdMS_TO_TICKS(800), result.wait_ticks[5]);
    TEST_ASSERT_EQUAL_UINT32(expected_stagger, result.last_wait_ticks);
    TEST_ASSERT_EQUAL_STRING("nonclean", result.jobs[4]->job_id);
    fixture_destroy();
}

TEST_CASE("Production scheduler version steps never overlap real BZM driver version variants",
          "[asic][bzm][driver][scheduler][version]")
{
    enum { ENGINES = SCHEDULER_DRIVER_ENGINES };
    scheduler_driver_fixture_init(ENGINES);
    scheduler_driver_ctx_t ctx = {0};
    const job_pipeline_harness_event_t events[] = {
        {.type = JOB_PIPELINE_HARNESS_NOTIFY, .slot = 0},
    };
    job_pipeline_harness_result_t result;
    job_pipeline_harness_run(scheduler_driver_config(&ctx), events, 1, &result);
    assert_scheduler_driver_run_complete(&result, &ctx);
    TEST_ASSERT_EQUAL_UINT32(ENGINES, result.total_job_count);

    uint32_t expected_version = 0x20000000;
    for (size_t i = 0; i < ENGINES; ++i) {
        TEST_ASSERT_TRUE(ctx.written[i]);
        TEST_ASSERT_EQUAL_HEX32(expected_version, result.jobs[i]->version);
        /* The driver builds BZM_VERSION_VARIANTS consecutive versions from each base. */
        TEST_ASSERT_EQUAL_HEX32(result.jobs[i]->version, ctx.versions[i][0]);
        for (size_t v = 1; v < BZM_VERSION_VARIANTS; ++v) {
            TEST_ASSERT_EQUAL_HEX32(
                increment_bitmask(ctx.versions[i][v - 1], BIP320_VERSION_ROLLING_MASK),
                ctx.versions[i][v]);
        }
        /* The next send must start exactly after this assignment's last variant. */
        if (i + 1 < ENGINES) {
            TEST_ASSERT_EQUAL_HEX32(
                increment_bitmask(ctx.versions[i][BZM_VERSION_VARIANTS - 1],
                                  BIP320_VERSION_ROLLING_MASK),
                result.jobs[i + 1]->version);
        }
        /* No two assignments share a header: same extranonce2 needs disjoint versions. */
        for (size_t j = 0; j < i; ++j) {
            if (strcmp(result.jobs[i]->extranonce2, result.jobs[j]->extranonce2) != 0) continue;
            for (size_t a = 0; a < BZM_VERSION_VARIANTS; ++a) {
                for (size_t b = 0; b < BZM_VERSION_VARIANTS; ++b) {
                    TEST_ASSERT_NOT_EQUAL_HEX32(ctx.versions[j][a], ctx.versions[i][b]);
                }
            }
        }
        for (unsigned step = 0; step < BZM_VERSION_VARIANTS; ++step) {
            expected_version = increment_bitmask(expected_version, BIP320_VERSION_ROLLING_MASK);
        }
    }
    fixture_destroy();
}

TEST_CASE("Production scheduler clean notify during a real BZM refill restarts it and retires old results",
          "[asic][bzm][driver][scheduler]")
{
    enum { ENGINES = SCHEDULER_DRIVER_ENGINES };
    scheduler_driver_fixture_init(ENGINES);
    scheduler_driver_ctx_t ctx = {.interrupt_after_send = 2, .interrupt_slot = 1};
    const job_pipeline_harness_event_t events[] = {
        {.type = JOB_PIPELINE_HARNESS_NOTIFY, .slot = 0},
    };
    job_pipeline_harness_result_t result;
    job_pipeline_harness_run(scheduler_driver_config(&ctx), events, 1, &result);
    assert_scheduler_driver_run_complete(&result, &ctx);
    TEST_ASSERT_EQUAL_UINT32(2 + ENGINES, result.total_job_count);
    TEST_ASSERT_EQUAL_UINT32(2, atomic_load(&BZM_STATE->work_epoch));
    TEST_ASSERT_EQUAL_UINT16(0, REFILL_REMAINING);
    TEST_ASSERT_TRUE(result.jobs[0]->clean_jobs);
    TEST_ASSERT_FALSE(result.jobs[1]->clean_jobs);
    TEST_ASSERT_TRUE(result.jobs[2]->clean_jobs);
    TEST_ASSERT_EQUAL_UINT16(ENGINES - 1, ctx.refill_after_send[2]);
    TEST_ASSERT_EQUAL_UINT16(0, ctx.refill_after_send[5]);
    TEST_ASSERT_EQUAL_UINT32(scheduler_driver_stagger_ticks(), result.last_wait_ticks);
    bzm_result_t mapped;
    TEST_ASSERT_FALSE(bzm_reactor_map_result(&REACTOR, &ctx.results[0], &mapped));
    TEST_ASSERT_FALSE(bzm_reactor_map_result(&REACTOR, &ctx.results[1], &mapped));
    TEST_ASSERT_TRUE(bzm_reactor_map_result(&REACTOR, &ctx.results[5], &mapped));
    TEST_ASSERT_EQUAL_STRING("clean2", mapped.job.job_id);
    fixture_destroy();
}

TEST_CASE("Production scheduler idles without blocking when real BZM dispatch is withdrawn",
          "[asic][bzm][driver][scheduler]")
{
    enum { ENGINES = SCHEDULER_DRIVER_ENGINES };
    scheduler_driver_fixture_init(ENGINES);
    scheduler_driver_ctx_t ctx = {.revoke_after_send = 1};
    const job_pipeline_harness_event_t events[] = {
        {.type = JOB_PIPELINE_HARNESS_NOTIFY, .slot = 0},
        {.type = JOB_PIPELINE_HARNESS_TIMEOUT, .advance_ms = 100},
    };
    job_pipeline_harness_result_t result;
    job_pipeline_harness_run(scheduler_driver_config(&ctx), events, 2, &result);
    assert_scheduler_driver_run_complete(&result, &ctx);
    TEST_ASSERT_TRUE(ctx.written[0]);
    for (size_t i = 1; i < ctx.send_count; ++i) {
        TEST_ASSERT_FALSE(ctx.written[i]);
    }
    TEST_ASSERT_EQUAL_UINT32(pdMS_TO_TICKS((uint32_t)BZM_IDLE_CHECK_INTERVAL_MS), result.wait_ticks[1]);
    TEST_ASSERT_EQUAL_UINT32(pdMS_TO_TICKS((uint32_t)BZM_IDLE_CHECK_INTERVAL_MS), result.last_wait_ticks);
    TEST_ASSERT_EQUAL_UINT16(ENGINES - 1, REFILL_REMAINING);
    fixture_destroy();
}
