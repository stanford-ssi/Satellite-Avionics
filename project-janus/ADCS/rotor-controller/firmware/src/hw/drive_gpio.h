#pragma once

// GPIO used by the drive: DRV8311 nSLEEP (wake) output, nFAULT input and the
// three Hall inputs. Thin wrapper over the SDK GPIO calls the C makes.
//
// The header has no SDK includes; drive_gpio.cpp does.

#include <cstdint>

namespace finertia::hw {

class DriveGpio {
public:
    constexpr DriveGpio() = default;

    // drive.c:536-545, in this order:
    //   gpio_init(driver_wake); gpio_put(driver_wake, false);
    //   gpio_set_input_enabled(driver_wake, false);
    //   gpio_set_dir(driver_wake, GPIO_OUT);
    //   gpio_init(driver_fault);
    //   gpio_init(hall_a), gpio_init(hall_a + 1), gpio_init(hall_a + 2).
    // No pulls are set (the board has external pull-ups). Main loop, from
    // Drive::init().
    void init();

    // gpio_put(driver_wake, awake). awake = false puts the DRV8311 to sleep
    // (all FETs off, outputs coast). Any context on core 0.
    void set_wake(bool awake);

    // gpio_get(driver_fault). True when nFAULT is high, i.e. the driver
    // reports no fault. Any context on core 0.
    [[nodiscard]] bool fault_line_high() const;

    // (gpio_get_all() >> hall_a) & 7: Hall A in bit 0, B in bit 1, C in
    // bit 2 (drive.c:112-115). Any context on core 0.
    [[nodiscard]] std::uint8_t read_halls() const;
};

}  // namespace finertia::hw
