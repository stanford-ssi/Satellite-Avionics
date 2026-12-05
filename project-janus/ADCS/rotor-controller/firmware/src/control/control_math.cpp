#include "control/control_math.h"

#include <cmath>

#include "control/drive_config.h"

namespace finertia {

float clamp(float value, float low, float high)
{
    // fminf/fmaxf, not std::clamp: a NaN value yields low, as in drive.c:98.
    return std::fmin(high, std::fmax(low, value));
}

float wrap_angle(float angle_rad)
{
    if (angle_rad >= config::two_pi) {
        return angle_rad - config::two_pi;
    }
    if (angle_rad < 0.0f) {
        return angle_rad + config::two_pi;
    }
    return angle_rad;
}

DutyCounts compute_duty(float alpha, float beta, float pwm_reference_counts)
{
    DutyCounts duty{};
    float a = alpha;
    float b = -0.5f * alpha + config::sqrt_three_half * beta;
    float c = -0.5f * alpha - config::sqrt_three_half * beta;
    // Shift all three phases so the lowest sits at min_duty, which keeps the
    // all-high window around the sync edge open for the current samples.
    float offset = config::min_duty - std::fmin(a, std::fmin(b, c));
    duty[0] = static_cast<std::uint16_t>(
        clamp(a + offset, config::min_duty, config::max_duty) * pwm_reference_counts + 0.5f);
    duty[1] = static_cast<std::uint16_t>(
        clamp(b + offset, config::min_duty, config::max_duty) * pwm_reference_counts + 0.5f);
    duty[2] = static_cast<std::uint16_t>(
        clamp(c + offset, config::min_duty, config::max_duty) * pwm_reference_counts + 0.5f);
    return duty;
}

float phase_current_a(std::uint16_t raw_code, float zero_code)
{
    // raw_code promotes to int, then converts to float for the subtraction.
    return (raw_code - zero_code) * config::adc_amp_per_code;
}

bool system_clock_supported(std::uint32_t sys_hz)
{
    // The carrier wrap is sys_hz / pwm_frequency_hz - 1 and must fit 16 bits;
    // whole MHz keeps the counts-per-microsecond sample window exact.
    return !(sys_hz % 1000000 || sys_hz % config::pwm_frequency_hz ||
             sys_hz / config::pwm_frequency_hz > 65536);
}

}  // namespace finertia
