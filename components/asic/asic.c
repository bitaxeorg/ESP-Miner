#include "asic_internal.h"

#include <esp_log.h>
#include <inttypes.h>

#include "bm1397.h"
#include "bzm/driver.h"
#include "bm1366.h"
#include "bm1368.h"
#include "bm1370.h"
#include "bm1373.h"

#include "asic.h"
#include "asic_common.h"
#include "bm_job_packet.h"
#include "global_state.h"
#include "device_config.h"
#include "frequency_transition_bmXX.h"

static const char *TAG = "asic";

static uint32_t s_active_hcn;
static bool asic_apply_nonce_space(GlobalState *GLOBAL_STATE);

uint8_t ASIC_init(GlobalState * GLOBAL_STATE)
{
    ESP_LOGI(TAG, "Initializing %dx %s", GLOBAL_STATE->DEVICE_CONFIG.family.asic_count, GLOBAL_STATE->DEVICE_CONFIG.family.asic.name);
    s_active_hcn = 0;
    uint8_t chip_count = 0;
    switch (GLOBAL_STATE->DEVICE_CONFIG.family.asic.id) {
        case BZM:
            return BZM_init(GLOBAL_STATE);
        case BM1397:
            chip_count = BM1397_init(GLOBAL_STATE);
            break;
        case BM1366:
            chip_count = BM1366_init(GLOBAL_STATE);
            break;
        case BM1368:
            chip_count = BM1368_init(GLOBAL_STATE);
            break;
        case BM1370:
            chip_count = BM1370_init(GLOBAL_STATE);
            break;
        case BM1373:
            chip_count = BM1373_init(GLOBAL_STATE);
            break;
        default:
            ESP_LOGE(TAG, "Unknown ASIC id %d", GLOBAL_STATE->DEVICE_CONFIG.family.asic.id);
            return 0;
    }
    if (chip_count == 0) {
        return 0;
    }
    if (!asic_apply_nonce_space(GLOBAL_STATE)) {
        return 0;
    }
    return chip_count;
}

task_result * ASIC_process_work(GlobalState * GLOBAL_STATE)
{
    switch (GLOBAL_STATE->DEVICE_CONFIG.family.asic.id) {
        case BZM:
            return BZM_process_work(GLOBAL_STATE);
        case BM1397:
            return BM1397_process_work(GLOBAL_STATE);
        case BM1366:
            return BM1366_process_work(GLOBAL_STATE);
        case BM1368:
            return BM1368_process_work(GLOBAL_STATE);
        case BM1370:
            return BM1370_process_work(GLOBAL_STATE);
        case BM1373:
            return BM1373_process_work(GLOBAL_STATE);
    }
    ESP_LOGE(TAG, "Unknown ASIC id %d — cannot process work", GLOBAL_STATE->DEVICE_CONFIG.family.asic.id);
    return NULL;
}

int ASIC_set_max_baud(GlobalState * GLOBAL_STATE)
{
    switch (GLOBAL_STATE->DEVICE_CONFIG.family.asic.id) {
        case BZM:
            return BZM_set_max_baud();
        case BM1397:
            return BM1397_set_max_baud();
        case BM1366:
            return BM1366_set_max_baud();
        case BM1368:
            return BM1368_set_max_baud();
        case BM1370:
            return BM1370_set_max_baud();
        case BM1373:
            return BM1373_set_max_baud();
    }
    ESP_LOGE(TAG, "Unknown ASIC id %d — cannot set max baud", GLOBAL_STATE->DEVICE_CONFIG.family.asic.id);
    return 0;
}

void ASIC_send_work(GlobalState * GLOBAL_STATE, const asic_job_t * next_job)
{
    switch (GLOBAL_STATE->DEVICE_CONFIG.family.asic.id) {
        case BZM:
            BZM_submit_job(GLOBAL_STATE, next_job);
            break;
        case BM1397:
            BM1397_send_work(GLOBAL_STATE, next_job);
            break;
        case BM1366:
            BM1366_send_work(GLOBAL_STATE, next_job);
            break;
        case BM1368:
            BM1368_send_work(GLOBAL_STATE, next_job);
            break;
        case BM1370:
            BM1370_send_work(GLOBAL_STATE, next_job);
            break;
        case BM1373:
            BM1373_send_work(GLOBAL_STATE, next_job);
            break;
        default:
            ESP_LOGE(TAG, "Unknown ASIC id %d — cannot send work", GLOBAL_STATE->DEVICE_CONFIG.family.asic.id);
            break;
    }
}

