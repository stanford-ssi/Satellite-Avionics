#include "hw/interrupt_guard.h"

#include "hardware/sync.h"

namespace finertia::hw {

InterruptGuard::InterruptGuard() : saved_(save_and_disable_interrupts()) {}

InterruptGuard::~InterruptGuard()
{
    restore_interrupts(saved_);
}

}  // namespace finertia::hw
