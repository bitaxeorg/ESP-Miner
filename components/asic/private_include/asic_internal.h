#ifndef ASIC_INTERNAL_H_
#define ASIC_INTERNAL_H_

#include <stdint.h>
#include "asic_job.h"
#include "esp_err.h"

typedef struct GlobalState GlobalState;

void ASIC_send_work(GlobalState *state, const asic_job_t *job);

esp_err_t receive_work_with_io(uint8_t *buffer, int buffer_size, uint64_t *out_timestamp_us,
                               int16_t (*rx_fn)(uint8_t *, uint16_t, uint16_t),
                               int64_t (*time_fn)(void));

#endif
