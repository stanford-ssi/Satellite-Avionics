#pragma once

// The core-0 application: start-up, the main-loop step, the application
// fault latch, the command lease, temperature and watchdog servicing, and the
// CAN command handler. Replaces main.c:48-121, 164-168, 222-235, 268-473 and
// the body of main() (main.c:476-529).
//
// Everything here runs in the core-0 main loop; no member is touched by an
// interrupt or by core 1. The only cross-context objects it uses are the two
// queues (see app/command_queues.h) and the Drive API.
//
// The header has no SDK includes. application.cpp calls hw::time_us(),
// hw::tight_loop() and hw::publish_and_signal().

#include <cstdint>

#include "app/app_types.h"
#include "app/can_protocol.h"
#include "app/command_queues.h"
#include "app/temperature_monitor.h"
#include "control/drive_config.h"
#include "control/drive_types.h"
#include "drive/drive.h"
#include "hw/board_io.h"
#include "hw/can_frame.h"
#include "hw/tmp100.h"

namespace finertia {

class Application {
public:
    static constexpr std::uint32_t watchdog_edge_interval_us = 50000;  // main.c:32
    static constexpr std::uint32_t drive_status_interval_us = 1000;    // main.c:33

    // can_enabled is ROTOR_USE_CAN2040. When false, step() never services
    // the command queue, as in the C build without CAN; the queues are then
    // unused.
    constexpr Application(Drive& drive, hw::BoardIo& board, hw::Tmp100& sensor,
                          CommandQueue& commands, ReplyQueue& replies,
                          can::CanAddress address, bool can_enabled)
        : drive_(drive), board_(board), sensor_(sensor), commands_(commands),
          replies_(replies), address_(address), can_enabled_(can_enabled) {}

    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    // main.c:478-500, in this order:
    //   board_.init_safe_outputs();
    //   sensor_.init_bus();
    //   temperature_.start(hw::time_us());
    //   drive_ready_ = drive_.init();
    //   if (!drive_ready_) trip(AppFault::init);
    // main() launches core 1 after this returns (main.c:504).
    void init();

    // One main-loop iteration (main.c:508-527), in this order:
    //   now = hw::time_us();
    //   if (drive_ready_) { drive_.service();
    //       if (armed_ && now - last_drive_status_us_ >= drive_status_interval_us) {
    //           last_drive_status_us_ = now;
    //           state = drive_.status().state;
    //           if (state is neither armed_idle nor running) armed_ = false; } }
    //   if (armed_ && now - last_command_us_ >= command_lease_us) trip(lease);
    //   fault = temperature_.service(now, sensor_); if (fault != none) trip(fault);
    //   if (can_enabled_) service_can();
    //   service_watchdog(hw::time_us());     (a second clock read)
    //   hw::tight_loop();
    void step();

    // Read-only views for tests and the harness.
    [[nodiscard]] AppFault app_fault() const { return app_fault_; }
    [[nodiscard]] bool armed() const { return armed_; }
    [[nodiscard]] bool drive_ready() const { return drive_ready_; }
    [[nodiscard]] const TemperatureMonitor& temperature() const { return temperature_; }

private:
    // main.c:60-69: latch cause if no fault is latched; if armed_, call
    // drive_.disarm() and clear armed_.
    void trip(AppFault cause);

    // main.c:114-121: if now - last_edge >= watchdog_edge_interval_us, toggle
    // the level, board_.set_watchdog(level), last_edge = now.
    void service_watchdog(std::uint32_t now_us);

    // Replaces service_can() (main.c:444-473). At most one command per call:
    //   switch (commands_.pop(command)):
    //     overflowed -> trip(can_overflow); return (no reply)
    //     empty      -> return
    //   opcode = command.frame.data[0];
    //   if (hw::time_us() - command.received_us >= command_lease_us &&
    //       opcode != disarm)                    (time read first, always)
    //       reply(opcode, inhibited);
    //   else if (opcode == telemetry && dlc == 1) reply_telemetry();
    //   else if (opcode == phase_sample && dlc == 1) reply_phase_sample();
    //   else { result = process_command(command); reply(opcode, result); }
    // process_command() runs before reply() takes its status snapshot.
    void service_can();

