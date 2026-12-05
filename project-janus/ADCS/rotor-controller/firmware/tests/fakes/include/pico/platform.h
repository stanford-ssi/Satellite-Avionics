// Host fake of the pico_platform items used by the firmware.
#ifndef FAKE_PICO_PLATFORM_H
#define FAKE_PICO_PLATFORM_H

#include "pico/types.h"

#ifdef __cplusplus
extern "C" {
#endif

// Code placement has no meaning on the host.
#define __not_in_flash_func(func_name) func_name
#define __time_critical_func(func_name) func_name

// Called once per main-loop iteration by the firmware. The fake uses it as
// the main-loop iteration boundary (see sim_loop_boundary in sim/sim.h).
void tight_loop_contents(void);

// Advances simulated time by the given number of system clock cycles.
void busy_wait_at_least_cycles(uint32_t minimum_cycles);

#ifdef __cplusplus
}
#endif

#endif
