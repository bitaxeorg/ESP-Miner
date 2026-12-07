#ifndef BZM_DRIVER_H
#define BZM_DRIVER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "asic_common.h"
#include "bzm/board.h"

typedef struct GlobalState GlobalState;

/* The large Bonanza reactor and transport state is created only after board
 * detection selects BZM, and must reside in external RAM. */
bool BZM_driver_state_init(GlobalState *state);

uint8_t BZM_init(GlobalState *state);
void BZM_set_frequency(GlobalState *state);
void BZM_set_difficulty(GlobalState *state, uint8_t difficulty_power);
int BZM_set_max_baud(void);
void BZM_submit_job(GlobalState *state, const asic_job_t *job);
bool BZM_clear_work(GlobalState * state);
double BZM_job_frequency_ms(GlobalState *state);
task_result * BZM_process_work(GlobalState * state);
float BZM_read_temperature(GlobalState * state);
bool BZM_sample_hashrate(GlobalState *state, float *interval_hashrate, float *current_hashrate);
bool BZM_get_hashrate_measurement(GlobalState *state, uint8_t asic_nr,
                                  uint64_t *time_us, float *hashrate);

bool BZM_get_state(bzm_bringup_state_t * state);
bool BZM_hold_reset(void);
/* Atomically publish the first hardware fault message across BZM tasks. */
void BZM_publish_hardware_fault(bool *hardware_fault, char *fault_msg, size_t fault_msg_size,
                                const char **asic_status, const char *reason);

#endif // BZM_DRIVER_H
