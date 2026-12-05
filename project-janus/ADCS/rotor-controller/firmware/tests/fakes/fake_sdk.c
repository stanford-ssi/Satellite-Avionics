// Host implementation of the Pico SDK subset used by the Finertia firmware,
// with models of the RP2350 peripherals behind it: GPIO, PWM slices, the
// microsecond timer and its alarms, NVIC priorities and PRIMASK per core,
// PL022 SPI, the SAR ADC and the I2C controller.
//
// Every entry point first calls mcu_sync(), which resolves deferred SPI
// data-register accesses, completes SPI words that are due and brings the
// board model to the current time.
//
// Calls with an external effect write an "E" trace record. SPI chip-select
// edges on GP17 are folded into one record per frame.
#include <stdio.h>
#include <string.h>

#include "can2040.h"
#include "fake_access.h"
#include "hardware/adc.h"
#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "hardware/irq.h"
#include "hardware/pwm.h"
#include "hardware/spi.h"
#include "hardware/sync.h"
#include "hardware/timer.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"

#include "../dut/dut.h"
#include "../sim/hw.h"
#include "../sim/monitor.h"
#include "../sim/sim.h"

#define NUM_PINS 30
#define PIN_SPI_CS 17

static void spi_sync_all(void);

void mcu_sync(void)
{
    spi_sync_all();
    plant_advance(sim_now());
}

#define FAKE_ENTRY() mcu_sync()

// ---- Clocks -------------------------------------------------------------------

static uint32_t sys_hz = 150000000u;

uint32_t clock_get_hz(clock_handle_t clock)
{
    FAKE_ENTRY();
    switch (clock) {
    case clk_ref:
        return 12000000u;
    case clk_adc:
    case clk_usb:
        return 48000000u;
    default:
        return sys_hz;
    }
}

uint32_t mcu_sys_hz(void) { return sys_hz; }
// Changes only the frequency the firmware reads; the simulated time base
// stays at 150 MHz. Used to exercise drive_init's clock check.
void mcu_inject_sys_hz(uint32_t hz) { sys_hz = hz; }

// ---- NVIC and PRIMASK ------------------------------------------------------------

typedef struct {
    irq_handler_t handler[2];
    uint8_t priority[2];
    bool enabled[2];
} irq_slot_t;

static irq_slot_t irqs[FAKE_IRQ_COUNT];
static int core0_level = 0x100;  // execution priority; 0x100 is thread mode
static bool primask[2];
static bool core1_in_isr;
static sim_time_t pwm_isr_latency;
static sim_time_t pwm_irq_blocked_from = SIM_NEVER, pwm_irq_blocked_until = SIM_NEVER;

static int calling_core(void)
{
    int core = sim_ctx_core();
    return core < 0 ? 0 : core;
}

irq_handler_t fake_irq_handler(int core, unsigned num)
{
    return num < FAKE_IRQ_COUNT ? irqs[num].handler[core] : NULL;
}

static bool pwm_irq_asserted(void);
static bool alarm_fired[4];
static hardware_alarm_callback_t alarm_cb[4];

hardware_alarm_callback_t fake_alarm_callback(unsigned alarm)
{
    return alarm < 4 ? alarm_cb[alarm] : NULL;
}

static bool irq_asserted(unsigned num)
{
    if (num == PWM_IRQ_WRAP_0) {
        sim_time_t t = sim_now();
        if (t >= pwm_irq_blocked_from && t < pwm_irq_blocked_until) {
            return false;
        }
        return pwm_irq_asserted();
    }
    if (num <= TIMER0_IRQ_3) {
        return alarm_fired[num - TIMER0_IRQ_0];
    }
    if (num == PIO0_IRQ_0) {
        return canbus_irq_pending();
    }
    return false;
}

static bool adc_waiting_forever;

// ADC conversions performed inside the current PWM handler, for K records.
static bool adc_capture_on;
static int adc_capture_n;
static uint16_t adc_capture_raw[8];
static sim_time_t adc_capture_t[8];

static void run_core0_irq(unsigned num)
{
    int saved = core0_level;
    core0_level = irqs[num].priority[0];
    if (num == PWM_IRQ_WRAP_0) {
        sim_time_t start = sim_now();
        sim_ctx_push(SIM_CTX_ISR, "pwm");
        if (pwm_isr_latency > 0) {
            sim_wait_cycles(pwm_isr_latency);
        }
        bool outer_capture = adc_capture_on;
        adc_capture_on = true;
        adc_capture_n = 0;
        dut_pwm_wrap_irq();
        adc_capture_on = outer_capture;
        adc_waiting_forever = false;
        sim_ctx_pop();
        core0_level = saved;
        sim_after_pwm_isr(start, adc_capture_n, adc_capture_raw, adc_capture_t);
    } else {
        unsigned alarm = num - TIMER0_IRQ_0;
        alarm_fired[alarm] = false;  // the SDK handler clears the alarm interrupt
        sim_ctx_push(SIM_CTX_ISR, "alarm");
        dut_timer_irq(alarm);
        sim_ctx_pop();
        core0_level = saved;
    }
}

