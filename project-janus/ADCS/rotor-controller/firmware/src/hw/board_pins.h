#pragma once

// RP2350A pin and peripheral assignments of the Finertia Mk 1.1 board, as
// used by src/drive.c:23-26 and src/main.c:22-29. No SDK headers.

namespace finertia::hw::pins {

inline constexpr unsigned can_tx = 2;         // PIO0 CAN TX, held recessive (high) at boot
inline constexpr unsigned can_rx = 3;         // PIO0 CAN RX
inline constexpr unsigned temp_sda = 4;       // I2C0 SDA to TMP100
inline constexpr unsigned temp_scl = 5;       // I2C0 SCL to TMP100
inline constexpr unsigned watchdog = 6;       // external watchdog input, toggled by the main loop
inline constexpr unsigned hall_a = 10;        // Hall A, B, C on GP10, GP11, GP12
inline constexpr unsigned hall_count = 3;
inline constexpr unsigned spi_rx = 16;        // SPI0 RX from DRV8311 SDO
inline constexpr unsigned spi_cs = 17;        // DRV8311 nSCS, driven as a GPIO
inline constexpr unsigned spi_sck = 18;       // SPI0 SCK
inline constexpr unsigned spi_tx = 19;        // SPI0 TX to DRV8311 SDI
inline constexpr unsigned driver_sync = 20;   // PWM sync reference to DRV8311 (slice 2 A)
inline constexpr unsigned driver_wake = 21;   // DRV8311 nSLEEP; main.c calls it PIN_BRIDGE_SLEEP_N
inline constexpr unsigned driver_fault = 22;  // DRV8311 nFAULT input, high = no fault
inline constexpr unsigned sense_a = 26;       // ADC0, phase A current amplifier
inline constexpr unsigned sense_b = 27;       // ADC1, phase B current amplifier

// ADC input numbers for sense_a and sense_b (drive.c:337, 668).
inline constexpr unsigned adc_channel_a = 0;
inline constexpr unsigned adc_channel_b = 1;

}  // namespace finertia::hw::pins
