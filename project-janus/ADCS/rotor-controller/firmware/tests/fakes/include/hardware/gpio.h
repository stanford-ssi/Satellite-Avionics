// Host fake of hardware/gpio.h (the subset used by the firmware).
#ifndef FAKE_HARDWARE_GPIO_H
#define FAKE_HARDWARE_GPIO_H

#include "pico/types.h"

#ifdef __cplusplus
extern "C" {
#endif

// RP2350 function select values.
enum gpio_function_rp2350 {
    GPIO_FUNC_HSTX = 0,
    GPIO_FUNC_SPI = 1,
    GPIO_FUNC_UART = 2,
    GPIO_FUNC_I2C = 3,
    GPIO_FUNC_PWM = 4,
    GPIO_FUNC_SIO = 5,
    GPIO_FUNC_PIO0 = 6,
    GPIO_FUNC_PIO1 = 7,
    GPIO_FUNC_PIO2 = 8,
    GPIO_FUNC_GPCK = 9,
    GPIO_FUNC_USB = 10,
    GPIO_FUNC_UART_AUX = 11,
    GPIO_FUNC_NULL = 0x1f,
};
typedef enum gpio_function_rp2350 gpio_function_t;

#define GPIO_OUT 1
#define GPIO_IN 0

void gpio_init(uint gpio);
void gpio_set_function(uint gpio, gpio_function_t fn);
void gpio_set_dir(uint gpio, bool out);
void gpio_set_input_enabled(uint gpio, bool enabled);
void gpio_put(uint gpio, bool value);
bool gpio_get(uint gpio);
uint32_t gpio_get_all(void);

#ifdef __cplusplus
}
#endif

#endif
