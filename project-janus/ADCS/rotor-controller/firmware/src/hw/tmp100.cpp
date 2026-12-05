#include "hw/tmp100.h"

#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "hw/board_pins.h"

namespace finertia::hw {

void Tmp100::init_bus()
{
    i2c_init(i2c0, i2c_baud_hz);
    gpio_set_function(pins::temp_sda, GPIO_FUNC_I2C);
    gpio_set_function(pins::temp_scl, GPIO_FUNC_I2C);
}

bool Tmp100::write_configuration()
{
    // Pointer register 1 (configuration), value 0: continuous conversion,
    // 9-bit (0.5 C) resolution.
    const std::uint8_t config[] = {1, 0};
    return i2c_write_timeout_us(i2c0, address, config, sizeof(config), false, bus_timeout_us) ==
           static_cast<int>(sizeof(config));
}

bool Tmp100::read_temperature(std::array<std::uint8_t, 2>& data)
{
    // Pointer register 0 (temperature), then a repeated start and a 2-byte
    // read. The read is skipped if the pointer write fails.
    const std::uint8_t reg = 0;
    return i2c_write_timeout_us(i2c0, address, &reg, 1, true, bus_timeout_us) == 1 &&
           i2c_read_timeout_us(i2c0, address, data.data(), data.size(), false, bus_timeout_us) ==
               static_cast<int>(data.size());
}

void Tmp100::reset_bus()
{
    // Reset the controller state after a timeout during a repeated start.
    i2c_deinit(i2c0);
    i2c_init(i2c0, i2c_baud_hz);
}

}  // namespace finertia::hw
