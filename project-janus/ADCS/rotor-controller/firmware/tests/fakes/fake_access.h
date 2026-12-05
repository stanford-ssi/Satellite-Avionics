// Accessors that DUT implementations use to reach what the firmware
// registered through the fake SDK (interrupt handlers, alarm callbacks).
#ifndef FAKE_ACCESS_H
#define FAKE_ACCESS_H

#include "hardware/irq.h"
#include "hardware/timer.h"

#ifdef __cplusplus
extern "C" {
#endif

// Handler installed with irq_set_exclusive_handler() on the given core, or
// NULL.
irq_handler_t fake_irq_handler(int core, unsigned num);
// Callback installed with hardware_alarm_set_callback(), or NULL.
hardware_alarm_callback_t fake_alarm_callback(unsigned alarm);

#ifdef __cplusplus
}
#endif

#endif
