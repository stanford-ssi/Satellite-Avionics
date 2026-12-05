#pragma once

// A Classical CAN frame as exchanged with can2040, without the can2040
// header, so the CAN protocol and the queues compile on a host. Field
// meanings are those of struct can2040_msg (can2040.h at the pinned commit).

#include <array>
#include <cstdint>

namespace finertia::hw {

struct CanFrame {
    // 11-bit identifier, plus can2040's flag bits: bit 30 RTR, bit 31
    // extended identifier. A command is accepted only when the whole word
    // equals the command identifier, which also rejects RTR and extended
    // frames (main.c:179).
    std::uint32_t id = 0;
    // Data length code as received, 0..15. Values above 8 are rejected by
    // the receive filter (main.c:180).
    std::uint32_t dlc = 0;
    std::array<std::uint8_t, 8> data{};
};

inline constexpr std::uint32_t can_id_rtr_flag = 1u << 30;
inline constexpr std::uint32_t can_id_extended_flag = 1u << 31;

// can2040 notification, mapped by CanBus from the notify argument with exact
// equality, as main.c:173 and 179 compare it:
//   notify == CAN2040_NOTIFY_RX    -> received
//   notify == CAN2040_NOTIFY_TX    -> transmitted
//   notify == CAN2040_NOTIFY_ERROR -> error (receive overflow in can2040)
//   anything else                  -> other
enum class CanEvent : std::uint8_t { received, transmitted, error, other };

}  // namespace finertia::hw
