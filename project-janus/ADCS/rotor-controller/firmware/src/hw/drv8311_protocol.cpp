#include "hw/drv8311_protocol.h"

namespace finertia::hw::drv8311 {

std::uint16_t with_parity(std::uint16_t value, unsigned parity_bit)
{
    // __builtin_parity is 1 for an odd number of set bits, so setting it
    // makes the whole word even.
    return static_cast<std::uint16_t>(
        value | (static_cast<unsigned>(__builtin_parity(static_cast<unsigned>(value))) << parity_bit));
}

std::uint16_t header_word(bool read, std::uint8_t reg, bool parity_on)
{
    // SLVSK12 Table 7-9: 15 R/W, 14:11 device address, 10:3 register, 0 parity.
    std::uint16_t word = static_cast<std::uint16_t>((static_cast<unsigned>(read) << 15) |
                                                    (device_address << 11) | (reg << 3));
    if (parity_on) {
        word = with_parity(word, 0);
    }
    return word;
}

std::uint16_t data_word(std::uint16_t value, bool parity_on)
{
    return parity_on ? with_parity(value, 15) : value;
}

bool parity_error(std::uint16_t word)
{
    return __builtin_parity(static_cast<unsigned>(word)) != 0;
}

std::uint16_t register_value(std::uint16_t word)
{
    return static_cast<std::uint16_t>(word & 0x7fffu);
}

}  // namespace finertia::hw::drv8311
