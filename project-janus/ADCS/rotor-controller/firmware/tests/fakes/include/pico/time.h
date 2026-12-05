// Host fake of pico/time.h (the subset used by the firmware).
#ifndef FAKE_PICO_TIME_H
#define FAKE_PICO_TIME_H

#include "pico/types.h"

#ifdef __cplusplus
extern "C" {
#endif

// Blocks the calling context for us microseconds of simulated time.
// Interrupts that become due meanwhile are delivered.
void sleep_us(uint64_t us);
void sleep_ms(uint32_t ms);
absolute_time_t get_absolute_time(void);
absolute_time_t make_timeout_time_us(uint64_t us);
static inline uint64_t to_us_since_boot(absolute_time_t t) { return t; }

#ifdef __cplusplus
}
#endif

#endif
