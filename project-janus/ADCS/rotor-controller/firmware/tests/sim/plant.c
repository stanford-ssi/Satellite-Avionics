// Board model: DRV8311P bridge (tSPI), three-phase PMSM, Hall sensors,
// inline current sense and TMP100.
//
// Sources: TI DRV8311-Q1 data sheet SLVSK12 (October 2025): tSPI frame
// format and parity (section 7.5.1.1, Table 7-9, Figure 7-36), PWM generation
// and PWM_SYNC modes (Figures 7-8 and 7-11), register map (section 8),
// tWAKE/tSLEEP/tRST (section 6.5). Motor data as specified for this harness.
// Assumptions that the data sheet leaves open are marked ASSUMPTION.
#include "board.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "hw.h"
#include "sim.h"

#define TWO_PI 6.283185307179586
#define PIN_HALL_A 10
#define PIN_NSLEEP 21
#define PIN_NFAULT 22
#define PIN_CAN_RX 3

static board_params_t P = {
    .r_phase_ohm = 3.485,
    .l_phase_h = 243e-6,
    .kt_nm_per_a = 8.0e-3,
    .pole_pairs = 2.0,
    .inertia_kg_m2 = 7.9e-7,
    .friction_static_nm = 0.035e-3,
    .friction_nm_per_rpm = 8.85e-9,
    .vbus_v = 8.4,
    .hall_offset_rad = TWO_PI / 12.0,
    .sense_v_per_a = 5.0,
    .sense_vref_v = 1.65,
    .sense_vmin_v = 0.2,
    .sense_vmax_v = 3.1,
    .adc_noise_seed = 1,
    .drv_fsys_hz = 20e6,
    .drv_twake_s = 1e-3,
    .drv_tsleep_s = 100e-6,
    .drv_trst_min_s = 10e-6,
    .drv_trst_max_s = 65e-6,
    .drv_address = 0,
    .drv_load_at_peak = true,
};

board_params_t *board_params(void) { return &P; }

static double wrap2pi(double a)
{
    a = fmod(a, TWO_PI);
    return a < 0.0 ? a + TWO_PI : a;
}

static double now_s(void) { return sim_cycles_to_s(sim_now()); }

// ============================================================================
// DRV8311P
// ============================================================================

enum { PWR_OFF, PWR_WAKING, PWR_ON };

#define MAX_TRIGGERS 8
#define MAX_SCHEDULED 8

typedef struct {
    drv_trigger_t t;
    int count;
    bool done;
} trigger_slot_t;

static struct {
    int pwr;
    bool nsleep;
    double fall_t;      // last nSLEEP falling edge
    double wake_done;   // end of tWAKE
    uint16_t reg[64];
    bool pen;           // SPI_PEN
    uint16_t dev_sts;   // DEV_STS1 latched bits
    uint16_t sys_sts;   // SYS_STS latched bits
    bool nfault_latched;
    bool fault_hiz;
    // Conditions that persist through CLR_FLT and re-latch at wake.
    uint16_t cond_bits;
    bool cond_nfault, cond_hiz;
    // Frame state
    bool cs_low;
    int word;
    bool rw, selected, write_blocked;
    uint8_t rptr, wptr;
    drv_trigger_t trig_frame;  // trigger matched by the current frame
    bool active_on;
    // PWM
    uint16_t active[3];
    double last_load;
    double pwm_en_t;
    double mode1_t;
    double osc_error;
    int read_override[64];
    trigger_slot_t triggers[MAX_TRIGGERS];
    int ntriggers;
    struct {
        double t;
        uint16_t bits;
        bool hiz;
    } scheduled[MAX_SCHEDULED];
    int nscheduled;
} drv;

static double drv_fsys(void) { return P.drv_fsys_hz * (1.0 + drv.osc_error); }

static void drv_reset_registers(void)
{
    memset(drv.reg, 0, sizeof(drv.reg));
    drv.reg[0x10] = 0x0115;
    drv.reg[0x12] = 0x0515;
    drv.reg[0x13] = 0x0030;
    drv.reg[0x16] = 0x0003;
    drv.reg[0x1c] = 0x0777;
    drv.reg[0x20] = 0x0007;
    drv.reg[0x23] = 0x0008;
    drv.pen = false;
    drv.dev_sts = DRV_STS_RESET;
    drv.sys_sts = 0;
    drv.nfault_latched = false;
    drv.fault_hiz = false;
    drv.rptr = drv.wptr = 0;
    memset(drv.active, 0, sizeof(drv.active));
    drv.last_load = -1.0;
}

static void drv_apply_conditions(void)
{
    if (drv.cond_bits) {
        drv.dev_sts |= drv.cond_bits | DRV_STS_FAULT;
        drv.nfault_latched |= drv.cond_nfault;
        drv.fault_hiz |= drv.cond_hiz;
    }
}

