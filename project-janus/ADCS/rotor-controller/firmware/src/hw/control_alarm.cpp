#include "hw/control_alarm.h"

#include "control/drive_config.h"
#include "hardware/irq.h"
#include "hardware/timer.h"
#include "pico/stdlib.h"

namespace finertia::hw {

bool ControlAlarm::start(AlarmEntry entry)
{
    int claimed = hardware_alarm_claim_unused(false);
    if (claimed < 0) {
        return false;
    }
    alarm_index_ = static_cast<unsigned>(claimed);
    hardware_alarm_set_callback(alarm_index_, entry);
    irq_set_priority(hardware_alarm_get_irq_num(alarm_index_), irq_priority);
    hardware_alarm_set_target(alarm_index_, make_timeout_time_us(config::alarm_us));
    return true;
}

void ControlAlarm::rearm(unsigned alarm_num)
{
    // The "already passed" result is ignored, as in drive.c:527.
    hardware_alarm_set_target(alarm_num, make_timeout_time_us(config::alarm_us));
}

}  // namespace finertia::hw
