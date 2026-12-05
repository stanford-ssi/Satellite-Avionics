// Board and plant controls for scenarios: motor, DRV8311P, Hall sensors,
// current-sense path and TMP100. Everything here is deterministic.
#ifndef SIM_BOARD_H
#define SIM_BOARD_H

#include <stdbool.h>
#include <stdint.h>

#include "sim.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    // Motor: Faulhaber 2610T006B as specified for this harness.
    double r_phase_ohm;          // 3.485
    double l_phase_h;            // 243e-6
    double kt_nm_per_a;          // 8.0e-3 per A of q-axis phase-peak current
    double pole_pairs;           // 2
    double inertia_kg_m2;        // 7.9 g cm^2 = 7.9e-7
    double friction_static_nm;   // 0.035e-3 (Coulomb, also used as kinetic)
    double friction_nm_per_rpm;  // 8.85e-9
    double vbus_v;               // 8.4
    // Hall sensors: sensor A high for theta_e in [offset, offset + pi),
    // B and C shifted by +2pi/3 and +4pi/3. Per-sensor errors in radians.
    double hall_offset_rad;      // pi/6
    double hall_error_rad[3];
    // Inline sense: 0.100 ohm shunt x gain 50 about a 1.65 V reference into
    // a 12-bit ADC on 3.3 V. Output limited to 0.2 V .. 3.1 V (DESIGN.md).
    double sense_v_per_a;        // 5.0
    double sense_vref_v;         // 1.65
    double sense_vmin_v, sense_vmax_v;
    double sense_offset_v[2];
    double adc_noise_v;          // Gaussian sigma; 0 disables
    uint64_t adc_noise_seed;
    // DRV8311P timing (SLVSK12 section 6.5 electrical characteristics).
    double drv_fsys_hz;          // 20 MHz nominal internal clock
    double drv_twake_s;          // 1 ms typical (3 ms maximum)
    double drv_tsleep_s;         // 100 us typical (200 us maximum)
    double drv_trst_min_s;       // 10 us
    double drv_trst_max_s;       // 65 us
    unsigned drv_address;        // AD1/AD0 strapping, 0 on Finertia
    // Duty registers load into the PWM comparators at the counter peak
    // (true, default) or at the valley (false). The data sheet does not say.
    bool drv_load_at_peak;
} board_params_t;

// Parameters may be changed by the scenario before reset (time zero).
board_params_t *board_params(void);

// Electrical angle of Hall entry boundaries in forward order and the state
// entered there, for the configured offset with no sensor error. These are
// what a correct bench commissioning would send over CAN.
void board_hall_calibration(uint8_t states[6], double entry_rad[6]);

// ---- Plant state and disturbances ------------------------------------------
void board_set_rotor(double theta_e_rad, double rpm);
void board_set_vbus(double volts);
void board_set_external_torque(double nm);
void board_block_rotor(bool blocked);
// Forces the three Hall lines to `value` (bits A, B, C); -1 releases them.
void board_force_hall(int value);
void board_set_sense_offset(int channel, double volts);

// ---- TMP100 ------------------------------------------------------------------
// TMP100_NACK_READ acknowledges writes but not reads.
typedef enum { TMP100_OK = 0, TMP100_NACK, TMP100_BUS_HELD, TMP100_NACK_READ } tmp100_mode_t;
void board_set_temperature(double celsius);
void board_set_tmp100_mode(tmp100_mode_t mode);

// ---- DRV8311 fault injection -------------------------------------------------
// DEV_STS1 bits (SLVSK12 Table 8-3).
enum {
    DRV_STS_FAULT = 1u << 0,
    DRV_STS_OT = 1u << 1,
    DRV_STS_UVP = 1u << 2,
    DRV_STS_OCP = 1u << 5,
    DRV_STS_SPI_FLT = 1u << 6,
    DRV_STS_RESET = 1u << 7,
};
// Latches status bits; nfault drives nFAULT low; hiz turns the outputs off;
// persistent bits survive CLR_FLT until drv_clear_condition().
void drv_inject_fault(uint16_t status_bits, bool nfault, bool hiz, bool persistent);
void drv_clear_condition(void);
// Overrides the value read back from a register (not what is stored).
void drv_inject_read_override(uint8_t reg, int value);  // value < 0 clears
// XORs a stored register now (single-event upset).
void drv_inject_register_upset(uint8_t reg, uint16_t xor_mask);
void drv_set_oscillator_error(double fraction);

// Frame-triggered corruption: on the nth frame (counting from arming) whose
// header matches rw (0 write, 1 read, -1 any) and reg (-1 any), XOR
// `miso_xor` into the response of data word `word` (1 = first data word) and
// `mosi_xor` into the received word; if fault_bits is set, latch that fault
// with nFAULT `fault_delay` after the frame ends; if stall is set, stop the
// MCU's SPI shifter for that long from the end of the header word.
typedef struct {
    int rw;
    int reg;
    int nth;
    int word;
    uint16_t miso_xor;
    uint16_t mosi_xor;
    uint16_t fault_bits;
    sim_time_t fault_delay;
    sim_time_t stall;
} drv_trigger_t;
void drv_arm_trigger(const drv_trigger_t *trigger);
void drv_disarm_triggers(void);

#ifdef __cplusplus
}
#endif

#endif