static void drv_go_off(double t)
{
    (void)t;
    drv.pwr = PWR_OFF;
    drv_reset_registers();
    drv.cs_low = false;
    sim_note("drv sleep: outputs off, registers reset");
}

static void drv_update(double t)
{
    if (!drv.nsleep && drv.pwr != PWR_OFF && t >= drv.fall_t + P.drv_tsleep_s) {
        drv_go_off(drv.fall_t + P.drv_tsleep_s);
    }
    if (drv.pwr == PWR_WAKING && t >= drv.wake_done) {
        drv.pwr = PWR_ON;
        sim_note("drv ready");
    }
    for (int i = 0; i < drv.nscheduled;) {
        if (drv.scheduled[i].t <= t) {
            if (drv.pwr == PWR_ON) {
                drv.dev_sts |= drv.scheduled[i].bits | DRV_STS_FAULT;
                drv.nfault_latched = true;
                drv.fault_hiz |= drv.scheduled[i].hiz;
                sim_note("drv fault latched 0x%04x (triggered)", drv.scheduled[i].bits);
            }
            drv.scheduled[i] = drv.scheduled[--drv.nscheduled];
        } else {
            ++i;
        }
    }
}

static bool drv_powering_down(double t)
{
    return !drv.nsleep && drv.pwr != PWR_OFF && t - drv.fall_t > P.drv_trst_max_s;
}

static bool drv_spi_ready(double t)
{
    return drv.pwr == PWR_ON && !drv_powering_down(t);
}

static bool drv_nfault_level(double t)
{
    drv_update(t);
    if (drv.pwr == PWR_OFF) {
        return true;  // released; board pull-up
    }
    if (drv.pwr == PWR_WAKING || drv_powering_down(t)) {
        return false;  // held low while regulators start or stop (section 7.4.1.1 note)
    }
    return !drv.nfault_latched;
}

static void drv_clear_faults(const char *why)
{
    drv.dev_sts = 0;
    drv.sys_sts = 0;
    drv.nfault_latched = false;
    drv.fault_hiz = false;
    drv_apply_conditions();
    sim_note("drv faults cleared (%s) status=0x%04x", why, drv.dev_sts);
}

static void drv_nsleep_edge(bool level)
{
    double t = now_s();
    drv_update(t);
    if (level == drv.nsleep) {
        return;
    }
    drv.nsleep = level;
    if (!level) {
        drv.fall_t = t;
        return;
    }
    if (drv.pwr == PWR_OFF) {
        drv_reset_registers();
        drv.pwr = PWR_WAKING;
        drv.wake_done = t + P.drv_twake_s;
        drv_apply_conditions();
        sim_note("drv wake: tWAKE %.0f us", P.drv_twake_s * 1e6);
        return;
    }
    double w = t - drv.fall_t;
    if (w < P.drv_trst_min_s) {
        sim_note("drv nSLEEP low pulse %.3f us ignored", w * 1e6);
    } else if (w <= P.drv_trst_max_s) {
        drv_clear_faults("nSLEEP reset pulse");
    } else {
        // ASSUMPTION: a pulse longer than tRST but shorter than tSLEEP still
        // completes the shutdown; the device then wakes again.
        drv_go_off(t);
        drv_reset_registers();
        drv.pwr = PWR_WAKING;
        drv.wake_done = t + P.drv_twake_s;
        drv_apply_conditions();
        sim_note("drv nSLEEP low %.1f us: shutdown then wake", w * 1e6);
    }
}

// ---- PWM time base -------------------------------------------------------------
// Returns false if no counter runs. Otherwise *valley is the latest counter
// valley at or before t, *period the PWM period, both in seconds, and
// *half_counts the number of FSYS counts in half a period.
static bool drv_timebase(double t, double *valley, double *period, double *half_counts)
{
    uint16_t ctrl = drv.reg[0x1d];
    if (!(ctrl & (1u << 10))) {
        return false;
    }
    unsigned mode = (ctrl >> 5) & 7u;
    double fs = drv_fsys();
    sim_time_t first, per, high;
    if ((mode == 2 || mode == 6) && mcu_pwm_pin_wave(20, &first, &per, &high)) {
        // PWM_OSC_SYNC = 2h: counter reset on each PWM_SYNC rising edge, at
        // its valley (Figure 7-11).
        double f = sim_cycles_to_s(first);
        double T = sim_cycles_to_s(per);
        double k = floor((t - f) / T);
        *valley = f + k * T;
        *period = T;
        *half_counts = 0.5 * T * fs;
        return true;
    }
    unsigned prd = drv.reg[0x18] & 0x0fffu;
    if (prd == 0) {
        return false;
    }
    // Free-running up/down counter starting at PWM_PRD_OUT when enabled.
    double T = 2.0 * prd / fs;
    double base = drv.pwm_en_t + 0.5 * T;
    double k = floor((t - base) / T);
    *valley = base + k * T;
    *period = T;
    *half_counts = prd;
    return true;
}

