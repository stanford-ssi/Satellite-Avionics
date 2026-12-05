#include "hw/current_adc.h"

#include "control/drive_config.h"
#include "hardware/adc.h"
#include "hardware/timer.h"
#include "hw/board_pins.h"
#include "pico/stdlib.h"

namespace finertia::hw {

void CurrentAdc::init()
{
    adc_init();
    adc_gpio_init(pins::sense_a);
    adc_gpio_init(pins::sense_b);
}

std::optional<std::uint16_t> CurrentAdc::convert(unsigned channel)
{
    // Called from the PWM-wrap interrupt inside the 1 us sample window, so
    // the SDK calls and register accesses are made directly, as drive.c
    // does, with no other work.
    adc_select_input(channel);
    std::uint32_t started = time_us_32();
    hw_set_bits(&adc_hw->cs, ADC_CS_START_ONCE_BITS);
    while (!(adc_hw->cs & ADC_CS_READY_BITS)) {
        if (time_us_32() - started >= config::adc_timeout_us) {
            return std::nullopt;
        }
    }
    if (adc_hw->cs & ADC_CS_ERR_BITS) {
        return std::nullopt;
    }
    return static_cast<std::uint16_t>(adc_hw->result);
}

}  // namespace finertia::hw
