#ifndef BZM_CONTROLS_H
#define BZM_CONTROLS_H

#include "bzm/status.h"

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    BZM_CONTROL_STATE_SAFE_OFF = 0,
    BZM_CONTROL_STATE_CONTROLLED,
    BZM_CONTROL_STATE_FAULT_LATCHED,
} bzm_control_state_t;

typedef enum {
    BZM_CONTROL_FAULT_NONE = 0,
    BZM_CONTROL_FAULT_ASIC_TRIP,
    BZM_CONTROL_FAULT_STATUS_INVALID,
} bzm_control_fault_t;

/* Readback of board-owned safety and reset controls; failures leave valid false. */
typedef struct {
    bool valid;
    bzm_control_state_t state;
    bzm_control_fault_t fault;
    bool core_enabled;
    bool five_volt_enabled;
    bool asic_reset_asserted;
    bool fan_full;
    uint8_t fan_percent;
    bool trip_input_asserted;
} bzm_control_status_t;

/* Chain-level hooks injected by the board driver into the BZM ASIC runtime. */
typedef struct {
    bzm_status_t (*get_safety_status)(void *context, bzm_control_status_t * status);
    bzm_status_t (*safe_off)(void *context, bzm_control_status_t * status);
    bzm_status_t (*set_asic_reset)(void *context, bool high);
    // Optional; the caller holds ASIC reset and drains the data transmitter.
    bzm_status_t (*reset_bridge)(void *context);
} bzm_control_ops_t;

/* Bind before driver startup; the board layer owns pins, rails, fan, and fault latching. */
bool bzm_control_bind(const bzm_control_ops_t *ops, void *context);

bool bzm_control_status_allows_fault_clear(const bzm_control_status_t *status);
bzm_status_t bzm_control_get_safety_status(bzm_control_status_t *status);
bzm_status_t bzm_control_safe_off(bzm_control_status_t *status);
bzm_status_t bzm_control_set_asic_reset(bool high);
bzm_status_t bzm_control_pulse_asic_reset(void);
bzm_status_t bzm_control_reset_bridge(void);

#endif
