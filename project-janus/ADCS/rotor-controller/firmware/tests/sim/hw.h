// Internal interfaces between the scheduler, the fake MCU peripherals and
// the board models. Not used by firmware code.
#ifndef SIM_HW_H
#define SIM_HW_H

#include <stdbool.h>
#include <stdint.h>

#include "sim.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SIM_NEVER INT64_MAX

// ---- Fake MCU peripherals (fakes/fake_sdk.c) ------------------------------
// Earliest PWM wrap (for slices with the wrap interrupt enabled) or timer
// alarm that has not fired yet; SIM_NEVER if none.
sim_time_t mcu_next_event(void);
// Fires PWM wraps and alarms due at t and delivers core-0 interrupts.
void mcu_fire_events(sim_time_t t);
// Delivers pending core-0 interrupts allowed by PRIMASK and priority.
void mcu_core0_irq_check(void);
// Delivers the pending core-1 interrupt (PIO0_IRQ_0) if enabled there.
void mcu_core1_irq_check(void);
// Resolves deferred SPI data-register accesses and completes SPI words due.
void mcu_sync(void);
// Effective level of a pin as seen by the board: the driven level when the
// MCU drives it, otherwise the board's resistor default.
bool mcu_pin_level(unsigned pin);
// PWM output on a GPIO: true if the slice runs and the pin is muxed to PWM.
// Rising edges occur at first_rise + k * period (cycles); falling edges
// high_cycles after each rise.
bool mcu_pwm_pin_wave(unsigned pin, sim_time_t *first_rise, sim_time_t *period,
                      sim_time_t *high_cycles);
// Last three-word write to the duty registers seen on the SPI bus.
bool mcu_last_duty(uint16_t duty[3]);
uint32_t mcu_sys_hz(void);
// Start time of the most recent I2C write (-1 if none).
sim_time_t mcu_last_i2c_write(void);

// Fault injection on the MCU side.
void mcu_inject_sys_hz(uint32_t hz);
void mcu_inject_no_free_alarm(bool on);
void mcu_inject_spi_stall(sim_time_t from, sim_time_t until);
void mcu_inject_adc_stuck(int channel, int raw);       // raw < 0 clears
void mcu_inject_adc_never_ready(sim_time_t from, sim_time_t until);
void mcu_inject_adc_error(sim_time_t from, sim_time_t until);
// Restricts the two timed ADC injections above to one channel (-1: all).
void mcu_inject_adc_channel(int channel);
void mcu_inject_pwm_isr_latency(sim_time_t cycles);
void mcu_inject_pwm_irq_blocked(sim_time_t from, sim_time_t until);

// ---- Board models (sim/plant.c) -------------------------------------------
void board_init(void);
// Integrates the motor and bridge up to t (no-op if already there).
void plant_advance(sim_time_t t);
// Pin inputs from the board.
bool board_input_level(unsigned pin, bool *driven);
// Analog voltage on an ADC input (0 = GPIO26 ...), volts, at the current time.
double board_adc_volts(unsigned channel);
// Notifications of MCU output changes relevant to the board.
void board_pin_changed(unsigned pin, bool level);
// SPI word exchange with the DRV8311 (only while its chip select is low).
uint16_t board_spi_word(uint16_t mosi, bool format_ok);
void board_spi_cs(bool level, bool word_in_progress);

// Observation helpers for traces and checks.
typedef struct {
    double rpm;          // mechanical speed
    double theta_e;      // electrical angle of rotor flux, rad, [0, 2pi)
    double ia, ib, ic;   // phase currents into the motor, A
    double iq, id;       // amplitude-invariant dq currents on the true angle, A
    double torque_nm;    // electromagnetic torque
    bool bridge_driving; // any phase driven by the bridge
    int nsleep;          // effective nSLEEP level
} plant_obs_t;
void plant_observe(plant_obs_t *o);
// Largest |phase current| since the previous call, A.
double plant_take_peak_current(void);
// DRV8311 measured sync period register (0 if never measured).
unsigned drv_sync_counts(void);

// ---- TMP100 on I2C (sim/plant.c) ------------------------------------------
// Returns 1 if the address is acknowledged, 0 for NACK, -1 if the bus is held.
int tmp100_write(uint8_t addr, const uint8_t *data, unsigned len);
int tmp100_read(uint8_t addr, uint8_t *data, unsigned len);

// ---- CAN bus (sim/canbus.c) -----------------------------------------------
sim_time_t canbus_next_event(void);
void canbus_fire(sim_time_t t);
bool canbus_irq_pending(void);

// ---- Firmware-facing DUT callbacks (dut/dut.h) are declared there. --------

#ifdef __cplusplus
}
#endif

#endif
