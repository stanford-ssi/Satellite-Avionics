// CAN bus as seen by scenarios: an external node that sends frames to the
// controller and collects the controller's transmissions.
#ifndef SIM_CANBUS_H
#define SIM_CANBUS_H

#include <stdbool.h>
#include <stdint.h>

#include "sim.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t id;        // 11-bit or 29-bit identifier plus CAN2040_ID_* flags
    uint8_t dlc;        // DLC field, 0..15 (lengths above 8 carry 8 bytes)
    uint8_t data[8];
    sim_time_t end;     // end of frame on the bus (last EOF bit)
} can_frame_t;

// Queues a frame from the external node. It enters arbitration at the first
// bus-idle instant at or after `not_before` (use sim_now() for "now").
void can_send(uint32_t id, const uint8_t *data, uint8_t dlc, sim_time_t not_before);
// Number of frames queued by the external node that have not finished.
int can_external_pending(void);
// Makes the simulated PIO raise a receive-FIFO overrun at the next instant:
// can2040 reports it as CAN2040_NOTIFY_ERROR (can2040.c, v1.7.0, line 1034).
void can_inject_rx_overrun(void);
// Frames the controller has transmitted, in bus order. Index 0 is the first
// frame since reset.
int can_tx_count(void);
const can_frame_t *can_tx_frame(int index);
// Bit time in simulated cycles for the configured bitrate (0 before start).
sim_time_t can_bit_cycles(void);
// Number of bits on the wire, including stuff bits, ACK, EOF but not the
// intermission, for a frame.
int can_frame_bits(uint32_t id, const uint8_t *data, uint8_t dlc);

#ifdef __cplusplus
}
#endif

#endif
