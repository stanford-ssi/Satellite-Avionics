#include "hw/drive_gpio.h"

#include "hardware/gpio.h"
#include "hw/board_pins.h"
#include "pico/stdlib.h"

namespace finertia::hw {

void DriveGpio::init()
{
    gpio_init(pins::driver_wake);
    gpio_put(pins::driver_wake, false);
    // gpio_init enables the pad input buffer. Keep it off on this output,
    // including on RP2350 A2 where an enabled input can source current.
    gpio_set_input_enabled(pins::driver_wake, false);
    gpio_set_dir(pins::driver_wake, GPIO_OUT);
    gpio_init(pins::driver_fault);
    for (unsigned pin = pins::hall_a; pin < pins::hall_a + pins::hall_count; ++pin) {
        gpio_init(pin);
    }
}

void DriveGpio::set_wake(bool awake)
{
    gpio_put(pins::driver_wake, awake);
}

bool DriveGpio::fault_line_high() const
{
    return gpio_get(pins::driver_fault);
}

std::uint8_t DriveGpio::read_halls() const
{
    return static_cast<std::uint8_t>((gpio_get_all() >> pins::hall_a) & 7u);
}

}  // namespace finertia::hw