static bool drv_outputs_active(double t)
{
    (void)t;
    return drv.pwr == PWR_ON && !drv.fault_hiz;
}

// Phase output: 1 high side on, 0 low side on, -1 both off.
static int drv_phase_output(int phase, double t)
{
    if (!drv_outputs_active(t)) {
        return -1;
    }
    unsigned state = (drv.reg[0x1c] >> (4 * phase)) & 7u;
    bool pwm = false;
    double valley, period, half;
    if (drv_timebase(t, &valley, &period, &half)) {
        double duty = drv.active[phase];
        if (duty > half) {
            pwm = true;
        } else {
            double w = duty / drv_fsys();
            double d = fmin(t - valley, valley + period - t);
            pwm = d < w;
        }
    }
    switch (state) {
    case 0:
        return -1;
    case 1:
        return 0;
    case 2:
        return 1;
    case 5:
        return pwm ? 0 : -1;
    case 6:
        return pwm ? 1 : -1;
    case 7:
        return pwm ? 1 : 0;
    default:
        return -1;
    }
}

// Loads the duty registers into the comparators at each load point (peak
// or valley) that has passed. ASSUMPTION: SLVSK12 does not state when a
// written duty takes effect; the default here is the counter peak, which
// keeps each high-side pulse (centred on the valley) symmetric.
static void drv_load_duties(double t)
{
    double valley, period, half;
    if (!drv_timebase(t, &valley, &period, &half)) {
        return;
    }
    double load = P.drv_load_at_peak ? valley + 0.5 * period : valley;
    if (load > t) {
        load -= period;
    }
    if (load > drv.last_load) {
        drv.last_load = load;
        for (int i = 0; i < 3; ++i) {
            drv.active[i] = drv.reg[0x19 + i] & 0x0fffu;
        }
    }
}

// Next instant after t at which an output or the device state may change.
static double drv_next_boundary(double t)
{
    double next = INFINITY;
    double eps = 1e-12;
    if (!drv.nsleep && drv.pwr != PWR_OFF) {
        next = fmin(next, drv.fall_t + P.drv_tsleep_s);
    }
    if (drv.pwr == PWR_WAKING) {
        next = fmin(next, drv.wake_done);
    }
    for (int i = 0; i < drv.nscheduled; ++i) {
        next = fmin(next, drv.scheduled[i].t);
    }
    double valley, period, half;
    if (drv.pwr == PWR_ON && drv_timebase(t, &valley, &period, &half)) {
        double fs = drv_fsys();
        double cand[12];
        int n = 0;
        cand[n++] = valley + 0.5 * period;
        cand[n++] = valley + period;
        cand[n++] = valley + 1.5 * period;
        for (int ph = 0; ph < 3; ++ph) {
            double w = drv.active[ph] / fs;
            cand[n++] = valley + w;
            cand[n++] = valley + period - w;
            cand[n++] = valley + period + w;
        }
        for (int i = 0; i < n; ++i) {
            if (cand[i] > t + eps && cand[i] < next) {
                next = cand[i];
            }
        }
    }
    return next;
}

// ---- Registers and SPI -----------------------------------------------------------

static bool drv_reg_valid(unsigned a)
{
    static const uint8_t valid[] = {0x00, 0x04, 0x05, 0x06, 0x07, 0x0c, 0x10, 0x12, 0x13, 0x16, 0x17,
                                    0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x20, 0x22, 0x23, 0x3f};
    for (size_t i = 0; i < sizeof(valid); ++i) {
        if (valid[i] == a) {
            return true;
        }
    }
    return false;
}

static uint16_t drv_read_register(unsigned a, double t)
{
    if (a < 64 && drv.read_override[a] >= 0) {
        return (uint16_t)drv.read_override[a];
    }
    if (!drv_reg_valid(a)) {
        return 0;
    }
    switch (a) {
    case 0x00:
        return drv.dev_sts;
    case 0x07:
        return drv.sys_sts;
    case 0x0c: {
        unsigned mode = (drv.reg[0x1d] >> 5) & 7u;
        sim_time_t first, per, high;
        if (mode == 1 && mcu_pwm_pin_wave(20, &first, &per, &high)) {
            double T = sim_cycles_to_s(per);
            if (t - drv.mode1_t >= 2.0 * T) {
                drv.reg[0x0c] = (uint16_t)((unsigned)floor(T * drv_fsys() + 0.5) & 0x0fffu);
            }
        }
        return drv.reg[0x0c];
    }
    case 0x17:
        return 0;
    default:
        return drv.reg[a];
    }
}