void mcu_core0_irq_check(void)
{
    if (sim_ctx_core() == 1) {
        return;
    }
    for (;;) {
        if (primask[0]) {
            return;
        }
        int best = -1;
        for (unsigned n = 0; n < FAKE_IRQ_COUNT; ++n) {
            if (!irqs[n].enabled[0] || irqs[n].priority[0] >= core0_level || !irq_asserted(n)) {
                continue;
            }
            if (best < 0 || irqs[n].priority[0] < irqs[best].priority[0]) {
                best = (int)n;
            }
        }
        if (best < 0) {
            return;
        }
        if (best != PWM_IRQ_WRAP_0 && best > TIMER0_IRQ_3) {
            sim_fatal("core-0 IRQ %d is not modelled", best);
        }
        if (best == PWM_IRQ_WRAP_0 && !irqs[best].handler[0]) {
            sim_fatal("PWM_IRQ_WRAP_0 enabled on core 0 without a handler");
        }
        run_core0_irq((unsigned)best);
    }
}

void mcu_core1_irq_check(void)
{
    while (!core1_in_isr && !primask[1] && irqs[PIO0_IRQ_0].enabled[1] &&
           canbus_irq_pending()) {
        if (!irqs[PIO0_IRQ_0].handler[1]) {
            sim_fatal("PIO0_IRQ_0 enabled on core 1 without a handler");
        }
        core1_in_isr = true;
        sim_ctx_push(SIM_CTX_CORE1_ISR, "can");
        dut_can_irq();
        sim_ctx_pop();
        core1_in_isr = false;
        dut_core1_until_idle();
    }
}

static void irq_check_all(void)
{
    mcu_core0_irq_check();
    mcu_core1_irq_check();
}

void irq_set_exclusive_handler(uint num, irq_handler_t handler)
{
    FAKE_ENTRY();
    int core = calling_core();
    if (num >= FAKE_IRQ_COUNT) {
        sim_fatal("irq_set_exclusive_handler: bad IRQ %u", num);
    }
    if (irqs[num].handler[core] && irqs[num].handler[core] != handler) {
        sim_fatal("irq_set_exclusive_handler: IRQ %u already has a handler on core %d", num, core);
    }
    irqs[num].handler[core] = handler;
    sim_effect("irq handler %u core=%d", num, core);
}

void irq_set_priority(uint num, uint8_t priority)
{
    FAKE_ENTRY();
    int core = calling_core();
    irqs[num].priority[core] = priority;
    sim_effect("irq priority %u core=%d 0x%02x", num, core, priority);
}

void irq_set_enabled(uint num, bool enabled)
{
    FAKE_ENTRY();
    int core = calling_core();
    irqs[num].enabled[core] = enabled;
    sim_effect("irq enable %u core=%d %d", num, core, enabled);
    irq_check_all();
}

uint32_t save_and_disable_interrupts(void)
{
    FAKE_ENTRY();
    int core = calling_core();
    uint32_t old = primask[core];
    primask[core] = true;
    return old;
}

void restore_interrupts(uint32_t status)
{
    FAKE_ENTRY();
    int core = calling_core();
    primask[core] = status & 1u;
    if (!primask[core]) {
        irq_check_all();
    }
}

void __sev(void)
{
    FAKE_ENTRY();
    sim_sev();
}

void __wfe(void)
{
    FAKE_ENTRY();
    sim_core1_wfe();
}

void __wfi(void) { __wfe(); }
void __dsb(void) { FAKE_ENTRY(); }
void __dmb(void) { FAKE_ENTRY(); }
void __isb(void) { FAKE_ENTRY(); }

void mcu_inject_pwm_isr_latency(sim_time_t cycles) { pwm_isr_latency = cycles; }
void mcu_inject_pwm_irq_blocked(sim_time_t from, sim_time_t until)
{
    pwm_irq_blocked_from = from;
    pwm_irq_blocked_until = until;
}

// ---- Multicore --------------------------------------------------------------------

void multicore_launch_core1(void (*entry)(void))
{
    FAKE_ENTRY();
    sim_effect("multicore launch_core1");
    sim_core1_launch(entry);
}

// ---- GPIO -----------------------------------------------------------------------------

typedef struct {
    uint8_t func;
    bool out_en;
    bool out;
    bool in_en;
    bool level;       // last effective level reported to the board
    bool level_known;
} pin_t;

static pin_t pins[NUM_PINS];

static const char *func_name(unsigned f)
{
    static const char *names[] = {"hstx", "spi", "uart", "i2c", "pwm", "sio", "pio0", "pio1",
                                  "pio2", "gpck", "usb", "uart_aux"};
    if (f < sizeof(names) / sizeof(names[0])) {
        return names[f];
    }
    return f == GPIO_FUNC_NULL ? "null" : "?";
}

static void pins_reset(void)
{
    for (unsigned i = 0; i < NUM_PINS; ++i) {
        pins[i] = (pin_t){.func = GPIO_FUNC_NULL};
    }
}

// Resistor defaults on undriven board nets (DESIGN.md: R9 pulls nSLEEP low,
// R5 pulls CAN TX high). Chip select is assumed to idle high.
static bool board_default(unsigned pin)
{
    return pin == 2 || pin == PIN_SPI_CS;
}

static bool pwm_pin_level(unsigned pin);

