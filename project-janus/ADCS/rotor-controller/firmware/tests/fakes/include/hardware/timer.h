// Host fake of hardware/timer.h (the subset used by the firmware).
#ifndef FAKE_HARDWARE_TIMER_H
#define FAKE_HARDWARE_TIMER_H

#include "pico/types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*hardware_alarm_callback_t)(uint alarm_num);

// Simulated microsecond timer, locked to the simulated 150 MHz system clock.
uint32_t time_us_32(void);
uint64_t time_us_64(void);

int hardware_alarm_claim_unused(bool required);
void hardware_alarm_set_callback(uint alarm_num, hardware_alarm_callback_t callback);
// Returns true if the target had already passed; the callback then does not run.
bool hardware_alarm_set_target(uint alarm_num, absolute_time_t t);
uint hardware_alarm_get_irq_num(uint alarm_num);

#ifdef __cplusplus
}
#endif

#endif
