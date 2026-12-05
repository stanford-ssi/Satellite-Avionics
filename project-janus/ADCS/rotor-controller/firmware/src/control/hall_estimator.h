#pragma once

// Hall-sensor decoding, speed estimation and rotor-angle interpolation.
// Replaces update_hall() and hall_angle() (drive.c:251-310) and the Hall
// fields of the C (hall_index, live.hall_state, live.speed_rpm, hall_edge_us,
// hall_interval_us, direction; drive.c:75, 83, 87, 89).
//
// Pure logic: the caller reads the Hall pins and the clock and passes the
// values in. No SDK headers.
//
// Calling context and sharing: the object lives inside Drive. The PWM-wrap
// interrupt calls update(), angle_rad() and track_uncalibrated(). The main
// loop calls load(), restart() and the accessors only with interrupts
// disabled (InterruptGuard), or before the PWM interrupt is enabled
// (Drive::init). No atomics are needed because both users are on core 0 and
// the main loop masks interrupts.

#include <array>
#include <cmath>
#include <cstdint>

#include "control/control_math.h"
#include "control/drive_config.h"
#include "control/drive_types.h"

namespace finertia {

class HallEstimator {
public:
    constexpr HallEstimator() = default;

    // Installs a validated index table and the six entry angles.
    // Replaces memcpy(hall_index, ...) and the hall_entry_rad part of
    // settings = *calibration (drive.c:651-652). Main loop, interrupts
    // disabled.
    void load(const HallIndexTable& index, const std::array<float, 6>& entry_rad);

    // Starts estimation from rest: state = hall_state, edge time = now_us,
    // interval = 0, direction = 0, speed = 0 (drive.c:546-547, 653-658).
    // Main loop, interrupts disabled or before the PWM interrupt is enabled.
    void restart(std::uint8_t hall_state, std::uint32_t now_us);

    // Records the raw Hall state while the drive is uncalibrated and does
    // nothing else (drive.c:431). PWM-wrap interrupt.
    void track_uncalibrated(std::uint8_t hall_state);

    // Replaces update_hall(now) (drive.c:251-293), with next_state the value
    // read from the pins at this point of the interrupt. Returns true when
    // the Hall state is valid and any transition was to an adjacent state.
    // Behaviour to keep exactly:
    //  - Same state: if now_us - edge >= stopped_us, set interval 0,
    //    direction 0, speed 0. Return index[next] >= 0.
    //  - Changed state: record state and edge time first. If either the old
    //    or new state is invalid, zero interval, direction and speed and
    //    return false. steps = (next_index - prior_index + 6) % 6; anything
    //    other than 1 or 5 returns false with direction and speed unchanged.
    //  - width = wrap_angle(entry[(prior+1)%6] - entry[prior]) (the sector
    //    just left, valid for either direction).
    //  - If interval != 0 and interval < stopped_us:
    //        rpm = new_direction * width * hall_rpm_scale
    //              / (two_pi * interval)
    //    (int * float, then * float, then / (float * float(uint32))), and
    //    speed = (direction == new_direction) ? 0.5f * (speed + rpm) : rpm;
    //    interval_us = interval.
    //  - direction = new_direction; return true.
    // PWM-wrap interrupt.
    [[nodiscard]] bool update(std::uint8_t next_state, std::uint32_t now_us);

    // Replaces hall_angle(now) (drive.c:295-310). Electrical rotor angle in
    // radians, [0, 2*pi). Precondition: the current state is valid
    // (state_valid()); the C indexes the angle table without checking.
    //  - entry = entry[index], exit = entry[(index+1)%6],
    //    width = wrap_angle(exit - entry).
    //  - If interval == 0 or direction == 0: wrap_angle(entry + 0.5f * width).
    //  - Else angle_delta = fabsf(speed) * (two_pi / hall_rpm_scale)
    //                       * float(now_us - edge_us)
    //    traveled = fminf(width, angle_delta);
    //    wrap_angle(direction > 0 ? entry + traveled : exit - traveled).
    // PWM-wrap interrupt (via FocController::step).
    [[nodiscard]] float angle_rad(std::uint32_t now_us) const;

    // index[state] >= 0. Main loop (interrupts disabled) or PWM interrupt.
    [[nodiscard]] bool state_valid() const;

    // now_us - edge_us >= stopped_us, in wrapping uint32 arithmetic. The C
    // writes this comparison inline at drive.c:469, 692, 729 and (negated)
    // 765.
    [[nodiscard]] bool stopped(std::uint32_t now_us) const;

    [[nodiscard]] std::uint8_t state() const { return state_; }
    [[nodiscard]] float speed_rpm() const { return speed_rpm_; }
    // +1 forward, -1 reverse, 0 unknown or stopped.
    [[nodiscard]] int direction() const { return direction_; }
    [[nodiscard]] std::uint32_t edge_us() const { return edge_us_; }

private:
    // The C zero-initialises hall_index; it is never read before the first
    // calibration, so the port starts it at -1 (no valid state).
    HallIndexTable index_ = {-1, -1, -1, -1, -1, -1, -1, -1};
    std::array<float, 6> entry_rad_{};
    std::uint8_t state_ = 0;        // live.hall_state
    float speed_rpm_ = 0.0f;        // live.speed_rpm
    std::uint32_t edge_us_ = 0;     // hall_edge_us
    std::uint32_t interval_us_ = 0; // hall_interval_us, used only as nonzero flag
    int direction_ = 0;             // direction
};

// Defined here and always inlined so that, as hall_angle() is inlined into
// current_loop() in the C, its branches separate the speed-loop statements of
// FocController::step() from the current-loop statements. GCC forms fused
// multiply-adds only within one basic block; without those branches it fuses
// error_q = iq_target - iq (iq_target = sign * clamp(...)) into one rounding,
// which the C on the RP2350 does not, and the duties differ.
[[gnu::always_inline]] inline float HallEstimator::angle_rad(std::uint32_t now_us) const
{
    int index = index_[state_];
    float entry = entry_rad_[index];
    float exit = entry_rad_[(index + 1) % 6];
    float width = wrap_angle(exit - entry);
    if (!interval_us_ || !direction_) {
        return wrap_angle(entry + 0.5f * width);
    }

    // Convert the Hall-based speed estimate to rad/us for two pole pairs and
    // extrapolate from the last edge, capped at the sector width.
    float angle_delta = std::fabs(speed_rpm_) * (config::two_pi / config::hall_rpm_scale) *
                        static_cast<float>(now_us - edge_us_);
    float traveled = std::fmin(width, angle_delta);
    return wrap_angle(direction_ > 0 ? entry + traveled : exit - traveled);
}

}  // namespace finertia