void ASIC_set_version_mask(GlobalState * GLOBAL_STATE, uint32_t mask)
{
    uint32_t hw_mask = mask & GLOBAL_STATE->DEVICE_CONFIG.family.asic.hw_version_mask;
    switch (GLOBAL_STATE->DEVICE_CONFIG.family.asic.id) {
        case BZM:
            // No version-mask register: bzm_work_build uses each job's version_mask.
            break;
        case BM1397:
            BM1397_set_version_mask(hw_mask);
            break;
        case BM1366:
            BM1366_set_version_mask(hw_mask);
            break;
        case BM1368:
            BM1368_set_version_mask(hw_mask);
            break;
        case BM1370:
            BM1370_set_version_mask(hw_mask);
            break;
        case BM1373:
            BM1373_set_version_mask(hw_mask);
            break;
        default:
            ESP_LOGE(TAG, "Unknown ASIC id %d — cannot set version mask", GLOBAL_STATE->DEVICE_CONFIG.family.asic.id);
            break;
    }
}

float ASIC_get_min_frequency(GlobalState * GLOBAL_STATE)
{
    uint16_t min_frequency = GLOBAL_STATE->DEVICE_CONFIG.family.asic.min_frequency_mhz;
    return min_frequency > 0 ? (float)min_frequency : 50.0f;
}

void ASIC_set_frequency(GlobalState * GLOBAL_STATE)
{
    switch (GLOBAL_STATE->DEVICE_CONFIG.family.asic.id) {
        case BZM:
            BZM_set_frequency(GLOBAL_STATE);
            return;
        case BM1397:
            do_frequency_transition(GLOBAL_STATE, BM1397_send_hash_frequency);
            break;
        case BM1366:
            do_frequency_transition(GLOBAL_STATE, BM1366_send_hash_frequency);
            break;
        case BM1368:
            do_frequency_transition(GLOBAL_STATE, BM1368_send_hash_frequency);
            break;
        case BM1370:
            do_frequency_transition(GLOBAL_STATE, BM1370_send_hash_frequency);
            break;
        case BM1373:
            do_frequency_transition(GLOBAL_STATE, BM1373_send_hash_frequency);
            break;
        default:
            ESP_LOGE(TAG, "Unknown ASIC id %d — cannot set frequency", GLOBAL_STATE->DEVICE_CONFIG.family.asic.id);
            return;
    }
    (void)asic_apply_nonce_space(GLOBAL_STATE);
}

static bool asic_apply_nonce_space(GlobalState * GLOBAL_STATE)
{
    const AsicConfig *asic = &GLOBAL_STATE->DEVICE_CONFIG.family.asic;
    int asic_count = GLOBAL_STATE->DEVICE_CONFIG.family.asic_count;
    uint16_t stride = bm_address_stride(asic->addr_space, asic->max_addr_stride, asic_count);
    float freq = GLOBAL_STATE->POWER_MANAGEMENT_MODULE.actual_frequency;

    if (asic->id == BM1397) {
        s_active_hcn = 0;
        ESP_LOGI(TAG, "%s x%d: %u cores (%u small), stride %u/%u @ %.1f MHz",
                 asic->name, asic_count, asic->core_count, asic->small_core_count,
                 stride, asic->addr_space, freq);
        return true;
    }

    uint32_t hcn = calculate_bm_hcn(asic->addr_space, asic->max_addr_stride, 1.0,
                                    freq, asic_count, asic->core_count);
    if (hcn == 0) {
        ESP_LOGE(TAG, "Failed to compute HCN for %s", asic->name);
        return false;
    }

    switch (asic->id) {
        case BM1366:
            BM1366_set_hash_counting_number(hcn);
            break;
        case BM1368:
            BM1368_set_hash_counting_number(hcn);
            break;
        case BM1370:
            BM1370_set_hash_counting_number(hcn);
            break;
        case BM1373:
            if (!BM1373_set_hash_counting_number(hcn)) {
                return false;
            }
            break;
        default:
            ESP_LOGE(TAG, "Unknown ASIC id %d — cannot set nonce space", asic->id);
            return false;
    }

    s_active_hcn = hcn;
    ESP_LOGI(TAG, "%s x%d: %u cores (%u small), stride %u/%u, HCN 0x%08" PRIX32 " (%" PRIu32 ") @ %.1f MHz",
             asic->name, asic_count, asic->core_count, asic->small_core_count,
             stride, asic->addr_space, hcn, hcn, freq);
    return true;
}

