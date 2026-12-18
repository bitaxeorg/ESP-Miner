#ifndef STRATUM_LOCAL_CLIENT_H_
#define STRATUM_LOCAL_CLIENT_H_

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>
#include "asic_job.h"
#include "stratum_socket.h"

typedef struct GlobalState GlobalState;

// Run the Stratum Local client loop for pool_idx until disconnect, ASIC pause, or reconnect requested.
esp_err_t stratum_local_run(GlobalState *GLOBAL_STATE, uint16_t pool_idx, const stratum_connection_info_t *addr);

void stratum_local_close_connection(GlobalState *GLOBAL_STATE, uint16_t pool_idx);

// Abort active Stratum Local socket connection immediately
void stratum_local_abort_connection(uint16_t pool_idx);

// Submit a solved ASIC share to the active Stratum Local pool connection
int stratum_local_submit_share(GlobalState *GLOBAL_STATE, const asic_job_t *active_job, uint32_t nonce, uint32_t rolled_version, uint64_t *sent_time_us);

// Apply an updated payout address or graffiti in-place to the active Stratum Local job without reconnecting
bool stratum_local_apply_payout_update(GlobalState *GLOBAL_STATE, uint16_t pool_idx);

struct stratum_driver;
extern const struct stratum_driver g_stratum_local_driver;

#endif // STRATUM_LOCAL_CLIENT_H_
