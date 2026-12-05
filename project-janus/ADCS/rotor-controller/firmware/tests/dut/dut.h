// Device-under-test interface.
//
// The scheduler (sim/sim.c) and the fake SDK call these functions and
// nothing else that belongs to the firmware. Everything firmware-specific
// lives behind them: the C reference implementation is dut/ref/; a C++
// rewrite supplies its own implementation file and links against the same
// fakes, simulator and scenarios. See tests/README.md, "Second DUT".
//
// All functions have C linkage so that C and C++ firmware can provide them.
#ifndef DUT_H
#define DUT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Observable controller state. Every field is also visible over CAN
// (CONTROL.md status and telemetry replies), so any implementation has it.
typedef struct {
    int drive_state;   // status byte 2: 0 disarmed, 1 armed idle, 2 running, 3 faulted
    int drive_fault;   // status byte 3
    int app_fault;     // status byte 4
    int hall_state;    // status byte 5, bits 0-2: the firmware's latched Hall state
    int calibrated;    // status byte 5, bit 7
    uint16_t driver_status; // status bytes 6-7
    float speed_rpm;   // telemetry: estimated mechanical speed (binary32, unrounded)
    float target_rpm;  // telemetry: requested speed (binary32, unrounded)
    float iq_a;        // telemetry: measured q-axis current, phase-peak A (binary32)
} dut_obs_t;

// Short name written into trace headers, e.g. "ref-c".
const char *dut_name(void);

// Reset release: begin executing the firmware entry point on core 0 and
// return when start-up has reached its first idle main-loop iteration.
void dut_start(void);

// Resume core-0 thread code and return when one main-loop iteration has
// completed without recording an external effect (see sim_loop_boundary).
void dut_main_until_idle(void);

// Run the core-0 handler registered for PWM_IRQ_WRAP_0.
void dut_pwm_wrap_irq(void);

// Run the callback registered for hardware alarm `alarm` (timer IRQ).
void dut_timer_irq(unsigned alarm);

// Run the core-1 handler registered for PIO0_IRQ_0 (the can2040 IRQ). A
// received CAN frame reaches the firmware through this call: the fake
// can2040_pio_irq_handler() hands queued notifications to the firmware's
// can2040 callback.
void dut_can_irq(void);

// Resume core-1 thread code until it waits for an event (WFE).
void dut_core1_until_idle(void);

// Copy the observable state. Must not change firmware state or record
// effects.
void dut_observe(dut_obs_t *out);

#ifdef __cplusplus
}
#endif

#endif
