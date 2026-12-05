// Scheduler, coroutines, trace writer and run-time checks. See sim.h.
#define _XOPEN_SOURCE 600
#include "sim.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ucontext.h>

#include "../dut/dut.h"
#include "hw.h"
#include "monitor.h"

#pragma clang diagnostic ignored "-Wdeprecated-declarations"

// ---- Coroutines -------------------------------------------------------------

#define CTX_DEPTH 16
typedef struct {
    sim_ctx_kind_t kind;
    const char *label;
} ctx_entry_t;

struct sim_co {
    const char *name;
    ucontext_t uc;
    ucontext_t *resumer;
    struct sim_co *resumer_co;
    void (*entry)(void);
    void *stack;
    bool running;
    bool finished;
    ctx_entry_t ctx[CTX_DEPTH];
    int depth;
};

static struct sim_co root_co = {.name = "scheduler", .ctx = {{SIM_CTX_SCHED, "sim"}}, .depth = 1};
static struct sim_co *current_co = &root_co;
static struct sim_co *trampoline_co;

static void co_trampoline(void)
{
    struct sim_co *co = trampoline_co;
    co->entry();
    co->finished = true;
    sim_co_yield();
    sim_fatal("coroutine %s resumed after it finished", co->name);
}

sim_co_t *sim_co_create(const char *name, void (*entry)(void))
{
    struct sim_co *co = calloc(1, sizeof(*co));
    const size_t stack = 8u << 20;
    co->name = name;
    co->entry = entry;
    co->stack = malloc(stack);
    if (!co || !co->stack || getcontext(&co->uc) != 0) {
        sim_fatal("cannot create coroutine %s", name);
    }
    co->uc.uc_stack.ss_sp = co->stack;
    co->uc.uc_stack.ss_size = stack;
    co->uc.uc_link = NULL;
    makecontext(&co->uc, co_trampoline, 0);
    co->ctx[0] = (ctx_entry_t){SIM_CTX_SCHED, "sim"};
    co->depth = 1;
    return co;
}

void sim_co_resume(sim_co_t *co)
{
    if (co->finished) {
        return;
    }
    if (co->running || co == current_co) {
        sim_fatal("coroutine %s resumed while running", co->name);
    }
    struct sim_co *self = current_co;
    co->resumer_co = self;
    co->running = true;
    current_co = co;
    trampoline_co = co;
    swapcontext(&self->uc, &co->uc);
    current_co = self;
}

void sim_co_yield(void)
{
    struct sim_co *self = current_co;
    if (self == &root_co) {
        sim_fatal("yield from the scheduler context");
    }
    self->running = false;
    swapcontext(&self->uc, &self->resumer_co->uc);
}

bool sim_co_running(const sim_co_t *co) { return co->running; }
bool sim_co_finished(const sim_co_t *co) { return co->finished; }

void sim_ctx_push(sim_ctx_kind_t kind, const char *label)
{
    if (current_co->depth >= CTX_DEPTH) {
        sim_fatal("context stack overflow");
    }
    current_co->ctx[current_co->depth++] = (ctx_entry_t){kind, label};
}

void sim_ctx_pop(void)
{
    if (current_co->depth <= 1) {
        sim_fatal("context stack underflow");
    }
    --current_co->depth;
}

sim_ctx_kind_t sim_ctx_kind(void) { return current_co->ctx[current_co->depth - 1].kind; }
const char *sim_ctx_label(void) { return current_co->ctx[current_co->depth - 1].label; }

int sim_ctx_core(void)
{
    switch (sim_ctx_kind()) {
    case SIM_CTX_MAIN:
    case SIM_CTX_ISR:
        return 0;
    case SIM_CTX_CORE1:
    case SIM_CTX_CORE1_ISR:
        return 1;
    default:
        return -1;
    }
}

// ---- Time -----------------------------------------------------------------------

static sim_time_t now_cycles;
static uint64_t timer_offset_us;

