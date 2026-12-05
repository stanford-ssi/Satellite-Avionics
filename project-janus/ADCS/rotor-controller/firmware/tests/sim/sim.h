// Deterministic discrete-event simulator for the Finertia firmware tests.
//
// Time base: one tick is one cycle of the simulated 150 MHz RP2350 system
// clock. Nothing in the simulator reads wall time.
//
// Execution model:
// - The scheduler runs on the host thread. Core-0 thread code (the firmware
//   main), core-1 thread code and the scenario script each run as a
//   coroutine. Only one runs at a time, so execution is deterministic.
// - Interrupt handlers run synchronously, nested on whichever stack advanced
//   time past their trigger, exactly as a preempting ISR nests on the stack
//   of the code it interrupts.
// - Firmware code takes no simulated time except where it waits on modelled
//   hardware: busy waits, sleep_us, SPI words on the wire, ADC conversions
//   and I2C transfers. Those waits call sim_wait_until(), which delivers any
//   interrupts and scheduled events that fall inside the wait.
// - After every event the scheduler runs core-0 main-loop iterations until
//   one iteration records no external effect (sim_loop_boundary), then
//   advances to the next event. If no event is due within 25 us the
//   scheduler still runs one main-loop iteration after 25 us.
#ifndef SIM_H
#define SIM_H

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SIM_SYS_HZ 150000000LL
#define SIM_CYCLES_PER_US 150LL
#define SIM_US(x) ((int64_t)((x) * SIM_CYCLES_PER_US))
#define SIM_MS(x) ((int64_t)((x) * 1000.0 * SIM_CYCLES_PER_US))

typedef int64_t sim_time_t;

// Current simulated time in system clock cycles since simulated reset.
sim_time_t sim_now(void);
static inline double sim_cycles_to_s(sim_time_t t) { return (double)t / (double)SIM_SYS_HZ; }
// Microsecond timer value (includes the configurable start offset).
uint64_t sim_time_us64(void);
void sim_set_timer_offset_us(uint64_t offset);
uint64_t sim_timer_offset_us(void);
// Simulated time of a microsecond timer value.
sim_time_t sim_time_of_us64(uint64_t us);

// Blocks the current context until time t, delivering due events.
void sim_wait_until(sim_time_t t);
void sim_wait_cycles(sim_time_t dt);

// ---- Coroutines -----------------------------------------------------------
typedef struct sim_co sim_co_t;
sim_co_t *sim_co_create(const char *name, void (*entry)(void));
// Switches to co; returns when co calls sim_co_yield().
void sim_co_resume(sim_co_t *co);
void sim_co_yield(void);
bool sim_co_running(const sim_co_t *co);
bool sim_co_finished(const sim_co_t *co);

// ---- Execution context labels (for traces and effect attribution) ---------
typedef enum {
    SIM_CTX_SCHED = 0,   // scheduler / simulated hardware
    SIM_CTX_MAIN,        // core-0 thread mode (firmware main)
    SIM_CTX_ISR,         // core-0 interrupt handler
    SIM_CTX_CORE1,       // core-1 thread mode
    SIM_CTX_CORE1_ISR,   // core-1 interrupt handler
    SIM_CTX_SCENARIO,    // test script
} sim_ctx_kind_t;
void sim_ctx_push(sim_ctx_kind_t kind, const char *label);
void sim_ctx_pop(void);
sim_ctx_kind_t sim_ctx_kind(void);
const char *sim_ctx_label(void);
// Core executing the current context: 0, 1, or -1 for scheduler/scenario.
int sim_ctx_core(void);

// ---- Core 0 main loop and core 1 ------------------------------------------
// Called by tight_loop_contents() once per main-loop iteration.
void sim_loop_boundary(void);
void sim_core1_launch(void (*entry)(void));
void sim_core1_wfe(void);
void sim_sev(void);
// Resumes core-1 thread code if it is waiting and has an event.
void sim_core1_run(void);

// ---- Trace output ---------------------------------------------------------
// Opens the trace file and writes the header.
void sim_trace_open(const char *path, const char *scenario, const char *dut);
// External effect of firmware code: "E <time> <ctx> <text>". Counts toward
// main-loop busy detection when issued from core-0 thread code.
void sim_effect(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
// Model or harness note: "M <time> <text>". Never counts as firmware work.
void sim_note(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
// Raw line (already formatted, without time).
void sim_trace_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void sim_format_time(char *buf, size_t size, sim_time_t t);

// Observation records written by the scheduler (K, S, H). See README.
void sim_after_pwm_isr(sim_time_t isr_start, int adc_count, const uint16_t *adc_raw,
                       const sim_time_t *adc_time);
void sim_check_observation(void);

// Checks: count pass/fail and write "CHECK <time> PASS|FAIL <text>".
void sim_check(bool ok, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
int sim_check_failures(void);

// ---- Scenario control -----------------------------------------------------
// Runs the scenario script and the firmware until the script returns, then
// writes the trailer, closes the trace and exits the process.
void sim_run(void (*scenario)(void));
// From the scenario coroutine: wait until simulated time t.
void sim_scenario_wait_until(sim_time_t t);

// Fatal harness error: prints, writes it to the trace, exits with status 3.
void sim_fatal(const char *fmt, ...) __attribute__((format(printf, 1, 2), noreturn));

#ifdef __cplusplus
}
#endif

#endif
