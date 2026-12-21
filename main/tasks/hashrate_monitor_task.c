#include <string.h>
#include <inttypes.h>
#include <esp_heap_caps.h>
#include <math.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "global_state.h"
#include "system.h"
#include "asic_common.h"
#include "asic.h"
#include "bm_hashrate.h"
#include "utils.h"

#define EPSILON 0.0001f

#define HASHRATE_UNIT 0x100000uLL // Hashrate register unit (2^20 hashes)

#define POLL_RATE 1000
#define HASHRATE_1M_SIZE (60000 / POLL_RATE)  // 12
#define HASHRATE_10M_SIZE 10
#define HASHRATE_1H_SIZE 6
#define DIV_10M (HASHRATE_1M_SIZE)
#define DIV_1H (HASHRATE_10M_SIZE * DIV_10M)
#define DOMAIN_STALL_POLLS 30

static unsigned long poll_count = 0;
static float hashrate_1m[HASHRATE_1M_SIZE];
static float hashrate_10m_prev;
static float hashrate_10m[HASHRATE_10M_SIZE];
static float hashrate_1h_prev;
static float hashrate_1h[HASHRATE_1H_SIZE];

static const char *TAG = "hashrate_monitor";

static float sum_hashrates(measurement_t * measurement, int asic_count)
{
    if (asic_count == 1) return measurement[0].hashrate;

    float total = 0;
    for (int asic_nr = 0; asic_nr < asic_count; asic_nr++) {
        total += measurement[asic_nr].hashrate;
    }
    return total;
}

void hashrate_monitor_reset_measurements(void *pvParameters)
{
    GlobalState * GLOBAL_STATE = (GlobalState *)pvParameters;    
    HashrateMonitorModule * HASHRATE_MONITOR_MODULE = &GLOBAL_STATE->HASHRATE_MONITOR_MODULE;

    if (!HASHRATE_MONITOR_MODULE->is_initialized) {
        return;
    }

    int asic_count = GLOBAL_STATE->DEVICE_CONFIG.family.asic_count;
    int hash_domains = GLOBAL_STATE->DEVICE_CONFIG.family.asic.hash_domains;

    pthread_mutex_lock(&HASHRATE_MONITOR_MODULE->lock);
    memset(HASHRATE_MONITOR_MODULE->total_measurement, 0, asic_count * sizeof(measurement_t));
    memset(HASHRATE_MONITOR_MODULE->domain_measurements[0], 0, asic_count * hash_domains * sizeof(measurement_t));
    memset(HASHRATE_MONITOR_MODULE->domain_stall_counts[0], 0, asic_count * hash_domains * sizeof(uint8_t));
    memset(HASHRATE_MONITOR_MODULE->domain_stalled[0], 0, asic_count * hash_domains * sizeof(bool));
    memset(HASHRATE_MONITOR_MODULE->error_measurement, 0, asic_count * sizeof(measurement_t));
    HASHRATE_MONITOR_MODULE->stall_detection_active = false;
    pthread_mutex_unlock(&HASHRATE_MONITOR_MODULE->lock);
}

bool hashrate_monitor_has_partial_stall(void *pvParameters, int *stalled_count_out)
{
    GlobalState * GLOBAL_STATE = (GlobalState *)pvParameters;
    if (!GLOBAL_STATE || !GLOBAL_STATE->HASHRATE_MONITOR_MODULE.is_initialized ||
        GLOBAL_STATE->DEVICE_CONFIG.family.asic.id == BM1397) {
        if (stalled_count_out) *stalled_count_out = 0;
        return false;
    }

    HashrateMonitorModule * monitor = &GLOBAL_STATE->HASHRATE_MONITOR_MODULE;
    int asic_count = GLOBAL_STATE->DEVICE_CONFIG.family.asic_count;
    int hash_domains = GLOBAL_STATE->DEVICE_CONFIG.family.asic.hash_domains;
    int count = 0;
    bool partial_stall = false;

    pthread_mutex_lock(&monitor->lock);
    uint64_t now_us = esp_timer_get_time();
    uint64_t stall_timeout_us = (uint64_t)DOMAIN_STALL_POLLS * 1000000ULL;
    for (int i = 0; i < asic_count; i++) {
        int stalled = 0;
        bool live = false;
        for (int j = 0; j < hash_domains; j++) {
            measurement_t *measurement = &monitor->domain_measurements[i][j];
            if (monitor->domain_stalled[i][j]) {
                stalled++;
            } else if (measurement->time_us != 0 && measurement->time_us <= now_us &&
                       now_us - measurement->time_us < stall_timeout_us && measurement->hashrate > 0.0f) {
                live = true;
            }
        }
        count += stalled;
        // Require at least one live domain on the same ASIC so an entirely silent
        // chip stays flagged in the UI without triggering partial-stall restarts.
        partial_stall |= stalled > 0 && live;
    }
    pthread_mutex_unlock(&monitor->lock);

    if (stalled_count_out) {
        *stalled_count_out = count;
    }
    return partial_stall;
}

