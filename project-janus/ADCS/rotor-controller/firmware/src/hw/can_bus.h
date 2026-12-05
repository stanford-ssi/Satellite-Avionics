#pragma once

// can2040 on PIO0, run entirely on core 1. Replaces the hardware part of
// can_core() (main.c:202-209), can_irq() (main.c:195-200) and the
// can2040_transmit() call (main.c:214).
//
// can_bus.cpp includes can2040.h and is built only when ROTOR_USE_CAN2040 is
// on. It holds the single struct can2040 instance at file scope, because the
// can2040 PIO interrupt handler is a plain function with no object pointer.
// Create exactly one CanBus.
//
// The header has no SDK or can2040 includes.

#include <cstdint>

#include "hw/can_frame.h"

namespace finertia::hw {

// Receives every can2040 notification, in the core-1 PIO0_IRQ_0 interrupt.
// Defined in app/main.cpp, forwarding to CanService::on_event().
using CanEventEntry = void (*)(CanEvent event, const CanFrame& frame);

class CanBus {
public:
    constexpr CanBus() = default;

    // main.c:204-209, in this order:
    //   can2040_setup(&can, 0);
    //   can2040_callback_config(&can, <file-scope callback>);
    //   irq_set_exclusive_handler(PIO0_IRQ_0, <file-scope can_irq>);
    //   irq_set_priority(PIO0_IRQ_0, PICO_HIGHEST_IRQ_PRIORITY);
    //   can2040_start(&can, clock_get_hz(clk_sys), bitrate_bps, can_rx, can_tx);
    //   irq_set_enabled(PIO0_IRQ_0, true);
    // Store event_entry before can2040_setup. The file-scope can_irq is
    // __not_in_flash_func and does can2040_pio_irq_handler(&can); __sev();
    // The file-scope callback copies the can2040_msg into a CanFrame
    // (id, dlc, data[0..7]), maps notify to CanEvent and calls event_entry.
    // Core 1 only, once, before the transmit loop.
    void start(std::uint32_t bitrate_bps, CanEventEntry event_entry);

    // can2040_transmit(&can, &msg) == 0, with msg copied from frame. False
    // when can2040's own transmit queue is full. Core 1 thread context.
    [[nodiscard]] bool transmit(const CanFrame& frame);
};

}  // namespace finertia::hw
