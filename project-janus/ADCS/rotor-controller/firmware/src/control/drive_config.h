#pragma once

// Every numeric constant of the drive, with the values of src/drive.h and
// src/drive.c. A literal that appears inline in the C is given a name here and
// the C line is cited. Floating-point constants are written with exactly the
// C's expression so that they round to the same float.
//
// No SDK headers. Used by control/, drive/ and hw/.

#include <cstdint>

namespace finertia::config {

// PWM carrier and control timing (drive.c:16-21, 49-52).
// The C allows the build to override the carrier with -DDRIVE_PWM_FREQUENCY_HZ;
// neither CMake target sets it. The same override is honoured here.
#ifdef DRIVE_PWM_FREQUENCY_HZ
inline constexpr std::uint32_t pwm_frequency_hz = DRIVE_PWM_FREQUENCY_HZ;
#else
inline constexpr std::uint32_t pwm_frequency_hz = 40000;
#endif
static_assert(pwm_frequency_hz == 20000 || pwm_frequency_hz == 40000,
              "The drive timing supports 20 kHz and 40 kHz only");

inline constexpr std::uint32_t control_frequency_hz = 5000;
// Carrier cycles per control cycle: 8 at 40 kHz, 4 at 20 kHz. The control
// step runs on the wrap where the divider count returns to 0; the duty write
// is pipelined into the next carrier cycle (count 1).
inline constexpr std::uint32_t control_divider = pwm_frequency_hz / control_frequency_hz;
// Divider counts at which the periodic SPI checks run when no duty write is
// pending (drive.c:485, 491), every 32 duty updates (cycle_count % 32 == 0).
inline constexpr unsigned duty_readback_slot = 2;
inline constexpr unsigned status_read_slot = 3;
inline constexpr std::uint32_t spi_check_period_cycles = 32;

// The sample PWM slice wraps this long before the sync slice (drive.c:52, 582).
inline constexpr std::uint32_t sample_lead_us = 2;
// Sample window, in units of PWM counts per microsecond (drive.c:333, 341):
// the ISR must reach the first conversion within 1 us of the sample wrap and
// finish both conversions within 5 us of it.
inline constexpr std::uint32_t sample_start_limit_us = 1;
inline constexpr std::uint32_t sample_end_limit_us = 5;

// Timeouts and supervision intervals (drive.c:53-58, 601).
inline constexpr std::uint32_t ts_frame_timeout_us = 20;     // one SPI frame
inline constexpr std::uint32_t adc_timeout_us = 5;           // one conversion
inline constexpr std::uint32_t stopped_us = 250000;          // no Hall edge => stopped
inline constexpr std::uint32_t stall_us = 1500000;           // run time before stall check
inline constexpr std::uint32_t alarm_us = 2000;              // control-alarm period
inline constexpr std::uint32_t maximum_control_gap_us = 1000;  // between duty writes
inline constexpr std::uint32_t armed_idle_timeout_us = 5000000;  // drive.c:601
inline constexpr unsigned missed_sample_limit = 3;           // drive.c:505

// Settling delays in Drive::arm() and Drv8311::configure().
inline constexpr std::uint32_t sleep_before_wake_us = 250;   // drive.c:700
inline constexpr std::uint32_t wake_settle_us = 3000;        // drive.c:710
inline constexpr std::uint32_t sync_measure_us = 1000;       // drive.c:237

// Command lease (drive.h:9). The drive compares with '>' (drive.c:459), the
// application with '>=' (main.c:463, 519); keep both as they are.
inline constexpr std::uint32_t command_lease_ms = 250;
inline constexpr std::uint32_t command_lease_us = command_lease_ms * 1000u;

// Absolute limits (drive.h:7-8).
inline constexpr float drive_max_rpm = 4000.0f;
inline constexpr float drive_max_phase_peak_a = 0.100f;

// Mathematical constants, exactly as drive.c:61-63.
inline constexpr float two_pi = 6.28318530718f;
inline constexpr float inv_sqrt_three = 0.57735026919f;
inline constexpr float sqrt_three_half = 0.86602540378f;

// Control period in seconds: 1.0f / 5000 (drive.c:64).
inline constexpr float control_dt = 1.0f / control_frequency_hz;

// Mk 1.1: 0.100 ohm shunts and INA241A3 gain 50 give 5.0 V/A at the ADC
// (drive.c:65-66). Amperes per ADC code.
inline constexpr float adc_amp_per_code = 3.3f / (4096.0f * 5.0f);

// Duty limits as fractions of the PWM period (drive.c:67-70). At 40 kHz
// min_duty leaves a nominal 3.4 us of all-high conduction on each side of the
// sync edge for the current samples. Keep the expression: it is
// 0.27f * 40000 / 40000.0f, which need not equal 0.27f.
inline constexpr float min_duty = 0.27f * pwm_frequency_hz / 40000.0f;
inline constexpr float max_duty = 0.995f;

// Speed setpoint ramp (drive.c:71).
inline constexpr float speed_ramp_rpm_s = 300.0f;

// Hall speed scaling (drive.c:286, 306): rpm = rad * 30000000 / (2*pi * us)
// for two pole pairs (60 s/min * 1e6 us/s / 2).
inline constexpr float hall_rpm_scale = 30000000.0f;

// Raw ADC codes outside [220, 3875] mean the amplifier is near a rail
// (drive.c:366-367).
inline constexpr std::uint16_t adc_code_min = 220;
inline constexpr std::uint16_t adc_code_max = 3875;

// ADC zero calibration at ARM (drive.c:663-677): 64 conversions per channel,
// accepted when each mean lies strictly inside (1800, 2300) codes.
inline constexpr unsigned adc_zero_samples = 64;
inline constexpr float adc_zero_samples_f = 64.0f;
inline constexpr float adc_zero_min_code = 1800.0f;
inline constexpr float adc_zero_max_code = 2300.0f;

// Phase current trip: peak > phase_peak_limit_a * 1.20f + 0.005f (drive.c:373).
inline constexpr float current_trip_gain = 1.20f;
inline constexpr float current_trip_offset_a = 0.005f;

// Overspeed trip: |speed| > fminf(4000 * 1.05f, max_speed_rpm * 1.10f)
// (drive.c:463-464).
inline constexpr float overspeed_absolute_factor = 1.05f;
inline constexpr float overspeed_calibrated_factor = 1.10f;

// Calibration acceptance limits (drive.c:612-648).
inline constexpr float current_kp_max_per_a = 20.0f;
inline constexpr float current_ki_max_per_a_s = 10000.0f;
inline constexpr float speed_kp_max_a_per_rpm = 0.01f;
inline constexpr float speed_ki_max_a_per_rpm_s = 0.1f;
inline constexpr float phase_peak_min_a = 0.005f;
inline constexpr float max_speed_min_rpm = 1.0f;
inline constexpr float hall_sector_min_rad = 0.5f;
inline constexpr float hall_sector_max_rad = 1.7f;
inline constexpr float hall_total_tolerance_rad = 0.001f;

}  // namespace finertia::config