static void drv_write_register(unsigned a, uint16_t v, double t)
{
    static const struct {
        uint8_t reg;
        uint16_t mask;
    } masks[] = {{0x10, 0x01ff}, {0x12, 0x0fff}, {0x13, 0x00ff}, {0x16, 0x000f}, {0x18, 0x0fff},
                 {0x19, 0x0fff}, {0x1a, 0x0fff}, {0x1b, 0x0fff}, {0x1c, 0x0777}, {0x1d, 0x07ff},
                 {0x20, 0x0007}, {0x22, 0x0ff3}, {0x23, 0x000b}};
    if (a == 0x17) {
        if (v & 1u) {
            drv_clear_faults("CLR_FLT");
        }
        return;
    }
    if (a == 0x3f) {
        if (((v >> 12) & 7u) != 5u) {
            sim_note("drv SYS_CTRL write 0x%04x without key ignored", v);
            return;
        }
        drv.reg[0x3f] = v & 0x01ffu;
        drv.pen = (v >> 6) & 1u;
        return;
    }
    for (size_t i = 0; i < sizeof(masks) / sizeof(masks[0]); ++i) {
        if (masks[i].reg != a) {
            continue;
        }
        uint16_t old = drv.reg[a];
        uint16_t nv = v & masks[i].mask;
        drv.reg[a] = nv;
        if (a == 0x1d) {
            if (((nv >> 5) & 7u) == 1u && ((old >> 5) & 7u) != 1u) {
                drv.mode1_t = t;
            }
            if ((nv & (1u << 10)) && !(old & (1u << 10))) {
                drv.pwm_en_t = t;
            }
            if (nv != old) {
                sim_note("drv PWMG_CTRL 0x%04x", nv);
            }
        } else if (a == 0x1c && nv != old) {
            sim_note("drv PWM_STATE 0x%04x", nv);
        }
        return;
    }
    // Read-only or reserved: ignored.
}

static void drv_frame_error(const char *why)
{
    drv.sys_sts |= 1u << 0;
    drv.dev_sts |= DRV_STS_SPI_FLT | DRV_STS_FAULT;
    if (!(drv.reg[0x10] & (1u << 7))) {
        drv.nfault_latched = true;
    }
    sim_note("drv SPI frame error: %s", why);
}

static void drv_parity_error(const char *where)
{
    drv.sys_sts |= 1u << 2;
    drv.dev_sts |= DRV_STS_SPI_FLT | DRV_STS_FAULT;
    // ASSUMPTION: SPIFLT_MODE = 0 reports a parity error on nFAULT (section
    // 7.5.1.1 "Parity error gets latched and reported on nFAULT").
    if (!(drv.reg[0x10] & (1u << 7))) {
        drv.nfault_latched = true;
    }
    sim_note("drv SPI parity error in %s", where);
}

static int parity16(uint16_t v) { return __builtin_parity(v); }

void board_spi_cs(bool level, bool word_in_progress)
{
    double t = now_s();
    drv_update(t);
    if (!level) {
        drv.cs_low = true;
        drv.word = 0;
        drv.selected = false;
        drv.write_blocked = false;
        drv.active_on = false;
        return;
    }
    if (drv.cs_low && word_in_progress && drv_spi_ready(t)) {
        drv_frame_error("chip select rose inside a word");
    }
    if (drv.active_on && drv.trig_frame.fault_bits && drv.nscheduled < MAX_SCHEDULED) {
        drv.scheduled[drv.nscheduled].t = t + sim_cycles_to_s(drv.trig_frame.fault_delay);
        drv.scheduled[drv.nscheduled].bits = drv.trig_frame.fault_bits;
        drv.scheduled[drv.nscheduled].hiz = false;
        ++drv.nscheduled;
    }
    drv.active_on = false;
    drv.cs_low = false;
}

static void match_trigger(bool rw, unsigned reg)
{
    for (int i = 0; i < drv.ntriggers; ++i) {
        trigger_slot_t *s = &drv.triggers[i];
        if (s->done || (s->t.rw >= 0 && s->t.rw != (int)rw) || (s->t.reg >= 0 && s->t.reg != (int)reg)) {
            continue;
        }
        if (++s->count == s->t.nth) {
            s->done = true;
            drv.trig_frame = s->t;
            drv.active_on = true;
            sim_note("drv trigger armed for this frame (%c %02x)", rw ? 'R' : 'W', reg);
            return;
        }
    }
}

