// Classical CAN bus with two nodes (the controller through the fake
// can2040, and an external node driven by the scenario), and the host fake
// of the can2040 v1.7.0 API.
//
// Bus model: frames are serialised with CRC-15 and bit stuffing to obtain
// their exact length; arbitration picks the lowest identifier among frames
// waiting at a bus-idle instant (standard before extended for equal base
// identifier, data before remote). A frame ends after its 7-bit EOF; the bus
// is idle again after the 3-bit intermission. The external node always
// acknowledges. Error frames and bus errors are not modelled.
//
// can2040 behaviour reproduced: a four-entry transmit queue
// (can2040_transmit returns -1 when full); notifications are delivered only
// from can2040_pio_irq_handler(), one callback per completed frame, with
// CAN2040_NOTIFY_RX for frames from other nodes and CAN2040_NOTIFY_TX for the
// node's own frames; the raw 4-bit DLC is reported. ASSUMPTION: the
// notification is raised at the end of EOF (can2040 reports after the frame
// is confirmed; the exact bit within EOF is not modelled).
#include "canbus.h"

#include <stdio.h>
#include <string.h>

#include "can2040.h"
#include "hw.h"
#include "sim.h"

#define EXT_QUEUE 256
#define TX_LOG 4096
#define NOTIFY_QUEUE 64

typedef struct {
    can_frame_t f;
    sim_time_t ready;
    bool from_dut;
} pending_t;

static struct {
    struct can2040 *dev;   // controller instance once started
    bool started;
    uint32_t bitrate;
    pending_t ext[EXT_QUEUE];
    int ext_head, ext_count;
    // Frame on the wire
    bool busy;
    pending_t wire;
    sim_time_t wire_end;
    sim_time_t idle_at;
    // Notifications waiting for the PIO IRQ handler
    struct {
        uint32_t notify;
        struct can2040_msg msg;
    } nq[NOTIFY_QUEUE];
    int nq_head, nq_count;
    bool overrun_request;
    can_frame_t txlog[TX_LOG];
    int txlog_count;
    sim_time_t dut_ready;  // time the controller's queue head became ready
} bus = {.bitrate = 500000};

sim_time_t can_bit_cycles(void) { return SIM_SYS_HZ / bus.bitrate; }

// ---- Frame serialisation ------------------------------------------------------

static int stuffed_frame_bits(const uint8_t *bits, int n)
{
    // Bits from SOF to the end of the CRC sequence are stuffed: after five
    // equal bits a complementary bit is inserted.
    int out = 0, run = 0, last = -1;
    for (int i = 0; i < n; ++i) {
        int b = bits[i];
        ++out;
        if (b == last) {
            ++run;
        } else {
            run = 1;
            last = b;
        }
        if (run == 5) {
            ++out;  // stuff bit
            last = !b;
            run = 1;
        }
    }
    return out;
}

int can_frame_bits(uint32_t id, const uint8_t *data, uint8_t dlc)
{
    uint8_t bits[160];
    int n = 0;
    bool ext = id & CAN2040_ID_EFF;
    bool rtr = id & CAN2040_ID_RTR;
    uint32_t raw = id & 0x1fffffffu;
#define PUT(v) (bits[n++] = (uint8_t)((v) ? 1 : 0))
    PUT(0);  // SOF
    if (ext) {
        for (int i = 28; i >= 18; --i) {
            PUT((raw >> i) & 1u);
        }
        PUT(1);  // SRR
        PUT(1);  // IDE
        for (int i = 17; i >= 0; --i) {
            PUT((raw >> i) & 1u);
        }
        PUT(rtr);
        PUT(0);  // r1
        PUT(0);  // r0
    } else {
        for (int i = 10; i >= 0; --i) {
            PUT((raw >> i) & 1u);
        }
        PUT(rtr);
        PUT(0);  // IDE
        PUT(0);  // r0
    }
    for (int i = 3; i >= 0; --i) {
        PUT((dlc >> i) & 1u);
    }
    int len = rtr ? 0 : (dlc > 8 ? 8 : dlc);
    for (int k = 0; k < len; ++k) {
        for (int i = 7; i >= 0; --i) {
            PUT((data[k] >> i) & 1u);
        }
    }
    // CRC-15, polynomial 0x4599, over SOF..data.
    uint16_t crc = 0;
    for (int i = 0; i < n; ++i) {
        int next = bits[i] ^ ((crc >> 14) & 1);
        crc = (uint16_t)((crc << 1) & 0x7fff);
        if (next) {
            crc ^= 0x4599;
        }
    }
    for (int i = 14; i >= 0; --i) {
        PUT((crc >> i) & 1u);
    }
#undef PUT
    // + CRC delimiter, ACK slot, ACK delimiter, 7 EOF.
    return stuffed_frame_bits(bits, n) + 1 + 1 + 1 + 7;
}

