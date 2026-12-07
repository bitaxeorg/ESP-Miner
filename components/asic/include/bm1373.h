#ifndef BM1373_H_
#define BM1373_H_

#include "asic_common.h"
#include "asic_job.h"

typedef struct GlobalState GlobalState;

#define BM1373_SMALL_CORE_BITS 4

#define BM1373_SERIALTX_DEBUG false
#define BM1373_SERIALRX_DEBUG false
#define BM1373_DEBUG_WORK false //causes insane amount of debug output

uint8_t BM1373_init(GlobalState * GLOBAL_STATE);
void BM1373_send_work(GlobalState * GLOBAL_STATE, const asic_job_t * next_job);
void BM1373_set_version_mask(uint32_t version_mask);
int BM1373_set_max_baud(void);
float BM1373_send_hash_frequency(float frequency);
task_result * BM1373_process_work(GlobalState * GLOBAL_STATE);
void BM1373_read_registers(void);
bool BM1373_set_hash_counting_number(uint32_t hcn);
void BM1373_set_difficulty(uint8_t difficulty_power);
// The die temperature sensor is only polled on boards with DeviceConfig.asic_die_temp set.
// Die temperature in degrees C from the chip's own sensor, or NAN when there is no reading newer than 5 s.
float BM1373_get_die_temperature(uint8_t asic_nr, uint64_t now_us);
// Hottest die temperature of the chain, or NAN unless every one of chip_count chips has a current reading.
float BM1373_get_hottest_die_temperature(uint8_t chip_count, uint64_t now_us);

#endif /* BM1373_H_ */
