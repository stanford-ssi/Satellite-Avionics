#pragma once

// The bench CAN protocol of CONTROL.md: identifiers, opcodes, reply codes,
// byte-level field encoding, and the three reply frame layouts. Replaces
// main.c:124-149 and 237-306. Pure, no SDK headers; callable from any
// context.

#include <array>
#include <cstddef>
#include <cstdint>

#include "app/app_types.h"
#include "control/drive_types.h"
#include "hw/can_frame.h"

namespace finertia::can {

// Identifiers for node n are base + n, n in 0..0x7f (main.c:125-126, 146).
inline constexpr std::uint32_t command_base_id = 0x300;
inline constexpr std::uint32_t reply_base_id = 0x380;
inline constexpr std::uint32_t max_node_id = 0x7f;

struct CanAddress {
    std::uint32_t command_id;
    std::uint32_t reply_id;
};

[[nodiscard]] constexpr CanAddress address_for_node(std::uint32_t node_id)
{
    return CanAddress{command_base_id + node_id, reply_base_id + node_id};
}

// Ring size shared by both cross-core queues; each holds size - 1 entries
// (main.c:127).
inline constexpr std::size_t queue_size = 8;

// Confirmation byte required in ARM (main.c:405).
inline constexpr std::uint8_t arm_confirmation = 0xa5;

// Request opcodes (main.c:128-137). A received opcode byte may hold any
// value; convert with static_cast<Opcode>(byte) and switch with a default.
enum class Opcode : std::uint8_t {
    status = 0x00,
    telemetry = 0x01,
    phase_sample = 0x02,
    disarm = 0x10,
    arm = 0x11,
    speed = 0x12,
    config_reset = 0x20,
    config_hall = 0x21,
    config_parameter = 0x22,
    config_commit = 0x23,
};

// Reply result codes (main.c:138-143), status reply byte 1.
enum class Reply : std::uint8_t {
    ok = 0,
    format = 1,
    state = 2,
    range = 3,
    incomplete = 4,
    inhibited = 5,
};

// Little-endian field access on a frame's data bytes. offset + width must be
// within the 8 bytes.
// data[offset] | (data[offset + 1] << 8)  (main.c:237-240)
[[nodiscard]] std::uint16_t read_u16(const std::array<std::uint8_t, 8>& data, std::size_t offset);
// read_u16 as two's complement, returned as int in -32768..32767 (main.c:242-246)
[[nodiscard]] int read_i16(const std::array<std::uint8_t, 8>& data, std::size_t offset);
// data[offset] = low byte, data[offset + 1] = high byte (main.c:248-252)
void put_u16(std::array<std::uint8_t, 8>& data, std::size_t offset, std::uint16_t value);

// Replaces telemetry_word() (main.c:254-266): non-finite -> 0x8000;
// value < INT16_MIN + 1 -> (uint16_t)(INT16_MIN + 1) = 0x8001;
// value > INT16_MAX -> 0x7fff; else (uint16_t)(int16_t)lroundf(value).
[[nodiscard]] std::uint16_t telemetry_word(float value);

// Hall boundary angle from its 16-bit count (main.c:336, 339):
//     count * (6.283185307179586f / 65536.0f)
// count promoted to int, then converted to float for the multiply.
[[nodiscard]] float hall_angle_rad(std::uint16_t count);

// The IEEE 754 binary32 in bytes 2..5 (main.c:353-356):
// bits = read_u16(data, 2) | (read_u16(data, 4) << 16), reinterpreted as float.
[[nodiscard]] float read_binary32(const std::array<std::uint8_t, 8>& data);

// Status/acknowledgement reply (main.c:268-279), dlc 8:
// {opcode, result, state, fault, app_fault,
//  hall_state | (calibrated ? 0x80 : 0), driver_status (u16 LE)}.
// opcode is the request byte as received, which may be unknown.
[[nodiscard]] hw::CanFrame status_reply(std::uint32_t reply_id, std::uint8_t opcode, Reply result,
                                        const DriveStatus& status, AppFault app_fault);

// Telemetry reply (main.c:281-290), dlc 8:
// {0x01, temperature_valid ? (uint8_t)(temperature_half_c / 2) : 0x80,
//  telemetry_word(speed_rpm), telemetry_word(target_rpm),
//  telemetry_word(iq_a * 1000.0f)}. The division truncates toward zero.
[[nodiscard]] hw::CanFrame telemetry_reply(std::uint32_t reply_id, bool temperature_valid,
                                           std::int16_t temperature_half_c, const DriveStatus& status);

// Phase-sample reply (main.c:292-306), dlc 8. now_us is time_us_32() read
// after the status snapshot was taken. age = now_us - sample_time_us;
// fresh = state == running && cycle_count != 0 && age < 0xffff;
// {0x02, fresh ? 1 : 0, fresh ? adc_a : 0xffff, fresh ? adc_b : 0xffff,
//  fresh ? (uint16_t)age : 0xffff}.
[[nodiscard]] hw::CanFrame phase_sample_reply(std::uint32_t reply_id, const DriveStatus& status,
                                              std::uint32_t now_us);

}  // namespace finertia::can