bool mcu_pin_level(unsigned pin)
{
    if (pin >= NUM_PINS) {
        return false;
    }
    const pin_t *p = &pins[pin];
    if (p->func == GPIO_FUNC_SIO && p->out_en) {
        return p->out;
    }
    if (p->func == GPIO_FUNC_PWM) {
        return pwm_pin_level(pin);
    }
    return board_default(pin);
}

// SPI frame recorder (chip select on GP17).
typedef struct {
    bool open;
    sim_time_t start;
    int n;
    uint16_t tx[16], rx[16];
} spi_frame_t;
static spi_frame_t frame;
static uint16_t last_duty[3];
static bool have_duty;
static bool spi_word_in_progress(void);

static void frame_close(void)
{
    char t0[32];
    sim_format_time(t0, sizeof(t0), frame.start);
    char words[256];
    int k = 0;
    for (int i = 0; i < frame.n && k < (int)sizeof(words) - 16; ++i) {
        k += snprintf(words + k, sizeof(words) - (size_t)k, "%s%04x/%04x", i ? "," : "",
                      frame.tx[i], frame.rx[i]);
    }
    if (frame.n > 0) {
        unsigned h = frame.tx[0];
        sim_effect("spi %c %02x n=%d cs=%s %s", (h & 0x8000u) ? 'R' : 'W', (h >> 3) & 0xffu,
                   frame.n, t0, words);
        if (!(h & 0x8000u) && ((h >> 3) & 0xffu) == 0x19 && frame.n >= 4) {
            for (int i = 0; i < 3; ++i) {
                last_duty[i] = frame.tx[i + 1] & 0x0fffu;
            }
            have_duty = true;
            monitor_duty_frame(last_duty);
        }
    } else {
        sim_effect("spi empty frame cs=%s", t0);
    }
    frame.open = false;
}

bool mcu_last_duty(uint16_t duty[3])
{
    memcpy(duty, last_duty, sizeof(last_duty));
    return have_duty;
}

static void pin_update(unsigned pin)
{
    bool level = mcu_pin_level(pin);
    if (pins[pin].level_known && pins[pin].level == level) {
        return;
    }
    pins[pin].level = level;
    pins[pin].level_known = true;
    if (pin == PIN_SPI_CS) {
        board_spi_cs(level, spi_word_in_progress());
    } else {
        board_pin_changed(pin, level);
    }
}

void gpio_init(uint gpio)
{
    FAKE_ENTRY();
    pins[gpio].out_en = false;
    pins[gpio].out = false;
    pins[gpio].func = GPIO_FUNC_SIO;
    pins[gpio].in_en = true;
    sim_effect("gpio init %u", gpio);
    pin_update(gpio);
}

void gpio_set_function(uint gpio, gpio_function_t fn)
{
    FAKE_ENTRY();
    pins[gpio].func = (uint8_t)fn;
    pins[gpio].in_en = true;
    sim_effect("gpio func %u %s", gpio, func_name(fn));
    pin_update(gpio);
}

void gpio_set_dir(uint gpio, bool out)
{
    FAKE_ENTRY();
    pins[gpio].out_en = out;
    sim_effect("gpio dir %u %s", gpio, out ? "out" : "in");
    pin_update(gpio);
}

void gpio_set_input_enabled(uint gpio, bool enabled)
{
    FAKE_ENTRY();
    pins[gpio].in_en = enabled;
    sim_effect("gpio ie %u %d", gpio, enabled);
}

void gpio_put(uint gpio, bool value)
{
    FAKE_ENTRY();
    pin_t *p = &pins[gpio];
    bool driven = p->func == GPIO_FUNC_SIO && p->out_en;
    if (gpio == PIN_SPI_CS && driven) {
        bool old = p->out;
        p->out = value;
        if (old && !value) {
            if (frame.open) {
                frame_close();
            }
            frame = (spi_frame_t){.open = true, .start = sim_now()};
        } else if (!old && value) {
            pin_update(gpio);
            if (frame.open) {
                frame_close();
            }
            return;
        } else if (frame.open) {
            return;
        } else {
            sim_effect("gpio put %u %d", gpio, value);
        }
        pin_update(gpio);
        return;
    }
    p->out = value;
    sim_effect("gpio put %u %d", gpio, value);
    pin_update(gpio);
}

static bool pin_input(unsigned pin)
{
    const pin_t *p = &pins[pin];
    if (!p->in_en) {
        return false;
    }
    bool driven = false;
    bool level = board_input_level(pin, &driven);
    if (driven) {
        return level;
    }
    return mcu_pin_level(pin);
}

bool gpio_get(uint gpio)
{
    FAKE_ENTRY();
    return pin_input(gpio);
}

uint32_t gpio_get_all(void)
{
    FAKE_ENTRY();
    uint32_t v = 0;
    for (unsigned i = 0; i < NUM_PINS; ++i) {
        if (pin_input(i)) {
            v |= 1u << i;
        }
    }
    return v;
}

// ---- Timer and alarms ---------------------------------------------------------------

static bool alarm_claimed[4] = {false, false, false, true};  // alarm 3: SDK default pool
static bool alarm_armed[4];
static uint64_t alarm_target[4];
static bool no_free_alarm;

static sim_time_t spi_stall_from = SIM_NEVER, spi_stall_until = SIM_NEVER;
static bool spi_has_pending(void);

