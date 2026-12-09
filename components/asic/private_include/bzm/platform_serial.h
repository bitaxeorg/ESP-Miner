#ifndef BZM_PLATFORM_SERIAL_H_
#define BZM_PLATFORM_SERIAL_H_

#include "bzm/platform.h"

#include <stdbool.h>
#include <stdint.h>

#include "bzm/transport.h"

extern const bzm_serial_ops_t bzm_platform_serial_ops;

bzm_status_t bzm_port_serial_init(void);
bzm_status_t bzm_port_serial_prepare_session(int baud);
bzm_status_t bzm_port_serial_set_baud(int baud);
bzm_status_t bzm_port_serial_wait_tx_done(uint32_t timeout_ms);

#endif /* BZM_PLATFORM_SERIAL_H_ */