sim_time_t sim_now(void) { return now_cycles; }
uint64_t sim_time_us64(void) { return timer_offset_us + (uint64_t)(now_cycles / SIM_CYCLES_PER_US); }
void sim_set_timer_offset_us(uint64_t offset) { timer_offset_us = offset; }
uint64_t sim_timer_offset_us(void) { return timer_offset_us; }

sim_time_t sim_time_of_us64(uint64_t us)
{
    if (us <= timer_offset_us) {
        return 0;
    }
    return (sim_time_t)(us - timer_offset_us) * SIM_CYCLES_PER_US;
}

// ---- Scenario coroutine -----------------------------------------------------------

static sim_co_t *scenario_co;
static void (*scenario_fn)(void);
static sim_time_t scenario_wake = SIM_NEVER;

static void scenario_entry(void)
{
    sim_ctx_push(SIM_CTX_SCENARIO, "scn");
    scenario_fn();
    sim_ctx_pop();
    scenario_wake = SIM_NEVER;
}

void sim_scenario_wait_until(sim_time_t t)
{
    if (current_co != scenario_co) {
        sim_fatal("sim_scenario_wait_until outside the scenario");
    }
    scenario_wake = t < now_cycles ? now_cycles : t;
    sim_co_yield();
}

// ---- Event loop ---------------------------------------------------------------------

static sim_time_t next_event_time(void)
{
    sim_time_t t = scenario_wake;
    sim_time_t c = canbus_next_event();
    sim_time_t m = mcu_next_event();
    if (c < t) {
        t = c;
    }
    if (m < t) {
        t = m;
    }
    return t;
}

static void set_time(sim_time_t t)
{
    if (t > now_cycles) {
        now_cycles = t;
    }
}

static void fire_events(sim_time_t t)
{
    // Order at equal times: scenario actions, CAN bus, then MCU timers.
    if (scenario_wake <= t) {
        scenario_wake = SIM_NEVER;
        plant_advance(now_cycles);
        sim_co_resume(scenario_co);
        plant_advance(now_cycles);
    }
    if (canbus_next_event() <= t) {
        canbus_fire(t);
    }
    if (mcu_next_event() <= t) {
        mcu_fire_events(t);
    }
    monitor_poll();
}

void sim_wait_until(sim_time_t t)
{
    if (current_co == scenario_co) {
        sim_fatal("the scenario cannot block in firmware time; use sim_scenario_wait_until");
    }
    int core = sim_ctx_core();
    if (core == 1) {
        sim_fatal("core-1 code waited on simulated time (%s)", sim_ctx_label());
    }
    for (;;) {
        sim_time_t te = next_event_time();
        if (te > t) {
            break;
        }
        set_time(te);
        fire_events(te);
    }
    set_time(t);
    plant_advance(now_cycles);
}

void sim_wait_cycles(sim_time_t dt)
{
    if (dt > 0) {
        sim_wait_until(now_cycles + dt);
    }
}

// ---- Core 0 main loop and core 1 ------------------------------------------------

static bool main_busy;
static long busy_iterations;
static sim_co_t *core1_co;
static bool core1_event;
static bool core1_waiting;
static void (*core1_entry_fn)(void);

static void core1_entry(void)
{
    sim_ctx_push(SIM_CTX_CORE1, "core1");
    core1_entry_fn();
    sim_fatal("core-1 entry function returned");
}

void sim_loop_boundary(void)
{
    if (sim_ctx_kind() != SIM_CTX_MAIN) {
        return;
    }
    if (main_busy) {
        main_busy = false;
        if (++busy_iterations > 100000) {
            sim_fatal("main loop recorded effects on 100000 consecutive iterations");
        }
        return;
    }
    busy_iterations = 0;
    sim_co_yield();
}

void sim_core1_launch(void (*entry)(void))
{
    if (core1_co) {
        sim_fatal("core 1 launched twice");
    }
    core1_entry_fn = entry;
    core1_co = sim_co_create("core1", core1_entry);
    core1_event = true;
    sim_co_resume(core1_co);
}