static void format_frame(char *out, size_t size, const can_frame_t *f)
{
    int k = snprintf(out, size, "id=%s%03x%s dlc=%u data=", (f->id & CAN2040_ID_EFF) ? "x" : "",
                     f->id & 0x1fffffffu, (f->id & CAN2040_ID_RTR) ? " rtr" : "", f->dlc);
    int len = (f->id & CAN2040_ID_RTR) ? 0 : (f->dlc > 8 ? 8 : f->dlc);
    for (int i = 0; i < len && k < (int)size - 3; ++i) {
        k += snprintf(out + k, size - (size_t)k, "%02x", f->data[i]);
    }
    if (len == 0) {
        snprintf(out + k, size - (size_t)k, "-");
    }
}

// ---- Arbitration ------------------------------------------------------------------

// Arbitration field as a comparable key: smaller wins.
static uint64_t arb_key(uint32_t id)
{
    uint32_t raw = id & 0x1fffffffu;
    bool ext = id & CAN2040_ID_EFF;
    bool rtr = id & CAN2040_ID_RTR;
    uint64_t base = ext ? raw >> 18 : raw;
    uint64_t key = base << 32;
    // Standard data < standard remote ~ extended (SRR recessive) ...
    if (ext) {
        key |= 1ull << 31;  // IDE recessive loses against a standard frame
        key |= (uint64_t)(raw & 0x3ffffu) << 1;
        key |= rtr ? 1u : 0u;
    } else {
        key |= rtr ? (1ull << 30) : 0;
    }
    return key;
}

static bool dut_has_frame(void)
{
    return bus.started && bus.dev && bus.dev->tx_push_pos != bus.dev->tx_pull_pos;
}

static int ext_index(int k) { return (bus.ext_head + k) % EXT_QUEUE; }

// Earliest time at which a waiting frame could start.
static sim_time_t waiting_ready(void)
{
    sim_time_t t = SIM_NEVER;
    if (bus.ext_count > 0 && bus.ext[ext_index(0)].ready < t) {
        t = bus.ext[ext_index(0)].ready;
    }
    if (dut_has_frame() && bus.dut_ready < t) {
        t = bus.dut_ready;
    }
    return t;
}

static void notify(uint32_t what, const struct can2040_msg *msg)
{
    if (bus.nq_count >= NOTIFY_QUEUE) {
        sim_fatal("can2040 notification queue overflow in the model");
    }
    int i = (bus.nq_head + bus.nq_count) % NOTIFY_QUEUE;
    bus.nq[i].notify = what;
    bus.nq[i].msg = *msg;
    ++bus.nq_count;
}

static void start_frame(sim_time_t t)
{
    bool ext_ok = bus.ext_count > 0 && bus.ext[ext_index(0)].ready <= t;
    bool dut_ok = dut_has_frame() && bus.dut_ready <= t;
    if (!ext_ok && !dut_ok) {
        return;
    }
    pending_t p;
    if (dut_ok) {
        const struct can2040_msg *m = &bus.dev->tx_queue[bus.dev->tx_pull_pos % 4];
        p.f.id = m->id;
        p.f.dlc = (uint8_t)(m->dlc & 0x0f);
        memcpy(p.f.data, m->data, 8);
        p.from_dut = true;
        p.ready = bus.dut_ready;
    }
    if (ext_ok && (!dut_ok || arb_key(bus.ext[ext_index(0)].f.id) < arb_key(p.f.id))) {
        p = bus.ext[ext_index(0)];
        p.from_dut = false;
        bus.ext_head = (bus.ext_head + 1) % EXT_QUEUE;
        --bus.ext_count;
    } else if (dut_ok) {
        bus.dev->stats.tx_attempt++;
    }
    bus.busy = true;
    bus.wire = p;
    bus.wire_end = t + (sim_time_t)can_frame_bits(p.f.id, p.f.data, p.f.dlc) * can_bit_cycles();
}

static void finish_frame(void)
{
    bus.busy = false;
    bus.idle_at = bus.wire_end + 3 * can_bit_cycles();
    can_frame_t f = bus.wire.f;
    f.end = bus.wire_end;
    char text[96];
    format_frame(text, sizeof(text), &f);
    struct can2040_msg msg = {.id = f.id, .dlc = f.dlc};
    memcpy(msg.data, f.data, 8);
    if (bus.wire.from_dut) {
        sim_note("can wire tx %s", text);
        if (bus.txlog_count < TX_LOG) {
            bus.txlog[bus.txlog_count++] = f;
        }
        // The frame left the queue; can2040 then reports it.
        bus.dev->tx_pull_pos++;
        bus.dev->stats.tx_total++;
        bus.dut_ready = bus.wire_end;
        notify(CAN2040_NOTIFY_TX, &msg);
    } else {
        sim_note("can wire rx %s", text);
        if (bus.started) {
            bus.dev->stats.rx_total++;
            notify(CAN2040_NOTIFY_RX, &msg);
        }
    }
}

sim_time_t canbus_next_event(void)
{
    if (bus.overrun_request) {
        return sim_now();
    }
    if (bus.busy) {
        return bus.wire_end;
    }
    sim_time_t r = waiting_ready();
    if (r == SIM_NEVER) {
        return SIM_NEVER;
    }
    return r > bus.idle_at ? r : bus.idle_at;
}

