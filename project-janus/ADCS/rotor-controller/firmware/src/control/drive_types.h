#pragma once

// Plain data types shared by the drive, the CAN protocol and the tests.
// Replaces the enums and structs in src/drive.h:11-59. No SDK headers.

#include <array>
#include <cstdint>

namespace finertia {

// Drive state machine state. The numeric values go out on CAN (status reply
// byte 2, CONTROL.md "Replies"), so they must stay equal to drive.h:11-16.
enum class DriveState : std::uint8_t {
    disarmed = 0,    // nSLEEP low, no calibration requirement
    armed_idle = 1,  // driver configured and awake, outputs high impedance
    running = 2,     // PWM-wrap interrupt runs the speed and current loops
    faulted = 3,     // latched until disarm(); fault() says why
};

// Latched drive fault. Values go out on CAN (status reply byte 3) and must
// stay equal to drive.h:18-28.
enum class DriveFault : std::uint8_t {
    none = 0,
    driver = 1,     // DRV8311 nFAULT low or nonzero device status
    spi = 2,        // SPI timeout, parity error, or register readback mismatch
    hall = 3,       // invalid or skipped Hall state, direction error, stall
    adc = 4,        // ADC timeout/error, rail-clipped sample, bad zero
    current = 5,    // sampled phase current above the trip level
    overspeed = 6,  // measured speed above the overspeed limit
    timing = 7,     // missed current samples or control-alarm watchdog
    lease = 8,      // no accepted speed command within the drive lease
};

// Commissioning data, identical in meaning and field names to
// drive_calibration_t (drive.h:30-44). Staged over CAN and validated by
// validate_calibration() before the drive accepts it.
struct DriveCalibration {
    // Hall states (1..6, Hall A in bit 0) in order of positive electrical
    // rotation.
    std::array<std::uint8_t, 6> hall_order{};
    // Rotor flux angle at which the Hall signal enters hall_order[i] in
    // positive rotation, radians in [0, 2*pi).
    std::array<float, 6> hall_entry_rad{};

    // Current-loop outputs are fractions of the DC bus.
    float current_kp_per_a = 0.0f;      // (0, 20]
    float current_ki_per_a_s = 0.0f;    // [0, 10000]
    float speed_kp_a_per_rpm = 0.0f;    // (0, 0.01]
    float speed_ki_a_per_rpm_s = 0.0f;  // [0, 0.1]
    float phase_peak_limit_a = 0.0f;    // [0.005, 0.100]
    float max_speed_rpm = 0.0f;         // [1, 4000]
};

// Snapshot returned by Drive::status(). Same fields as drive_status_t
// (drive.h:46-59). Taken with interrupts disabled, so the fields are mutually
// consistent at one instant.
struct DriveStatus {
    DriveState state = DriveState::disarmed;
    DriveFault fault = DriveFault::none;
    std::uint16_t driver_status = 0;  // last DRV8311 device status word read
    std::uint8_t hall_state = 0;      // raw Hall bits, A in bit 0
    bool calibrated = false;
    float speed_rpm = 0.0f;           // Hall speed estimate, signed
    float target_rpm = 0.0f;          // commanded speed, signed
    float iq_a = 0.0f;                // last measured q-axis current
    std::uint32_t cycle_count = 0;    // duty updates sent since start
    std::uint32_t sample_time_us = 0; // time_us_32() of the last sample
    std::uint16_t adc_a = 0;          // raw ADC code, phase A sense
    std::uint16_t adc_b = 0;          // raw ADC code, phase B sense
};

// Maps a raw 3-bit Hall state (index 0..7) to its position 0..5 in
// DriveCalibration::hall_order, or -1 for a state that is not in the order
// (always 0 and 7). Replaces hall_index[8] (drive.c:75).
using HallIndexTable = std::array<std::int8_t, 8>;

// Three DRV8311 duty register values, phases A, B, C, in driver counts.
// Replaces uint16_t[3] (drive.c:91).
using DutyCounts = std::array<std::uint16_t, 3>;

}  // namespace finertia
