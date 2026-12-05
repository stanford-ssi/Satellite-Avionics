#include "app/command_queues.h"

namespace finertia {

namespace {

// Next ring index, (index + 1) % queue_size as in main.c:185.
unsigned command_queue_next_index(unsigned index)
{
    return static_cast<unsigned>((index + 1u) % can::queue_size);
}

}  // namespace

// Core-1 PIO0 interrupt. Only this side writes head_, so a relaxed load of
// it is current; the acquire load of tail_ orders the slot reuse after core
// 0 finished copying the slot out.
bool CommandQueue::full() const
{
    const unsigned head = head_.load(std::memory_order_relaxed);
    const unsigned next = command_queue_next_index(head);
    return next == tail_.load(std::memory_order_acquire);
}

// Core-1 PIO0 interrupt. The release store makes the slot contents visible
// to core 0 before the new head.
void CommandQueue::push(const ReceivedCommand& command)
{
    const unsigned head = head_.load(std::memory_order_relaxed);
    const unsigned next = command_queue_next_index(head);
    slots_[head] = command;
    head_.store(next, std::memory_order_release);
}

// Core-1 PIO0 interrupt. Core 1 is the only writer of the epoch; core 0
// compares it with the last value it handled.
void CommandQueue::record_overflow()
{
    const unsigned epoch = overflow_epoch_.load(std::memory_order_relaxed);
    overflow_epoch_.store(epoch + 1u, std::memory_order_release);
}

// Core-0 main loop.
ReceiveStatus CommandQueue::pop(ReceivedCommand& out)
{
    const unsigned epoch = overflow_epoch_.load(std::memory_order_acquire);
    const unsigned head = head_.load(std::memory_order_acquire);
    if (epoch != handled_overflow_epoch_) {
        handled_overflow_epoch_ = epoch;
        // Discard everything received up to the head just loaded.
        tail_.store(head, std::memory_order_release);
        return ReceiveStatus::overflowed;
    }

    const unsigned tail = tail_.load(std::memory_order_relaxed);
    if (tail == head) {
        return ReceiveStatus::empty;
    }
    out = slots_[tail];
    tail_.store(command_queue_next_index(tail), std::memory_order_release);
    return ReceiveStatus::command;
}

// Core-0 main loop.
bool ReplyQueue::push(const hw::CanFrame& frame)
{
    const unsigned head = head_.load(std::memory_order_relaxed);
    const unsigned next = command_queue_next_index(head);
    if (next == tail_.load(std::memory_order_acquire)) {
        return false;
    }
    slots_[head] = frame;
    head_.store(next, std::memory_order_release);
    return true;
}

// Core-1 transmit loop.
const hw::CanFrame* ReplyQueue::front() const
{
    const unsigned tail = tail_.load(std::memory_order_relaxed);
    if (tail == head_.load(std::memory_order_acquire)) {
        return nullptr;
    }
    return &slots_[tail];
}

// Core-1 transmit loop, after can2040 accepted the frame at front().
void ReplyQueue::pop()
{
    const unsigned tail = tail_.load(std::memory_order_relaxed);
    tail_.store(command_queue_next_index(tail), std::memory_order_release);
}

}  // namespace finertia