// A loop that polls the timer while waiting on hardware that will never
// finish would otherwise not advance simulated time. While an injected
// stall leaves such work pending, each timer read costs 1 us.
static void stall_cost(void)
{
    if (sim_ctx_core() != 0) {
        return;  // core 1 and the scheduler never pay for core-0 stalls
    }
    sim_time_t t = sim_now();
    bool spi_stalled = t >= spi_stall_from && t < spi_stall_until && spi_has_pending();
    if (spi_stalled || adc_waiting_forever) {
        sim_wait_cycles(SIM_CYCLES_PER_US);
    }
}

uint32_t time_us_32(void)
{
    FAKE_ENTRY();
    stall_cost();
    return (uint32_t)sim_time_us64();
}

uint64_t time_us_64(void)
{
    FAKE_ENTRY();
    stall_cost();
    return sim_time_us64();
}

absolute_time_t get_absolute_time(void) { return time_us_64(); }
absolute_time_t make_timeout_time_us(uint64_t us) { return time_us_64() + us; }

void sleep_us(uint64_t us)
{
    FAKE_ENTRY();
    sim_wait_cycles((sim_time_t)us * SIM_CYCLES_PER_US);
}

void sleep_ms(uint32_t ms) { sleep_us((uint64_t)ms * 1000u); }

void busy_wait_at_least_cycles(uint32_t minimum_cycles)
{
    FAKE_ENTRY();
    sim_wait_cycles(minimum_cycles);
}

void tight_loop_contents(void)
{
    FAKE_ENTRY();
    if (sim_ctx_kind() == SIM_CTX_MAIN) {
        adc_waiting_forever = false;
    }
    sim_loop_boundary();
}

void mcu_inject_no_free_alarm(bool on) { no_free_alarm = on; }

int hardware_alarm_claim_unused(bool required)
{
    FAKE_ENTRY();
    int alarm = -1;
    if (!no_free_alarm) {
        for (int i = 0; i < 4; ++i) {
            if (!alarm_claimed[i]) {
                alarm = i;
                break;
            }
        }
    }
    if (alarm < 0 && required) {
        sim_fatal("hardware_alarm_claim_unused(true) with no free alarm");
    }
    if (alarm >= 0) {
        alarm_claimed[alarm] = true;
    }
    sim_effect("alarm claim -> %d", alarm);
    return alarm;
}

void hardware_alarm_set_callback(uint alarm, hardware_alarm_callback_t callback)
{
    FAKE_ENTRY();
    int core = calling_core();
    alarm_cb[alarm] = callback;
    // The SDK installs its own handler and enables the alarm IRQ on this core.
    irqs[TIMER0_IRQ_0 + alarm].enabled[core] = callback != NULL;
    sim_effect("alarm callback %u core=%d", alarm, core);
}

bool hardware_alarm_set_target(uint alarm, absolute_time_t t)
{
    FAKE_ENTRY();
    if (t <= sim_time_us64()) {
        alarm_armed[alarm] = false;
        return true;
    }
    alarm_armed[alarm] = true;
    alarm_target[alarm] = t;
    return false;
}

uint hardware_alarm_get_irq_num(uint alarm)
{
    FAKE_ENTRY();
    return TIMER0_IRQ_0 + alarm;
}

// ---- PWM ----------------------------------------------------------------------------

typedef struct {
    bool enabled;
    uint32_t top;
    uint16_t cc[2];
    sim_time_t t_base;   // time at which the counter had value c_base
    uint32_t c_base;
    bool inte;
    bool intr;
    sim_time_t last_wrap;
} slice_t;

static slice_t slices[NUM_PWM_SLICES];
pwm_hw_t fake_pwm_hw;

static uint32_t slice_counter(const slice_t *s, sim_time_t t)
{
    if (!s->enabled) {
        return s->c_base;
    }
    return (uint32_t)((s->c_base + (uint64_t)(t - s->t_base)) % (s->top + 1u));
}

// First wrap (counter TOP -> 0) strictly after time `after`.
static sim_time_t slice_next_wrap(const slice_t *s, sim_time_t after)
{
    if (!s->enabled) {
        return SIM_NEVER;
    }
    sim_time_t period = (sim_time_t)s->top + 1;
    sim_time_t first = s->t_base + (period - (sim_time_t)(s->c_base % period)) % period;
    if (first <= s->t_base) {
        first += period;  // a counter starting at 0 does not wrap at enable
    }
    if (first > after) {
        return first;
    }
    sim_time_t k = (after - first) / period + 1;
    return first + k * period;
}

static bool pwm_irq_asserted(void)
{
    for (unsigned i = 0; i < NUM_PWM_SLICES; ++i) {
        if (slices[i].inte && slices[i].intr) {
            return true;
        }
    }
    return false;
}

static bool pwm_pin_level(unsigned pin)
{
    const slice_t *s = &slices[(pin >> 1) & 7u];
    uint32_t level = s->cc[pin & 1u];
    if (!s->enabled) {
        return slice_counter(s, sim_now()) < level;
    }
    return slice_counter(s, sim_now()) < level;
}

