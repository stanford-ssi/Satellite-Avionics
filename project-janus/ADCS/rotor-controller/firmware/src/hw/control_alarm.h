#pragma once

// The 2 ms hardware alarm that watches for a stalled control loop and forces
// the driver to sleep (drive.c:515-528, 565-572). Its interrupt has a higher
// priority than the PWM-wrap interrupt so it can act while that interrupt is
// stuck in an SPI or ADC wait.
//
// The header has no SDK includes; control_alarm.cpp does.

namespace finertia::hw {

// Alarm callback type, identical to the SDK's hardware_alarm_callback_t
// (void (*)(uint alarm_num)). Defined in app/main.cpp, forwarding to
// Drive::on_control_alarm().
using AlarmEntry = void (*)(unsigned alarm_num);

class ControlAlarm {
public:
    // NVIC priority of the alarm interrupt (drive.c:571).
    static constexpr unsigned irq_priority = 0x40;

    constexpr ControlAlarm() = default;

    // drive.c:565-572, in this order:
    //   claimed = hardware_alarm_claim_unused(false);
    //   if (claimed < 0) return false;
    //   alarm_index = claimed;
    //   hardware_alarm_set_callback(alarm_index, entry);
    //   irq_set_priority(hardware_alarm_get_irq_num(alarm_index), irq_priority);
    //   hardware_alarm_set_target(alarm_index, make_timeout_time_us(alarm_us));
    //   return true;
    // Main loop, from Drive::init().
    [[nodiscard]] bool start(AlarmEntry entry);

    // hardware_alarm_set_target(alarm_num, make_timeout_time_us(alarm_us)).
    // Last statement of the alarm callback (drive.c:527). Uses the alarm
    // number passed to the callback, as the C does, not the stored index.
    void rearm(unsigned alarm_num);

private:
    unsigned alarm_index_ = 0;
};

}  // namespace finertia::hw
