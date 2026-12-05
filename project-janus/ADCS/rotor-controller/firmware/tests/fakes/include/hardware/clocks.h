// Host fake of hardware/clocks.h.
#ifndef FAKE_HARDWARE_CLOCKS_H
#define FAKE_HARDWARE_CLOCKS_H

#include "pico/types.h"

#ifdef __cplusplus
extern "C" {
#endif

enum clock_num_rp2350 {
    clk_gpout0 = 0, clk_gpout1, clk_gpout2, clk_gpout3,
    clk_ref, clk_sys, clk_peri, clk_hstx, clk_usb, clk_adc,
    CLK_COUNT
};
typedef enum clock_num_rp2350 clock_handle_t;

// Returns the simulated frequency (150 MHz system clock by default).
uint32_t clock_get_hz(clock_handle_t clock);

#ifdef __cplusplus
}
#endif

#endif
