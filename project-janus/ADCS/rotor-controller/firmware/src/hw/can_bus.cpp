#include "hw/can_bus.h"

#include <cstring>

#include "hardware/clocks.h"
#include "hardware/irq.h"
#include "hardware/sync.h"
#include "hw/board_pins.h"

// can2040.h has no C++ linkage guard.
extern "C" {
#include "can2040.h"
}

namespace finertia::hw {

namespace {

// The single can2040 instance. can2040's PIO interrupt handler takes no
// object pointer, so the instance and the event entry live at file scope.
struct can2040 can_bus_instance;
CanEventEntry can_bus_event_entry = nullptr;

// can2040 callback, core-1 PIO0_IRQ_0 interrupt. can2040 always passes a
// valid message pointer (an empty message for errors).
void can_bus_on_notify(struct can2040* device, std::uint32_t notify, struct can2040_msg* msg)
{
    (void)device;
    // Exact equality, as main.c:173 and 179 compare the notify word.
    CanEvent event = CanEvent::other;
    if (notify == CAN2040_NOTIFY_RX) {
        event = CanEvent::received;
    } else if (notify == CAN2040_NOTIFY_TX) {
        event = CanEvent::transmitted;
    } else if (notify == CAN2040_NOTIFY_ERROR) {
        event = CanEvent::error;
    }

    CanFrame frame;
    frame.id = msg->id;
    frame.dlc = msg->dlc;
    std::memcpy(frame.data.data(), msg->data, frame.data.size());
    can_bus_event_entry(event, frame);
}

// PIO0_IRQ_0 handler on core 1. The SEV wakes the transmit loop: a can2040
// transmit slot may have opened while it was about to wait.
void __not_in_flash_func(can_bus_irq)()
{
    can2040_pio_irq_handler(&can_bus_instance);
    __sev();
}

}  // namespace

void CanBus::start(std::uint32_t bitrate_bps, CanEventEntry event_entry)
{
    can_bus_event_entry = event_entry;
    can2040_setup(&can_bus_instance, 0);
    can2040_callback_config(&can_bus_instance, can_bus_on_notify);
    irq_set_exclusive_handler(PIO0_IRQ_0, can_bus_irq);
    irq_set_priority(PIO0_IRQ_0, PICO_HIGHEST_IRQ_PRIORITY);
    can2040_start(&can_bus_instance, clock_get_hz(clk_sys), bitrate_bps, pins::can_rx,
                  pins::can_tx);
    irq_set_enabled(PIO0_IRQ_0, true);
}

bool CanBus::transmit(const CanFrame& frame)
{
    // can2040_transmit copies the message into its own queue, so a local is
    // enough.
    struct can2040_msg msg = {};
    msg.id = frame.id;
    msg.dlc = frame.dlc;
    std::memcpy(msg.data, frame.data.data(), frame.data.size());
    return can2040_transmit(&can_bus_instance, &msg) == 0;
}

}  // namespace finertia::hw
