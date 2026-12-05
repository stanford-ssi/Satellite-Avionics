#include "app/can_protocol.h"

#include <bit>
#include <cmath>
#include <cstdint>

namespace finertia::can {

static_assert(sizeof(float) == sizeof(std::uint32_t), "CAN parameters use binary32");

std::uint16_t read_u16(const std::array<std::uint8_t, 8>& data, std::size_t offset)
{
    return static_cast<std::uint16_t>(data[offset] | (data[offset + 1] << 8));
}

int read_i16(const std::array<std::uint8_t, 8>& data, std::size_t offset)
{
    const std::uint16_t value = read_u16(data, offset);
    return value >= 0x8000 ? static_cast<int>(value) - 0x10000 : value;
}

void put_u16(std::array<std::uint8_t, 8>& data, std::size_t offset, std::uint16_t value)
{
    data[offset] = static_cast<std::uint8_t>(value);
    data[offset + 1] = static_cast<std::uint8_t>(value >> 8);
}

std::uint16_t telemetry_word(float value)
{
    if (!std::isfinite(value)) {
        return 0x8000;
    }
    // 0x8000 is reserved for "unavailable", so the lowest reported value is
    // -32767.
    if (value < INT16_MIN + 1) {
        return static_cast<std::uint16_t>(INT16_MIN + 1);
    }
    if (value > INT16_MAX) {
        return INT16_MAX;
    }
    // std::lround(float) is lroundf: round half away from zero.
    return static_cast<std::uint16_t>(static_cast<std::int16_t>(std::lround(value)));
}

float hall_angle_rad(std::uint16_t count)
{
    // One count is 2*pi / 65536 rad. The float quotient is formed exactly as
    // in main.c:336 so that every count maps to the same float.
    const float radians_per_count = 6.283185307179586f / 65536.0f;
    return count * radians_per_count;
}

float read_binary32(const std::array<std::uint8_t, 8>& data)
{
    const std::uint32_t bits = static_cast<std::uint32_t>(read_u16(data, 2)) |
                               (static_cast<std::uint32_t>(read_u16(data, 4)) << 16);
    return std::bit_cast<float>(bits);
}

hw::CanFrame status_reply(std::uint32_t reply_id, std::uint8_t opcode, Reply result,
                          const DriveStatus& status, AppFault app_fault)
{
    hw::CanFrame frame;
    frame.id = reply_id;
    frame.dlc = 8;
    frame.data[0] = opcode;
    frame.data[1] = static_cast<std::uint8_t>(result);
    frame.data[2] = static_cast<std::uint8_t>(status.state);
    frame.data[3] = static_cast<std::uint8_t>(status.fault);
    frame.data[4] = static_cast<std::uint8_t>(app_fault);
    frame.data[5] = static_cast<std::uint8_t>(status.hall_state | (status.calibrated ? 0x80 : 0));
    put_u16(frame.data, 6, status.driver_status);
    return frame;
}

hw::CanFrame telemetry_reply(std::uint32_t reply_id, bool temperature_valid,
                             std::int16_t temperature_half_c, const DriveStatus& status)
{
    hw::CanFrame frame;
    frame.id = reply_id;
    frame.dlc = 8;
    frame.data[0] = static_cast<std::uint8_t>(Opcode::telemetry);
    // Whole degrees C, truncated toward zero; 0x80 marks no valid reading.
    frame.data[1] = temperature_valid ? static_cast<std::uint8_t>(temperature_half_c / 2) : 0x80;
    put_u16(frame.data, 2, telemetry_word(status.speed_rpm));
    put_u16(frame.data, 4, telemetry_word(status.target_rpm));
    // q-axis current in mA.
    put_u16(frame.data, 6, telemetry_word(status.iq_a * 1000.0f));
    return frame;
}

hw::CanFrame phase_sample_reply(std::uint32_t reply_id, const DriveStatus& status,
                                std::uint32_t now_us)
{
    const std::uint32_t age = now_us - status.sample_time_us;
    const bool fresh =
        status.state == DriveState::running && status.cycle_count != 0 && age < UINT16_MAX;
    hw::CanFrame frame;
    frame.id = reply_id;
    frame.dlc = 8;
    frame.data[0] = static_cast<std::uint8_t>(Opcode::phase_sample);
    frame.data[1] = fresh ? 1 : 0;
    put_u16(frame.data, 2, fresh ? status.adc_a : UINT16_MAX);
    put_u16(frame.data, 4, fresh ? status.adc_b : UINT16_MAX);
    put_u16(frame.data, 6, fresh ? static_cast<std::uint16_t>(age) : UINT16_MAX);
    return frame;
}

}  // namespace finertia::can