uint16_t board_spi_word(uint16_t mosi, bool format_ok)
{
    double t = now_s();
    drv_update(t);
    if (!drv.cs_low || !drv_spi_ready(t)) {
        return 0;  // SDO high impedance; the MCU pad pull-down reads 0
    }
    if (!format_ok) {
        drv_frame_error("SPI format is not 16-bit mode 1 MSB first");
        return 0;
    }
    int index = drv.word++;
    const drv_trigger_t *trig = drv.active_on ? &drv.trig_frame : NULL;
    if (index == 0) {
        bool rw = mosi >> 15;
        unsigned id = (mosi >> 11) & 0xfu;
        unsigned addr = (mosi >> 3) & 0xffu;
        drv.selected = id == P.drv_address || (id == 15 && !rw);
        if (!drv.selected) {
            return 0;
        }
        match_trigger(rw, addr);
        trig = drv.active_on ? &drv.trig_frame : NULL;
        if (trig && trig->stall > 0) {
            mcu_inject_spi_stall(sim_now(), sim_now() + trig->stall);
            sim_note("drv trigger: SPI stalled for %.3f us", sim_cycles_to_s(trig->stall) * 1e6);
        }
        if (trig && trig->word == 0) {
            mosi ^= trig->mosi_xor;
            rw = mosi >> 15;
            addr = (mosi >> 3) & 0xffu;
        }
        drv.rw = rw;
        bool bad = drv.pen && parity16(mosi);
        if (bad) {
            drv_parity_error("header");
        }
        if (rw) {
            drv.rptr = (uint8_t)addr;
        } else if (!bad) {
            drv.wptr = (uint8_t)addr;
        } else {
            drv.write_blocked = true;
        }
        uint16_t resp = drv_read_register(0x00, t) & 0x00ffu;
        if (trig && trig->word == 0) {
            resp ^= trig->miso_xor;
        }
        return id == 15 ? 0 : resp;
    }
    if (!drv.selected) {
        return 0;
    }
    if (trig && trig->word == index) {
        mosi ^= trig->mosi_xor;
    }
    uint16_t data = drv_read_register(drv.rptr, t) & 0x7fffu;
    if (drv.pen && parity16(data)) {
        data |= 0x8000u;
    }
    drv.rptr++;
    if (!drv.rw) {
        bool bad = drv.pen && parity16(mosi);
        if (bad) {
            drv_parity_error("data word");
            drv.write_blocked = true;
        }
        if (!drv.write_blocked) {
            drv_write_register(drv.wptr, mosi & 0x7fffu, t);
        }
        drv.wptr++;
    }
    if (trig && trig->word == index) {
        data ^= trig->miso_xor;
    }
    return data;
}

unsigned drv_sync_counts(void) { return drv.reg[0x0c]; }

void drv_inject_fault(uint16_t status_bits, bool nfault, bool hiz, bool persistent)
{
    double t = now_s();
    drv_update(t);
    if (persistent) {
        drv.cond_bits |= status_bits;
        drv.cond_nfault |= nfault;
        drv.cond_hiz |= hiz;
    }
    if (drv.pwr != PWR_OFF) {
        drv.dev_sts |= status_bits | DRV_STS_FAULT;
        drv.nfault_latched |= nfault;
        drv.fault_hiz |= hiz;
    }
    sim_note("drv fault injected 0x%04x nfault=%d hiz=%d persistent=%d", status_bits, nfault, hiz,
             persistent);
}

void drv_clear_condition(void)
{
    drv.cond_bits = 0;
    drv.cond_nfault = drv.cond_hiz = false;
    sim_note("drv injected condition removed");
}

void drv_inject_read_override(uint8_t reg, int value)
{
    drv.read_override[reg & 63u] = value;
}

void drv_inject_register_upset(uint8_t reg, uint16_t xor_mask)
{
    drv_update(now_s());
    drv.reg[reg & 63u] ^= xor_mask;
    sim_note("drv register 0x%02x upset by 0x%04x", reg, xor_mask);
}

void drv_set_oscillator_error(double fraction) { drv.osc_error = fraction; }

void drv_arm_trigger(const drv_trigger_t *trigger)
{
    for (int i = 0; i < drv.ntriggers; ++i) {
        if (drv.triggers[i].done) {
            drv.triggers[i] = (trigger_slot_t){.t = *trigger};
            return;
        }
    }
    if (drv.ntriggers >= MAX_TRIGGERS) {
        sim_fatal("too many DRV8311 triggers armed");
    }
    drv.triggers[drv.ntriggers++] = (trigger_slot_t){.t = *trigger};
}

void drv_disarm_triggers(void)
{
    drv.ntriggers = 0;
}

// ============================================================================
// Motor
// ============================================================================

