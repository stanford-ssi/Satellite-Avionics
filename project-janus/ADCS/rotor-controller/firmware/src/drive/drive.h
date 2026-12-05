#pragma once

// The motor drive: state machine, PWM-wrap interrupt, control-alarm
// interrupt, and the main-loop API. Replaces src/drive.c and src/drive.h.
//
// Drive composes the pure control core (control/) with the thin hardware
// classes (hw/). This header and drive.cpp / drive_interrupts.cpp include no
// SDK headers, so the state machine compiles on a host. On the target the hw
// classes are implemented with the Pico SDK; a host unit test may link its
// own definitions of the hw classes instead.
//
// One Drive object exists, defined in app/main.cpp with static storage.
// Its constructor only stores the two interrupt entry points; init() does
// the hardware work.
//
// Contexts (all core 0):
//   main loop          init, service, set_calibration, arm, disarm,
//                      set_speed_rpm, status
//   PWM-wrap interrupt on_pwm_wrap (priority 0x80, every carrier cycle)
//   control-alarm IRQ  on_control_alarm (priority 0x40, preempts PWM-wrap)
// Core 1 never touches the drive.
//
// Shared data (writer -> reader, and how it is protected):
//   state_, fault_, target_rpm_, iq_a_
//       written by PWM-wrap (coast, control step), control alarm, and the
//       main loop under InterruptGuard; read by all three. std::atomic with
//       relaxed order, replacing the C's volatile live struct: every access
//       is a real load or store, which matters because the alarm can change
//       them in the middle of the PWM-wrap interrupt.
//   control_time_us_
//       written by PWM-wrap (duty sent) and the main loop under guard;
//       read by the control alarm. std::atomic (was volatile).
//   hall_, cycle_count_, sample_time_us_, adc_a_, adc_b_, calibrated_,
//   settings_, command_time_us_, started_us_, missed_samples_
//       written by PWM-wrap and by the main loop under InterruptGuard; the
//       main loop reads them under guard. Plain members.
//   foc_, pending_duty_, duty_pending_, pwm_divider_count_
//       PWM-wrap, plus coast() from whichever context calls it.
//   last_duty_, adc_zero_a_, adc_zero_b_, pwm_reference_counts_,
//   driver_status_ (in arm)
//       written by the main loop without a guard while the state is
//       disarmed or armed idle, when the interrupt does not use them; read
//       by PWM-wrap while running. Same as the C; keep the invariant.

#include <atomic>
#include <cstdint>

#include "control/drive_config.h"
#include "control/drive_types.h"
#include "control/foc_controller.h"
#include "control/hall_estimator.h"
#include "hw/control_alarm.h"
#include "hw/current_adc.h"
#include "hw/drive_gpio.h"
#include "hw/drv8311.h"
#include "hw/pwm_timing.h"

namespace finertia {

static_assert(std::atomic<DriveState>::is_always_lock_free);
static_assert(std::atomic<DriveFault>::is_always_lock_free);
static_assert(std::atomic<float>::is_always_lock_free);
static_assert(std::atomic<std::uint32_t>::is_always_lock_free);

class Drive {
public:
    // pwm_wrap_entry and alarm_entry are the plain functions registered with
    // the SDK (defined in app/main.cpp); each forwards to on_pwm_wrap() or
    // on_control_alarm() of this object.
    constexpr Drive(hw::InterruptEntry pwm_wrap_entry, hw::AlarmEntry alarm_entry)
        : pwm_wrap_entry_(pwm_wrap_entry), alarm_entry_(alarm_entry) {}

    Drive(const Drive&) = delete;
    Drive& operator=(const Drive&) = delete;

    // Replaces drive_init() (drive.c:530-593). Returns true at once if
    // already initialised. Sequence:
    //   gpio_.init();
    //   hall_.restart(gpio_.read_halls(), hw::time_us());
    //   driver_.init_bus();
    //   adc_.init();
    //   sys_hz = hw::system_clock_hz();
    //   if (!system_clock_supported(sys_hz)) return false;
    //   if (!alarm_.start(alarm_entry_)) return false;
    //   pwm_.start(sys_hz, pwm_wrap_entry_);
    //   initialized_ = true; return true.
    // On failure the hardware set up so far stays as it is. Main loop, once.
    [[nodiscard]] bool init();

    // Replaces drive_service() (drive.c:595-605). If initialised: under
    // InterruptGuard, if state is armed_idle and
    // hw::time_us() - armed_us_ > armed_idle_timeout_us, coast(none).
    // time_us() is read only when the state is armed_idle (short-circuit).
    // Main loop, every iteration.
    void service();