bool mcu_pwm_pin_wave(unsigned pin, sim_time_t *first_rise, sim_time_t *period,
                      sim_time_t *high_cycles)
{
    const slice_t *s = &slices[(pin >> 1) & 7u];
    uint32_t level = s->cc[pin & 1u];
    if (pins[pin].func != GPIO_FUNC_PWM || !s->enabled || level == 0 || level > s->top) {
        return false;
    }
    sim_time_t p = (sim_time_t)s->top + 1;
    // The output rises when the counter wraps to zero.
    *first_rise = s->t_base + (p - (sim_time_t)(s->c_base % p)) % p;
    *period = p;
    *high_cycles = level;
    return true;
}

uint pwm_gpio_to_slice_num(uint gpio)
{
    FAKE_ENTRY();
    return (gpio >> 1) & 7u;
}

pwm_config pwm_get_default_config(void)
{
    FAKE_ENTRY();
    pwm_config c = {.csr = 0, .div = 1u << 4, .top = 0xffff};
    return c;
}

void pwm_config_set_wrap(pwm_config *c, uint16_t wrap)
{
    FAKE_ENTRY();
    c->top = wrap;
}

void pwm_init(uint slice_num, pwm_config *c, bool start)
{
    FAKE_ENTRY();
    slice_t *s = &slices[slice_num];
    if (c->csr != 0 || c->div != (1u << 4)) {
        sim_fatal("pwm_init: only the default divider and edge-aligned mode are modelled");
    }
    *s = (slice_t){.top = c->top, .t_base = sim_now(), .last_wrap = -1};
    s->enabled = start;
    if (start) {
        fake_pwm_hw.en |= 1u << slice_num;
    } else {
        fake_pwm_hw.en &= ~(1u << slice_num);
    }
    sim_effect("pwm init %u top=%u start=%d", slice_num, c->top, start);
}

void pwm_set_counter(uint slice_num, uint16_t c)
{
    FAKE_ENTRY();
    slice_t *s = &slices[slice_num];
    s->c_base = c;
    s->t_base = sim_now();
    sim_effect("pwm counter %u %u", slice_num, c);
}

uint16_t pwm_get_counter(uint slice_num)
{
    FAKE_ENTRY();
    return (uint16_t)slice_counter(&slices[slice_num], sim_now());
}

void pwm_set_gpio_level(uint gpio, uint16_t level)
{
    FAKE_ENTRY();
    slices[(gpio >> 1) & 7u].cc[gpio & 1u] = level;
    sim_effect("pwm level gpio=%u %u", gpio, level);
}

void pwm_clear_irq(uint slice_num)
{
    FAKE_ENTRY();
    slices[slice_num].intr = false;
}

void pwm_set_irq_enabled(uint slice_num, bool enabled)
{
    FAKE_ENTRY();
    slices[slice_num].inte = enabled;
    if (enabled) {
        fake_pwm_hw.inte |= 1u << slice_num;
    } else {
        fake_pwm_hw.inte &= ~(1u << slice_num);
    }
    sim_effect("pwm irq %u %d", slice_num, enabled);
    mcu_core0_irq_check();
}

static void pwm_enable_mask(uint32_t mask)
{
    sim_time_t t = sim_now();
    for (unsigned i = 0; i < NUM_PWM_SLICES; ++i) {
        if ((mask & (1u << i)) && !slices[i].enabled) {
            slices[i].enabled = true;
            slices[i].t_base = t;
            slices[i].last_wrap = t;
        }
    }
    fake_pwm_hw.en |= mask;
    sim_effect("pwm enable mask=0x%02x", mask);
}

// ---- ADC -----------------------------------------------------------------------------

adc_hw_t fake_adc_hw;
static unsigned adc_input;
static int adc_stuck[5] = {-1, -1, -1, -1, -1};
static sim_time_t adc_never_from = SIM_NEVER, adc_never_until = SIM_NEVER;
static sim_time_t adc_err_from = SIM_NEVER, adc_err_until = SIM_NEVER;
static int adc_fault_channel = -1;  // channel the timed injections apply to; -1 all
static const sim_time_t adc_conversion_cycles = 2 * SIM_CYCLES_PER_US;  // 96 clocks at 48 MHz

void mcu_inject_adc_stuck(int channel, int raw) { adc_stuck[channel] = raw; }
void mcu_inject_adc_never_ready(sim_time_t from, sim_time_t until)
{
    adc_never_from = from;
    adc_never_until = until;
}
void mcu_inject_adc_error(sim_time_t from, sim_time_t until)
{
    adc_err_from = from;
    adc_err_until = until;
}
void mcu_inject_adc_channel(int channel) { adc_fault_channel = channel; }

void adc_init(void)
{
    FAKE_ENTRY();
    fake_adc_hw.cs = ADC_CS_EN_BITS | ADC_CS_READY_BITS;
    sim_effect("adc init");
}

void adc_gpio_init(uint gpio)
{
    FAKE_ENTRY();
    pins[gpio].func = GPIO_FUNC_NULL;
    pins[gpio].in_en = false;
    sim_effect("adc gpio %u", gpio);
}

void adc_select_input(uint input)
{
    FAKE_ENTRY();
    adc_waiting_forever = false;
    adc_input = input;
    fake_adc_hw.cs = (fake_adc_hw.cs & ~ADC_CS_AINSEL_BITS) | (input << ADC_CS_AINSEL_LSB);
}

