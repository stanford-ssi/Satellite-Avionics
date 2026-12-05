#pragma once

// The two inline current-sense channels on the RP2350 ADC. Thin wrapper over
// the SDK calls and the ADC register accesses that the C makes.
//
// The header has no SDK includes; current_adc.cpp does.

#include <cstdint>
#include <optional>

namespace finertia::hw {

class CurrentAdc {
public:
    constexpr CurrentAdc() = default;

    // drive.c:556-558: adc_init(); adc_gpio_init(sense_a);
    // adc_gpio_init(sense_b). Main loop, from Drive::init().
    void init();

    // One blocking conversion, replacing read_current_adc() (drive.c:312-327).
    // Exactly, in this order:
    //   adc_select_input(channel);
    //   started = time_us_32();
    //   hw_set_bits(&adc_hw->cs, ADC_CS_START_ONCE_BITS);
    //   while (!(adc_hw->cs & ADC_CS_READY_BITS)) {
    //       if (time_us_32() - started >= adc_timeout_us) return nullopt;
    //   }
    //   if (adc_hw->cs & ADC_CS_ERR_BITS) return nullopt;
    //   return (uint16_t)adc_hw->result;
    // The direct adc_hw accesses are the C's and must stay; the harness fakes
    // adc_hw. Called from the PWM-wrap interrupt (running) and from the main
    // loop during Drive::arm() (disarmed); the two never overlap because the
    // interrupt samples only while running.
    [[nodiscard]] std::optional<std::uint16_t> convert(unsigned channel);
};

}  // namespace finertia::hw