void sim_core1_wfe(void)
{
    if (sim_ctx_core() != 1) {
        return;  // WFE on core 0 is not used by the firmware; treat as a no-op.
    }
    if (core1_event) {
        core1_event = false;
        return;
    }
    core1_waiting = true;
    sim_co_yield();
    core1_waiting = false;
    core1_event = false;
}

void sim_core1_run(void)
{
    if (!core1_co || !core1_waiting || !core1_event || sim_co_running(core1_co)) {
        return;
    }
    sim_co_resume(core1_co);
}

void sim_sev(void)
{
    core1_event = true;
    if (sim_ctx_kind() == SIM_CTX_MAIN) {
        main_busy = true;
    }
    if (sim_ctx_core() != 1) {
        dut_core1_until_idle();
    }
}

// ---- Trace ----------------------------------------------------------------------------

static FILE *trace;
static char trace_path[1024];
static int checks, failures;

void sim_format_time(char *buf, size_t size, sim_time_t t)
{
    long long us = t / SIM_CYCLES_PER_US;
    long long ns = (t % SIM_CYCLES_PER_US) * 1000 / SIM_CYCLES_PER_US;
    snprintf(buf, size, "%lld.%03lld", us, ns);
}

void sim_trace_open(const char *path, const char *scenario, const char *dut)
{
    snprintf(trace_path, sizeof(trace_path), "%s", path);
    trace = fopen(path, "w");
    if (!trace) {
        fprintf(stderr, "cannot open %s\n", path);
        exit(3);
    }
    setvbuf(trace, NULL, _IOFBF, 1 << 20);
    fprintf(trace, "# Finertia firmware golden trace, format 1\n");
    fprintf(trace, "# scenario %s\n", scenario);
    fprintf(trace, "# dut %s\n", dut);
    fprintf(trace, "# Lines starting with # are not compared. See tests/README.md for fields.\n");
}

static void trace_vline(char kind, const char *ctx, const char *fmt, va_list ap)
{
    if (!trace) {
        return;
    }
    char t[32];
    sim_format_time(t, sizeof(t), now_cycles);
    if (ctx) {
        fprintf(trace, "%c %s %s ", kind, t, ctx);
    } else {
        fprintf(trace, "%c %s ", kind, t);
    }
    vfprintf(trace, fmt, ap);
    fputc('\n', trace);
}

void sim_effect(const char *fmt, ...)
{
    if (sim_ctx_kind() == SIM_CTX_MAIN) {
        main_busy = true;
    }
    va_list ap;
    va_start(ap, fmt);
    trace_vline('E', sim_ctx_label(), fmt, ap);
    va_end(ap);
}

void sim_note(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    trace_vline('M', NULL, fmt, ap);
    va_end(ap);
}

void sim_trace_line(const char *fmt, ...)
{
    if (!trace) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    vfprintf(trace, fmt, ap);
    va_end(ap);
    fputc('\n', trace);
}

