#pragma once

// TMP100 board temperature sensor on I2C0. Thin wrapper over the SDK I2C
// calls of main.c:79-99 and main.c:492-494. Decoding and the trip policy are
// in app/temperature_monitor.h.
//
// Main loop only. The header has no SDK includes; tmp100.cpp does.

#include <array>
#include <cstdint>

namespace finertia::hw {

class Tmp100 {
public:
    static constexpr std::uint8_t address = 0x48;            // main.c:29
    static constexpr unsigned i2c_baud_hz = 100000;          // main.c:99, 492
    static constexpr unsigned bus_timeout_us = 1000;         // main.c:31

    constexpr Tmp100() = default;

    // main.c:492-494: i2c_init(i2c0, i2c_baud_hz);
    // gpio_set_function(temp_sda, GPIO_FUNC_I2C);
    // gpio_set_function(temp_scl, GPIO_FUNC_I2C).
    void init_bus();

    // Continuous conversion, 9-bit resolution (main.c:80-83): writes the two
    // bytes {1, 0} with
    //   i2c_write_timeout_us(i2c0, address, config, 2, false, bus_timeout_us)
    // and returns true when the call returned 2.
    [[nodiscard]] bool write_configuration();

    // Temperature register read (main.c:90-94):
    //   i2c_write_timeout_us(i2c0, address, {0}, 1, true, bus_timeout_us) == 1
    //   && i2c_read_timeout_us(i2c0, address, data, 2, false, bus_timeout_us) == 2
    // The read is attempted only after a successful write. Returns the
    // combined result; data is valid only on true.
    [[nodiscard]] bool read_temperature(std::array<std::uint8_t, 2>& data);

    // main.c:98-99: i2c_deinit(i2c0); i2c_init(i2c0, i2c_baud_hz). Clears a
    // controller stuck after a timeout during a repeated start.
    void reset_bus();
};

}  // namespace finertia::hw
