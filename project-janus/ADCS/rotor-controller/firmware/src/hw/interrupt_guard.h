#pragma once

// Scoped interrupt masking on the calling core. Replaces the C pattern
//     uint32_t interrupts = save_and_disable_interrupts();
//     ...
//     restore_interrupts(interrupts);
// The constructor calls save_and_disable_interrupts() and the destructor
// calls restore_interrupts() with the saved value. Place the guard in a block
// whose closing brace is exactly where the C calls restore_interrupts(); when
// the C restores before a return, the return must be inside that block so the
// order "work, restore, return" is unchanged.
//
// Main loop on core 0 only. It masks the PWM-wrap and control-alarm
// interrupts; it does nothing to core 1.
//
// The header has no SDK includes; interrupt_guard.cpp does.

#include <cstdint>

namespace finertia::hw {

class InterruptGuard {
public:
    // [[nodiscard]] makes "InterruptGuard();" (a temporary that unmasks
    // immediately) a compiler warning. Write "InterruptGuard guard;".
    [[nodiscard]] InterruptGuard();
    ~InterruptGuard();

    InterruptGuard(const InterruptGuard&) = delete;
    InterruptGuard& operator=(const InterruptGuard&) = delete;

private:
    std::uint32_t saved_;  // PRIMASK returned by save_and_disable_interrupts()
};

}  // namespace finertia::hw
