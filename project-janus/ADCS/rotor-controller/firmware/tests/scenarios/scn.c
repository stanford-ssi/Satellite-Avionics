// Scenario helper implementation. See scn.h.
#include "scn.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "can2040.h"

// Starting gains from the test brief. The current-loop zero cancels the
// winding pole: Ki/Kp = 652 / 0.0454 = 14361 s^-1, R/L = 3.485 / 243e-6 =
// 14342 s^-1. Speed loop: Kp 2.60e-4 A/rpm, Ki 1.63e-3 A/(rpm s).
const scn_gains_t scn_default_gains = {
    .current_kp = 0.0454f,
    .current_ki = 652.0f,
    .speed_kp = 2.60e-4f,
    .speed_ki = 1.63e-3f,
    .limit_a = 0.100f,
    .max_rpm = 3000.0f,
};

double scn_now_us(void) { return (double)sim_now() / SIM_CYCLES_PER_US; }

void scn_wait_us(double us)
{
    sim_scenario_wait_until(sim_now() + (sim_time_t)llround(us * SIM_CYCLES_PER_US));
}

void scn_wait_until_us(double t_us)
{
    sim_scenario_wait_until((sim_time_t)llround(t_us * SIM_CYCLES_PER_US));
}

void scn_step(const char *fmt, ...)
{
    char text[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    sim_note("scn: %s", text);
}

// ---- CAN ----------------------------------------------------------------------------

static int replies_seen;

void scn_send(uint32_t id, const uint8_t *data, uint8_t dlc) { can_send(id, data, dlc, sim_now()); }

int scn_cmd(const uint8_t *data, uint8_t dlc, uint8_t reply[8])
{
    replies_seen = can_tx_count();
    scn_send(CAN_CMD_ID, data, dlc);
    uint8_t opcode = dlc ? data[0] : 0;
    sim_time_t deadline = sim_now() + SIM_MS(20);
    while (sim_now() < deadline) {
        scn_wait_us(20);
        while (replies_seen < can_tx_count()) {
            const can_frame_t *f = can_tx_frame(replies_seen++);
            if (f->id == CAN_REPLY_ID && f->dlc >= 2 && f->data[0] == opcode) {
                if (reply) {
                    memcpy(reply, f->data, 8);
                }
                return f->data[1];
            }
        }
    }
    return R_NONE;
}

int scn_drain_replies(double max_wait_us)
{
    sim_time_t deadline = sim_now() + (sim_time_t)(max_wait_us * SIM_CYCLES_PER_US);
    int last = can_tx_count();
    while (sim_now() < deadline) {
        scn_wait_us(500);
        if (can_tx_count() == last && can_external_pending() == 0) {
            break;
        }
        last = can_tx_count();
    }
    int n = can_tx_count() - replies_seen;
    replies_seen = can_tx_count();
    return n;
}

int scn_status(uint8_t reply[8])
{
    uint8_t d[] = {0x00};
    return scn_cmd(d, 1, reply);
}

int scn_arm(void)
{
    uint8_t d[] = {0x11, 0xa5};
    return scn_cmd(d, 2, NULL);
}

int scn_disarm(void)
{
    uint8_t d[] = {0x10};
    return scn_cmd(d, 1, NULL);
}

int scn_speed(int rpm)
{
    uint16_t v = (uint16_t)(int16_t)rpm;
    uint8_t d[] = {0x12, (uint8_t)v, (uint8_t)(v >> 8)};
    return scn_cmd(d, 3, NULL);
}

int scn_config_reset(void)
{
    uint8_t d[] = {0x20};
    return scn_cmd(d, 1, NULL);
}

uint16_t scn_angle_code(double rad)
{
    const double two_pi = 6.283185307179586;
    double a = fmod(rad, two_pi);
    if (a < 0.0) {
        a += two_pi;
    }
    return (uint16_t)((long)llround(a * 65536.0 / two_pi) & 0xffff);
}

int scn_config_hall(int pair, uint8_t s0, double a0, uint8_t s1, double a1)
{
    uint16_t c0 = scn_angle_code(a0), c1 = scn_angle_code(a1);
    uint8_t d[] = {0x21, (uint8_t)pair, s0, (uint8_t)c0, (uint8_t)(c0 >> 8),
                   s1, (uint8_t)c1, (uint8_t)(c1 >> 8)};
    return scn_cmd(d, 8, NULL);
}

int scn_config_param(int index, float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    uint8_t d[] = {0x22, (uint8_t)index, (uint8_t)bits, (uint8_t)(bits >> 8),
                   (uint8_t)(bits >> 16), (uint8_t)(bits >> 24)};
    return scn_cmd(d, 6, NULL);
}

int scn_config_commit(void)
{
    uint8_t d[] = {0x23};
    return scn_cmd(d, 1, NULL);
}

void scn_commission(const scn_gains_t *g)
{
    uint8_t states[6];
    double entry[6];
    board_hall_calibration(states, entry);
    scn_step("commission");
    scn_expect(scn_config_reset() == R_OK, "config reset accepted");
    for (int pair = 0; pair < 3; ++pair) {
        int r = scn_config_hall(pair, states[2 * pair], entry[2 * pair], states[2 * pair + 1],
                                entry[2 * pair + 1]);
        scn_expect(r == R_OK, "hall pair %d accepted", pair);
    }
    const float values[6] = {g->current_kp, g->current_ki, g->speed_kp,
                             g->speed_ki, g->limit_a, g->max_rpm};
    for (int i = 0; i < 6; ++i) {
        scn_expect(scn_config_param(i, values[i]) == R_OK, "parameter %d accepted", i);
    }
    scn_expect(scn_config_commit() == R_OK, "commit accepted");
}

void scn_commission_and_arm(const scn_gains_t *g)
{
    scn_commission(g);
    // drive_set_calibration restarts the Hall quiet time; the TMP100 is read
    // every 150 ms from boot.
    double ready = scn_now_us() + 260000.0;
    if (ready < 160000.0) {
        ready = 160000.0;
    }
    scn_wait_until_us(ready);
    scn_step("arm");
    scn_expect(scn_arm() == R_OK, "arm accepted");
    scn_expect_state(ST_ARMED, F_NONE, AF_NONE, "after arm");
}

bool scn_run(int rpm, double ms)
{
    double end = scn_now_us() + ms * 1000.0;
    bool ok = true;
    while (scn_now_us() < end) {
        double next = scn_now_us() + 50000.0;
        int r = scn_speed(rpm);
        if (r != R_OK) {
            ok = false;
            scn_step("speed %d rejected with %d", rpm, r);
            break;
        }
        scn_wait_until_us(next < end ? next : end);
    }
    return ok;
}

// ---- Observation ------------------------------------------------------------------------

void scn_observe(dut_obs_t *o)
{
    plant_advance(sim_now());
    dut_observe(o);
}

void scn_plant(plant_obs_t *p) { plant_observe(p); }

void scn_expect(bool ok, const char *fmt, ...)
{
    char text[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    sim_check(ok, "%s", text);
}

void scn_expect_state(int state, int fault, int app_fault, const char *what)
{
    dut_obs_t o;
    scn_observe(&o);
    scn_expect(o.drive_state == state && o.drive_fault == fault && o.app_fault == app_fault,
               "%s: state %d fault %d app %d (expected %d %d %d)", what, o.drive_state,
               o.drive_fault, o.app_fault, state, fault, app_fault);
}

void scn_expect_speed(double rpm, double tol)
{
    plant_obs_t p;
    dut_obs_t o;
    scn_plant(&p);
    scn_observe(&o);
    double err = fabs(p.rpm - rpm) / fabs(rpm);
    scn_expect(err <= tol, "rotor speed %.1f rpm within %.0f%% of %.0f rpm", p.rpm, tol * 100.0,
               rpm);
    double est = fabs((double)o.speed_rpm - p.rpm) / fabs(rpm);
    scn_expect(est <= tol, "firmware estimate %.1f rpm within %.0f%% of rotor speed %.1f rpm",
               (double)o.speed_rpm, tol * 100.0, p.rpm);
}

void scn_expect_current_within(double limit_a)
{
    monitor_stats_t s;
    monitor_get(&s);
    // The firmware limits the q-axis current target to the configured limit
    // and trips at 1.2 x limit + 5 mA on a sampled phase current. The true
    // phase current also carries PWM ripple, which the centre-aligned
    // samples do not see.
    scn_expect(s.iq_meas_running <= 1.05 * limit_a,
               "measured |iq| while running %.4f A <= 1.05 x limit %.4f A", s.iq_meas_running,
               limit_a);
    scn_expect(s.i_peak_running <= 1.2 * limit_a + 0.005,
               "true phase current peak while running %.4f A <= trip level %.4f A",
               s.i_peak_running, 1.2 * limit_a + 0.005);
}
