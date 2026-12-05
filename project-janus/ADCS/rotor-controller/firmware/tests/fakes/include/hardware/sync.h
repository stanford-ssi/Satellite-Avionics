// Host fake of hardware/sync.h.
#ifndef FAKE_HARDWARE_SYNC_H
#define FAKE_HARDWARE_SYNC_H

#include "pico/types.h"

#ifdef __cplusplus
extern "C" {
#endif

// Sets PRIMASK on the calling core and returns its previous value.
uint32_t save_and_disable_interrupts(void);
// Restores PRIMASK; pending interrupts are delivered at once if it clears.
void restore_interrupts(uint32_t status);
// SEV: sets the event flag of both cores and wakes core 1 if it waits.
void __sev(void);
// WFE on core 1 parks the core-1 coroutine until SEV or an interrupt.
void __wfe(void);
void __wfi(void);
void __dsb(void);
void __dmb(void);
void __isb(void);

#ifdef __cplusplus
}
#endif

#endif