static struct {
    double t;
    double theta_m;  // mechanical angle, rad
    double omega;    // mechanical speed, rad/s
    double i[3];
    double t_ext;
    bool blocked;
    double peak;
    int forced_hall;
    double temp_c;
    tmp100_mode_t tmp_mode;
    uint8_t tmp_ptr, tmp_config;
    uint64_t rng;
} m = {.forced_hall = -1, .temp_c = 25.0};

static double theta_e(void) { return wrap2pi(P.pole_pairs * m.theta_m); }

static const double phase_angle[3] = {0.0, TWO_PI / 3.0, -TWO_PI / 3.0};

static void dq(double th, const double i[3], double *d, double *q)
{
    double alpha = i[0];
    double beta = (i[0] + 2.0 * i[1]) / sqrt(3.0);
    *d = alpha * cos(th) + beta * sin(th);
    *q = beta * cos(th) - alpha * sin(th);
}

// Electrical step of length h with constant switch states. Each phase is
// R-L in series with sinusoidal back-EMF, star-connected, floating neutral.
// Driven phases sit at 0 or Vbus. A phase with both FETs off conducts
// through a body diode (ideal, 0 V drop) while its current is non-zero and
// is open otherwise; an open phase starts conducting if its terminal voltage
// would leave the rails. Currents are integrated exactly for constant
// voltage (exponential solution); the back-EMF is evaluated at the step
// midpoint angle.
static void electrical_step(double h, const int out[3], double th, double omega_m)
{
    const double ke = 2.0 / 3.0 * P.kt_nm_per_a;  // phase-peak V per mechanical rad/s
    double e[3], v[3];
    int cond[3];  // 0 open, 1 driven, 2 diode
    for (int x = 0; x < 3; ++x) {
        e[x] = -ke * omega_m * sin(th - phase_angle[x]);
        if (out[x] >= 0) {
            v[x] = out[x] ? P.vbus_v : 0.0;
            cond[x] = 1;
        } else if (m.i[x] > 1e-12) {
            v[x] = 0.0;
            cond[x] = 2;
        } else if (m.i[x] < -1e-12) {
            v[x] = P.vbus_v;
            cond[x] = 2;
        } else {
            v[x] = 0.0;
            cond[x] = 0;
            m.i[x] = 0.0;
        }
    }
    double vn = 0.0;
    for (int pass = 0; pass < 3; ++pass) {
        int n = 0;
        double sum = 0.0;
        for (int x = 0; x < 3; ++x) {
            if (cond[x]) {
                ++n;
                sum += v[x] - e[x];
            }
        }
        bool changed = false;
        if (n >= 2) {
            vn = sum / n;
            for (int x = 0; x < 3; ++x) {
                if (!cond[x]) {
                    double terminal = vn + e[x];
                    if (terminal > P.vbus_v) {
                        cond[x] = 2;
                        v[x] = P.vbus_v;
                        changed = true;
                    } else if (terminal < 0.0) {
                        cond[x] = 2;
                        v[x] = 0.0;
                        changed = true;
                    }
                }
            }
        } else {
            int hi = 0, lo = 0;
            for (int x = 1; x < 3; ++x) {
                if (e[x] > e[hi]) {
                    hi = x;
                }
                if (e[x] < e[lo]) {
                    lo = x;
                }
            }
            if (e[hi] - e[lo] > P.vbus_v) {
                cond[hi] = 2;
                v[hi] = P.vbus_v;
                cond[lo] = 2;
                v[lo] = 0.0;
                changed = true;
            }
        }
        if (!changed) {
            break;
        }
    }
    int n = 0;
    for (int x = 0; x < 3; ++x) {
        n += cond[x] != 0;
    }
    if (n < 2) {
        m.i[0] = m.i[1] = m.i[2] = 0.0;
        return;
    }
    double a = exp(-P.r_phase_ohm * h / P.l_phase_h);
    double inew[3];
    for (int x = 0; x < 3; ++x) {
        if (!cond[x]) {
            inew[x] = 0.0;
            continue;
        }
        double u = v[x] - vn - e[x];
        double iss = u / P.r_phase_ohm;
        inew[x] = iss + (m.i[x] - iss) * a;
    }
    // A diode cannot carry reverse current: clamp, then restore sum(i) = 0
    // on the phases that are still conducting.
    int free_count = 0;
    double residual = 0.0;
    bool clamped[3] = {false, false, false};
    for (int x = 0; x < 3; ++x) {
        if (cond[x] == 2 && ((v[x] == 0.0 && inew[x] < 0.0) || (v[x] == P.vbus_v && inew[x] > 0.0))) {
            inew[x] = 0.0;
            clamped[x] = true;
        }
    }
    for (int x = 0; x < 3; ++x) {
        residual += inew[x];
        if (cond[x] && !clamped[x]) {
            ++free_count;
        }
    }
    if (free_count > 0) {
        for (int x = 0; x < 3; ++x) {
            if (cond[x] && !clamped[x]) {
                inew[x] -= residual / free_count;
            }
        }
    }
    for (int x = 0; x < 3; ++x) {
        m.i[x] = inew[x];
        double mag = fabs(inew[x]);
        if (mag > m.peak) {
            m.peak = mag;
        }
    }
}