float ASIC_get_asic_job_frequency_ms(GlobalState * GLOBAL_STATE, uint32_t version_mask)
{
    const AsicConfig *asic = &GLOBAL_STATE->DEVICE_CONFIG.family.asic;
    int asic_count = GLOBAL_STATE->DEVICE_CONFIG.family.asic_count;

    if (asic->id == BZM) {
        return BZM_job_frequency_ms(GLOBAL_STATE);
    }

    uint32_t hw_bits = version_mask & asic->hw_version_mask;
    uint8_t midstates = (asic->packet_midstates > 0) ? asic->packet_midstates : 1;
    uint64_t versions_per_packet = (uint64_t)midstates << __builtin_popcount(hw_bits);

    if (asic->id != BM1397 && s_active_hcn > 0) {
        return calculate_bm_hcn_timeout_ms(s_active_hcn, asic->small_core_count, asic->core_count, versions_per_packet, 0.95f);
    }

    float freq = GLOBAL_STATE->POWER_MANAGEMENT_MODULE.actual_frequency;
    if (freq <= 0.0f) {
        freq = GLOBAL_STATE->POWER_MANAGEMENT_MODULE.frequency_value;
    }

    return calculate_bm_timeout_ms(asic->addr_space, asic->max_addr_stride, freq, asic_count, asic->small_core_count, asic->core_count, versions_per_packet, 0.95f);
}

void ASIC_read_registers(GlobalState * GLOBAL_STATE)
{
    switch (GLOBAL_STATE->DEVICE_CONFIG.family.asic.id) {
        case BZM:
            return;
        case BM1397:
            BM1397_read_registers(GLOBAL_STATE);
            break;
        case BM1366:
            BM1366_read_registers(GLOBAL_STATE);
            break;
        case BM1368:
            BM1368_read_registers(GLOBAL_STATE);
            break;
        case BM1370:
            BM1370_read_registers(GLOBAL_STATE);
            break;
        case BM1373:
            BM1373_read_registers();
            break;
        default:
            ESP_LOGE(TAG, "Unknown ASIC id %d — cannot read registers", GLOBAL_STATE->DEVICE_CONFIG.family.asic.id);
            break;
    }
}

bool ASIC_sample_hashrate(GlobalState *state, float *interval_hashrate, float *current_hashrate)
{
    if (interval_hashrate) *interval_hashrate = 0.0f;
    if (current_hashrate) *current_hashrate = 0.0f;
    if (state == NULL || state->DEVICE_CONFIG.family.asic.id != BZM) {
        return false;
    }
    return BZM_sample_hashrate(state, interval_hashrate, current_hashrate);
}

float ASIC_get_temperature(GlobalState *state)
{
    if (state == NULL || !state->DEVICE_CONFIG.family.asic.native_temperature) {
        return -1;
    }
    switch (state->DEVICE_CONFIG.family.asic.id) {
        case BZM:
            return BZM_read_temperature(state);
        default:
            return -1;
    }
}

