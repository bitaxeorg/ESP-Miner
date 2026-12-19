#ifndef ASIC_INTERNAL_H_
#define ASIC_INTERNAL_H_

#include <stdbool.h>
#include <stdint.h>
#include "asic_job.h"
#include "esp_err.h"

typedef struct GlobalState GlobalState;
typedef struct task_result task_result;

typedef struct AsicDriverOps {
    uint8_t (*init)(GlobalState *state);
    task_result *(*process_work)(GlobalState *state);
    int (*set_max_baud)(GlobalState *state);
    void (*send_work)(GlobalState *state, const asic_job_t *job);
    void (*set_version_mask)(GlobalState *state, uint32_t mask);
    void (*set_frequency)(GlobalState *state);
    float (*get_job_frequency_ms)(GlobalState *state, uint32_t version_mask);
    void (*read_registers)(GlobalState *state);
    bool (*sample_hashrate)(GlobalState *state, float *interval_hashrate, float *current_hashrate);
    bool (*get_asic_measurement)(GlobalState *state, uint8_t asic_nr, uint64_t *time_us, float *hashrate);
    bool (*get_domain_measurement)(GlobalState *state, uint8_t asic_nr, uint8_t domain_nr,
                                   uint64_t *time_us, float *hashrate);
    float (*read_temperature)(GlobalState *state);
    void (*set_difficulty)(GlobalState *state, uint8_t difficulty_power);
    void (*clear_work)(GlobalState *state);
    void (*init_job_slots)(GlobalState *state);
    void (*clear_transport)(GlobalState *state);
    bool (*is_running)(GlobalState *state);
    bool (*hold_reset)(GlobalState *state);
} AsicDriverOps;

void ASIC_send_work(GlobalState *state, const asic_job_t *job);

esp_err_t receive_work_with_io(uint8_t *buffer, int buffer_size, uint64_t *out_timestamp_us,
                               int16_t (*rx_fn)(uint8_t *, uint16_t, uint16_t),
                               int64_t (*time_fn)(void));

#endif
