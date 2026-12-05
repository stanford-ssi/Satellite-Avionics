// Host fake of the Pico SDK basic types used by the Finertia firmware.
#ifndef FAKE_PICO_TYPES_H
#define FAKE_PICO_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef unsigned int uint;

// The SDK uses an opaque 64-bit microsecond count unless
// PICO_OPAQUE_ABSOLUTE_TIME_T is set. The firmware treats it as a value.
typedef uint64_t absolute_time_t;

// Register access types from hardware/address_mapped.h.
typedef volatile uint32_t io_rw_32;
typedef const volatile uint32_t io_ro_32;
typedef volatile uint32_t io_wo_32;

// Writes to registers are intercepted: see fakes/fake_sdk.c.
void hw_set_bits(io_rw_32 *addr, uint32_t mask);
void hw_clear_bits(io_rw_32 *addr, uint32_t mask);

#ifdef __cplusplus
}
#endif

#endif
