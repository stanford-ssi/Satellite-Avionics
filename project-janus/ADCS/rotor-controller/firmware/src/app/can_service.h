#pragma once

// Core 1: runs can2040, fills the command queue from the CAN receive
// interrupt and drains the reply queue to the bus. Replaces on_can_event()
// (main.c:170-193) and can_core() (main.c:202-220).
//
// can_service.cpp is built only when ROTOR_USE_CAN2040 is on. The header has
// no SDK includes.
//
// Contexts (core 1 only):
//   run()       core-1 thread, launched by main() with hw::launch_core1()
//   on_event()  core-1 PIO0_IRQ_0 interrupt, via hw::CanBus

#include <cstdint>

#include "app/command_queues.h"
#include "hw/can_bus.h"
#include "hw/can_frame.h"

namespace finertia {

class CanService {
public:
    // event_entry is the plain function in app/main.cpp that forwards to
    // on_event() of this object.
    constexpr CanService(hw::CanBus& bus, CommandQueue& commands, ReplyQueue& replies,
                         std::uint32_t command_id, std::uint32_t bitrate_bps,
                         hw::CanEventEntry event_entry)
        : bus_(bus), commands_(commands), replies_(replies), command_id_(command_id),
          bitrate_bps_(bitrate_bps), event_entry_(event_entry) {}

    CanService(const CanService&) = delete;
    CanService& operator=(const CanService&) = delete;

    // Replaces can_core(). bus_.start(bitrate_bps_, event_entry_); then for
    // ever: frame = replies_.front(); if (frame && bus_.transmit(*frame))
    // replies_.pop(); else hw::wait_for_event();
    // (transmit is attempted only when a frame is pending).
    [[noreturn]] void run();

    // Replaces on_can_event(). In this order:
    //   if (event == error) { commands_.record_overflow(); return; }
    //   if (event != received || frame.id != command_id_ || frame.dlc == 0 ||
    //       frame.dlc > 8) return;
    //   if (commands_.full()) { commands_.record_overflow(); return; }
    //   commands_.push({frame, hw::time_us()});
    // The clock is read only for a frame that is queued.
    void on_event(hw::CanEvent event, const hw::CanFrame& frame);

private:
    hw::CanBus& bus_;
    CommandQueue& commands_;
    ReplyQueue& replies_;
    std::uint32_t command_id_;
    std::uint32_t bitrate_bps_;
    hw::CanEventEntry event_entry_;
};

}  // namespace finertia
