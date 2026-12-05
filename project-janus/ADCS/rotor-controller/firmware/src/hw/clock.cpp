#include "hw/clock.h"

#include "hardware/clocks.h"
#include "hardware/timer.h"
#include "pico/stdlib.h"

namespace finertia::hw {

std::uint32_t time_us()
{
    return time_us_32();
}

void sleep_us(std::uint32_t duration_us)
{
    // Qualified: unqualified lookup here would find this function again.
    ::sleep_us(duration_us);
}

void busy_wait_cycles(std::uint32_t cycles)
{
    busy_wait_at_least_cycles(cycles);
}

std::uint32_t system_clock_hz()
{
    return clock_get_hz(clk_sys);
}

void tight_loop()
{
    tight_loop_contents();
}

}  // namespace finertia::hw
