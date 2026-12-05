#pragma once

// DRV8311P tSPI register map and frame arithmetic. Pure: no SDK headers, no
// I/O. Values from drive.c:28-47 and the framing in drive.c:131-134, 177-185,
// 194-197 (TI SLVSK12, Table 7-9).

#include <cstdint>

namespace finertia::hw::drv8311 {

// Register addresses.
inline constexpr std::uint8_t reg_device_status = 0x00;
inline constexpr std::uint8_t reg_sync_counts = 0x0c;
inline constexpr std::uint8_t reg_fault_mode = 0x10;
inline constexpr std::uint8_t reg_fault_clear = 0x17;
inline constexpr std::uint8_t reg_period = 0x18;
inline constexpr std::uint8_t reg_duty_a = 0x19;  // duty B and C follow at 0x1a, 0x1b
inline constexpr std::uint8_t reg_phase_state = 0x1c;
inline constexpr std::uint8_t reg_pwm_control = 0x1d;
inline constexpr std::uint8_t reg_pwm_mode = 0x20;
inline constexpr std::uint8_t reg_system_control = 0x3f;

// tSPI device address field (bits 14:11 of the header word).
inline constexpr std::uint16_t device_address = 0;

// Register values and fields.
inline constexpr std::uint16_t reset_status = 1u << 7;          // DEV_STS RESET bit, allowed at wake
inline constexpr std::uint16_t parity_enable = 0x0040;          // SYS_CTRL
inline constexpr std::uint16_t write_key = 0x5000;              // SYS_CTRL write key
inline constexpr std::uint16_t pwm_measure_sync = 1u << 5;      // PWM_CTRL mode 1
inline constexpr std::uint16_t pwm_lock_to_sync = 2u << 5;      // PWM_CTRL mode 2
inline constexpr std::uint16_t pwm_enable = 1u << 10;
inline constexpr std::uint16_t all_high_z = 0x0000;             // PHASE_STATE: all outputs Hi-Z
inline constexpr std::uint16_t complementary_pwm = 0x0777;      // PHASE_STATE: all phases PWM
inline constexpr std::uint16_t fault_mode_ocp_latch = 0x0125;   // FLT_MODE written at configure (drive.c:228)
inline constexpr std::uint16_t fault_clear_command = 1;         // FLT_CLR (drive.c:246)
inline constexpr std::uint16_t pwm_mode_expected = 7;           // PWMG mode read back at wake (drive.c:220)

// The driver's internal oscillator, used to predict the SYNC count:
// nominal_counts = 20000000 / pwm_frequency_hz (drive.c:216). The measured
// count must lie in [nominal * 9 / 10, nominal * 11 / 10] (integer division).
inline constexpr std::uint32_t oscillator_hz = 20000000;

// Longest frame: one header word plus three data words (the duty registers).
inline constexpr unsigned max_data_words = 3;

// Replaces ts_word() (drive.c:131-134): value with its even-parity bit set at
// bit position parity_bit: value | (parity(value) << parity_bit), where
// parity(value) is 1 when value has an odd number of set bits. The header
// word uses parity_bit 0, data words use 15.
[[nodiscard]] std::uint16_t with_parity(std::uint16_t value, unsigned parity_bit);

// Header word (drive.c:179-182): (read << 15) | (device_address << 11) |
// (reg << 3), then with_parity(..., 0) when parity_on.
[[nodiscard]] std::uint16_t header_word(bool read, std::uint8_t reg, bool parity_on);

// Data word for a write (drive.c:184): with_parity(value, 15) when parity_on,
// else value unchanged.
[[nodiscard]] std::uint16_t data_word(std::uint16_t value, bool parity_on);

// True when a received word has odd parity over all 16 bits, i.e. the check
// __builtin_parity(word) != 0 (drive.c:194). Only meaningful when parity is on.
[[nodiscard]] bool parity_error(std::uint16_t word);

// Register value from a received data word: word & 0x7fff (drive.c:197).
// Applied whether or not parity is on, as in the C.
[[nodiscard]] std::uint16_t register_value(std::uint16_t word);

}  // namespace finertia::hw::drv8311
