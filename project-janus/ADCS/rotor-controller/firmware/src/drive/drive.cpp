// Main-loop side of the drive (drive.c:530-817 except the interrupts). The
// interrupt side, coast() and sample_currents() are in drive_interrupts.cpp.

#include "drive/drive.h"

#include <cmath>
#include <optional>

#include "control/calibration.h"
#include "control/control_math.h"
#include "hw/board_pins.h"
#include "hw/clock.h"
#include "hw/drv8311_protocol.h"
#include "hw/interrupt_guard.h"

namespace finertia {

bool Drive::init()
{
    if (initialized_) {
        return true;
    }

    gpio_.init();
    // Separate statements: the C reads the Hall pins before the clock
    // (drive.c:546-547), and C++ leaves argument evaluation order open.
    std::uint8_t hall = gpio_.read_halls();
    std::uint32_t now = hw::time_us();
    hall_.restart(hall, now);

    driver_.init_bus();
    adc_.init();

    std::uint32_t sys_hz = hw::system_clock_hz();
    if (!system_clock_supported(sys_hz)) {
        return false;
    }
    if (!alarm_.start(alarm_entry_)) {
        return false;
    }
    pwm_.start(sys_hz, pwm_wrap_entry_);
    initialized_ = true;
    return true;
}

void Drive::service()
{
    if (!initialized_) {
        return;
    }
    hw::InterruptGuard guard;
    // The clock is read only in armed idle (short-circuit, as drive.c:601).
    if (load_state() == DriveState::armed_idle &&
        hw::time_us() - armed_us_ > config::armed_idle_timeout_us) {
        coast(DriveFault::none);
    }
}

bool Drive::set_calibration(const DriveCalibration& calibration)
{
    // The state is read without a guard, as drive.c:609.
    if (!initialized_ || load_state() != DriveState::disarmed) {
        return false;
    }
    std::optional<HallIndexTable> indices = validate_calibration(calibration);
    if (!indices) {
        return false;
    }

    {
        hw::InterruptGuard guard;
        hall_.load(*indices, calibration.hall_entry_rad);
        settings_ = calibration;
        std::uint8_t hall = gpio_.read_halls();
        calibrated_ = true;
        std::uint32_t now = hw::time_us();
        hall_.restart(hall, now);
    }
    return true;
}

bool Drive::measure_adc_zero()
{
    std::uint32_t sum_a = 0, sum_b = 0;
    for (unsigned sample = 0; sample < config::adc_zero_samples; ++sample) {
        std::optional<std::uint16_t> raw_a = adc_.convert(hw::pins::adc_channel_a);
        if (!raw_a) {
            return false;
        }
        // Channel B is converted only after A succeeded (drive.c:668).
        std::optional<std::uint16_t> raw_b = adc_.convert(hw::pins::adc_channel_b);
        if (!raw_b) {
            return false;
        }
        sum_a += *raw_a;
        sum_b += *raw_b;
    }
    // The means are stored even when the range check below fails.
    adc_zero_a_ = sum_a / config::adc_zero_samples_f;
    adc_zero_b_ = sum_b / config::adc_zero_samples_f;
    return adc_zero_a_ > config::adc_zero_min_code && adc_zero_a_ < config::adc_zero_max_code &&
           adc_zero_b_ > config::adc_zero_min_code && adc_zero_b_ < config::adc_zero_max_code;
}

bool Drive::arm()
{
    if (!initialized_) {
        return false;
    }
    bool ready = false;
    {
        hw::InterruptGuard guard;
        // The clock is read only if the first three conditions hold.
        ready = calibrated_ && load_state() == DriveState::disarmed && hall_.state_valid() &&
                hall_.stopped(hw::time_us());
    }
    if (!ready) {
        return false;
    }

    // Complete sleep before subsequent wake so a previously asserted nSLEEP
    // is treated as a shutdown rather than the short fault-clear pulse.
    hw::sleep_us(config::sleep_before_wake_us);
    // Interrupts stay enabled from here to the last guard, including in the
    // coast() calls, as in drive.c:700-725.
    if (!measure_adc_zero()) {
        coast(DriveFault::adc);
        return false;
    }
    driver_.reset_bus_if_required();
    gpio_.set_wake(true);
    hw::sleep_us(config::wake_settle_us);

    if (!driver_.configure(pwm_reference_counts_)) {
        coast(DriveFault::spi);
        return false;
    }
    std::uint16_t status = 0;
    if (!driver_.read_register(hw::drv8311::reg_device_status, status)) {
        coast(DriveFault::spi);
        return false;
    }
    driver_status_ = status;
    // nFAULT is read only when the status word is 0 (short-circuit).
    if (status || !gpio_.fault_line_high()) {
        coast(DriveFault::driver);
        return false;
    }

    {
        hw::InterruptGuard guard;
        std::uint32_t now = hw::time_us();
        if (!hall_.state_valid() || !hall_.stopped(now)) {
            coast(DriveFault::hall);
            return false;
        }
        armed_us_ = now;
        store_state(DriveState::armed_idle);
    }
    return true;
}

void Drive::disarm()
{
    if (!initialized_) {
        return;
    }
    hw::InterruptGuard guard;
    coast(DriveFault::none);
}

bool Drive::set_speed_rpm(float rpm)
{
    if (!initialized_ || !std::isfinite(rpm)) {
        return false;
    }

    {
        hw::InterruptGuard guard;
        DriveState state = load_state();
        // A zero command is always accepted; it stops an armed or running drive.
        if (rpm == 0.0f) {
            if (state == DriveState::armed_idle || state == DriveState::running) {
                coast(DriveFault::none);
            }
            return true;
        }
        if ((state != DriveState::armed_idle && state != DriveState::running) ||
            std::fabs(rpm) > settings_.max_speed_rpm) {
            return false;
        }
        std::uint32_t now = hw::time_us();
        bool reverse = (load_target_rpm() > 0.0f) != (rpm > 0.0f);
        bool decelerate = std::fabs(rpm) < std::fabs(load_target_rpm()) &&
                          std::fabs(rpm) < std::fabs(hall_.speed_rpm());
        // The speed loop only motors; reversal or deceleration needs a coast
        // and a stopped re-arm.
        if ((state == DriveState::running && (reverse || decelerate)) ||
            (state == DriveState::armed_idle && !hall_.stopped(now))) {
            coast(DriveFault::none);
            return false;
        }
        if (state == DriveState::running) {
            store_target_rpm(rpm);
            command_time_us_ = now;
            return true;
        }
    }

    // The output states are still high impedance at this point. Preload
    // identical duty values to start with zero differential motor voltage.
    // No guard: the interrupt does not use SPI or last_duty_ in armed idle.
    last_duty_ = compute_duty(0.0f, 0.0f, pwm_reference_counts_);
    DutyCounts preload{};
    std::uint16_t phase_state = 0;
    if (!driver_.write_duties(last_duty_) || !driver_.read_duties(preload) ||
        preload != last_duty_ || !gpio_.fault_line_high() ||
        !driver_.write_register(hw::drv8311::reg_phase_state, hw::drv8311::complementary_pwm) ||
        !driver_.read_register(hw::drv8311::reg_phase_state, phase_state) ||
        phase_state != hw::drv8311::complementary_pwm) {
        coast(DriveFault::spi);
        return false;
    }

    {
        hw::InterruptGuard guard;
        if (load_state() != DriveState::armed_idle || !gpio_.fault_line_high()) {
            // Only nSLEEP is lowered; the state is left as the interrupt set it.
            gpio_.set_wake(false);
            return false;
        }
        std::uint32_t now = hw::time_us();
        command_time_us_ = now;
        control_time_us_.store(now, std::memory_order_relaxed);
        started_us_ = now;
        // Do not report a sample from a preceding run as a fresh first sample.
        cycle_count_ = 0;
        store_target_rpm(rpm);
        store_state(DriveState::running);
        missed_samples_ = 0;
    }
    return true;
}

DriveStatus Drive::status() const
{
    DriveStatus snapshot;
    {
        hw::InterruptGuard guard;
        snapshot.state = load_state();
        snapshot.fault = load_fault();
        snapshot.driver_status = driver_status_;
        snapshot.hall_state = hall_.state();
        snapshot.calibrated = calibrated_;
        snapshot.speed_rpm = hall_.speed_rpm();
        snapshot.target_rpm = load_target_rpm();
        snapshot.iq_a = load_iq_a();
        snapshot.cycle_count = cycle_count_;
        snapshot.sample_time_us = sample_time_us_;
        snapshot.adc_a = adc_a_;
        snapshot.adc_b = adc_b_;
    }
    return snapshot;
}

}  // namespace finertia
