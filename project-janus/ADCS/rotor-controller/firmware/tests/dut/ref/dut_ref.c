// dut.h for the reference C firmware (tests/reference/ at fc06ac3).
#include "../dut.h"

#include "../../fakes/fake_access.h"
#include "../../reference/drive.h"
#include "../../sim/sim.h"

int firmware_main(void);
const volatile drive_status_t *ref_drive_live(void);
int ref_app_fault(void);

static sim_co_t *core0;

static void core0_entry(void)
{
    sim_ctx_push(SIM_CTX_MAIN, "main");
    firmware_main();
    sim_fatal("firmware main returned");
}

const char *dut_name(void) { return "ref-c-fc06ac3"; }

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

void dut_observe(dut_obs_t *out)
{
    const volatile drive_status_t *s = ref_drive_live();
    out->drive_state = (int)s->state;
    out->drive_fault = (int)s->fault;
    out->app_fault = ref_app_fault();
    out->hall_state = s->hall_state;
    out->calibrated = s->calibrated ? 1 : 0;
    out->driver_status = s->driver_status;
    out->speed_rpm = s->speed_rpm;
    out->target_rpm = s->target_rpm;
    out->iq_a = s->iq_a;
}
