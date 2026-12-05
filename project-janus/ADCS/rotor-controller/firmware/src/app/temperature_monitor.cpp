#include "app/temperature_monitor.h"

namespace finertia {

std::int16_t decode_tmp100_half_c(const std::array<std::uint8_t, 2>& data)
{
    // 9-bit two's complement, 0.5 C per count, left-justified in the
    // 16-bit temperature register.
    const int raw = (data[0] << 1) | (data[1] >> 7);
    return static_cast<std::int16_t>(raw >= 256 ? raw - 512 : raw);
}

void TemperatureMonitor::start(std::uint32_t now_us)
{
    last_read_us_ = now_us - read_interval_us;
}

AppFault TemperatureMonitor::service(std::uint32_t now_us, hw::Tmp100& sensor)
{
    if (now_us - last_read_us_ < read_interval_us) {
        return AppFault::none;
    }
    last_read_us_ = now_us;

    if (!configured_) {
        configured_ = sensor.write_configuration();
        return configured_ ? AppFault::none : AppFault::temp_io;
    }

    std::array<std::uint8_t, 2> data{};
    if (!sensor.read_temperature(data)) {
        valid_ = false;
        configured_ = false;
        sensor.reset_bus();
        return AppFault::temp_io;
    }

    half_c_ = decode_tmp100_half_c(data);
    valid_ = half_c_ >= valid_min_half_c && half_c_ <= valid_max_half_c;
    if (!valid_) {
        return AppFault::temp_io;
    }
    if (half_c_ >= trip_half_c) {
        return AppFault::temp_high;
    }
    return AppFault::none;
}

}  // namespace finertia