static void mechanical_step(double h)
{
    if (m.blocked) {
        m.omega = 0.0;
        return;
    }
    double d, q;
    dq(theta_e(), m.i, &d, &q);
    double torque = P.kt_nm_per_a * q + m.t_ext;
    double rpm = m.omega * 60.0 / TWO_PI;
    double ts = P.friction_static_nm;
    double next;
    if (m.omega == 0.0) {
        if (fabs(torque) <= ts) {
            return;
        }
        double net = torque - copysign(ts, torque);
        next = net / P.inertia_kg_m2 * h;
    } else {
        double net = torque - copysign(ts, m.omega) - P.friction_nm_per_rpm * rpm;
        next = m.omega + net / P.inertia_kg_m2 * h;
        if ((next > 0.0) != (m.omega > 0.0)) {
            next = 0.0;  // friction stops the rotor inside this step
        }
    }
    m.theta_m += 0.5 * (m.omega + next) * h;
    m.omega = next;
}

void plant_advance(sim_time_t tc)
{
    double t1 = sim_cycles_to_s(tc);
    while (m.t < t1) {
        drv_update(m.t);
        drv_load_duties(m.t);
        double tn = fmin(t1, drv_next_boundary(m.t));
        int out[3];
        bool any_current = m.i[0] != 0.0 || m.i[1] != 0.0 || m.i[2] != 0.0;
        bool driving = drv_outputs_active(m.t);
        double dt_max = (driving || any_current) ? 1e-6 : 25e-6;
        if (tn - m.t > dt_max) {
            tn = m.t + dt_max;
        }
        if (tn <= m.t) {
            tn = nextafter(m.t, INFINITY);
        }
        double mid = 0.5 * (m.t + tn);
        for (int x = 0; x < 3; ++x) {
            out[x] = drv_phase_output(x, mid);
        }
        double h = tn - m.t;
        double th_mid = wrap2pi(P.pole_pairs * (m.theta_m + 0.5 * h * m.omega));
        double omega0 = m.omega;
        electrical_step(h, out, th_mid, omega0);
        mechanical_step(h);
        m.t = tn;
    }
    drv_update(m.t);
    drv_load_duties(m.t);
}

double plant_take_peak_current(void)
{
    double p = m.peak;
    m.peak = 0.0;
    return p;
}

void plant_observe(plant_obs_t *o)
{
    plant_advance(sim_now());
    o->rpm = m.omega * 60.0 / TWO_PI;
    o->theta_e = theta_e();
    o->ia = m.i[0];
    o->ib = m.i[1];
    o->ic = m.i[2];
    dq(o->theta_e, m.i, &o->id, &o->iq);
    o->torque_nm = P.kt_nm_per_a * o->iq;
    o->bridge_driving = false;
    for (int x = 0; x < 3; ++x) {
        if (drv_phase_output(x, m.t) >= 0) {
            o->bridge_driving = true;
        }
    }
    o->nsleep = drv.nsleep;
}

// ============================================================================
// Hall sensors, current sense, pins
// ============================================================================

static int hall_bits(double th)
{
    if (m.forced_hall >= 0) {
        return m.forced_hall;
    }
    int v = 0;
    for (int x = 0; x < 3; ++x) {
        double a = wrap2pi(th - (P.hall_offset_rad + x * TWO_PI / 3.0 + P.hall_error_rad[x]));
        if (a < TWO_PI / 2.0) {
            v |= 1 << x;
        }
    }
    return v;
}

void board_hall_calibration(uint8_t states[6], double entry_rad[6])
{
    for (int k = 0; k < 6; ++k) {
        double entry = wrap2pi(P.hall_offset_rad + k * TWO_PI / 6.0);
        entry_rad[k] = entry;
        // Sample just inside the sector, without forced values.
        int saved = m.forced_hall;
        m.forced_hall = -1;
        states[k] = (uint8_t)hall_bits(entry + 1e-6);
        m.forced_hall = saved;
    }
}

bool board_input_level(unsigned pin, bool *driven)
{
    plant_advance(sim_now());
    *driven = true;
    if (pin >= PIN_HALL_A && pin < PIN_HALL_A + 3) {
        return (hall_bits(theta_e()) >> (pin - PIN_HALL_A)) & 1;
    }
    if (pin == PIN_NFAULT) {
        return drv_nfault_level(m.t);
    }
    if (pin == PIN_CAN_RX) {
        return true;  // recessive; the PIO receiver is modelled at frame level
    }
    *driven = false;
    return false;
}

