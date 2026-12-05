#pragma once

// Speed ramp, speed PI, Clarke/Park transforms, d/q current PI with bridge
// saturation and back-calculation, and duty computation. Replaces
// current_loop() (drive.c:364-423) and the integrator state speed_setpoint,
// speed_integral, id_integral, iq_integral (drive.c:94).
//
// Pure logic, no SDK headers. step() runs in the PWM-wrap interrupt on a
// control cycle with a fresh current sample. reset() runs wherever
// Drive::coast() runs (PWM-wrap interrupt, or main loop with or without
// interrupts disabled, exactly as the C calls coast()).
//
// Bit-exact duties: step() must evaluate the same floating-point operations
// in the same order as drive.c:378-421, one statement per C statement, inside
// this one function, so that the compiler sees the same expressions as it
// does for the C (see the note in control/control_math.h). Keep the local
// variable names of the C so a reviewer can compare line by line.

#include <cstdint>

#include "control/drive_types.h"
#include "control/hall_estimator.h"

namespace finertia {

// Inputs to one control step, all read by Drive at the points where the C
// reads them.
struct FocInputs {
    std::uint32_t now_us = 0;       // time_us_32() taken at the top of the ISR
    float phase_a_a = 0.0f;         // phase_current_a(adc_a, adc_zero_a)
    float phase_b_a = 0.0f;         // phase_current_a(adc_b, adc_zero_b)
    std::uint16_t adc_a_code = 0;   // raw codes of the same sample
    std::uint16_t adc_b_code = 0;
    // live.target_rpm, read once by Drive. The C reads it twice
    // (drive.c:379-380); see the report on why one read is equivalent.
    float target_rpm = 0.0f;
    float measured_rpm = 0.0f;      // HallEstimator::speed_rpm()
};

// Result of one control step.
struct FocOutput {
    // none: iq_a and duties are valid and Drive must publish iq_a, store the
    // duties as pending and set duty_pending (drive.c:394, 421-422).
    // adc or current: Drive must coast() with this fault; iq_a and duties
    // are unused (drive.c:366-376 return before they are computed).
    DriveFault fault = DriveFault::none;
    float iq_a = 0.0f;
    DutyCounts duties{};
};

class FocController {
public:
    constexpr FocController() = default;

    // Sets speed_setpoint, speed_integral, id_integral, iq_integral to 0, in
    // that order (drive.c:125-128). Called only from Drive::coast().
    void reset();

    // One control step. Exactly drive.c:366-421:
    //  1. If adc_a_code or adc_b_code < adc_code_min or > adc_code_max:
    //     return fault adc.
    //  2. peak = fmaxf(fabsf(a), fmaxf(fabsf(b), fabsf(a + b)));
    //     if peak > calibration.phase_peak_limit_a * current_trip_gain
    //               + current_trip_offset_a: return fault current.
    //  3. ramp_step = speed_ramp_rpm_s * control_dt;
    //     speed_setpoint += clamp(target - speed_setpoint, -ramp_step, ramp_step);
    //     sign = target > 0.0f ? 1.0f : -1.0f;
    //     speed_error = sign * (speed_setpoint - measured_rpm);
    //     speed_integral = clamp(speed_integral + speed_ki_a_per_rpm_s
    //                            * speed_error * control_dt,
    //                            0.0f, phase_peak_limit_a);
    //     iq_target = sign * clamp(speed_kp_a_per_rpm * speed_error
    //                              + speed_integral, 0.0f, phase_peak_limit_a);
    //  4. angle = hall.angle_rad(now_us); sin_angle = sinf(angle);
    //     cos_angle = cosf(angle);
    //     beta = (a + 2.0f * b) * inv_sqrt_three;
    //     id = a * cos_angle + beta * sin_angle;
    //     iq = beta * cos_angle - a * sin_angle;   -> output iq_a
    //  5. error_d = -id; error_q = iq_target - iq;
    //     voltage_d = current_kp_per_a * error_d + id_integral;
    //     voltage_q = current_kp_per_a * error_q + iq_integral;
    //     alpha = voltage_d * cos_angle - voltage_q * sin_angle;
    //     beta = voltage_d * sin_angle + voltage_q * cos_angle;
    //  6. line_b = -0.5f * alpha + sqrt_three_half * beta;
    //     line_c = -0.5f * alpha - sqrt_three_half * beta;
    //     span = fmaxf(alpha, fmaxf(line_b, line_c))
    //            - fminf(alpha, fminf(line_b, line_c));
    //     span_limit = max_duty - min_duty;
    //     if span > span_limit: scale = span_limit / span; alpha *= scale;
    //        beta *= scale; id_integral += voltage_d * (scale - 1.0f);
    //        iq_integral += voltage_q * (scale - 1.0f);
    //     else: id_integral += current_ki_per_a_s * error_d * control_dt;
    //           iq_integral += current_ki_per_a_s * error_q * control_dt;
    //     id_integral = clamp(id_integral, -span_limit, span_limit);
    //     iq_integral = clamp(iq_integral, -span_limit, span_limit);
    //  7. duties = compute_duty(alpha, beta, pwm_reference_counts).
    // The integrators change only when step() reaches 3 (speed) or 6
    // (current); a fault in 1 or 2 leaves all state untouched.
    // PWM-wrap interrupt.
    [[nodiscard]] FocOutput step(const FocInputs& inputs, const DriveCalibration& calibration,
                                 const HallEstimator& hall, float pwm_reference_counts);

    [[nodiscard]] float speed_setpoint_rpm() const { return speed_setpoint_rpm_; }
    [[nodiscard]] float speed_integral_a() const { return speed_integral_a_; }
    [[nodiscard]] float id_integral() const { return id_integral_; }
    [[nodiscard]] float iq_integral() const { return iq_integral_; }

private:
    float speed_setpoint_rpm_ = 0.0f;  // ramped setpoint, rpm
    float speed_integral_a_ = 0.0f;    // speed PI integral, A, in [0, peak]
    float id_integral_ = 0.0f;         // d-axis voltage integral, fraction of bus
    float iq_integral_ = 0.0f;         // q-axis voltage integral, fraction of bus
};

}  // namespace finertia