    // Replaces drive_set_calibration() (drive.c:607-661). Returns false if
    // not initialised, if the state is not disarmed (read without a guard,
    // as in the C), or if validate_calibration() rejects it. Otherwise,
    // under InterruptGuard: hall_.load(table, entry angles);
    // settings_ = calibration; read the Hall pins; calibrated_ = true;
    // read the time; hall_.restart(hall, now). The pins are read before the
    // time, as in drive.c:653-655. Returns true. Main loop.
    [[nodiscard]] bool set_calibration(const DriveCalibration& calibration);

    // Replaces drive_arm(true) (drive.c:679-738). Sequence:
    //   if (!initialized_) return false;
    //   { guard: ready = calibrated_ && state == disarmed &&
    //            hall_.state_valid() && hall_.stopped(hw::time_us()); }
    //     (short-circuit: the time is read only if the first three hold)
    //   if (!ready) return false;
    //   hw::sleep_us(sleep_before_wake_us);
    //   if (!measure_adc_zero()) { coast(adc); return false; }   no guard
    //   driver_.reset_bus_if_required();
    //   gpio_.set_wake(true);
    //   hw::sleep_us(wake_settle_us);
    //   if (!driver_.configure(pwm_reference_counts_)) { coast(spi); return false; }
    //   if (!driver_.read_register(reg_device_status, status)) { coast(spi); return false; }
    //   driver_status_ = status;
    //   if (status != 0 || !gpio_.fault_line_high()) { coast(driver); return false; }
    //     (short-circuit: nFAULT is read only when status == 0)
    //   { guard: now = hw::time_us();
    //     if (!hall_.state_valid() || !hall_.stopped(now)) { coast(hall); return false; }
    //     armed_us_ = now; state = armed_idle; }
    //   return true.
    // The coast() calls before the last guard run with interrupts enabled,
    // as in the C. Main loop.
    [[nodiscard]] bool arm();

    // Replaces drive_arm(false) (drive.c:681-689), which always returned
    // true. If not initialised, does nothing. Otherwise under InterruptGuard
    // coast(none). Clears any latched fault. Main loop.
    void disarm();

    // Replaces drive_set_speed_rpm() (drive.c:740-808). Sequence:
    //   if (!initialized_ || !std::isfinite(rpm)) return false;
    //   { guard:
    //     state = state_;
    //     if (rpm == 0.0f) { if (state is armed_idle or running) coast(none);
    //                        return true; }
    //     if (state is neither armed_idle nor running ||
    //         fabsf(rpm) > settings_.max_speed_rpm) return false;
    //     now = hw::time_us();
    //     reverse = (target_rpm > 0.0f) != (rpm > 0.0f);
    //     decelerate = fabsf(rpm) < fabsf(target_rpm) &&
    //                  fabsf(rpm) < fabsf(hall_.speed_rpm());
    //     if ((state == running && (reverse || decelerate)) ||
    //         (state == armed_idle && !hall_.stopped(now))) {
    //         coast(none); return false; }
    //     if (state == running) { target_rpm = rpm; command_time_us_ = now;
    //                             return true; }
    //   }
    //   last_duty_ = compute_duty(0.0f, 0.0f, pwm_reference_counts_);
    //   if (!driver_.write_duties(last_duty_) || !driver_.read_duties(preload) ||
    //       preload != last_duty_ || !gpio_.fault_line_high() ||
    //       !driver_.write_register(reg_phase_state, complementary_pwm) ||
    //       !driver_.read_register(reg_phase_state, phase_state) ||
    //       phase_state != complementary_pwm) { coast(spi); return false; }
    //     (no guard; short-circuit order is the SPI/GPIO order)
    //   { guard:
    //     if (state_ != armed_idle || !gpio_.fault_line_high()) {
    //         gpio_.set_wake(false); return false; }   state is NOT changed
    //     now = hw::time_us(); command_time_us_ = now; control_time_us_ = now;
    //     started_us_ = now; cycle_count_ = 0; target_rpm = rpm;
    //     state = running; missed_samples_ = 0; return true; }
    // Main loop.
    [[nodiscard]] bool set_speed_rpm(float rpm);

    // Replaces drive_status() (drive.c:810-817): a copy of the status fields
    // taken under InterruptGuard. Each call is one save/restore pair, so call
    // it exactly where the C calls drive_status(). Works before init().
    // Main loop.
    [[nodiscard]] DriveStatus status() const;