static uint16_t adc_quantize(double volts)
{
    // Ideal 12-bit converter on a 3.3 V reference, mid-tread: code k for
    // volts in [(k - 0.5), (k + 0.5)) LSB.
    double code = volts * 4096.0 / 3.3 + 0.5;
    if (code < 0.0) {
        return 0;
    }
    if (code >= 4095.0) {
        return 4095;
    }
    return (uint16_t)code;
}

static void adc_start(void)
{
    sim_time_t t0 = sim_now();
    unsigned ch = adc_input;
    fake_adc_hw.cs &= ~(ADC_CS_READY_BITS | ADC_CS_ERR_BITS);
    bool targeted = adc_fault_channel < 0 || (unsigned)adc_fault_channel == ch;
    if (targeted && t0 >= adc_never_from && t0 < adc_never_until) {
        adc_waiting_forever = true;
        sim_note("adc conversion ch=%u never completes (injected)", ch);
        return;
    }
    adc_waiting_forever = false;
    plant_advance(t0);
    double v = board_adc_volts(ch);
    uint16_t raw = adc_quantize(v);
    if (ch < 5 && adc_stuck[ch] >= 0) {
        raw = (uint16_t)adc_stuck[ch];
    }
    sim_wait_cycles(adc_conversion_cycles);
    *(volatile uint32_t *)&fake_adc_hw.result = raw;
    fake_adc_hw.cs |= ADC_CS_READY_BITS;
    if (targeted && t0 >= adc_err_from && t0 < adc_err_until) {
        fake_adc_hw.cs |= ADC_CS_ERR_BITS;
    }
    if (adc_capture_on && sim_ctx_kind() == SIM_CTX_ISR && adc_capture_n < 8) {
        adc_capture_raw[adc_capture_n] = raw;
        adc_capture_t[adc_capture_n] = t0;
        ++adc_capture_n;
    } else {
        sim_effect("adc ch=%u raw=%u", ch, raw);
    }
}

void hw_set_bits(io_rw_32 *addr, uint32_t mask)
{
    FAKE_ENTRY();
    if (addr == &fake_adc_hw.cs) {
        fake_adc_hw.cs |= mask & ~ADC_CS_START_ONCE_BITS;
        if (mask & ADC_CS_START_ONCE_BITS) {
            adc_start();
        }
        return;
    }
    if (addr == &fake_pwm_hw.en) {
        pwm_enable_mask(mask);
        return;
    }
    *addr |= mask;
}

void hw_clear_bits(io_rw_32 *addr, uint32_t mask)
{
    FAKE_ENTRY();
    if (addr == &fake_pwm_hw.en) {
        sim_fatal("disabling PWM slices is not modelled");
    }
    *addr &= ~mask;
}

// ---- SPI (PL022) -------------------------------------------------------------------

#define DR_SENTINEL 0xdead0000u

typedef struct {
    bool enabled;
    uint baud;
    sim_time_t bit_cycles;
    uint bits;
    int cpol, cpha, order;
    uint16_t txq[8];
    int txn;
    uint16_t rxq[8];
    int rxn;
    bool shifting;
    uint16_t shift_word;
    sim_time_t shift_end;
    bool write_pending, read_pending;
} spi_t;

spi_hw_t fake_spi_hw[2];
static spi_t spis[2];

static int spi_index(const spi_inst_t *spi) { return (const spi_hw_t *)spi == &fake_spi_hw[1]; }

void mcu_inject_spi_stall(sim_time_t from, sim_time_t until)
{
    spi_stall_from = from;
    spi_stall_until = until;
}

static bool spi_stalled(sim_time_t t) { return t >= spi_stall_from && t < spi_stall_until; }

static bool spi_has_pending(void) { return spis[0].txn > 0 || spis[0].shifting; }
static bool spi_word_in_progress(void) { return spis[0].shifting; }

static bool spi_format_ok(const spi_t *s)
{
    return s->bits == 16 && s->cpol == 0 && s->cpha == 1 && s->order == SPI_MSB_FIRST;
}

static void spi_start_next(spi_t *s, sim_time_t t)
{
    if (s->shifting || s->txn == 0 || spi_stalled(t)) {
        return;
    }
    s->shift_word = s->txq[0];
    memmove(s->txq, s->txq + 1, (size_t)(s->txn - 1) * sizeof(s->txq[0]));
    --s->txn;
    s->shifting = true;
    s->shift_end = t + (sim_time_t)s->bits * s->bit_cycles;
}

// Completes words whose last bit has been clocked by time t.
static void spi_update(int index, sim_time_t t)
{
    spi_t *s = &spis[index];
    for (;;) {
        if (!s->shifting) {
            spi_start_next(s, t);
            if (!s->shifting) {
                return;
            }
        }
        if (s->shift_end > t) {
            return;
        }
        sim_time_t end = s->shift_end;
        s->shifting = false;
        uint16_t rx = 0;
        if (index == 0) {
            plant_advance(end);
            rx = board_spi_word(s->shift_word, spi_format_ok(s));
            if (frame.open && frame.n < 16) {
                frame.tx[frame.n] = s->shift_word;
                frame.rx[frame.n] = rx;
                ++frame.n;
            } else if (!frame.open) {
                sim_effect("spi word without chip select tx=%04x", s->shift_word);
            }
        }
        if (s->rxn < 8) {
            s->rxq[s->rxn++] = rx;
        }
        if (s->txn > 0 && !spi_stalled(end)) {
            spi_start_next(s, end);
        }
    }
}

