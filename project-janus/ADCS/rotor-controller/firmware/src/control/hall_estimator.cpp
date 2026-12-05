#include "control/hall_estimator.h"

#include "control/control_math.h"
#include "control/drive_config.h"

namespace finertia {

void HallEstimator::load(const HallIndexTable& index, const std::array<float, 6>& entry_rad)
{
    index_ = index;
    entry_rad_ = entry_rad;
}

void HallEstimator::restart(std::uint8_t hall_state, std::uint32_t now_us)
{
    state_ = hall_state;
    edge_us_ = now_us;
    interval_us_ = 0;
    direction_ = 0;
    speed_rpm_ = 0.0f;
}

void HallEstimator::track_uncalibrated(std::uint8_t hall_state)
{
    state_ = hall_state;
}

bool HallEstimator::update(std::uint8_t next_state, std::uint32_t now_us)
{
    std::uint8_t next = next_state;
    if (next == state_) {
        if (now_us - edge_us_ >= config::stopped_us) {
            interval_us_ = 0;
            direction_ = 0;
            speed_rpm_ = 0.0f;
        }
        return index_[next] >= 0;
    }

    int prior_index = index_[state_];
    int next_index = index_[next];
    std::uint32_t interval = now_us - edge_us_;
    // The new state and edge time are recorded before any validity check,
    // so a bad edge still restarts the stopped timer.
    state_ = next;
    edge_us_ = now_us;
    if (prior_index < 0 || next_index < 0) {
        interval_us_ = 0;
        direction_ = 0;
        speed_rpm_ = 0.0f;
        return false;
    }

    int steps = (next_index - prior_index + 6) % 6;
    if (steps != 1 && steps != 5) {
        // A skipped state: speed and direction are left as they were.
        return false;
    }

    int new_direction = steps == 1 ? 1 : -1;
    // The interval that just finished was spent in the previous state
    // in either direction. Hall sectors need not have equal widths.
    float width = wrap_angle(entry_rad_[(prior_index + 1) % 6] - entry_rad_[prior_index]);
    if (interval && interval < config::stopped_us) {
        // rpm from rad per us for two pole pairs; operand order as drive.c:286.
        float rpm = new_direction * width * config::hall_rpm_scale / (config::two_pi * interval);
        speed_rpm_ = direction_ == new_direction ? 0.5f * (speed_rpm_ + rpm) : rpm;
        interval_us_ = interval;
    }
    direction_ = new_direction;
    return true;
}

// angle_rad() is defined in hall_estimator.h; see the note there.

bool HallEstimator::state_valid() const
{
    return index_[state_] >= 0;
}

bool HallEstimator::stopped(std::uint32_t now_us) const
{
    return now_us - edge_us_ >= config::stopped_us;
}

}  // namespace finertia
