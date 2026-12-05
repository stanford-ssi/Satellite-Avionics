#pragma once

// Small arithmetic helpers of the drive. Pure functions, no SDK headers,
// callable from any context (PWM-wrap interrupt, main loop, host tests).
//
// Floating-point rule for every function in control/: write each statement
// with the same operands, the same operators and the same association as the
// C line it replaces, one C statement to one C++ statement. Use std::fmin,
// std::fmax, std::fabs, std::sin, std::cos on float arguments (they call
// fminf/fmaxf/fabsf/sinf/cosf). Do not substitute std::min, std::max or
// std::clamp: they differ from fminf/fmaxf for NaN and signed zero.

#include <cstdint>

#include "control/drive_types.h"

namespace finertia {

// Replaces clamp() (drive.c:96-99). Returns
//     std::fmin(high, std::fmax(low, value))
// in that order. A NaN value returns low (fmaxf ignores the NaN). This is not
// std::clamp.
[[nodiscard]] float clamp(float value, float low, float high);

// Replaces wrap_angle() (drive.c:101-110). One conditional correction:
// angle >= two_pi returns angle - two_pi; angle < 0 returns angle + two_pi;
// otherwise angle. Inputs must lie in (-2*pi, 4*pi) for the result to be in
// [0, 2*pi); the C does not check this and neither does the port.
[[nodiscard]] float wrap_angle(float angle_rad);

// Replaces compute_duty() (drive.c:353-362). alpha and beta are stationary-
// frame voltage commands as fractions of the DC bus; pwm_reference_counts is
// half the DRV8311 sync-period count measured by Drv8311::configure().
// Exactly, per phase:
//     a = alpha
//     b = -0.5f * alpha + sqrt_three_half * beta
//     c = -0.5f * alpha - sqrt_three_half * beta
//     offset = min_duty - fminf(a, fminf(b, c))
//     duty[i] = (uint16_t)(clamp(x + offset, min_duty, max_duty)
//                          * pwm_reference_counts + 0.5f)
// The float-to-uint16 conversion truncates. compute_duty(0, 0, counts) is the
// zero-voltage preload used by Drive::set_speed_rpm().
[[nodiscard]] DutyCounts compute_duty(float alpha, float beta, float pwm_reference_counts);

// Phase current in amperes from one raw ADC code (drive.c:348-349):
//     (raw_code - zero_code) * adc_amp_per_code
// raw_code is promoted to int, then converted to float for the subtraction.
[[nodiscard]] float phase_current_a(std::uint16_t raw_code, float zero_code);

// True when the system clock can generate the carrier (drive.c:561-564):
// sys_hz is a whole number of MHz, a whole multiple of pwm_frequency_hz, and
// sys_hz / pwm_frequency_hz <= 65536 (the wrap fits in 16 bits).
[[nodiscard]] bool system_clock_supported(std::uint32_t sys_hz);

}  // namespace finertia