static void spi_sync_all(void)
{
    for (int i = 0; i < 2; ++i) {
        spi_t *s = &spis[i];
        spi_hw_t *hw = &fake_spi_hw[i];
        if (s->write_pending) {
            s->write_pending = false;
            if (hw->dr != DR_SENTINEL) {
                if (s->txn < 8) {
                    s->txq[s->txn++] = (uint16_t)hw->dr;
                }
                hw->dr = 0;
            }
        }
        if (s->read_pending) {
            s->read_pending = false;
            if (s->rxn > 0) {
                memmove(s->rxq, s->rxq + 1, (size_t)(s->rxn - 1) * sizeof(s->rxq[0]));
                --s->rxn;
            }
        }
        if (s->enabled) {
            spi_update(i, sim_now());
        }
    }
}

static sim_time_t spi_next_event(void)
{
    sim_time_t t = SIM_NEVER;
    for (int i = 0; i < 2; ++i) {
        const spi_t *s = &spis[i];
        if (s->shifting && s->shift_end < t) {
            t = s->shift_end;
        }
        if (!s->shifting && s->txn > 0 && spi_stall_until > sim_now() && spi_stall_until < t) {
            t = spi_stall_until;
        }
    }
    return t;
}

uint spi_init(spi_inst_t *spi, uint baudrate)
{
    FAKE_ENTRY();
    int i = spi_index(spi);
    spi_t *s = &spis[i];
    // Clock divider search as in the SDK's spi_set_baudrate().
    uint32_t freq_in = sys_hz;
    uint32_t prescale, postdiv;
    for (prescale = 2; prescale <= 254; prescale += 2) {
        if (freq_in < (prescale + 2) * 256ull * baudrate) {
            break;
        }
    }
    for (postdiv = 256; postdiv > 1; --postdiv) {
        if (freq_in / (prescale * (postdiv - 1)) > baudrate) {
            break;
        }
    }
    *s = (spi_t){.enabled = true, .bits = 8, .order = SPI_MSB_FIRST};
    s->baud = freq_in / (prescale * postdiv);
    // Bit time in simulated cycles (the time base is always 150 MHz).
    s->bit_cycles = (sim_time_t)prescale * postdiv * SIM_SYS_HZ / freq_in;
    fake_spi_hw[i].dr = 0;
    sim_effect("spi init %d %u -> %u", i, baudrate, s->baud);
    return s->baud;
}

void spi_deinit(spi_inst_t *spi)
{
    FAKE_ENTRY();
    int i = spi_index(spi);
    spis[i] = (spi_t){0};
    sim_effect("spi deinit %d", i);
}

void spi_set_format(spi_inst_t *spi, uint data_bits, spi_cpol_t cpol, spi_cpha_t cpha,
                    spi_order_t order)
{
    FAKE_ENTRY();
    int i = spi_index(spi);
    spi_t *s = &spis[i];
    s->bits = data_bits;
    s->cpol = cpol;
    s->cpha = cpha;
    s->order = order;
    sim_effect("spi format %d bits=%u cpol=%d cpha=%d %s", i, data_bits, cpol, cpha,
               order == SPI_MSB_FIRST ? "msb" : "lsb");
}

bool spi_is_writable(const spi_inst_t *spi)
{
    FAKE_ENTRY();
    int i = spi_index(spi);
    spi_t *s = &spis[i];
    if (!s->enabled || s->txn >= 8) {
        return false;
    }
    fake_spi_hw[i].dr = DR_SENTINEL;
    s->write_pending = true;
    return true;
}

bool spi_is_readable(const spi_inst_t *spi)
{
    FAKE_ENTRY();
    int i = spi_index(spi);
    spi_t *s = &spis[i];
    if (!s->enabled) {
        return false;
    }
    if (s->rxn == 0 && s->shifting) {
        sim_wait_until(s->shift_end);
        mcu_sync();
    }
    if (s->rxn == 0) {
        return false;
    }
    fake_spi_hw[i].dr = s->rxq[0];
    s->read_pending = true;
    return true;
}

bool spi_is_busy(const spi_inst_t *spi)
{
    FAKE_ENTRY();
    int i = spi_index(spi);
    spi_t *s = &spis[i];
    if (!s->enabled || (!s->shifting && s->txn == 0)) {
        return false;
    }
    if (s->shifting) {
        sim_wait_until(s->shift_end);
        mcu_sync();
    }
    return s->shifting || s->txn > 0;
}

// ---- I2C controller ------------------------------------------------------------------

i2c_inst_t fake_i2c_inst[2] = {{0}, {1}};
static uint i2c_baud[2];

uint i2c_init(i2c_inst_t *i2c, uint baudrate)
{
    FAKE_ENTRY();
    // SDK: period = round(freq_in / baud); actual = freq_in / period.
    uint32_t period = (sys_hz + baudrate / 2) / baudrate;
    i2c_baud[i2c->index] = sys_hz / period;
    sim_effect("i2c init %d %u -> %u", i2c->index, baudrate, i2c_baud[i2c->index]);
    return i2c_baud[i2c->index];
}

void i2c_deinit(i2c_inst_t *i2c)
{
    FAKE_ENTRY();
    i2c_baud[i2c->index] = 0;
    sim_effect("i2c deinit %d", i2c->index);
}

