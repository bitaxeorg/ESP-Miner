#ifndef ASIC_INIT_H_
#define ASIC_INIT_H_

#include <stdbool.h>
#include <stdint.h>

typedef struct GlobalState GlobalState;

typedef enum {
    ASIC_INIT_COLD_BOOT,    // Fresh system startup - calls SERIAL_init()
    ASIC_INIT_RECOVERY      // Live recovery - only resets baud rate
} asic_init_mode_t;

/**
 * Initialize or reinitialize ASIC chip(s)
 * 
 * Handles both cold boot initialization and live recovery scenarios.
 * Key difference: Cold boot does full UART init, recovery only resets baud.
 * 
 * @param mode ASIC_INIT_COLD_BOOT for startup, ASIC_INIT_RECOVERY for live recovery
 */
uint8_t asic_initialize(GlobalState *GLOBAL_STATE, asic_init_mode_t mode, uint32_t stabilization_delay_ms);

/**
 * Return whether cold-boot ASIC startup was cleanly deferred (for example,
 * mining was paused during driver-managed startup) without a hardware fault,
 * so boot should still create the mining and stratum tasks for later resume.
 */
bool asic_cold_boot_deferred(const GlobalState *GLOBAL_STATE, uint8_t chip_count);

#endif /* ASIC_INIT_H_ */