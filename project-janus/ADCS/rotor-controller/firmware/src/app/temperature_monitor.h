#pragma once

// Board temperature supervision with the TMP100. Replaces service_temperature()
// (main.c:71-112) and its state (main.c:52-55). The decoding and trip policy
// are pure; the I2C traffic goes through hw::Tmp100. Main loop only.

#include <array>
#include <cstdint>

#include "app/app_types.h"
#include "hw/tmp100.h"

namespace finertia {

// TMP100 temperature register to half degrees Celsius (main.c:104-105):
// raw = (data[0] << 1) | (data[1] >> 7); raw >= 256 ? raw - 512 : raw.
[[nodiscard]] std::int16_t decode_tmp100_half_c(const std::array<std::uint8_t, 2>& data);

class TemperatureMonitor {
public:
    static constexpr std::uint32_t read_interval_us = 150000;  // main.c:30
    // Bench interlocks on the PCB temperature (main.c:34-36).
    static constexpr std::int16_t trip_half_c = 130;   // 65 C
    static constexpr std::int16_t rearm_half_c = 120;  // 60 C
    // Readings outside [-80, 250] half-C (-40 to 125 C) are invalid (main.c:106).
    static constexpr std::int16_t valid_min_half_c = -80;
    static constexpr std::int16_t valid_max_half_c = 250;

    constexpr TemperatureMonitor() = default;

    // last_read = now_us - read_interval_us, so the first service() call acts
    // at once (main.c:495).
    void start(std::uint32_t now_us);

    // Replaces service_temperature(now). Returns the fault to pass to
    // Application::trip(), or AppFault::none. In the C, trip() is the last
    // statement of every branch, so returning the fault and tripping in the
    // caller keeps the order of hardware calls. Exactly:
    //   if (now_us - last_read < read_interval_us) return none;
    //   last_read = now_us;
    //   if (!configured) { configured = sensor.write_configuration();
    //                      return configured ? none : temp_io; }
    //   if (!sensor.read_temperature(data)) { valid = false;
    //       configured = false; sensor.reset_bus(); return temp_io; }
    //   half_c = decode_tmp100_half_c(data);
    //   valid = valid_min_half_c <= half_c <= valid_max_half_c;
    //   if (!valid) return temp_io;
    //   if (half_c >= trip_half_c) return temp_high;
    //   return none.
    // A failed configuration write does not reset the bus, as in the C.
    [[nodiscard]] AppFault service(std::uint32_t now_us, hw::Tmp100& sensor);

    [[nodiscard]] bool valid() const { return valid_; }
    [[nodiscard]] std::int16_t half_c() const { return half_c_; }

private:
    bool configured_ = false;
    bool valid_ = false;
    std::int16_t half_c_ = 0;
    std::uint32_t last_read_us_ = 0;
};

}  // namespace finertia
