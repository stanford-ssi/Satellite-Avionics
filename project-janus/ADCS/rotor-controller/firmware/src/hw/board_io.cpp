#include "hw/board_io.h"

#include "hardware/gpio.h"
#include "hw/board_pins.h"

namespace finertia::hw {

void BoardIo::init_safe_outputs()
{
    // DRV8311 nSLEEP low before the pin becomes an output, so the bridge
    // never wakes during start-up. The input buffer is disabled as in the C.
    gpio_init(pins::driver_wake);
    gpio_put(pins::driver_wake, false);
    gpio_set_input_enabled(pins::driver_wake, false);
    gpio_set_dir(pins::driver_wake, GPIO_OUT);
    gpio_init(pins::watchdog);
    gpio_put(pins::watchdog, false);
    gpio_set_dir(pins::watchdog, GPIO_OUT);

    // CAN TX high (recessive) until the PIO state machines take the pin.
    gpio_init(pins::can_tx);
    gpio_put(pins::can_tx, true);
    gpio_set_dir(pins::can_tx, GPIO_OUT);
}

void BoardIo::set_watchdog(bool level)
{
    gpio_put(pins::watchdog, level);
}

}  // namespace finertia::hw
