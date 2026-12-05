// Interrupt-side members of Drive: the PWM-wrap interrupt body, the
// control-alarm callback body, and coast(), sample_currents() and
// run_control_step(). Port of drive.c:117-129, 329-351, 425-528. No SDK
// headers, so this file also compiles on a host.

#include <cmath>
#include <cstdint>
#include <optional>

#include "control/control_math.h"
#include "control/drive_config.h"
#include "drive/drive.h"
#include "hw/board_pins.h"
#include "hw/clock.h"
#include "hw/drv8311_protocol.h"

namespace finertia {

void Drive::coast(DriveFault fault)
{
    gpio_.set_wake(false);
    store_target_rpm(0.0f);
    store_iq_a(0.0f);
    store_state(fault == DriveFault::none ? DriveState::disarmed : DriveState::faulted);
    store_fault(fault);
    duty_pending_ = false;
    foc_.reset();
}

bool Drive::sample_currents(float& phase_a_a, float& phase_b_a)
{
    // Figure 7-11 centers high-side PWM at the sync rising edge. A separate
    // PWM slice schedules ADC0 followed by ADC1 across that edge. A sample
    // started more than 1 us after the sample-slice wrap would miss it.
    if (pwm_.sample_counter() > pwm_.counts_per_us() * config::sample_start_limit_us) {
        return false;
    }
    std::optional<std::uint16_t> raw_a = adc_.convert(hw::pins::adc_channel_a);
    std::optional<std::uint16_t> raw_b;
    if (raw_a) {
        raw_b = adc_.convert(hw::pins::adc_channel_b);
    }
    if (!raw_a || !raw_b) {
        coast(DriveFault::adc);
        return false;
    }
    if (pwm_.sample_counter() >= config::sample_end_limit_us * pwm_.counts_per_us()) {
        return false;
    }

    adc_a_ = *raw_a;
    adc_b_ = *raw_b;
    sample_time_us_ = hw::time_us();
    phase_a_a = phase_current_a(*raw_a, adc_zero_a_);
    phase_b_a = phase_current_a(*raw_b, adc_zero_b_);
    return true;
}

void Drive::run_control_step(std::uint32_t now_us, float phase_a_a, float phase_b_a)
{
    FocInputs inputs;
    inputs.now_us = now_us;
    inputs.phase_a_a = phase_a_a;
    inputs.phase_b_a = phase_b_a;
    inputs.adc_a_code = adc_a_;
    inputs.adc_b_code = adc_b_;
    inputs.target_rpm = load_target_rpm();
    inputs.measured_rpm = hall_.speed_rpm();
    const FocOutput out = foc_.step(inputs, settings_, hall_, pwm_reference_counts_);
    if (out.fault != DriveFault::none) {
        coast(out.fault);
        return;
    }
    store_iq_a(out.iq_a);
    pending_duty_ = out.duties;
    duty_pending_ = true;
}

void Drive::on_pwm_wrap()
{
    pwm_.clear_wrap_irq();
    // One clock read serves the whole interrupt, as in drive.c:428.
    std::uint32_t now = hw::time_us();

    if (!calibrated_) {
        hall_.track_uncalibrated(gpio_.read_halls());
        return;
    }
    bool control_cycle = ++pwm_divider_count_ == config::control_divider;
    if (control_cycle) {
        pwm_divider_count_ = 0;
    }
    bool running = load_state() == DriveState::running;
    // Start the conversion at the wrap before Hall estimation (which can
    // include a division) or other unscheduled work changes the sample phase.
    float phase_a = 0.0f;
    float phase_b = 0.0f;
    bool sampled = running && control_cycle && sample_currents(phase_a, phase_b);
    bool hall_valid = hall_.update(gpio_.read_halls(), now);
    // Each state check below is a fresh load: sample_currents() or the
    // control alarm may have changed it since running was read.
    if (load_state() == DriveState::faulted) {
        return;
    }
    if (!hall_valid && (running || load_state() == DriveState::armed_idle)) {
        coast(DriveFault::hall);
        return;
    }
    if ((running || load_state() == DriveState::armed_idle) && !gpio_.fault_line_high()) {
        coast(DriveFault::driver);
        return;
    }
    if (!running) {
        return;
    }
    if (now - command_time_us_ > config::command_lease_us) {
        coast(DriveFault::lease);
        return;
    }
    if (std::fabs(hall_.speed_rpm()) >
        std::fmin(config::drive_max_rpm * config::overspeed_absolute_factor,
                  settings_.max_speed_rpm * config::overspeed_calibrated_factor)) {
        coast(DriveFault::overspeed);
        return;
    }
    // target_rpm * direction is float * int, as in drive.c:468.
    if ((hall_.direction() != 0 && load_target_rpm() * hall_.direction() < 0.0f) ||
        (now - started_us_ > config::stall_us && hall_.stopped(now))) {
        coast(DriveFault::hall);
        return;
    }
    if (!control_cycle) {
        // Pipeline the 64-bit SPI update into a separate carrier cycle,
        // leaving the current acquisition and math their own time budget.
        if (duty_pending_) {
            duty_pending_ = false;
            if (!driver_.write_duties(pending_duty_)) {
                coast(DriveFault::spi);
                return;
            }
            last_duty_ = pending_duty_;
            control_time_us_.store(hw::time_us(), std::memory_order_relaxed);
            ++cycle_count_;
        } else if (pwm_divider_count_ == config::duty_readback_slot &&
                   cycle_count_ % config::spi_check_period_cycles == 0) {
            DutyCounts duty{};
            if (!driver_.read_duties(duty) || duty != last_duty_) {
                coast(DriveFault::spi);
            }
        } else if (pwm_divider_count_ == config::status_read_slot &&
                   cycle_count_ % config::spi_check_period_cycles == 0) {
            std::uint16_t status = 0;
            if (!driver_.read_register(hw::drv8311::reg_device_status, status)) {
                coast(DriveFault::spi);
            } else {
                driver_status_ = status;
                if (status) {
                    coast(DriveFault::driver);
                }
            }
        }
        return;
    }
    if (!sampled) {
        if (++missed_samples_ >= config::missed_sample_limit) {
            coast(DriveFault::timing);
        }
        return;
    }

    missed_samples_ = 0;
    run_control_step(now, phase_a, phase_b);
}

void Drive::on_control_alarm(unsigned alarm_num)
{
    std::uint32_t now = hw::time_us();
    if (load_state() == DriveState::running &&
        now - control_time_us_.load(std::memory_order_relaxed) > config::maximum_control_gap_us) {
        // This interrupt preempts the PWM-wrap interrupt. Force the separate
        // hardware sleep line low even when a control SPI/ADC transaction is
        // wedged. Not coast(): the integrators and duty_pending_ stay as
        // they are, as in drive.c:521-525.
        gpio_.set_wake(false);
        store_fault(DriveFault::timing);
        store_state(DriveState::faulted);
        store_target_rpm(0.0f);
        store_iq_a(0.0f);
    }
    alarm_.rearm(alarm_num);
}

}  // namespace finertia
