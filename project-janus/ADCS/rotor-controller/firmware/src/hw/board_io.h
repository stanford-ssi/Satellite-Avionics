#pragma once

// Board-level outputs set at reset and the external watchdog input.
// Replaces main.c:478-490 and the gpio_put in service_watchdog (main.c:118).
//
// The header has no SDK includes; board_io.cpp does.

namespace finertia::hw {

class BoardIo {
public:
    constexpr BoardIo() = default;

    // main.c:478-490, in this order. Must be the first hardware access after
    // reset so the bridge stays asleep and the CAN transceiver recessive:
    //   gpio_init(driver_wake); gpio_put(driver_wake, false);
    //   gpio_set_input_enabled(driver_wake, false);
    //   gpio_set_dir(driver_wake, GPIO_OUT);
    //   gpio_init(watchdog); gpio_put(watchdog, false);
    //   gpio_set_dir(watchdog, GPIO_OUT);
    //   gpio_init(can_tx); gpio_put(can_tx, true); gpio_set_dir(can_tx, GPIO_OUT);
    // Drive::init() initialises driver_wake again; both stay.
    // Main loop, from Application::init().
    void init_safe_outputs();

    // gpio_put(watchdog, level). Main loop.
    void set_watchdog(bool level);
};

}  // namespace finertia::hw