void sim_check(bool ok, const char *fmt, ...)
{
    ++checks;
    if (!ok) {
        ++failures;
    }
    char text[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    char t[32];
    sim_format_time(t, sizeof(t), now_cycles);
    if (trace) {
        fprintf(trace, "CHECK %s %s %s\n", t, ok ? "PASS" : "FAIL", text);
    }
    if (!ok) {
        fprintf(stderr, "CHECK FAIL at %s us: %s\n", t, text);
    }
}

int sim_check_failures(void) { return failures; }

void sim_fatal(const char *fmt, ...)
{
    char text[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    char t[32];
    sim_format_time(t, sizeof(t), now_cycles);
    fprintf(stderr, "harness error at %s us: %s\n", t, text);
    if (trace) {
        fprintf(trace, "FATAL %s %s\n", t, text);
        fclose(trace);
    }
    exit(3);
}

// ---- Observation records -------------------------------------------------------------

static dut_obs_t last_obs;
static bool have_obs;
static sim_time_t last_record;

static void write_obs(char kind, const dut_obs_t *o, const char *extra)
{
    if (!trace) {
        return;
    }
    uint16_t duty[3] = {0, 0, 0};
    mcu_last_duty(duty);
    char t[32];
    sim_format_time(t, sizeof(t), now_cycles);
    fprintf(trace, "%c %s st=%d f=%d af=%d hall=%d cal=%d dst=%u duty=%u,%u,%u%s rpm~%.9g tgt~%.9g iq~%.9g",
            kind, t, o->drive_state, o->drive_fault, o->app_fault, o->hall_state, o->calibrated,
            o->driver_status, duty[0], duty[1], duty[2], extra ? extra : "", (double)o->speed_rpm,
            (double)o->target_rpm, (double)o->iq_a);
    if (kind != 'K') {
        // Plant state on state changes and heartbeats only; control-cycle
        // records carry firmware quantities, which determine the plant.
        plant_obs_t p;
        plant_observe(&p);
        fprintf(trace, " | sleep=%d prpm~%.9g pth~%.9g pia~%.9g pib~%.9g piq~%.9g",
                p.nsleep ? 0 : 1, p.rpm, p.theta_e, p.ia, p.ib, p.iq);
    }
    fputc('\n', trace);
    last_record = now_cycles;
}

static bool obs_changed(const dut_obs_t *a, const dut_obs_t *b)
{
    return a->drive_state != b->drive_state || a->drive_fault != b->drive_fault ||
           a->app_fault != b->app_fault || a->calibrated != b->calibrated ||
           a->driver_status != b->driver_status;
}

static void note_obs(const dut_obs_t *o)
{
    if (have_obs) {
        monitor_state_change(last_obs.drive_state, o->drive_state);
    }
    last_obs = *o;
    have_obs = true;
}

void sim_after_pwm_isr(sim_time_t isr_start, int adc_count, const uint16_t *adc_raw,
                       const sim_time_t *adc_time)
{
    dut_obs_t o;
    dut_observe(&o);
    if (adc_count > 0) {
        char extra[256];
        int n = snprintf(extra, sizeof(extra), " adc=");
        for (int i = 0; i < adc_count && n < (int)sizeof(extra) - 32; ++i) {
            n += snprintf(extra + n, sizeof(extra) - (size_t)n, "%s%u@%lld", i ? "," : "",
                          adc_raw[i], (long long)(adc_time[i] - isr_start));
        }
        write_obs('K', &o, extra);
        monitor_control_cycle(&o);
    } else if (!have_obs || obs_changed(&o, &last_obs)) {
        write_obs('S', &o, NULL);
    }
    note_obs(&o);
}

void sim_check_observation(void)
{
    dut_obs_t o;
    dut_observe(&o);
    if (!have_obs || obs_changed(&o, &last_obs)) {
        write_obs('S', &o, NULL);
    } else if (now_cycles - last_record >= SIM_MS(10)) {
        write_obs('H', &o, NULL);
    }
    note_obs(&o);
}

// ---- Top level --------------------------------------------------------------------------

static void finish(void)
{
    monitor_finish();
    char t[32];
    sim_format_time(t, sizeof(t), now_cycles);
    if (trace) {
        fprintf(trace, "END %s checks=%d failures=%d\n", t, checks, failures);
        fclose(trace);
        trace = NULL;
    }
    exit(0);
}

void sim_run(void (*scenario)(void))
{
    board_init();
    scenario_fn = scenario;
    scenario_co = sim_co_create("scenario", scenario_entry);
    // The script runs first so it can set board conditions before reset.
    sim_co_resume(scenario_co);
    if (sim_co_finished(scenario_co)) {
        finish();
    }
    dut_start();
    sim_time_t last_idle = now_cycles;
    for (;;) {
        sim_check_observation();
        if (sim_co_finished(scenario_co)) {
            finish();
        }
        sim_time_t t = next_event_time();
        sim_time_t tick = last_idle + SIM_US(25);
        if (tick < t) {
            t = tick;
        }
        sim_wait_until(t);
        dut_main_until_idle();
        dut_core1_until_idle();
        last_idle = now_cycles;
    }
}