void update_hashrate(measurement_t * measurement, uint32_t value)
{
    uint8_t flag_long = (value & 0x80000000) >> 31;
    uint32_t hashrate_value = value & 0x7FFFFFFF;    

    if (hashrate_value != 0x007FFFFF && !flag_long) {
        float hashrate = hashrate_value * (float)HASHRATE_UNIT; // Make sure it stays in float
        measurement->hashrate =  hashrate / 1e9f; // Convert to Gh/s
    }
}

void update_hash_counter(measurement_t * measurement, uint32_t value, uint64_t time_us)
{
    uint64_t previous_time_us = measurement->time_us;
    if (previous_time_us != 0) {
        uint64_t duration_us = time_us - previous_time_us;
        if (duration_us < 1000000) {
            // Ignore updates that are too close (e.g. rapid bursts) to avoid huge hashrate spikes
            return;
        }
        uint32_t counter = value - measurement->value; // Compute counter difference, handling uint32_t wraparound
        measurement->hashrate = bm_hash_counter_to_ghs(duration_us, counter);
    }

    measurement->value = value;
    measurement->time_us = time_us;
}

static void update_domain_hash_counter(HashrateMonitorModule *module, uint8_t asic_nr, uint8_t domain_nr, uint32_t value, uint64_t time_us)
{
    measurement_t *measurement = &module->domain_measurements[asic_nr][domain_nr];
    uint32_t previous_value = measurement->value;
    uint64_t previous_time_us = measurement->time_us;

    update_hash_counter(measurement, value, time_us);

    if (previous_time_us == 0 || measurement->time_us == previous_time_us) {
        return;
    }

    if (value != previous_value) {
        module->domain_stall_counts[asic_nr][domain_nr] = 0;
        module->domain_stalled[asic_nr][domain_nr] = false;
        return;
    }

    if (!module->stall_detection_active) {
        return;
    }

    if (module->domain_stall_counts[asic_nr][domain_nr] < DOMAIN_STALL_POLLS) {
        module->domain_stall_counts[asic_nr][domain_nr]++;
    }

    if (module->domain_stall_counts[asic_nr][domain_nr] >= DOMAIN_STALL_POLLS && !module->domain_stalled[asic_nr][domain_nr]) {
        ESP_LOGW(TAG, "ASIC %d domain %d hash counter stalled", asic_nr, domain_nr);
        module->domain_stalled[asic_nr][domain_nr] = true;
    }
}

static void init_averages()
{
    float nan_val = nanf("");
    for (int i = 0; i < HASHRATE_1M_SIZE; i++) hashrate_1m[i] = nan_val;
    for (int i = 0; i < HASHRATE_10M_SIZE; i++) hashrate_10m[i] = nan_val;
    for (int i = 0; i < HASHRATE_1H_SIZE; i++) hashrate_1h[i] = nan_val;
}

static float calculate_avg_nan_safe(const float arr[], int size) {
    float sum = 0.0f;
    int count = 0;
    for (int i = 0; i < size; i++) {
        if (!isnanf(arr[i])) {
            sum += arr[i];
            count++;
        }
    }
    return (count > 0) ? (sum / count) : 0.0f;
}