esp_err_t ASIC_get_asic_measurement(GlobalState * GLOBAL_STATE, uint8_t asic_nr,
                                    asic_domain_measurement_t * measurement)
{
    if (!GLOBAL_STATE || !measurement) {
        return ESP_ERR_INVALID_ARG;
    }

    *measurement = (asic_domain_measurement_t){0};

    if (asic_nr >= GLOBAL_STATE->DEVICE_CONFIG.family.asic_count) {
        return ESP_ERR_INVALID_ARG;
    }

    if (GLOBAL_STATE->DEVICE_CONFIG.family.asic.id == BZM) {
        asic_domain_measurement_t sample = {0};
        if (!BZM_get_hashrate_measurement(GLOBAL_STATE, asic_nr, &sample.time_us, &sample.hashrate)) {
            return ESP_ERR_INVALID_STATE;
        }
        *measurement = sample;
        return ESP_OK;
    }

    HashrateMonitorModule *monitor = &GLOBAL_STATE->HASHRATE_MONITOR_MODULE;
    if (!monitor->is_initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    pthread_mutex_lock(&monitor->lock);
    measurement_t register_measurement = monitor->total_measurement[asic_nr];
    pthread_mutex_unlock(&monitor->lock);

    measurement->time_us = register_measurement.time_us;
    measurement->hashrate = register_measurement.hashrate;
    return ESP_OK;
}

esp_err_t ASIC_get_domain_measurement(GlobalState * GLOBAL_STATE, uint8_t asic_nr,
                                      uint8_t domain_nr, asic_domain_measurement_t * measurement)
{
    if (GLOBAL_STATE == NULL || measurement == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    *measurement = (asic_domain_measurement_t){0};

    if (asic_nr >= GLOBAL_STATE->DEVICE_CONFIG.family.asic_count ||
        domain_nr >= GLOBAL_STATE->DEVICE_CONFIG.family.asic.hash_domains) {
        return ESP_ERR_INVALID_ARG;
    }

    if (GLOBAL_STATE->DEVICE_CONFIG.family.asic.id == BZM) {
        asic_domain_measurement_t sample = {0};
        if (!BZM_get_hashrate_measurement(GLOBAL_STATE, asic_nr, &sample.time_us, &sample.hashrate)) {
            return ESP_ERR_INVALID_STATE;
        }
        *measurement = sample;
        return ESP_OK;
    }

    HashrateMonitorModule * monitor = &GLOBAL_STATE->HASHRATE_MONITOR_MODULE;
    if (!monitor->is_initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    pthread_mutex_lock(&monitor->lock);
    measurement_t register_measurement = monitor->domain_measurements[asic_nr][domain_nr];
    pthread_mutex_unlock(&monitor->lock);

    measurement->time_us = register_measurement.time_us;
    measurement->hashrate = register_measurement.hashrate;
    return ESP_OK;
}

void ASIC_set_difficulty(GlobalState * GLOBAL_STATE, uint8_t difficulty_power)
{
    if (!GLOBAL_STATE || !GLOBAL_STATE->ASIC_initalized) {
        return;
    }

    uint8_t minimum = GLOBAL_STATE->DEVICE_CONFIG.family.asic.min_difficulty_power;
    if (difficulty_power < minimum) {
        difficulty_power = minimum;
    }
    GLOBAL_STATE->SYSTEM_MODULE.current_difficulty_power = difficulty_power;

    ESP_LOGI(TAG, "ASIC difficulty set to %u", 1U << difficulty_power);

    switch (GLOBAL_STATE->DEVICE_CONFIG.family.asic.id) {
        case BZM:
            BZM_set_difficulty(GLOBAL_STATE, difficulty_power);
            return;
        case BM1397:
            BM1397_set_difficulty(difficulty_power);
            return;
        case BM1366:
            BM1366_set_difficulty(difficulty_power);
            return;
        case BM1368:
            BM1368_set_difficulty(difficulty_power);
            return;
        case BM1370:
            BM1370_set_difficulty(difficulty_power);
            return;
        case BM1373:
            BM1373_set_difficulty(difficulty_power);
            return;
    }
    ESP_LOGE(TAG, "Unknown ASIC id %d — cannot set difficulty", GLOBAL_STATE->DEVICE_CONFIG.family.asic.id);
}

void ASIC_clear_work(GlobalState * GLOBAL_STATE)
{
    if (!GLOBAL_STATE) {
        return;
    }

    switch (GLOBAL_STATE->DEVICE_CONFIG.family.asic.id) {
        case BZM:
            (void)BZM_clear_work(GLOBAL_STATE);
            return;
        case BM1397:
        case BM1366:
        case BM1368:
        case BM1370:
        case BM1373:
            bm13xx_clear_work(&GLOBAL_STATE->job_store);
            return;
    }
    ESP_LOGE(TAG, "Unknown ASIC id %d — cannot clear work", GLOBAL_STATE->DEVICE_CONFIG.family.asic.id);
}

void ASIC_init_job_slots(GlobalState * GLOBAL_STATE)
{
    if (!GLOBAL_STATE) {
        return;
    }

    switch (GLOBAL_STATE->DEVICE_CONFIG.family.asic.id) {
        case BZM:
            // BZM allocates its generation-aware store at board startup.
            return;
        case BM1397:
            bm13xx_init_job_slots(&GLOBAL_STATE->job_store, BM1397_JOB_SLOT_COUNT);
            return;
        case BM1366:
        case BM1368:
        case BM1370:
        case BM1373:
            bm13xx_init_job_slots(&GLOBAL_STATE->job_store, BM13XX_JOB_SLOT_COUNT);
            return;
    }
    ESP_LOGE(TAG, "Unknown ASIC id %d — cannot init job slots", GLOBAL_STATE->DEVICE_CONFIG.family.asic.id);
}