    // Replaces process_command() (main.c:382-442):
    //   status:  dlc == 1 ? ok : format
    //   telemetry, phase_sample (dlc != 1 here): format
    //   disarm:  dlc != 1 -> format; if drive_ready_ drive_.disarm();
    //            armed_ = false; if (drive_ready_ && temperature valid &&
    //            half_c < rearm_half_c) app_fault_ = none; ok
    //   arm:     dlc != 2 || data[1] != arm_confirmation -> format;
    //            !drive_ready_ || !temperature valid || app_fault_ != none
    //              -> inhibited;
    //            armed_ || !configuration_committed_ || !drive_.arm() -> state
    //              (drive_.arm() called only if the first two are false);
    //            armed_ = true; last_command_us_ = received_us; ok
    //   speed:   dlc != 3 -> format; rpm = read_i16(data, 1);
    //            !armed_ -> state;
    //            (float)rpm outside [-drive_max_rpm, drive_max_rpm] -> range;
    //            accepted = drive_.set_speed_rpm((float)rpm);
    //            state = drive_.status().state;
    //            if (state is neither armed_idle nor running) armed_ = false;
    //            if (!accepted) return armed_ ? range : state;
    //            last_command_us_ = received_us; ok
    //   default: drive_ready_ ? configure(opcode, frame) : inhibited
    [[nodiscard]] can::Reply process_command(const ReceivedCommand& command);

    // Replaces configure() (main.c:308-380), with len = frame.dlc:
    //   drive_.status().state != disarmed, or (opcode != config_reset &&
    //   !staging_open_) -> state   (checked before the opcode is examined)
    //   config_reset: len != 1 -> format; staged_ = {}; staged_hall_ = 0;
    //       staged_parameters_ = 0; staging_open_ = true;
    //       configuration_committed_ = false; ok
    //   config_hall: len != 8 || data[1] >= 3 -> format;
    //       pair = data[1]; first = data[2]; second = data[5];
    //       first or second outside 1..6 -> range;
    //       hall_order[2*pair] = first; hall_order[2*pair+1] = second;
    //       hall_entry_rad[2*pair] = hall_angle_rad(read_u16(data, 3));
    //       hall_entry_rad[2*pair+1] = hall_angle_rad(read_u16(data, 6));
    //       staged_hall_ |= 1 << pair; ok
    //   config_parameter: len != 6 || data[1] >= 6 -> format;
    //       value = read_binary32(data); !isfinite(value) || value <= 0 -> range;
    //       parameter data[1] in order current_kp_per_a, current_ki_per_a_s,
    //       speed_kp_a_per_rpm, speed_ki_a_per_rpm_s, phase_peak_limit_a,
    //       max_speed_rpm = value; staged_parameters_ |= 1 << data[1]; ok
    //   config_commit: len != 1 -> format; staged_hall_ != 0x07 ||
    //       staged_parameters_ != 0x3f -> incomplete;
    //       !drive_.set_calibration(staged_) -> range;
    //       staging_open_ = false; configuration_committed_ = true; ok
    //   any other opcode -> format
    [[nodiscard]] can::Reply configure(std::uint8_t opcode, const hw::CanFrame& frame);

    // reply(): status = drive_.status(); queue_reply(status_reply(...))
    // (main.c:268-279).
    void reply(std::uint8_t opcode, can::Reply result);
    // drive_.status(), then telemetry_reply(...) with the temperature state
    // (main.c:281-290).
    void reply_telemetry();
    // drive_.status(), then hw::time_us(), then phase_sample_reply(...)
    // (main.c:292-306).
    void reply_phase_sample();
    // main.c:222-235: if (!replies_.push(frame)) { trip(can_overflow); return; }
    // hw::publish_and_signal();
    void queue_reply(const hw::CanFrame& frame);

    Drive& drive_;
    hw::BoardIo& board_;
    hw::Tmp100& sensor_;
    CommandQueue& commands_;
    ReplyQueue& replies_;
    can::CanAddress address_;
    bool can_enabled_;

    TemperatureMonitor temperature_;

    bool drive_ready_ = false;
    AppFault app_fault_ = AppFault::none;
    bool armed_ = false;                     // application's view of the drive
    std::uint32_t last_command_us_ = 0;      // receive time of last accepted ARM/SPEED
    std::uint32_t last_watchdog_edge_us_ = 0;
    std::uint32_t last_drive_status_us_ = 0;
    bool watchdog_level_ = false;

    // Commissioning staging (main.c:164-168).
    DriveCalibration staged_{};
    std::uint8_t staged_hall_ = 0;           // bit per Hall pair received
    std::uint8_t staged_parameters_ = 0;     // bit per parameter received
    bool staging_open_ = false;
    bool configuration_committed_ = false;
};

}  // namespace finertia