static double gaussian(void)
{
    // xorshift64* and Box-Muller; deterministic for a given seed.
    if (m.rng == 0) {
        m.rng = P.adc_noise_seed ? P.adc_noise_seed : 1;
    }
    double u[2];
    for (int k = 0; k < 2; ++k) {
        m.rng ^= m.rng >> 12;
        m.rng ^= m.rng << 25;
        m.rng ^= m.rng >> 27;
        uint64_t r = m.rng * 2685821657736338717ull;
        u[k] = ((r >> 11) + 0.5) / 9007199254740992.0;
    }
    return sqrt(-2.0 * log(u[0])) * cos(TWO_PI * u[1]);
}

double board_adc_volts(unsigned channel)
{
    plant_advance(sim_now());
    double v;
    if (channel <= 1) {
        v = P.sense_vref_v + P.sense_v_per_a * m.i[channel] + P.sense_offset_v[channel];
        if (P.adc_noise_v > 0.0) {
            v += P.adc_noise_v * gaussian();
        }
        v = fmin(P.sense_vmax_v, fmax(P.sense_vmin_v, v));
    } else if (channel == 3) {
        v = P.vbus_v * 3.3 / 25.3;  // R22/R23 divider on GP29
    } else {
        v = 0.0;
    }
    return v;
}

void board_pin_changed(unsigned pin, bool level)
{
    if (pin == PIN_NSLEEP) {
        drv_nsleep_edge(level);
    }
}

void board_set_rotor(double theta_e_rad, double rpm)
{
    m.theta_m = theta_e_rad / P.pole_pairs;
    m.omega = rpm * TWO_PI / 60.0;
}

void board_set_vbus(double volts) { P.vbus_v = volts; }
void board_set_external_torque(double nm) { m.t_ext = nm; }
void board_block_rotor(bool blocked)
{
    m.blocked = blocked;
    if (blocked) {
        m.omega = 0.0;
    }
}
void board_force_hall(int value) { m.forced_hall = value; }
void board_set_sense_offset(int channel, double volts) { P.sense_offset_v[channel] = volts; }

void board_init(void)
{
    m.rng = 0;  // seeded on first use, after the scenario has set parameters
    m.t = 0.0;
    drv_reset_registers();
    drv.pwr = PWR_OFF;
    drv.nsleep = false;
    drv.fall_t = -1.0;
    for (int i = 0; i < 64; ++i) {
        drv.read_override[i] = -1;
    }
}

// ============================================================================
// TMP100 (I2C address 0x48)
// ============================================================================

void board_set_temperature(double celsius) { m.temp_c = celsius; }
void board_set_tmp100_mode(tmp100_mode_t mode) { m.tmp_mode = mode; }

static uint16_t tmp100_temperature_register(void)
{
    // Resolution from configuration bits R1:R0 (9 to 12 bits); the value is
    // left-justified two's complement. ASSUMPTION: the reading is the
    // present temperature (conversion time is not modelled).
    unsigned bits = 9u + ((m.tmp_config >> 5) & 3u);
    double step = 1.0 / (double)(1u << (bits - 8u));
    long raw = (long)floor(m.temp_c / step);
    long lo = -(1l << (bits - 1u)), hi = (1l << (bits - 1u)) - 1;
    raw = raw < lo ? lo : raw > hi ? hi : raw;
    return (uint16_t)((uint32_t)raw << (16u - bits));
}

int tmp100_write(uint8_t addr, const uint8_t *data, unsigned len)
{
    if (m.tmp_mode == TMP100_BUS_HELD) {
        return -1;
    }
    if (addr != 0x48 || m.tmp_mode == TMP100_NACK) {
        return 0;
    }
    if (len >= 1) {
        m.tmp_ptr = data[0] & 3u;
    }
    if (len >= 2 && m.tmp_ptr == 1) {
        m.tmp_config = data[1];
    }
    return 1;
}

int tmp100_read(uint8_t addr, uint8_t *data, unsigned len)
{
    if (m.tmp_mode == TMP100_BUS_HELD) {
        return -1;
    }
    if (addr != 0x48 || m.tmp_mode == TMP100_NACK || m.tmp_mode == TMP100_NACK_READ) {
        return 0;
    }
    uint16_t reg = m.tmp_ptr == 0 ? tmp100_temperature_register()
                   : m.tmp_ptr == 1 ? (uint16_t)(m.tmp_config << 8)
                                    : 0;
    for (unsigned i = 0; i < len; ++i) {
        data[i] = (uint8_t)(i % 2 == 0 ? reg >> 8 : reg & 0xff);
    }
    return 1;
}
