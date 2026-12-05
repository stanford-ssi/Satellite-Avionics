// Host fake of pico/multicore.h.
#ifndef FAKE_PICO_MULTICORE_H
#define FAKE_PICO_MULTICORE_H

#include "pico/types.h"

#ifdef __cplusplus
extern "C" {
#endif

// Starts entry on simulated core 1. Core 1 runs as a coroutine that the
// scheduler resumes when it has an event (SEV or an enabled interrupt).
void multicore_launch_core1(void (*entry)(void));

#ifdef __cplusplus
}
#endif

#endif