static void update_hashrate_averages(SystemModule * SYSTEM_MODULE)
{
    hashrate_1m[poll_count % HASHRATE_1M_SIZE] = SYSTEM_MODULE->current_hashrate;
    SYSTEM_MODULE->hashrate_1m = calculate_avg_nan_safe(hashrate_1m, HASHRATE_1M_SIZE);

    int hashrate_10m_blend = poll_count % HASHRATE_1M_SIZE;
    if (hashrate_10m_blend == 0) {
        hashrate_10m_prev = hashrate_10m[(poll_count / DIV_10M) % HASHRATE_10M_SIZE];
    }
    float hashrate_1m_value = SYSTEM_MODULE->hashrate_1m;
    if (!isnanf(hashrate_10m_prev)) {
        float f = (hashrate_10m_blend + 1.0f) / (float)HASHRATE_1M_SIZE;
        hashrate_1m_value = f * hashrate_1m_value + (1.0f - f) * hashrate_10m_prev;
    }

    hashrate_10m[(poll_count / DIV_10M) % HASHRATE_10M_SIZE] = hashrate_1m_value;
    SYSTEM_MODULE->hashrate_10m = calculate_avg_nan_safe(hashrate_10m, HASHRATE_10M_SIZE);

    int hashrate_1h_blend = poll_count % DIV_1H;
    if (hashrate_1h_blend == 0) {
        hashrate_1h_prev = hashrate_1h[(poll_count / DIV_1H) % HASHRATE_1H_SIZE];
    }
    float hashrate_10m_value = SYSTEM_MODULE->hashrate_10m;
    if (!isnanf(hashrate_1h_prev)) {
        float f = (hashrate_1h_blend + 1.0f) / (float)DIV_1H;
        hashrate_10m_value = f * hashrate_10m_value + (1.0f - f) * hashrate_1h_prev;
    }

    hashrate_1h[(poll_count / DIV_1H) % HASHRATE_1H_SIZE] = hashrate_10m_value;
    SYSTEM_MODULE->hashrate_1h = calculate_avg_nan_safe(hashrate_1h, HASHRATE_1H_SIZE);

    poll_count++;
}