static sim_time_t i2c_bits(int index, unsigned bits)
{
    uint baud = i2c_baud[index] ? i2c_baud[index] : 100000;
    return (sim_time_t)bits * SIM_SYS_HZ / baud;
}

static void hex_bytes(char *out, size_t size, const uint8_t *d, size_t n)
{
    size_t k = 0;
    out[0] = 0;
    for (size_t i = 0; i < n && k + 4 < size; ++i) {
        k += (size_t)snprintf(out + k, size - k, "%s%02x", i ? " " : "", d[i]);
    }
}

static sim_time_t i2c_last_write = -1;
sim_time_t mcu_last_i2c_write(void) { return i2c_last_write; }

int i2c_write_timeout_us(i2c_inst_t *i2c, uint8_t addr, const uint8_t *src, size_t len,
                         bool nostop, uint timeout_us)
{
    FAKE_ENTRY();
    i2c_last_write = sim_now();
    char hex[64];
    hex_bytes(hex, sizeof(hex), src, len);
    if (!i2c_baud[i2c->index]) {
        sim_effect("i2c write %02x [%s] on disabled controller -> %d", addr, hex,
                   PICO_ERROR_GENERIC);
        return PICO_ERROR_GENERIC;
    }
    int ack = tmp100_write(addr, src, (unsigned)len);
    int result;
    if (ack < 0) {
        sim_wait_cycles((sim_time_t)timeout_us * SIM_CYCLES_PER_US);
        result = PICO_ERROR_TIMEOUT;
    } else if (ack == 0) {
        sim_wait_cycles(i2c_bits(i2c->index, 1 + 9 + 1));
        result = PICO_ERROR_GENERIC;
    } else {
        sim_wait_cycles(i2c_bits(i2c->index, 1 + 9 * (1 + (unsigned)len) + (nostop ? 0 : 1)));
        result = (int)len;
    }
    sim_effect("i2c write %02x [%s] stop=%d -> %d", addr, hex, !nostop, result);
    return result;
}

int i2c_read_timeout_us(i2c_inst_t *i2c, uint8_t addr, uint8_t *dst, size_t len, bool nostop,
                        uint timeout_us)
{
    FAKE_ENTRY();
    if (!i2c_baud[i2c->index]) {
        sim_effect("i2c read %02x len=%zu on disabled controller -> %d", addr, len,
                   PICO_ERROR_GENERIC);
        return PICO_ERROR_GENERIC;
    }
    int ack = tmp100_read(addr, dst, (unsigned)len);
    int result;
    if (ack < 0) {
        sim_wait_cycles((sim_time_t)timeout_us * SIM_CYCLES_PER_US);
        result = PICO_ERROR_TIMEOUT;
    } else if (ack == 0) {
        sim_wait_cycles(i2c_bits(i2c->index, 1 + 9 + 1));
        result = PICO_ERROR_GENERIC;
    } else {
        sim_wait_cycles(i2c_bits(i2c->index, 1 + 9 * (1 + (unsigned)len) + (nostop ? 0 : 1)));
        result = (int)len;
    }
    char hex[64] = "";
    if (result > 0) {
        hex_bytes(hex, sizeof(hex), dst, len);
    }
    sim_effect("i2c read %02x len=%zu stop=%d -> %d [%s]", addr, len, !nostop, result, hex);
    return result;
}

// ---- Scheduler hooks ------------------------------------------------------------------

sim_time_t mcu_next_event(void)
{
    sim_time_t now = sim_now();
    sim_time_t t = spi_next_event();
    for (unsigned i = 0; i < NUM_PWM_SLICES; ++i) {
        sim_time_t w = slice_next_wrap(&slices[i], slices[i].last_wrap);
        if (w < t) {
            t = w;
        }
    }
    for (int a = 0; a < 4; ++a) {
        if (alarm_armed[a]) {
            sim_time_t w = sim_time_of_us64(alarm_target[a]);
            if (w < now) {
                w = now;
            }
            if (w < t) {
                t = w;
            }
        }
    }
    if (pwm_irq_blocked_until > now && pwm_irq_blocked_until < t && pwm_irq_asserted()) {
        t = pwm_irq_blocked_until;
    }
    return t;
}

void mcu_fire_events(sim_time_t t)
{
    mcu_sync();
    for (unsigned i = 0; i < NUM_PWM_SLICES; ++i) {
        slice_t *s = &slices[i];
        sim_time_t w = slice_next_wrap(s, s->last_wrap);
        if (w <= t) {
            s->last_wrap = w;
            s->intr = true;
        }
    }
    for (int a = 0; a < 4; ++a) {
        if (alarm_armed[a] && sim_time_of_us64(alarm_target[a]) <= t) {
            alarm_armed[a] = false;
            alarm_fired[a] = true;
        }
    }
    mcu_core0_irq_check();
}

__attribute__((constructor)) static void fake_sdk_init(void)
{
    pins_reset();
    // The SDK runtime sets every IRQ to the default priority at start-up.
    for (unsigned n = 0; n < FAKE_IRQ_COUNT; ++n) {
        irqs[n].priority[0] = irqs[n].priority[1] = PICO_DEFAULT_IRQ_PRIORITY;
    }
}
