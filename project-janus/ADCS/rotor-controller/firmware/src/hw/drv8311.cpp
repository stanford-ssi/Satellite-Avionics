#include "hw/drv8311.h"

#include <array>
#include <cstddef>

#include "control/drive_config.h"
#include "hardware/gpio.h"
#include "hardware/spi.h"
#include "hardware/timer.h"
#include "hw/board_pins.h"
#include "hw/drv8311_protocol.h"
#include "pico/stdlib.h"

namespace finertia::hw {

void Drv8311::init_bus()
{
    gpio_init(pins::spi_cs);
    gpio_put(pins::spi_cs, true);
    gpio_set_dir(pins::spi_cs, GPIO_OUT);
    setup_spi();
    gpio_set_function(pins::spi_rx, GPIO_FUNC_SPI);
    gpio_set_function(pins::spi_sck, GPIO_FUNC_SPI);
    gpio_set_function(pins::spi_tx, GPIO_FUNC_SPI);
}

void Drv8311::reset_bus_if_required()
{
    if (spi_requires_reset_.load(std::memory_order_relaxed)) {
        spi_deinit(spi0);
        setup_spi();
    }
}

bool Drv8311::configure(float& pwm_reference_counts)
{
    std::uint16_t value = 0;
    const unsigned nominal_counts = drv8311::oscillator_hz / config::pwm_frequency_hz;
    parity_enabled_ = false;
    // RESET may be set until FLT_CLR. Any other status at wake is a fault.
    if (!read_register(drv8311::reg_device_status, value) || (value & ~drv8311::reset_status) ||
        !read_register(drv8311::reg_pwm_mode, value) || value != drv8311::pwm_mode_expected ||
        !write_register(drv8311::reg_phase_state, drv8311::all_high_z) ||
        !write_register(drv8311::reg_system_control,
                        static_cast<std::uint16_t>(drv8311::write_key | drv8311::parity_enable))) {
        return false;
    }

    parity_enabled_ = true;
    if (!read_register(drv8311::reg_system_control, value) || value != drv8311::parity_enable ||
        !write_register(drv8311::reg_fault_mode, drv8311::fault_mode_ocp_latch) ||
        !write_register(drv8311::reg_period, static_cast<std::uint16_t>(nominal_counts / 2)) ||
        !write_register(drv8311::reg_pwm_control,
                        static_cast<std::uint16_t>(drv8311::pwm_measure_sync | drv8311::pwm_enable))) {
        return false;
    }

    // Mode 1 reports the driver's oscillator counts per reference period.
    // Mode 2 uses the external period and resets the up/down counter on each
    // reference edge. TI specifies mode 6 only for a 20 kHz reference.
    ::sleep_us(config::sync_measure_us);
    if (!read_register(drv8311::reg_sync_counts, value) ||
        value < nominal_counts * 9 / 10 || value > nominal_counts * 11 / 10) {
        return false;
    }
    pwm_reference_counts = 0.5f * value;

    const std::uint16_t pwm_control =
        static_cast<std::uint16_t>(drv8311::pwm_lock_to_sync | drv8311::pwm_enable);
    return write_register(drv8311::reg_pwm_control, pwm_control) &&
           write_register(drv8311::reg_fault_clear, drv8311::fault_clear_command) &&
           read_register(drv8311::reg_pwm_control, value) && value == pwm_control &&
           read_register(drv8311::reg_phase_state, value) && value == drv8311::all_high_z;
}

bool Drv8311::read_register(std::uint8_t reg, std::uint16_t& value)
{
    // A one-word read stores its result only when the frame and parity are
    // good, so value is written only on success.
    return transfer(true, reg, {}, std::span<std::uint16_t>(&value, 1));
}

bool Drv8311::write_register(std::uint8_t reg, std::uint16_t value)
{
    return transfer(false, reg, std::span<const std::uint16_t>(&value, 1), {});
}

bool Drv8311::write_duties(const DutyCounts& duties)
{
    return transfer(false, drv8311::reg_duty_a, duties, {});
}

bool Drv8311::read_duties(DutyCounts& duties)
{
    return transfer(true, drv8311::reg_duty_a, {}, duties);
}

void Drv8311::setup_spi()
{
    spi_init(spi0, spi_baud_hz);
    spi_set_format(spi0, 16, SPI_CPOL_0, SPI_CPHA_1, SPI_MSB_FIRST);
    spi_requires_reset_.store(false, std::memory_order_relaxed);
}

bool Drv8311::transfer(bool read, std::uint8_t reg, std::span<const std::uint16_t> values,
                       std::span<std::uint16_t> results)
{
    const std::size_t count = read ? results.size() : values.size();
    std::array<std::uint16_t, 1 + drv8311::max_data_words> tx{};
    std::array<std::uint16_t, 1 + drv8311::max_data_words> rx{};

    tx[0] = drv8311::header_word(read, reg, parity_enabled_);
    // A read sends zero data words; values is empty then.
    for (std::size_t i = 0; i < values.size(); ++i) {
        tx[i + 1] = drv8311::data_word(values[i], parity_enabled_);
    }

    // RP2350 SPI0 is Mode 1 with manually framed, MSB-first 16-bit words.
    // Consecutive words share chip select, including the three duty words.
    if (!exchange(std::span<const std::uint16_t>(tx.data(), count + 1),
                  std::span<std::uint16_t>(rx.data(), count + 1))) {
        return false;
    }
    if (read) {
        for (std::size_t i = 0; i < count; ++i) {
            if (parity_enabled_ && drv8311::parity_error(rx[i + 1])) {
                return false;
            }
            results[i] = drv8311::register_value(rx[i + 1]);
        }
    }
    return true;
}

bool Drv8311::exchange(std::span<const std::uint16_t> tx, std::span<std::uint16_t> rx)
{
    const std::size_t count = tx.size();
    std::uint32_t started = time_us_32();
    spi_hw_t* hw = spi_get_hw(spi0);
    std::size_t sent = 0;
    std::size_t received = 0;
    gpio_put(pins::spi_cs, false);
    busy_wait_at_least_cycles(cs_setup_cycles);
    while (received < count || spi_is_busy(spi0)) {
        // The maximum frame is four words, within both eight-word FIFOs.
        if (sent < count && spi_is_writable(spi0)) {
            hw->dr = tx[sent++];
        }
        if (received < count && spi_is_readable(spi0)) {
            rx[received++] = static_cast<std::uint16_t>(hw->dr);
        }
        if (time_us_32() - started >= config::ts_frame_timeout_us) {
            // nSLEEP goes low here, before the caller coasts, so a wedged
            // frame stops the bridge even if the caller is delayed.
            gpio_put(pins::driver_wake, false);
            gpio_put(pins::spi_cs, true);
            spi_requires_reset_.store(true, std::memory_order_relaxed);
            return false;
        }
    }
    busy_wait_at_least_cycles(cs_hold_cycles);
    gpio_put(pins::spi_cs, true);
    busy_wait_at_least_cycles(cs_high_cycles);
    return true;
}

}  // namespace finertia::hw
