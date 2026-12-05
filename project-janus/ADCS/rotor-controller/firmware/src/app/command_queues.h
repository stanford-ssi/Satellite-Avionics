#pragma once

// The two single-producer, single-consumer rings that carry CAN commands from
// core 1 to core 0 and replies from core 0 to core 1. Replaces main.c:150-163,
// 184-192, 212-215, 222-231 and 446-460. Pure (std::atomic only), no SDK
// headers; the wake-up signals are the caller's job.
//
// Each ring index has exactly one writer. A writer publishes its index with a
// release store after writing or reading a slot; the other side loads it with
// an acquire load. No locks, no cross-core interrupts.

#include <array>
#include <atomic>
#include <cstdint>

#include "app/can_protocol.h"
#include "hw/can_frame.h"

namespace finertia {

static_assert(std::atomic<unsigned>::is_always_lock_free,
              "CAN rings require lock-free unsigned atomics");

// A command frame with its core-1 receive time (main.c:150-153).
struct ReceivedCommand {
    hw::CanFrame frame;
    std::uint32_t received_us = 0;  // time_us_32() in the core-1 CAN interrupt
};

enum class ReceiveStatus : std::uint8_t {
    empty,       // nothing pending
    overflowed,  // overflow seen since the last call; queue emptied
    command,     // one command returned
};

class CommandQueue {
public:
    constexpr CommandQueue() = default;

    // Producer side: core-1 PIO0 interrupt, inside the can2040 callback.

    // (head + 1) % queue_size == tail, with head loaded relaxed and tail
    // loaded acquire (main.c:184-186).
    [[nodiscard]] bool full() const;

    // Writes the slot at head, then publishes head + 1 with a release store
    // (main.c:191-192). Precondition: !full().
    void push(const ReceivedCommand& command);

    // Increments the overflow epoch: relaxed load, release store of epoch + 1
    // (main.c:175-176, 187-188). Called for a can2040 error notification and
    // for a full ring.
    void record_overflow();

    // Consumer side: core 0 main loop.

    // Replaces the queue part of service_can() (main.c:446-460):
    //   epoch = acquire load; head = acquire load;
    //   if (epoch != handled_epoch) { handled_epoch = epoch;
    //       tail = head (release store); return overflowed; }
    //   tail = relaxed load; if (tail == head) return empty;
    //   out = slots[tail]; tail = (tail + 1) % queue_size (release store);
    //   return command.
    // out is written only for command.
    [[nodiscard]] ReceiveStatus pop(ReceivedCommand& out);

private:
    std::array<ReceivedCommand, can::queue_size> slots_{};
    std::atomic<unsigned> head_{0};            // written by core 1
    std::atomic<unsigned> tail_{0};            // written by core 0
    std::atomic<unsigned> overflow_epoch_{0};  // written by core 1
    unsigned handled_overflow_epoch_ = 0;      // core 0 only
};

class ReplyQueue {
public:
    constexpr ReplyQueue() = default;

    // Producer side: core 0 main loop. Replaces the ring part of
    // queue_reply() (main.c:224-231): head relaxed, tail acquire; if
    // (head + 1) % queue_size == tail return false; else write the slot,
    // publish head + 1 (release) and return true. The caller trips on false
    // and calls hw::publish_and_signal() on true.
    [[nodiscard]] bool push(const hw::CanFrame& frame);

    // Consumer side: core 1 transmit loop (thread context).
    // tail relaxed, head acquire; nullptr when tail == head, else the slot
    // at tail (main.c:212-214). The pointer stays valid until pop().
    [[nodiscard]] const hw::CanFrame* front() const;
    // tail = (tail + 1) % queue_size, release store (main.c:215).
    void pop();

private:
    std::array<hw::CanFrame, can::queue_size> slots_{};
    std::atomic<unsigned> head_{0};  // written by core 0
    std::atomic<unsigned> tail_{0};  // written by core 1
};

}  // namespace finertia
