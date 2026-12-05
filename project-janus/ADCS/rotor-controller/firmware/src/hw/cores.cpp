#include "hw/cores.h"

#include "hardware/sync.h"
#include "pico/multicore.h"

namespace finertia::hw {

void launch_core1(void (*entry)())
{
    multicore_launch_core1(entry);
}

void wait_for_event()
{
    __wfe();
}

void publish_and_signal()
{
    // The barrier completes the reply-queue stores before the event wakes
    // core 1 from WFE.
    __dsb();
    __sev();
}

}  // namespace finertia::hw
