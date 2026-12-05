// Host fake of hardware/spi.h and the PL022 data register.
//
// The firmware drives the data register directly (hw->dr = x; x = hw->dr).
// A C struct field cannot trap accesses, so the fake resolves them lazily:
// spi_is_writable() parks a sentinel in DR and the next fake call that sees
// DR changed treats it as a write; spi_is_readable() loads DR with the head
// of the receive FIFO and the next fake call pops it. This matches code that
// reads or writes DR immediately after the corresponding status test, which
// is what the Finertia firmware does. Every fake entry point resolves
// pending DR accesses first.
//
// Each 16-bit word takes 16 SCK periods. When code polls spi_is_readable()
// or spi_is_busy() while a word is on the wire, simulated time advances to
// the end of that word, as a CPU spinning on the status register would.
#ifndef FAKE_HARDWARE_SPI_H
#define FAKE_HARDWARE_SPI_H

#include "pico/types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    io_rw_32 cr0;
    io_rw_32 cr1;
    io_rw_32 dr;
    io_ro_32 sr;
    io_rw_32 cpsr;
    io_rw_32 imsc;
    io_ro_32 ris;
    io_ro_32 mis;
    io_wo_32 icr;
    io_rw_32 dmacr;
} spi_hw_t;

typedef struct spi_inst spi_inst_t;

extern spi_hw_t fake_spi_hw[2];
#define spi0 ((spi_inst_t *)&fake_spi_hw[0])
#define spi1 ((spi_inst_t *)&fake_spi_hw[1])

typedef enum { SPI_CPHA_0 = 0, SPI_CPHA_1 = 1 } spi_cpha_t;
typedef enum { SPI_CPOL_0 = 0, SPI_CPOL_1 = 1 } spi_cpol_t;
typedef enum { SPI_LSB_FIRST = 0, SPI_MSB_FIRST = 1 } spi_order_t;

static inline spi_hw_t *spi_get_hw(spi_inst_t *spi) { return (spi_hw_t *)spi; }

uint spi_init(spi_inst_t *spi, uint baudrate);
void spi_deinit(spi_inst_t *spi);
void spi_set_format(spi_inst_t *spi, uint data_bits, spi_cpol_t cpol, spi_cpha_t cpha,
                    spi_order_t order);
bool spi_is_writable(const spi_inst_t *spi);
bool spi_is_readable(const spi_inst_t *spi);
bool spi_is_busy(const spi_inst_t *spi);

#ifdef __cplusplus
}
#endif

#endif
