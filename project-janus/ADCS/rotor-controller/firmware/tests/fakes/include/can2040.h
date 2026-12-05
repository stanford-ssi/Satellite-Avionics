// Host fake of can2040 (https://github.com/KevinOConnor/can2040, commit
// 90515f53ce89442f1bcc3033aae222e9eb77818c, v1.7.0). The public declarations
// and constants match that header. struct can2040 keeps the library's field
// names for the setup and queue state; the bit-level PIO state is omitted.
//
// Behaviour modelled (see sim/canbus.c): a four-entry transmit queue, frames
// on a simulated Classical CAN bus with bit stuffing and arbitration, and
// notifications delivered only from can2040_pio_irq_handler(), which the
// simulated PIO0_IRQ_0 on core 1 calls.
#ifndef _CAN2040_H
#define _CAN2040_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct can2040_msg {
    uint32_t id;
    uint32_t dlc;
    union {
        uint8_t data[8];
        uint32_t data32[2];
    };
};

enum {
    CAN2040_ID_RTR = 1 << 30,
    CAN2040_ID_EFF = 1 << 31,
};

enum {
    CAN2040_NOTIFY_RX = 1 << 20,
    CAN2040_NOTIFY_TX = 1 << 21,
    CAN2040_NOTIFY_ERROR = 1 << 23,
};

struct can2040;
typedef void (*can2040_rx_cb)(struct can2040 *cd, uint32_t notify, struct can2040_msg *msg);

struct can2040_stats {
    uint32_t rx_total, tx_total;
    uint32_t tx_attempt;
    uint32_t parse_error;
};

void can2040_setup(struct can2040 *cd, uint32_t pio_num);
void can2040_callback_config(struct can2040 *cd, can2040_rx_cb rx_cb);
void can2040_start(struct can2040 *cd, uint32_t sys_clock, uint32_t bitrate, uint32_t gpio_rx,
                   uint32_t gpio_tx);
void can2040_stop(struct can2040 *cd);
void can2040_get_statistics(struct can2040 *cd, struct can2040_stats *stats);
void can2040_pio_irq_handler(struct can2040 *cd);
int can2040_check_transmit(struct can2040 *cd);
int can2040_transmit(struct can2040 *cd, struct can2040_msg *msg);

struct can2040 {
    uint32_t pio_num;
    void *pio_hw;
    uint32_t gpio_rx, gpio_tx;
    can2040_rx_cb rx_cb;
    struct can2040_stats stats;
    uint32_t tx_pull_pos, tx_push_pos;
    struct can2040_msg tx_queue[4];
};

#ifdef __cplusplus
}
#endif

#endif