void hashrate_monitor_task(void *pvParameters)
{
    GlobalState * GLOBAL_STATE = (GlobalState *)pvParameters;
    HashrateMonitorModule * HASHRATE_MONITOR_MODULE = &GLOBAL_STATE->HASHRATE_MONITOR_MODULE;
    SystemModule * SYSTEM_MODULE = &GLOBAL_STATE->SYSTEM_MODULE;

    int asic_count = GLOBAL_STATE->DEVICE_CONFIG.family.asic_count;
    int hash_domains = GLOBAL_STATE->DEVICE_CONFIG.family.asic.hash_domains;

    HASHRATE_MONITOR_MODULE->total_measurement = heap_caps_malloc(asic_count * sizeof(measurement_t), MALLOC_CAP_SPIRAM);
    measurement_t* data = heap_caps_malloc(asic_count * hash_domains * sizeof(measurement_t), MALLOC_CAP_SPIRAM);
    HASHRATE_MONITOR_MODULE->domain_measurements = heap_caps_malloc(asic_count * sizeof(measurement_t*), MALLOC_CAP_SPIRAM);
    uint8_t* stall_count_data = heap_caps_malloc(asic_count * hash_domains * sizeof(uint8_t), MALLOC_CAP_SPIRAM);
    HASHRATE_MONITOR_MODULE->domain_stall_counts = heap_caps_malloc(asic_count * sizeof(uint8_t*), MALLOC_CAP_SPIRAM);
    bool* stalled_data = heap_caps_malloc(asic_count * hash_domains * sizeof(bool), MALLOC_CAP_SPIRAM);
    HASHRATE_MONITOR_MODULE->domain_stalled = heap_caps_malloc(asic_count * sizeof(bool*), MALLOC_CAP_SPIRAM);
    for (size_t asic_nr = 0; asic_nr < asic_count; asic_nr++) {
        HASHRATE_MONITOR_MODULE->domain_measurements[asic_nr] = data + (asic_nr * hash_domains);
        HASHRATE_MONITOR_MODULE->domain_stall_counts[asic_nr] = stall_count_data + (asic_nr * hash_domains);
        HASHRATE_MONITOR_MODULE->domain_stalled[asic_nr] = stalled_data + (asic_nr * hash_domains);
    }
    HASHRATE_MONITOR_MODULE->error_measurement = heap_caps_malloc(asic_count * sizeof(measurement_t), MALLOC_CAP_SPIRAM);

    memset(HASHRATE_MONITOR_MODULE->total_measurement, 0, asic_count * sizeof(measurement_t));
    memset(HASHRATE_MONITOR_MODULE->domain_measurements[0], 0, asic_count * hash_domains * sizeof(measurement_t));
    memset(HASHRATE_MONITOR_MODULE->domain_stall_counts[0], 0, asic_count * hash_domains * sizeof(uint8_t));
    memset(HASHRATE_MONITOR_MODULE->domain_stalled[0], 0, asic_count * hash_domains * sizeof(bool));
    memset(HASHRATE_MONITOR_MODULE->error_measurement, 0, asic_count * sizeof(measurement_t));
    HASHRATE_MONITOR_MODULE->stall_detection_active = false;

    pthread_mutex_init(&HASHRATE_MONITOR_MODULE->lock, NULL);
    HASHRATE_MONITOR_MODULE->is_initialized = true;

    init_averages();

    bool was_asic_initialized = false;
    bool was_mining_active = false;
    TickType_t mining_active_ticks = xTaskGetTickCount();
    TickType_t taskWakeTime = xTaskGetTickCount();
    while (1) {
        bool is_asic_initialized = GLOBAL_STATE->ASIC_initalized;

        if (was_asic_initialized && !is_asic_initialized) {
            // ASIC just stopped (pause or overheat): clear measurements so that
            // time_us resets to 0. This prevents update_hash_counter from computing
            // a huge uint32_t wraparound diff (counter resets to 0 on ASIC reset)
            // which would cause a hashrate spike when resuming.
            hashrate_monitor_reset_measurements(GLOBAL_STATE);
        }
        was_asic_initialized = is_asic_initialized;

        PoolSession *active_session = POOL_get_active_session(GLOBAL_STATE);
        bool has_active_work = active_session && active_session->work_received > 0;
        bool mining_active = is_asic_initialized &&
                             has_active_work &&
                             !GLOBAL_STATE->SELF_TEST_MODULE.is_active &&
                             !SYSTEM_MODULE->mining_paused;

        if (!was_mining_active && mining_active) {
            mining_active_ticks = xTaskGetTickCount();
        }
        was_mining_active = mining_active;

        bool check_stalls = mining_active &&
                            GLOBAL_STATE->DEVICE_CONFIG.family.asic.id != BM1397 &&
                            ((xTaskGetTickCount() - mining_active_ticks) * portTICK_PERIOD_MS >= 15000);

        pthread_mutex_lock(&HASHRATE_MONITOR_MODULE->lock);
        HASHRATE_MONITOR_MODULE->stall_detection_active = check_stalls;
        if (!mining_active) {
            memset(HASHRATE_MONITOR_MODULE->domain_stall_counts[0], 0, asic_count * hash_domains * sizeof(uint8_t));
            memset(HASHRATE_MONITOR_MODULE->domain_stalled[0], 0, asic_count * hash_domains * sizeof(bool));
        }
        pthread_mutex_unlock(&HASHRATE_MONITOR_MODULE->lock);

        if (is_asic_initialized) {
            ASIC_read_registers(GLOBAL_STATE);
            vTaskDelay(100 / portTICK_PERIOD_MS);

            pthread_mutex_lock(&HASHRATE_MONITOR_MODULE->lock);
            float current_hashrate = sum_hashrates(HASHRATE_MONITOR_MODULE->total_measurement, asic_count);
            float error_hashrate = sum_hashrates(HASHRATE_MONITOR_MODULE->error_measurement, asic_count);

            if (check_stalls) {
                uint64_t now_us = esp_timer_get_time();
                uint64_t stall_timeout_us = (uint64_t)DOMAIN_STALL_POLLS * 1000000ULL;
                for (int i = 0; i < asic_count; i++) {
                    for (int j = 0; j < hash_domains; j++) {
                        measurement_t *m = &HASHRATE_MONITOR_MODULE->domain_measurements[i][j];
                        if (m->time_us == 0) {
                            if (HASHRATE_MONITOR_MODULE->domain_stall_counts[i][j] < DOMAIN_STALL_POLLS) {
                                HASHRATE_MONITOR_MODULE->domain_stall_counts[i][j]++;
                            }
                        } else if (now_us > m->time_us && (now_us - m->time_us) >= stall_timeout_us) {
                            HASHRATE_MONITOR_MODULE->domain_stall_counts[i][j] = DOMAIN_STALL_POLLS;
                        }

                        if (HASHRATE_MONITOR_MODULE->domain_stall_counts[i][j] >= DOMAIN_STALL_POLLS) {
                            m->hashrate = 0.0f;
                            if (!HASHRATE_MONITOR_MODULE->domain_stalled[i][j]) {
                                ESP_LOGW(TAG, "ASIC %d domain %d unresponsive / stalled", i, j);
                                HASHRATE_MONITOR_MODULE->domain_stalled[i][j] = true;
                            }
                        }
                    }
                }
            }
            pthread_mutex_unlock(&HASHRATE_MONITOR_MODULE->lock);

            SYSTEM_MODULE->current_hashrate = current_hashrate;
            SYSTEM_MODULE->error_percentage = current_hashrate > 0 ? error_hashrate / current_hashrate * 100.f : 0;

            if (current_hashrate > 0.0f) update_hashrate_averages(SYSTEM_MODULE);
        } else {
            SYSTEM_MODULE->current_hashrate = 0;
        }

        SYSTEM_noinit_update(SYSTEM_MODULE);

        vTaskDelayUntil(&taskWakeTime, POLL_RATE / portTICK_PERIOD_MS);
    }
}

