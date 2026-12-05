#pragma once

// Validation of a commissioning record before the drive accepts it.
// Replaces the checks in drive_set_calibration() (drive.c:612-648). Pure, no
// SDK headers. Main loop.

#include <optional>

#include "control/drive_types.h"

namespace finertia {

// Returns the Hall index table for a valid calibration, or std::nullopt.
// Checks, all of which must pass (limits in control/drive_config.h):
//  - Each gain and limit is finite and within its range:
//    0 < current_kp_per_a <= 20, 0 <= current_ki_per_a_s <= 10000,
//    0 < speed_kp_a_per_rpm <= 0.01, 0 <= speed_ki_a_per_rpm_s <= 0.1,
//    0.005 <= phase_peak_limit_a <= 0.100, 1 <= max_speed_rpm <= 4000.
//  - For i = 0..5, with hall = hall_order[i] and
//    change = hall ^ hall_order[(i+1)%6]: hall is 1..6 and not repeated,
//    change is 1, 2 or 4 (one Hall line changes), hall_entry_rad[i] is
//    finite and in [0, two_pi), and
//    width = wrap_angle(hall_entry_rad[(i+1)%6] - hall_entry_rad[i]) is in
//    [0.5, 1.7]. Sum the widths in a float in index order.
//  - fabsf(angle_total - two_pi) <= 0.001.
// The table maps hall_order[i] to i and every other entry to -1.
[[nodiscard]] std::optional<HallIndexTable> validate_calibration(const DriveCalibration& calibration);

}  // namespace finertia