    // Body of the PWM_IRQ_WRAP_0 handler; replaces on_pwm_wrap()
    // (drive.c:425-513). Implemented in drive_interrupts.cpp. Sequence:
    //   pwm_.clear_wrap_irq(); now = hw::time_us();
    //   if (!calibrated_) { hall_.track_uncalibrated(gpio_.read_halls()); return; }
    //   control_cycle = ++pwm_divider_count_ == control_divider;
    //   if (control_cycle) pwm_divider_count_ = 0;
    //   running = state == running;
    //   sampled = running && control_cycle && sample_currents(a, b);
    //   hall_valid = hall_.update(gpio_.read_halls(), now);
    //   if (state == faulted) return;                        (re-read state)
    //   if (!hall_valid && (running || state == armed_idle)) { coast(hall); return; }
    //   if ((running || state == armed_idle) && !gpio_.fault_line_high())
    //       { coast(driver); return; }   (nFAULT read only when armed)
    //   if (!running) return;
    //   if (now - command_time_us_ > command_lease_us) { coast(lease); return; }
    //   if (fabsf(speed) > fminf(drive_max_rpm * overspeed_absolute_factor,
    //           settings_.max_speed_rpm * overspeed_calibrated_factor))
    //       { coast(overspeed); return; }
    //   if ((direction != 0 && target_rpm * direction < 0.0f) ||
    //       (now - started_us_ > stall_us && hall_.stopped(now)))
    //       { coast(hall); return; }
    //   if (!control_cycle) {
    //     if (duty_pending_) { duty_pending_ = false;
    //       if (!driver_.write_duties(pending_duty_)) { coast(spi); return; }
    //       last_duty_ = pending_duty_; control_time_us_ = hw::time_us();
    //       ++cycle_count_; }
    //     else if (pwm_divider_count_ == duty_readback_slot &&
    //              cycle_count_ % spi_check_period_cycles == 0) {
    //       if (!driver_.read_duties(duty) || duty != last_duty_) coast(spi); }
    //     else if (pwm_divider_count_ == status_read_slot &&
    //              cycle_count_ % spi_check_period_cycles == 0) {
    //       if (!driver_.read_register(reg_device_status, status)) coast(spi);
    //       else { driver_status_ = status; if (status) coast(driver); } }
    //     return; }
    //   if (!sampled) { if (++missed_samples_ >= missed_sample_limit)
    //                       coast(timing); return; }
    //   missed_samples_ = 0;
    //   run the control step (see run_control_step()).
    // "state", "speed", "direction" and "target_rpm" above are fresh loads
    // at each point, as the C's volatile reads were.
    void on_pwm_wrap();

    // Body of the control-alarm callback; replaces on_control_alarm()
    // (drive.c:515-528). Implemented in drive_interrupts.cpp. Sequence:
    //   now = hw::time_us();
    //   if (state == running && now - control_time_us_ > maximum_control_gap_us) {
    //     gpio_.set_wake(false); fault = timing; state = faulted;
    //     target_rpm = 0.0f; iq_a = 0.0f; }      (not coast(): the
    //                                             integrators and duty_pending
    //                                             are left as they are)
    //   alarm_.rearm(alarm_num);
    void on_control_alarm(unsigned alarm_num);

private:
    // Replaces coast() (drive.c:117-129). In this order:
    //   gpio_.set_wake(false); target_rpm = 0.0f; iq_a = 0.0f;
    //   state = (fault == none) ? disarmed : faulted; fault_ = fault;
    //   duty_pending_ = false; foc_.reset();
    // Called from every context, with or without a guard exactly as the C
    // calls it. Implemented in drive_interrupts.cpp.
    void coast(DriveFault fault);

    // Replaces sample_currents() (drive.c:329-351). PWM-wrap interrupt, on
    // a control cycle while running. Implemented in drive_interrupts.cpp.
    //   if (pwm_.sample_counter() > pwm_.counts_per_us() * sample_start_limit_us)
    //       return false;                       (too late; counts as missed)
    //   raw_a = adc_.convert(adc_channel_a); then, only if that succeeded,
    //   raw_b = adc_.convert(adc_channel_b);
    //   if either failed { coast(adc); return false; }
    //   if (pwm_.sample_counter() >= sample_end_limit_us * pwm_.counts_per_us())
    //       return false;                       (too slow; counts as missed)
    //   adc_a_ = raw_a; adc_b_ = raw_b; sample_time_us_ = hw::time_us();
    //   phase_a = phase_current_a(raw_a, adc_zero_a_);
    //   phase_b = phase_current_a(raw_b, adc_zero_b_);
    //   return true.
    [[nodiscard]] bool sample_currents(float& phase_a_a, float& phase_b_a);

