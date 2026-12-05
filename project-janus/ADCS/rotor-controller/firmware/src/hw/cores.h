#pragma once

// Core 1 launch and the event signals that wake core 1 from WFE.
// Thin wrappers over the SDK calls of main.c:217, 233-234 and 504.
//
// The header has no SDK includes; cores.cpp does.

namespace finertia::hw {

// multicore_launch_core1(entry). Core 0 main loop, once, after the drive is
// initialised and disarmed (main.c:502-504).
void launch_core1(void (*entry)());

// __wfe(). Core 1 transmit loop, when there is nothing it can send.
void wait_for_event();

// __dsb(); __sev(); in that order: completes the reply-queue publication
// before waking core 1 (main.c:232-234). Core 0 main loop, after a reply is
// queued.
void publish_and_signal();

}  // namespace finertia::hw
