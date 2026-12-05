// Composition root: every long-lived object, with static storage and
// constant initialisation, and the plain functions the SDK and can2040 call.

#include "app/application.h"
#include "app/can_protocol.h"
#include "app/command_queues.h"
#include "drive/drive.h"
#include "hw/board_io.h"
#include "hw/tmp100.h"
// pico.h only for __not_in_flash_func.
#include "pico.h"

#if ROTOR_USE_CAN2040
#include "app/can_service.h"
#include "hw/can_bus.h"
#include "hw/can_frame.h"
#include "hw/cores.h"

static_assert(ROTOR_CAN_NODE_ID >= 0 && ROTOR_CAN_NODE_ID <= 0x7f, "CAN node ID 0–127");
static_assert(ROTOR_CAN_BITRATE > 0 && ROTOR_CAN_BITRATE <= 1000000, "Classical CAN bitrate");
#endif

namespace {

// Interrupt entry points registered with the SDK by Drive::init(). Each
// forwards to the one Drive object.
void __not_in_flash_func(on_pwm_wrap_irq)();
void on_control_alarm_irq(unsigned alarm_num);

constinit finertia::Drive drive{on_pwm_wrap_irq, on_control_alarm_irq};
constinit finertia::hw::BoardIo board;
constinit finertia::hw::Tmp100 sensor;
constinit finertia::CommandQueue commands;
constinit finertia::ReplyQueue replies;
constinit finertia::Application app{drive,
                                    board,
                                    sensor,
                                    commands,
                                    replies,
                                    finertia::can::address_for_node(ROTOR_CAN_NODE_ID),
                                    ROTOR_USE_CAN2040 != 0};

#if ROTOR_USE_CAN2040
// can2040 notification entry, core-1 PIO0_IRQ_0 interrupt.
void on_can_event(finertia::hw::CanEvent event, const finertia::hw::CanFrame& frame);

constinit finertia::hw::CanBus can_bus;
constinit finertia::CanService can_service{
    can_bus,
    commands,
    replies,
    finertia::can::address_for_node(ROTOR_CAN_NODE_ID).command_id,
    ROTOR_CAN_BITRATE,
    on_can_event};

void on_can_event(finertia::hw::CanEvent event, const finertia::hw::CanFrame& frame)
{
    can_service.on_event(event, frame);
}

// Core-1 entry: runs can2040 and the reply transmit loop for ever.
void core1_entry()
{
    can_service.run();
}
#endif

// PWM_IRQ_WRAP_0, core 0, every carrier cycle; kept in RAM as in the C.
void __not_in_flash_func(on_pwm_wrap_irq)()
{
    drive.on_pwm_wrap();
}

// Control-alarm callback, core-0 timer interrupt.
void on_control_alarm_irq(unsigned alarm_num)
{
    drive.on_control_alarm(alarm_num);
}

}  // namespace

int main()
{
    app.init();
#if ROTOR_USE_CAN2040
    // Complete the SDK launch handshake while the drive is disarmed.
    // PIO0_IRQ_0 is enabled only on core 1.
    finertia::hw::launch_core1(core1_entry);
#endif
    for (;;) {
        app.step();
    }
}
