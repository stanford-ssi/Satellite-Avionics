// Host fake of hardware/adc.h and the ADC register block.
//
// Starting a conversion with hw_set_bits(&adc_hw->cs, ADC_CS_START_ONCE_BITS)
// samples the simulated input at that instant, advances simulated time by
// the conversion time (96 ADC clocks at 48 MHz, 2 us) and then sets READY and
// RESULT. The calling code therefore sees a finished conversion on its first
// poll. Fault injection can withhold READY or set ERR.
#ifndef FAKE_HARDWARE_ADC_H
#define FAKE_HARDWARE_ADC_H

#include "pico/types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    io_rw_32 cs;
    io_ro_32 result;
    io_rw_32 fcs;
    io_ro_32 fifo;
    io_rw_32 div;
    io_ro_32 intr;
    io_rw_32 inte;
    io_rw_32 intf;
    io_ro_32 ints;
} adc_hw_t;

extern adc_hw_t fake_adc_hw;
#define adc_hw (&fake_adc_hw)

#define ADC_CS_EN_BITS 0x00000001u
#define ADC_CS_START_ONCE_BITS 0x00000004u
#define ADC_CS_READY_BITS 0x00000100u
#define ADC_CS_ERR_BITS 0x00000200u
#define ADC_CS_AINSEL_LSB 12u
#define ADC_CS_AINSEL_BITS 0x0000f000u

void adc_init(void);
void adc_gpio_init(uint gpio);
void adc_select_input(uint input);

#ifdef __cplusplus
}
#endif

#endif
