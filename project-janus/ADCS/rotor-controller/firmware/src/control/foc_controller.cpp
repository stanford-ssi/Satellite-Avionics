#include "control/foc_controller.h"

#include <cmath>

#include "control/control_math.h"
#include "control/drive_config.h"

namespace finertia {

void FocController::reset()
{
    speed_setpoint_rpm_ = 0.0f;
    speed_integral_a_ = 0.0f;
    id_integral_ = 0.0f;
    iq_integral_ = 0.0f;
}

// One statement per C statement of drive.c:366-421, same operands and
// association, all in this function: GCC forms fused multiply-adds within a
// function body, so splitting it would change the duties on the target.
FocOutput FocController::step(const FocInputs& inputs, const DriveCalibration& calibration,
                              const HallEstimator& hall, float pwm_reference_counts)
{
    FocOutput out;
    float phase_a = inputs.phase_a_a;
    float phase_b = inputs.phase_b_a;

    // Codes near either rail mean the sense amplifier is clipping.
    if (inputs.adc_a_code < config::adc_code_min || inputs.adc_a_code > config::adc_code_max ||
        inputs.adc_b_code < config::adc_code_min || inputs.adc_b_code > config::adc_code_max) {
        out.fault = DriveFault::adc;
        return out;
    }

    float peak = std::fmax(std::fabs(phase_a),
                           std::fmax(std::fabs(phase_b), std::fabs(phase_a + phase_b)));
    if (peak > calibration.phase_peak_limit_a * config::current_trip_gain +
                   config::current_trip_offset_a) {
        out.fault = DriveFault::current;
        return out;
    }

    float ramp_step = config::speed_ramp_rpm_s * config::control_dt;
    speed_setpoint_rpm_ += clamp(inputs.target_rpm - speed_setpoint_rpm_, -ramp_step, ramp_step);
    float sign = inputs.target_rpm > 0.0f ? 1.0f : -1.0f;
    float speed_error = sign * (speed_setpoint_rpm_ - inputs.measured_rpm);
    speed_integral_a_ = clamp(speed_integral_a_ + calibration.speed_ki_a_per_rpm_s *
                              speed_error * config::control_dt, 0.0f, calibration.phase_peak_limit_a);
    // The speed controller requests motoring torque only. A command for
    // active deceleration or reversal coasts and requires a stopped re-arm.
    float iq_target = sign * clamp(calibration.speed_kp_a_per_rpm * speed_error +
                                   speed_integral_a_, 0.0f, calibration.phase_peak_limit_a);
    float angle = hall.angle_rad(inputs.now_us);
    float sin_angle = std::sin(angle);
    float cos_angle = std::cos(angle);
    float beta = (phase_a + 2.0f * phase_b) * config::inv_sqrt_three;
    float id = phase_a * cos_angle + beta * sin_angle;
    float iq = beta * cos_angle - phase_a * sin_angle;
    out.iq_a = iq;

    float error_d = -id;
    float error_q = iq_target - iq;
    float voltage_d = calibration.current_kp_per_a * error_d + id_integral_;
    float voltage_q = calibration.current_kp_per_a * error_q + iq_integral_;
    float alpha = voltage_d * cos_angle - voltage_q * sin_angle;
    beta = voltage_d * sin_angle + voltage_q * cos_angle;

    float line_b = -0.5f * alpha + config::sqrt_three_half * beta;
    float line_c = -0.5f * alpha - config::sqrt_three_half * beta;
    float span = std::fmax(alpha, std::fmax(line_b, line_c)) -
                 std::fmin(alpha, std::fmin(line_b, line_c));
    float span_limit = config::max_duty - config::min_duty;
    if (span > span_limit) {
        float scale = span_limit / span;
        alpha *= scale;
        beta *= scale;
        // Back-calculate both current integrators when the bridge saturates.
        id_integral_ += voltage_d * (scale - 1.0f);
        iq_integral_ += voltage_q * (scale - 1.0f);
    } else {
        id_integral_ += calibration.current_ki_per_a_s * error_d * config::control_dt;
        iq_integral_ += calibration.current_ki_per_a_s * error_q * config::control_dt;
    }

    id_integral_ = clamp(id_integral_, -span_limit, span_limit);
    iq_integral_ = clamp(iq_integral_, -span_limit, span_limit);
    out.duties = compute_duty(alpha, beta, pwm_reference_counts);
    return out;
}

}  // namespace finertia
