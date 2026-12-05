// Host fake of pico/stdlib.h. Includes what the real header brings in that
// the firmware relies on (GPIO, time, platform helpers).
#ifndef FAKE_PICO_STDLIB_H
#define FAKE_PICO_STDLIB_H

#include "pico/types.h"
#include "pico/error.h"
#include "pico/platform.h"
#include "pico/time.h"
#include "hardware/gpio.h"
#include "hardware/timer.h"

#endif