void canbus_fire(sim_time_t t)
{
    if (bus.overrun_request) {
        bus.overrun_request = false;
        if (bus.started) {
            struct can2040_msg zero = {0};
            sim_note("can pio rx fifo overrun (injected)");
            notify(CAN2040_NOTIFY_ERROR, &zero);
        }
    }
    if (bus.busy && bus.wire_end <= t) {
        finish_frame();
    }
    if (!bus.busy && t >= bus.idle_at) {
        start_frame(t);
    }
    mcu_core1_irq_check();
}

bool canbus_irq_pending(void) { return bus.nq_count > 0; }

// ---- Scenario side -------------------------------------------------------------------

void can_send(uint32_t id, const uint8_t *data, uint8_t dlc, sim_time_t not_before)
{
    if (bus.ext_count >= EXT_QUEUE) {
        sim_fatal("external CAN queue full");
    }
    pending_t *p = &bus.ext[ext_index(bus.ext_count)];
    memset(p, 0, sizeof(*p));
    p->f.id = id;
    p->f.dlc = dlc & 0x0f;
    int len = dlc > 8 ? 8 : dlc;
    if (data && len) {
        memcpy(p->f.data, data, (size_t)len);
    }
    p->ready = not_before > sim_now() ? not_before : sim_now();
    ++bus.ext_count;
}

int can_external_pending(void) { return bus.ext_count + ((bus.busy && !bus.wire.from_dut) ? 1 : 0); }

void can_inject_rx_overrun(void) { bus.overrun_request = true; }

int can_tx_count(void) { return bus.txlog_count; }

const can_frame_t *can_tx_frame(int index)
{
    return index >= 0 && index < bus.txlog_count ? &bus.txlog[index] : NULL;
}

// ---- can2040 API --------------------------------------------------------------------

void can2040_setup(struct can2040 *cd, uint32_t pio_num)
{
    mcu_sync();
    memset(cd, 0, sizeof(*cd));
    cd->pio_num = pio_num;
    sim_effect("can2040 setup pio=%u", pio_num);
}

void can2040_callback_config(struct can2040 *cd, can2040_rx_cb rx_cb)
{
    mcu_sync();
    cd->rx_cb = rx_cb;
    sim_effect("can2040 callback");
}

void can2040_start(struct can2040 *cd, uint32_t sys_clock, uint32_t bitrate, uint32_t gpio_rx,
                   uint32_t gpio_tx)
{
    mcu_sync();
    cd->gpio_rx = gpio_rx;
    cd->gpio_tx = gpio_tx;
    bus.dev = cd;
    bus.started = true;
    bus.bitrate = bitrate;
    if (bus.idle_at < sim_now()) {
        // The receiver needs 11 recessive bits before it joins the bus.
        bus.idle_at = sim_now() + 11 * can_bit_cycles();
    }
    sim_effect("can2040 start sys=%u bitrate=%u rx=%u tx=%u", sys_clock, bitrate, gpio_rx,
               gpio_tx);
}

void can2040_stop(struct can2040 *cd)
{
    mcu_sync();
    (void)cd;
    bus.started = false;
    sim_effect("can2040 stop");
}

void can2040_get_statistics(struct can2040 *cd, struct can2040_stats *stats)
{
    mcu_sync();
    *stats = cd->stats;
}

void can2040_pio_irq_handler(struct can2040 *cd)
{
    mcu_sync();
    while (bus.nq_count > 0) {
        uint32_t what = bus.nq[bus.nq_head].notify;
        struct can2040_msg msg = bus.nq[bus.nq_head].msg;
        bus.nq_head = (bus.nq_head + 1) % NOTIFY_QUEUE;
        --bus.nq_count;
        if (cd->rx_cb) {
            cd->rx_cb(cd, what, &msg);
        }
    }
}

int can2040_check_transmit(struct can2040 *cd)
{
    mcu_sync();
    return 4 - (int)(cd->tx_push_pos - cd->tx_pull_pos);
}

int can2040_transmit(struct can2040 *cd, struct can2040_msg *msg)
{
    mcu_sync();
    char text[96];
    can_frame_t f = {.id = msg->id, .dlc = (uint8_t)(msg->dlc > 8 ? 8 : msg->dlc)};
    memcpy(f.data, msg->data, 8);
    format_frame(text, sizeof(text), &f);
    if (cd->tx_push_pos - cd->tx_pull_pos >= 4) {
        sim_effect("can2040 transmit %s -> -1", text);
        return -1;
    }
    if (cd->tx_push_pos == cd->tx_pull_pos) {
        bus.dut_ready = sim_now();
    }
    struct can2040_msg *slot = &cd->tx_queue[cd->tx_push_pos % 4];
    slot->id = msg->id;
    slot->dlc = msg->dlc > 8 ? 8 : msg->dlc;
    memcpy(slot->data, msg->data, 8);
    cd->tx_push_pos++;
    sim_effect("can2040 transmit %s -> 0", text);
    return 0;
}
