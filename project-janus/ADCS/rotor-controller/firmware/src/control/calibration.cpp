#include "control/calibration.h"

#include <cmath>

#include "control/control_math.h"
#include "control/drive_config.h"

namespace finertia {

std::optional<HallIndexTable> validate_calibration(const DriveCalibration& calibration)
{
    if (!std::isfinite(calibration.current_kp_per_a) || calibration.current_kp_per_a <= 0.0f ||
        calibration.current_kp_per_a > config::current_kp_max_per_a ||
        !std::isfinite(calibration.current_ki_per_a_s) || calibration.current_ki_per_a_s < 0.0f ||
        calibration.current_ki_per_a_s > config::current_ki_max_per_a_s ||
        !std::isfinite(calibration.speed_kp_a_per_rpm) || calibration.speed_kp_a_per_rpm <= 0.0f ||
        calibration.speed_kp_a_per_rpm > config::speed_kp_max_a_per_rpm ||
        !std::isfinite(calibration.speed_ki_a_per_rpm_s) || calibration.speed_ki_a_per_rpm_s < 0.0f ||
        calibration.speed_ki_a_per_rpm_s > config::speed_ki_max_a_per_rpm_s ||
        !std::isfinite(calibration.phase_peak_limit_a) ||
        calibration.phase_peak_limit_a < config::phase_peak_min_a ||
        calibration.phase_peak_limit_a > config::drive_max_phase_peak_a ||
        !std::isfinite(calibration.max_speed_rpm) || calibration.max_speed_rpm < config::max_speed_min_rpm ||
        calibration.max_speed_rpm > config::drive_max_rpm) {
        return std::nullopt;
    }

    HallIndexTable indices;
    indices.fill(-1);
    float angle_total = 0.0f;
    for (int i = 0; i < 6; ++i) {
        unsigned hall = calibration.hall_order[i];
        unsigned change = hall ^ calibration.hall_order[(i + 1) % 6];
        float angle = calibration.hall_entry_rad[i];
        // hall is range-checked before it indexes the table (short-circuit).
        if (!hall || hall >= 7 || indices[hall] >= 0 ||
            (change != 1 && change != 2 && change != 4) ||
            !std::isfinite(angle) || angle < 0.0f || angle >= config::two_pi) {
            return std::nullopt;
        }
        float width = wrap_angle(calibration.hall_entry_rad[(i + 1) % 6] - angle);
        if (width < config::hall_sector_min_rad || width > config::hall_sector_max_rad) {
            return std::nullopt;
        }
        angle_total += width;
        indices[hall] = static_cast<std::int8_t>(i);
    }
    if (std::fabs(angle_total - config::two_pi) > config::hall_total_tolerance_rad) {
        return std::nullopt;
    }
    return indices;
}

}  // namespace finertia