void hashrate_monitor_register_read(void *pvParameters, register_type_t register_type, uint8_t asic_nr, uint32_t value, uint64_t timestamp_us)
{
    GlobalState * GLOBAL_STATE = (GlobalState *)pvParameters;
    HashrateMonitorModule * HASHRATE_MONITOR_MODULE = &GLOBAL_STATE->HASHRATE_MONITOR_MODULE;

    int asic_count = GLOBAL_STATE->DEVICE_CONFIG.family.asic_count;

    if (asic_nr >= asic_count) {
        ESP_LOGE(TAG, "Asic nr out of bounds [%d]", asic_nr);
        return;
    }

    pthread_mutex_lock(&HASHRATE_MONITOR_MODULE->lock);

    switch(register_type) {
        case REGISTER_HASHRATE:
            update_hashrate(&HASHRATE_MONITOR_MODULE->total_measurement[asic_nr], value);
            update_hashrate(&HASHRATE_MONITOR_MODULE->domain_measurements[asic_nr][0], value);
            break;
        case REGISTER_TOTAL_COUNT:
            update_hash_counter(&HASHRATE_MONITOR_MODULE->total_measurement[asic_nr], value, timestamp_us);
            break;
        case REGISTER_DOMAIN_0_COUNT:
        case REGISTER_DOMAIN_1_COUNT:
        case REGISTER_DOMAIN_2_COUNT:
        case REGISTER_DOMAIN_3_COUNT:
        case REGISTER_DOMAIN_4_COUNT:
        case REGISTER_DOMAIN_5_COUNT:
        case REGISTER_DOMAIN_6_COUNT:
        case REGISTER_DOMAIN_7_COUNT: {
            uint8_t domain_idx = register_type - REGISTER_DOMAIN_0_COUNT;
            if (domain_idx < GLOBAL_STATE->DEVICE_CONFIG.family.asic.hash_domains) {
                update_domain_hash_counter(HASHRATE_MONITOR_MODULE, asic_nr, domain_idx, value, timestamp_us);
            }
            break;
        }
        case REGISTER_ERROR_COUNT:
            update_hash_counter(&HASHRATE_MONITOR_MODULE->error_measurement[asic_nr], value, timestamp_us);
            break;
        case REGISTER_PLL_PARAM:
            ESP_LOGD(TAG, "PLL param read asic %d: 0x%08" PRIX32, asic_nr, value);
            break;
        case REGISTER_INVALID:
            ESP_LOGE(TAG, "Invalid register type");
            break;
    }

    pthread_mutex_unlock(&HASHRATE_MONITOR_MODULE->lock);
}

/*
    // From NerdAxe codebase, temparature conversion?
    if (asic_result.data & 0x80000000) {
        float ftemp = (float) (asic_result.data & 0x0000ffff) * 0.171342f - 299.5144f;
        ESP_LOGI(TAG, "asic %d temp: %.3f", (int) asic_result.asic_nr, ftemp);
        board->setChipTemp(asic_result.asic_nr, ftemp);
    }
    break;
*/
