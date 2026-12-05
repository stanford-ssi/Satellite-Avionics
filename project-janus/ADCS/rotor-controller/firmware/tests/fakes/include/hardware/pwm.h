// Host fake of hardware/pwm.h (the subset used by the firmware).
//
// Each slice counts system clock cycles from 0 to TOP, edge aligned, divider
// 1. A wrap sets the slice's INTR bit; PWM_IRQ_WRAP_0 is asserted while any
// INTR bit with INTE set is pending. Enabling slices is done with
// hw_set_bits(&pwm_hw->en, mask), which the fake intercepts.
#ifndef FAKE_HARDWARE_PWM_H
#define FAKE_HARDWARE_PWM_H

#include "pico/types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t csr;
    uint32_t div;
    uint32_t top;
} pwm_config;

typedef struct {
    io_rw_32 en;
    io_rw_32 intr;
    io_rw_32 inte;
    io_rw_32 intf;
    io_ro_32 ints;
} pwm_hw_t;

extern pwm_hw_t fake_pwm_hw;
#define pwm_hw (&fake_pwm_hw)

#define NUM_PWM_SLICES 8u

uint pwm_gpio_to_slice_num(uint gpio);
pwm_config pwm_get_default_config(void);
void pwm_config_set_wrap(pwm_config *c, uint16_t wrap);
void pwm_init(uint slice_num, pwm_config *c, bool start);
void pwm_set_counter(uint slice_num, uint16_t c);
uint16_t pwm_get_counter(uint slice_num);
void pwm_set_gpio_level(uint gpio, uint16_t level);
void pwm_clear_irq(uint slice_num);
void pwm_set_irq_enabled(uint slice_num, bool enabled);

#ifdef __cplusplus
}
#endif

#endif
