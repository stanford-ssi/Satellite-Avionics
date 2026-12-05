#pragma once

// SPI link to the DRV8311P (tSPI variant) on SPI0 with a GPIO chip select.
// Replaces setup_spi, ts_exchange, ts_transfer, read_reg, write_reg and
// configure_driver (drive.c:136-249) and the parity_enabled and
// spi_requires_reset variables (drive.c:77-78).
//
// Calling contexts: main loop (Drive::init, Drive::arm, Drive::set_speed_rpm)
// and the PWM-wrap interrupt (duty writes and periodic checks while running).
// The class is not reentrant. The two contexts never overlap because the
// interrupt uses SPI only in the running state, and the main loop uses it
// only while disarmed or armed idle. Keep that invariant.
//
// The header has no SDK includes; drv8311.cpp does.

#include <atomic>
#include <cstdint>
#include <span>

#include "control/drive_types.h"

namespace finertia::hw {

class Drv8311 {
public:
    // SPI0 clock (drive.c:138).
    static constexpr unsigned spi_baud_hz = 5000000;
    // Chip-select setup, hold and minimum high time, in CPU cycles, as
    // busy_wait_at_least_cycles() arguments (drive.c:149, 165, 167).
    static constexpr std::uint32_t cs_setup_cycles = 8;
    static constexpr std::uint32_t cs_hold_cycles = 8;
    static constexpr std::uint32_t cs_high_cycles = 100;

    constexpr Drv8311() = default;

    // drive.c:549-555, in this order:
    //   gpio_init(spi_cs); gpio_put(spi_cs, true); gpio_set_dir(spi_cs, GPIO_OUT);
    //   setup_spi();
    //   gpio_set_function(spi_rx, GPIO_FUNC_SPI);
    //   gpio_set_function(spi_sck, GPIO_FUNC_SPI);
    //   gpio_set_function(spi_tx, GPIO_FUNC_SPI);
    // Main loop, from Drive::init().
    void init_bus();

    // drive.c:705-708: if an earlier frame timed out, spi_deinit(spi0) and
    // setup_spi(). Main loop, from Drive::arm().
    void reset_bus_if_required();

    // Replaces configure_driver() (drive.c:213-249). Call with the driver
    // awake. Sequence, stopping at the first failure (short-circuit order
    // matters, each step is SPI traffic the harness sees):
    //   parity off;
    //   read DEVICE_STATUS, fail if any bit other than reset_status is set;
    //   read PWM_MODE, fail unless == pwm_mode_expected;
    //   write PHASE_STATE = all_high_z;
    //   write SYSTEM_CONTROL = write_key | parity_enable;
    //   parity on;
    //   read SYSTEM_CONTROL, fail unless == parity_enable;
    //   write FAULT_MODE = fault_mode_ocp_latch;
    //   write PERIOD = nominal_counts / 2;
    //   write PWM_CONTROL = pwm_measure_sync | pwm_enable;
    //   sleep_us(sync_measure_us);
    //   read SYNC_COUNTS, fail if < nominal*9/10 or > nominal*11/10;
    //   pwm_reference_counts = 0.5f * value;    (written here, before the
    //                                            remaining steps, as in C)
    //   write PWM_CONTROL = pwm_lock_to_sync | pwm_enable;
    //   write FAULT_CLEAR = fault_clear_command;
    //   read PWM_CONTROL, fail unless == pwm_lock_to_sync | pwm_enable;
    //   read PHASE_STATE, fail unless == all_high_z.
    // Returns true when every step succeeded. Main loop, from Drive::arm().
    [[nodiscard]] bool configure(float& pwm_reference_counts);

    // read_reg() / write_reg() (drive.c:203-211): one-word frames.
    // read_register writes value only on success.
    [[nodiscard]] bool read_register(std::uint8_t reg, std::uint16_t& value);
    [[nodiscard]] bool write_register(std::uint8_t reg, std::uint16_t value);

    // Three duty registers starting at reg_duty_a in one four-word frame
    // (drive.c:478, 782). PWM-wrap interrupt (running) or main loop
    // (preload in Drive::set_speed_rpm).
    [[nodiscard]] bool write_duties(const DutyCounts& duties);

    // Reads the three duty registers (drive.c:487, 783). On a parity error
    // the words before the bad one have already been stored, as in the C.
    [[nodiscard]] bool read_duties(DutyCounts& duties);

private:
    // spi_init(spi0, spi_baud_hz);
    // spi_set_format(spi0, 16, SPI_CPOL_0, SPI_CPHA_1, SPI_MSB_FIRST);
    // spi_requires_reset = false. (drive.c:136-141)
    void setup_spi();

    // Replaces ts_transfer() (drive.c:171-201). A frame of 1 + count words:
    // count = values.size() for a write (read == false, results empty) and
    // results.size() for a read (values empty). Builds tx[0] with
    // header_word(); for a write, tx[i+1] = data_word(values[i]); for a read
    // the data words are 0 (no parity applied). Calls exchange(). For a read,
    // for each word in order: if parity is on and parity_error(rx[i+1]),
    // return false; else results[i] = register_value(rx[i+1]).
    // count must be 1..max_data_words.
    [[nodiscard]] bool transfer(bool read, std::uint8_t reg, std::span<const std::uint16_t> values,
                                std::span<std::uint16_t> results);

    // Replaces ts_exchange() (drive.c:143-169). tx and rx have equal size
    // (at most four words, which fits both eight-word FIFOs). Exactly:
    //   started = time_us_32(); hw = spi_get_hw(spi0);
    //   gpio_put(spi_cs, false); busy_wait_at_least_cycles(cs_setup_cycles);
    //   while (received < count || spi_is_busy(spi0)) {
    //       if (sent < count && spi_is_writable(spi0)) hw->dr = tx[sent++];
    //       if (received < count && spi_is_readable(spi0)) rx[received++] = hw->dr;
    //       if (time_us_32() - started >= ts_frame_timeout_us) {
    //           gpio_put(driver_wake, false); gpio_put(spi_cs, true);
    //           spi_requires_reset = true; return false;
    //       }
    //   }
    //   busy_wait_at_least_cycles(cs_hold_cycles); gpio_put(spi_cs, true);
    //   busy_wait_at_least_cycles(cs_high_cycles); return true;
    // The timeout drives nSLEEP low here, directly, before the caller
    // coasts; keep both. The hw->dr accesses are the C's direct register
    // accesses and must stay.
    [[nodiscard]] bool exchange(std::span<const std::uint16_t> tx, std::span<std::uint16_t> rx);

    // Written only by configure() (main loop, disarmed); read by transfer()
    // in both contexts.
    bool parity_enabled_ = false;
    // Set by exchange() on timeout (either context), cleared by setup_spi()
    // (main loop), read by reset_bus_if_required() (main loop). Atomic in
    // place of the C's volatile.
    std::atomic<bool> spi_requires_reset_{false};
};

}  // namespace finertia::hw
