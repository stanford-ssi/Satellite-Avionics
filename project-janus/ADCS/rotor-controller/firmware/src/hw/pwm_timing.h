#pragma once

// The two PWM slices that set the drive's timing: the sync slice drives the
// DRV8311 SYNC reference on GP20, and the next slice (no pin) wraps
// sample_lead_us earlier and raises PWM_IRQ_WRAP_0, which runs the drive's
// PWM-wrap interrupt. Replaces drive.c:574-590 and the sample_slice and
// pwm_counts_per_us variables (drive.c:79, 81).
//
// The header has no SDK includes; pwm_timing.cpp does.

#include <cstdint>

namespace finertia::hw {

// A plain interrupt entry function, registered with
// irq_set_exclusive_handler(). Defined in app/main.cpp with
// __not_in_flash_func and forwarding to Drive::on_pwm_wrap().
using InterruptEntry = void (*)();

class PwmTiming {
public:
    // NVIC priority of PWM_IRQ_WRAP_0 (drive.c:588). Lower than the control
    // alarm (0x40), which can therefore preempt it.
    static constexpr unsigned wrap_irq_priority = 0x80;

    constexpr PwmTiming() = default;

    // drive.c:574-590, in this order:
    //   counts_per_us = sys_hz / 1000000;
    //   wrap = (uint16_t)(sys_hz / pwm_frequency_hz - 1u);
    //   sync_slice = pwm_gpio_to_slice_num(driver_sync);
    //   sample_slice = sync_slice + 1;
    //   config = pwm_get_default_config(); pwm_config_set_wrap(&config, wrap);
    //   pwm_init(sync_slice, &config, false);
    //   pwm_init(sample_slice, &config, false);
    //   pwm_set_counter(sample_slice, (uint16_t)(sample_lead_us * counts_per_us));
    //   pwm_set_gpio_level(driver_sync, (wrap + 1u) / 2u);
    //   gpio_set_function(driver_sync, GPIO_FUNC_PWM);
    //   pwm_clear_irq(sample_slice);
    //   pwm_set_irq_enabled(sample_slice, true);
    //   irq_set_exclusive_handler(PWM_IRQ_WRAP_0, wrap_entry);
    //   irq_set_priority(PWM_IRQ_WRAP_0, wrap_irq_priority);
    //   irq_set_enabled(PWM_IRQ_WRAP_0, true);
    //   hw_set_bits(&pwm_hw->en, (1u << sync_slice) | (1u << sample_slice));
    // The final register write starts both slices in the same cycle; keep it
    // a direct pwm_hw access as in the C. Precondition:
    // system_clock_supported(sys_hz). Main loop, from Drive::init(), after
    // the control alarm is started.
    void start(std::uint32_t sys_hz, InterruptEntry wrap_entry);

    // pwm_clear_irq(sample_slice). First statement of the PWM-wrap interrupt.
    void clear_wrap_irq();

    // pwm_get_counter(sample_slice): counts since the sample-slice wrap.
    // PWM-wrap interrupt.
    [[nodiscard]] std::uint16_t sample_counter() const;

    // PWM counts per microsecond (sys_hz / 1e6), set by start().
    [[nodiscard]] std::uint32_t counts_per_us() const { return counts_per_us_; }

private:
    unsigned sample_slice_ = 0;
    std::uint32_t counts_per_us_ = 0;
};

}  // namespace finertia::hw
