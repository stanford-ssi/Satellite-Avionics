// Host fake of hardware/irq.h with the RP2350 interrupt numbers.
#ifndef FAKE_HARDWARE_IRQ_H
#define FAKE_HARDWARE_IRQ_H

// The SDK header includes pico.h, which brings __not_in_flash_func.
#include "pico.h"
#include "pico/types.h"

#ifdef __cplusplus
extern "C" {
#endif

enum irq_num_rp2350 {
    TIMER0_IRQ_0 = 0,
    TIMER0_IRQ_1 = 1,
    TIMER0_IRQ_2 = 2,
    TIMER0_IRQ_3 = 3,
    PWM_IRQ_WRAP_0 = 8,
    PIO0_IRQ_0 = 15,
    FAKE_IRQ_COUNT = 52,
};

#define PICO_HIGHEST_IRQ_PRIORITY 0x00
#define PICO_DEFAULT_IRQ_PRIORITY 0x80
#define PICO_LOWEST_IRQ_PRIORITY 0xff

typedef void (*irq_handler_t)(void);

// Handlers, priorities and enables are per calling core, as on the RP2350.
void irq_set_exclusive_handler(uint num, irq_handler_t handler);
void irq_set_priority(uint num, uint8_t hardware_priority);
void irq_set_enabled(uint num, bool enabled);

#ifdef __cplusplus
}
#endif

#endif
