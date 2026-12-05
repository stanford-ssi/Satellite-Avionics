// Host fake of hardware/i2c.h (blocking controller transfers with timeout).
//
// Each transfer takes simulated bus time (9 bit times per byte plus start
// and stop at the configured rate) and returns the SDK's result codes:
// the byte count, PICO_ERROR_GENERIC on an address NACK, or
// PICO_ERROR_TIMEOUT when the bus is held and the timeout expires.
#ifndef FAKE_HARDWARE_I2C_H
#define FAKE_HARDWARE_I2C_H

#include "pico/types.h"
#include "pico/error.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct i2c_inst i2c_inst_t;
struct i2c_inst {
    int index;
};

extern i2c_inst_t fake_i2c_inst[2];
#define i2c0 (&fake_i2c_inst[0])
#define i2c1 (&fake_i2c_inst[1])

uint i2c_init(i2c_inst_t *i2c, uint baudrate);
void i2c_deinit(i2c_inst_t *i2c);
int i2c_write_timeout_us(i2c_inst_t *i2c, uint8_t addr, const uint8_t *src, size_t len,
                         bool nostop, uint timeout_us);
int i2c_read_timeout_us(i2c_inst_t *i2c, uint8_t addr, uint8_t *dst, size_t len,
                        bool nostop, uint timeout_us);

#ifdef __cplusplus
}
#endif

#endif
