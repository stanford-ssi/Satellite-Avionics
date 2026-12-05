#pragma once

// Time and delay functions. Each is one call to the Pico SDK function named
// in its comment, so the host harness sees the same SDK calls in the same
// order as for the C. Callable from any context on either core.
//
// The header has no SDK includes; clock.cpp does.

#include <cstdint>

namespace finertia::hw {

// time_us_32(): microseconds since boot, wrapping at 2^32. Compare times
// only by unsigned subtraction (now - then), as the C does.
[[nodiscard]] std::uint32_t time_us();

// sleep_us(duration_us). Main loop only.
void sleep_us(std::uint32_t duration_us);

// busy_wait_at_least_cycles(cycles). Used for DRV8311 chip-select setup and
// hold times.
void busy_wait_cycles(std::uint32_t cycles);

// clock_get_hz(clk_sys).
[[nodiscard]] std::uint32_t system_clock_hz();

// tight_loop_contents(). Main loop.
void tight_loop();

}  // namespace finertia::hw
