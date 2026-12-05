#include "hw/pwm_timing.h"

#include "control/drive_config.h"
#include "hardware/irq.h"
#include "hardware/pwm.h"
#include "hw/board_pins.h"
#include "pico/stdlib.h"

namespace finertia::hw {

void PwmTiming::start(std::uint32_t sys_hz, InterruptEntry wrap_entry)
{
    counts_per_us_ = sys_hz / 1000000;
    std::uint16_t wrap = static_cast<std::uint16_t>(sys_hz / config::pwm_frequency_hz - 1u);
    unsigned sync_slice = pwm_gpio_to_slice_num(pins::driver_sync);
    sample_slice_ = sync_slice + 1;
    pwm_config pwm_settings = pwm_get_default_config();
    pwm_config_set_wrap(&pwm_settings, wrap);
    pwm_init(sync_slice, &pwm_settings, false);
    pwm_init(sample_slice_, &pwm_settings, false);
    // The sample slice runs sample_lead_us ahead, so its wrap interrupt
    // starts the current conversions just before the SYNC rising edge.
    pwm_set_counter(sample_slice_, static_cast<std::uint16_t>(config::sample_lead_us * counts_per_us_));
    pwm_set_gpio_level(pins::driver_sync, (wrap + 1u) / 2u);
    gpio_set_function(pins::driver_sync, GPIO_FUNC_PWM);
    pwm_clear_irq(sample_slice_);
    pwm_set_irq_enabled(sample_slice_, true);
    irq_set_exclusive_handler(PWM_IRQ_WRAP_0, wrap_entry);
    irq_set_priority(PWM_IRQ_WRAP_0, wrap_irq_priority);
    irq_set_enabled(PWM_IRQ_WRAP_0, true);
    // One register write enables both slices in the same clock cycle, which
    // keeps the sample lead fixed.
    hw_set_bits(&pwm_hw->en, (1u << sync_slice) | (1u << sample_slice_));
}

void PwmTiming::clear_wrap_irq()
{
    pwm_clear_irq(sample_slice_);
}

std::uint16_t PwmTiming::sample_counter() const
{
    return pwm_get_counter(sample_slice_);
}

}  // namespace finertia::hw
