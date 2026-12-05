// dut.h for the C++ port (src/control, src/hw, src/drive, src/app). Same
// structure as dut/ref/dut_ref.c; the firmware entry point and the state
// read are in main_cxx.cpp.
#include "../dut.h"

#include "../../fakes/fake_access.h"
#include "../../sim/sim.h"

int firmware_main();
void cxx_observe(dut_obs_t *out);

namespace {

sim_co_t *core0 = nullptr;

void core0_entry(void)
{
    sim_ctx_push(SIM_CTX_MAIN, "main");
    firmware_main();
    sim_fatal("firmware main returned");
}

}  // namespace

extern "C" {

const char *dut_name(void) { return "cxx"; }

void dut_start(void)
{
    core0 = sim_co_create("core0", core0_entry);
    dut_main_until_idle();
}

void dut_main_until_idle(void)
{
    if (core0 && !sim_co_running(core0)) {
        sim_co_resume(core0);
    }
}

void dut_pwm_wrap_irq(void)
{
    irq_handler_t h = fake_irq_handler(0, PWM_IRQ_WRAP_0);
    if (!h) {
        sim_fatal("no PWM_IRQ_WRAP_0 handler");
    }
    h();
}

void dut_timer_irq(unsigned alarm)
{
    hardware_alarm_callback_t cb = fake_alarm_callback(alarm);
    if (!cb) {
        sim_fatal("alarm %u fired without a callback", alarm);
    }
    cb(alarm);
}

void dut_can_irq(void)
{
    irq_handler_t h = fake_irq_handler(1, PIO0_IRQ_0);
    if (!h) {
        sim_fatal("no PIO0_IRQ_0 handler on core 1");
    }
    h();
}

void dut_core1_until_idle(void) { sim_core1_run(); }

void dut_observe(dut_obs_t *out) { cxx_observe(out); }

}  // extern "C"
