#include "app/application.h"

#include <cmath>

#include "hw/clock.h"
#include "hw/cores.h"

namespace finertia {

namespace {

// The application's armed flag follows the drive: anything other than armed
// idle or running means the drive has coasted (main.c:430, 514).
bool application_drive_is_armed(DriveState state)
{
    return state == DriveState::armed_idle || state == DriveState::running;
}

}  // namespace

void Application::init()
{
    // A reset or early boot never enables the bridge, and the CAN
    // transceiver stays recessive until the PIO takes over.
    board_.init_safe_outputs();
    sensor_.init_bus();
    temperature_.start(hw::time_us());

    drive_ready_ = drive_.init();
    if (!drive_ready_) {
        trip(AppFault::init);
    }
}

void Application::step()
{
    const std::uint32_t now = hw::time_us();
    if (drive_ready_) {
        drive_.service();
        if (armed_ && now - last_drive_status_us_ >= drive_status_interval_us) {
            last_drive_status_us_ = now;
            const DriveState state = drive_.status().state;
            if (!application_drive_is_armed(state)) {
                armed_ = false;
            }
        }
    }
    if (armed_ && now - last_command_us_ >= config::command_lease_us) {
        trip(AppFault::lease);
    }
    const AppFault temperature_fault = temperature_.service(now, sensor_);
    if (temperature_fault != AppFault::none) {
        trip(temperature_fault);
    }
    if (can_enabled_) {
        service_can();
    }
    // A fresh clock read, as in main.c:526: CAN handling may have taken time.
    service_watchdog(hw::time_us());
    hw::tight_loop();
}

void Application::trip(AppFault cause)
{
    // The first fault is kept; later causes do not overwrite it.
    if (app_fault_ == AppFault::none) {
        app_fault_ = cause;
    }
    if (armed_) {
        drive_.disarm();
        armed_ = false;
    }
}

void Application::service_watchdog(std::uint32_t now_us)
{
    // One edge every 50 ms: a falling edge every 100 ms on GP6.
    if (now_us - last_watchdog_edge_us_ >= watchdog_edge_interval_us) {
        watchdog_level_ = !watchdog_level_;
        board_.set_watchdog(watchdog_level_);
        last_watchdog_edge_us_ = now_us;
    }
}

void Application::service_can()
{
    ReceivedCommand command;
    switch (commands_.pop(command)) {
    case ReceiveStatus::overflowed:
        // Commands were lost, so none of the queued ones is trusted.
        trip(AppFault::can_overflow);
        return;
    case ReceiveStatus::empty:
        return;
    case ReceiveStatus::command:
        break;
    }

    const std::uint8_t opcode = command.frame.data[0];
    // A command that waited a full lease in the queue is refused, except
    // DISARM, which is always safe to act on.
    if (hw::time_us() - command.received_us >= config::command_lease_us &&
        opcode != static_cast<std::uint8_t>(can::Opcode::disarm)) {
        reply(opcode, can::Reply::inhibited);
    } else if (opcode == static_cast<std::uint8_t>(can::Opcode::telemetry) &&
               command.frame.dlc == 1) {
        reply_telemetry();
    } else if (opcode == static_cast<std::uint8_t>(can::Opcode::phase_sample) &&
               command.frame.dlc == 1) {
        reply_phase_sample();
    } else {
        // process_command() runs first so the reply reports the state after
        // the command took effect.
        const can::Reply result = process_command(command);
        reply(opcode, result);
    }
}

can::Reply Application::process_command(const ReceivedCommand& command)
{
    const hw::CanFrame& frame = command.frame;
    const std::uint8_t opcode = frame.data[0];
    switch (static_cast<can::Opcode>(opcode)) {
    case can::Opcode::status:
        return frame.dlc == 1 ? can::Reply::ok : can::Reply::format;
    case can::Opcode::telemetry:
    case can::Opcode::phase_sample:
        // Reached only with a length other than 1.
        return can::Reply::format;
    case can::Opcode::disarm:
        if (frame.dlc != 1) {
            return can::Reply::format;
        }
        if (drive_ready_) {
            drive_.disarm();
        }
        armed_ = false;
        // The application fault clears only once the temperature is known
        // to be below the re-arm level.
        if (drive_ready_ && temperature_.valid() &&
            temperature_.half_c() < TemperatureMonitor::rearm_half_c) {
            app_fault_ = AppFault::none;
        }
        return can::Reply::ok;
    case can::Opcode::arm:
        if (frame.dlc != 2 || frame.data[1] != can::arm_confirmation) {
            return can::Reply::format;
        }
        if (!drive_ready_ || !temperature_.valid() || app_fault_ != AppFault::none) {
            return can::Reply::inhibited;
        }
        if (armed_ || !configuration_committed_ || !drive_.arm()) {
            return can::Reply::state;
        }
        armed_ = true;
        last_command_us_ = command.received_us;
        return can::Reply::ok;
    case can::Opcode::speed: {
        if (frame.dlc != 3) {
            return can::Reply::format;
        }
        const int rpm = can::read_i16(frame.data, 1);
        if (!armed_) {
            return can::Reply::state;
        }
        if (static_cast<float>(rpm) < -config::drive_max_rpm ||
            static_cast<float>(rpm) > config::drive_max_rpm) {
            return can::Reply::range;
        }
        const bool accepted = drive_.set_speed_rpm(static_cast<float>(rpm));
        const DriveState state = drive_.status().state;
        if (!application_drive_is_armed(state)) {
            armed_ = false;
        }
        if (!accepted) {
            return armed_ ? can::Reply::range : can::Reply::state;
        }
        last_command_us_ = command.received_us;
        return can::Reply::ok;
    }
    default:
        return drive_ready_ ? configure(opcode, frame) : can::Reply::inhibited;
    }
}

can::Reply Application::configure(std::uint8_t opcode, const hw::CanFrame& frame)
{
    const std::uint32_t len = frame.dlc;
    const std::array<std::uint8_t, 8>& data = frame.data;
    if (drive_.status().state != DriveState::disarmed ||
        (opcode != static_cast<std::uint8_t>(can::Opcode::config_reset) && !staging_open_)) {
        return can::Reply::state;
    }

    switch (static_cast<can::Opcode>(opcode)) {
    case can::Opcode::config_reset:
        if (len != 1) {
            return can::Reply::format;
        }
        staged_ = DriveCalibration{};
        staged_hall_ = 0;
        staged_parameters_ = 0;
        staging_open_ = true;
        configuration_committed_ = false;
        return can::Reply::ok;
    case can::Opcode::config_hall: {
        if (len != 8 || data[1] >= 3) {
            return can::Reply::format;
        }
        const unsigned pair = data[1];
        const std::uint8_t first = data[2];
        const std::uint8_t second = data[5];
        if (first < 1 || first > 6 || second < 1 || second > 6) {
            return can::Reply::range;
        }
        staged_.hall_order[2 * pair] = first;
        staged_.hall_order[2 * pair + 1] = second;
        staged_.hall_entry_rad[2 * pair] = can::hall_angle_rad(can::read_u16(data, 3));
        staged_.hall_entry_rad[2 * pair + 1] = can::hall_angle_rad(can::read_u16(data, 6));
        staged_hall_ |= static_cast<std::uint8_t>(1u << pair);
        return can::Reply::ok;
    }
    case can::Opcode::config_parameter: {
        // Parameter index order is the CONTROL.md table.
        float* const parameters[] = {
            &staged_.current_kp_per_a,   &staged_.current_ki_per_a_s,
            &staged_.speed_kp_a_per_rpm, &staged_.speed_ki_a_per_rpm_s,
            &staged_.phase_peak_limit_a, &staged_.max_speed_rpm,
        };
        if (len != 6 || data[1] >= sizeof(parameters) / sizeof(parameters[0])) {
            return can::Reply::format;
        }
        const float value = can::read_binary32(data);
        if (!std::isfinite(value) || value <= 0.0f) {
            return can::Reply::range;
        }
        *parameters[data[1]] = value;
        staged_parameters_ |= static_cast<std::uint8_t>(1u << data[1]);
        return can::Reply::ok;
    }
    case can::Opcode::config_commit:
        if (len != 1) {
            return can::Reply::format;
        }
        if (staged_hall_ != 0x07 || staged_parameters_ != 0x3f) {
            return can::Reply::incomplete;
        }
        if (!drive_.set_calibration(staged_)) {
            return can::Reply::range;
        }
        staging_open_ = false;
        configuration_committed_ = true;
        return can::Reply::ok;
    default:
        return can::Reply::format;
    }
}

void Application::reply(std::uint8_t opcode, can::Reply result)
{
    const DriveStatus status = drive_.status();
    queue_reply(can::status_reply(address_.reply_id, opcode, result, status, app_fault_));
}

void Application::reply_telemetry()
{
    const DriveStatus status = drive_.status();
    queue_reply(can::telemetry_reply(address_.reply_id, temperature_.valid(),
                                     temperature_.half_c(), status));
}

void Application::reply_phase_sample()
{
    // The status snapshot comes before the clock read, so the age is never
    // negative for a sample in the snapshot.
    const DriveStatus status = drive_.status();
    const std::uint32_t now = hw::time_us();
    queue_reply(can::phase_sample_reply(address_.reply_id, status, now));
}

void Application::queue_reply(const hw::CanFrame& frame)
{
    if (!replies_.push(frame)) {
        // A reply backlog means core 1 cannot keep up with the bus; stop the
        // drive rather than run without reliable replies.
        trip(AppFault::can_overflow);
        return;
    }
    hw::publish_and_signal();
}

}  // namespace finertia
