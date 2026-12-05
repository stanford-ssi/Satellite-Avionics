#include "app/can_service.h"

#include "hw/clock.h"
#include "hw/cores.h"

namespace finertia {

void CanService::run()
{
    bus_.start(bitrate_bps_, event_entry_);

    // Core-1 transmit loop. A frame leaves the reply queue only once can2040
    // has accepted it; otherwise wait for the next event (a CAN interrupt or
    // a new reply from core 0).
    for (;;) {
        const hw::CanFrame* frame = replies_.front();
        if (frame != nullptr && bus_.transmit(*frame)) {
            replies_.pop();
        } else {
            hw::wait_for_event();
        }
    }
}

void CanService::on_event(hw::CanEvent event, const hw::CanFrame& frame)
{
    if (event == hw::CanEvent::error) {
        // can2040 lost a received frame; core 0 treats it as an overflow.
        commands_.record_overflow();
        return;
    }
    // The whole id word is compared, so RTR and extended frames never match.
    if (event != hw::CanEvent::received || frame.id != command_id_ || frame.dlc == 0 ||
        frame.dlc > frame.data.size()) {
        return;
    }

    if (commands_.full()) {
        commands_.record_overflow();
        return;
    }
    commands_.push(ReceivedCommand{frame, hw::time_us()});
}

}  // namespace finertia