    // drive.c:512 current_loop(now, a, b), split as: build FocInputs from
    // now, the currents, adc_a_/adc_b_, one load of target_rpm and
    // hall_.speed_rpm(); out = foc_.step(inputs, settings_, hall_,
    // pwm_reference_counts_); if out.fault != none coast(out.fault);
    // else { iq_a = out.iq_a; pending_duty_ = out.duties;
    //        duty_pending_ = true; }
    // PWM-wrap interrupt. Implemented in drive_interrupts.cpp.
    void run_control_step(std::uint32_t now_us, float phase_a_a, float phase_b_a);

    // Replaces measure_adc_zero() (drive.c:663-677). 64 times: convert
    // channel A, then (only if A succeeded) channel B, summing each in a
    // uint32_t; any failure returns false at once. Then
    // adc_zero_a_ = sum_a / adc_zero_samples_f; adc_zero_b_ = sum_b / ...;
    // (stored even when out of range) and return whether both lie strictly
    // between adc_zero_min_code and adc_zero_max_code. Main loop, from arm(),
    // interrupts enabled. Implemented in drive.cpp.
    [[nodiscard]] bool measure_adc_zero();

    // Relaxed atomic accessors for the fields the control alarm shares.
    [[nodiscard]] DriveState load_state() const { return state_.load(std::memory_order_relaxed); }
    void store_state(DriveState state) { state_.store(state, std::memory_order_relaxed); }
    [[nodiscard]] DriveFault load_fault() const { return fault_.load(std::memory_order_relaxed); }
    void store_fault(DriveFault fault) { fault_.store(fault, std::memory_order_relaxed); }
    [[nodiscard]] float load_target_rpm() const { return target_rpm_.load(std::memory_order_relaxed); }
    void store_target_rpm(float rpm) { target_rpm_.store(rpm, std::memory_order_relaxed); }
    [[nodiscard]] float load_iq_a() const { return iq_a_.load(std::memory_order_relaxed); }
    void store_iq_a(float iq_a) { iq_a_.store(iq_a, std::memory_order_relaxed); }

    hw::InterruptEntry pwm_wrap_entry_;
    hw::AlarmEntry alarm_entry_;

    hw::DriveGpio gpio_;
    hw::CurrentAdc adc_;
    hw::PwmTiming pwm_;
    hw::ControlAlarm alarm_;
    hw::Drv8311 driver_;

    HallEstimator hall_;
    FocController foc_;
    DriveCalibration settings_{};

    bool initialized_ = false;
    bool calibrated_ = false;                  // live.calibrated

    std::atomic<DriveState> state_{DriveState::disarmed};
    std::atomic<DriveFault> fault_{DriveFault::none};
    std::atomic<float> target_rpm_{0.0f};      // live.target_rpm, rpm
    std::atomic<float> iq_a_{0.0f};            // live.iq_a, A
    std::atomic<std::uint32_t> control_time_us_{0};  // last duty write

    std::uint16_t driver_status_ = 0;          // live.driver_status
    std::uint32_t cycle_count_ = 0;            // live.cycle_count
    std::uint32_t sample_time_us_ = 0;         // live.sample_time_us
    std::uint16_t adc_a_ = 0;                  // live.adc_a, raw code
    std::uint16_t adc_b_ = 0;                  // live.adc_b, raw code

    float pwm_reference_counts_ = 0.0f;        // half the measured SYNC count
    std::uint32_t command_time_us_ = 0;        // last accepted speed command
    std::uint32_t started_us_ = 0;             // entry to running
    std::uint32_t armed_us_ = 0;               // entry to armed_idle
    unsigned pwm_divider_count_ = 0;           // 0 .. control_divider-1
    unsigned missed_samples_ = 0;              // consecutive missed samples
    DutyCounts last_duty_{};                   // last duties confirmed sent
    DutyCounts pending_duty_{};                // computed, not yet sent
    bool duty_pending_ = false;
    float adc_zero_a_ = 0.0f;                  // ADC codes at zero current
    float adc_zero_b_ = 0.0f;
};

}  // namespace finertia
