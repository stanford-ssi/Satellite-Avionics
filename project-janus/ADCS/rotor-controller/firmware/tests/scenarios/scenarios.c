// Scenario scripts. Each starts from reset with the board at 25 C, the rotor
// at rest at electrical angle 0 and an 8.4 V bus. The checks in a scenario
// state what the reference firmware was observed to do; where that differs
// from CONTROL.md the comment says so. See README.md for the list.
#include <math.h>
#include <string.h>

#include "can2040.h"
#include "scn.h"

static const scn_gains_t *G = &scn_default_gains;

// ---- Helpers -------------------------------------------------------------------

static void wait_stopped(void)
{
    plant_obs_t p;
    for (int i = 0; i < 400; ++i) {
        scn_plant(&p);
        if (p.rpm == 0.0) {
            break;
        }
        scn_wait_us(10000);
    }
    scn_plant(&p);
    scn_expect(p.rpm == 0.0, "rotor at rest");
    // drive_arm needs 250 ms without a Hall edge.
    scn_wait_us(300000);
}

// DISARM, wait for the rotor to stop and the Hall line to settle, ARM.
static void recover_and_arm(void)
{
    scn_expect(scn_disarm() == R_OK, "disarm accepted");
    scn_expect_state(ST_DISARMED, F_NONE, AF_NONE, "after disarm");
    wait_stopped();
    scn_expect(scn_arm() == R_OK, "re-arm accepted");
}

static void start_running(int rpm, double ms)
{
    scn_step("run at %d rpm for %.0f ms", rpm, ms);
    scn_expect(scn_run(rpm, ms), "speed commands accepted");
    scn_expect_state(ST_RUNNING, F_NONE, AF_NONE, "running");
}

// Sends a speed command every 50 ms for up to `ms`, polling the drive state
// every millisecond, and returns once the drive is neither armed nor
// running or a speed command is not accepted.
static void run_until_fault(int rpm, double ms)
{
    double end = scn_now_us() + ms * 1000.0;
    double next_cmd = scn_now_us();
    while (scn_now_us() < end) {
        if (scn_now_us() >= next_cmd) {
            next_cmd += 50000.0;
            if (scn_speed(rpm) != R_OK) {
                return;
            }
        }
        dut_obs_t o;
        scn_observe(&o);
        if (o.drive_state != ST_RUNNING && o.drive_state != ST_ARMED) {
            return;
        }
        scn_wait_us(1000);
    }
}

static void spin(int rpm, double settle_ms)
{
    scn_commission_and_arm(G);
    monitor_reset_peaks();
    scn_step("command %d rpm from rest", rpm);
    double ramp_ms = fabs((double)rpm) / 300.0 * 1000.0;
    scn_expect(scn_run(rpm, ramp_ms + settle_ms), "speed commands accepted");
    scn_expect_state(ST_RUNNING, F_NONE, AF_NONE, "running");
    scn_expect_speed(rpm, 0.03);
    scn_expect_current_within(G->limit_a);
    scn_step("stop");
    scn_expect(scn_speed(0) == R_OK, "zero speed accepted");
    scn_expect_state(ST_DISARMED, F_NONE, AF_NONE, "stopped");
    scn_wait_us(300000);
}

// ---- Power-up and spin ---------------------------------------------------------------

static void boot(void)
{
    scn_step("power up");
    scn_wait_us(1000);
    uint8_t r[8];
    scn_expect(scn_status(r) == R_OK, "status reply");
    scn_expect(r[2] == ST_DISARMED && r[4] == AF_NONE && r[5] == 0x04, "disarmed, uncalibrated");
    uint8_t tel[] = {0x01};
    scn_cmd(tel, 1, r);
    scn_expect(r[1] == 0x80, "temperature unavailable before the first TMP100 read");
    scn_wait_until_us(200000);
    scn_cmd(tel, 1, r);
    scn_expect(r[1] == 25, "telemetry temperature 25 C");
    uint8_t ph[] = {0x02};
    scn_cmd(ph, 1, r);
    scn_expect(r[1] == 0 && r[2] == 0xff && r[7] == 0xff, "no phase sample while disarmed");
    scn_wait_until_us(400000);
    scn_expect_state(ST_DISARMED, F_NONE, AF_NONE, "after boot");
}

static void spin_300(void) { spin(300, 1500); }
static void spin_1000(void) { spin(1000, 1500); }
static void spin_3000(void) { spin(3000, 1500); }
static void spin_reverse_1000(void) { spin(-1000, 1500); }

// 4000 rpm is the absolute limit (DRIVE_MAX_RPM). The other scenarios keep
// the default 3000 rpm calibrated ceiling, so this one commissions with 4000.
// The duty span is limited to 0.725 of the bus (drive.c:406), which matters
// on a low battery: the second scenario runs the same profile at 6.0 V.
static void spin_to_limit(double vbus_v)
{
    scn_gains_t g = *G;
    g.max_rpm = 4000.0f;
    board_set_vbus(vbus_v);
    scn_commission_and_arm(&g);
    monitor_reset_peaks();
    scn_step("command 4000 rpm from rest on a %.1f V bus", vbus_v);
    scn_expect(scn_run(4000, 4000.0 / 300.0 * 1000.0 + 1500.0), "speed commands accepted");
    scn_expect_state(ST_RUNNING, F_NONE, AF_NONE, "running");
    scn_expect_speed(4000, 0.03);
    scn_expect_current_within(g.limit_a);
    scn_step("stop");
    scn_expect(scn_speed(0) == R_OK, "zero speed accepted");
    scn_expect_state(ST_DISARMED, F_NONE, AF_NONE, "stopped");
    scn_wait_us(300000);
}

static void spin_4000(void) { spin_to_limit(8.4); }
static void spin_4000_low_bus(void) { spin_to_limit(6.0); }

static void speed_change(void)
{
    scn_commission_and_arm(G);
    monitor_reset_peaks();
    scn_step("command 1000 rpm, lower to 800 rpm during the ramp");
    scn_expect(scn_run(1000, 2000), "1000 rpm accepted");
    plant_obs_t p;
    scn_plant(&p);
    scn_step("rotor at %.0f rpm when 800 rpm is commanded", p.rpm);
    scn_expect(scn_run(800, 2500), "800 rpm accepted while the estimate is below 800");
    scn_expect_speed(800, 0.03);
    scn_step("increase to 1200 rpm while running");
    scn_expect(scn_run(1200, 3000), "1200 rpm accepted");
    scn_expect_speed(1200, 0.03);
    scn_expect_current_within(G->limit_a);
    scn_expect(scn_speed(0) == R_OK, "stop");
    scn_wait_us(200000);
}

static void decel_command(void)
{
    scn_commission_and_arm(G);
    start_running(1000, 5000);
    scn_expect_speed(1000, 0.03);
    // drive.c:762-768: a lower speed than both the target and the estimate
    // coasts and is rejected. CONTROL.md describes only direction changes.
    scn_step("command 500 rpm while running at 1000 rpm");
    scn_expect(scn_speed(500) == R_STATE, "deceleration rejected with STATE");
    scn_expect_state(ST_DISARMED, F_NONE, AF_NONE, "coasting");
    scn_wait_us(500000);
    plant_obs_t p;
    scn_plant(&p);
    scn_expect(p.rpm > 500.0, "rotor coasts (%.0f rpm after 0.5 s)", p.rpm);
}

static void reverse_command(void)
{
    scn_commission_and_arm(G);
    start_running(300, 2500);
    scn_step("command -300 rpm while running at +300 rpm");
    scn_expect(scn_speed(-300) == R_STATE, "reversal rejected with STATE");
    scn_expect_state(ST_DISARMED, F_NONE, AF_NONE, "coasting");
    wait_stopped();
    scn_step("re-arm and run in reverse");
    scn_expect(scn_arm() == R_OK, "re-arm accepted");
    start_running(-300, 2500);
    scn_expect_speed(-300, 0.03);
    scn_expect(scn_speed(0) == R_OK, "stop");
    scn_wait_us(200000);
}

static void stop_and_rearm(void)
{
    scn_commission_and_arm(G);
    start_running(300, 2000);
    scn_step("disarm while running");
    scn_expect(scn_disarm() == R_OK, "disarm accepted");
    scn_expect_state(ST_DISARMED, F_NONE, AF_NONE, "coasting");
    wait_stopped();
    scn_expect(scn_arm() == R_OK, "re-arm accepted");
    start_running(300, 2000);
    scn_expect_speed(300, 0.03);
    scn_expect(scn_speed(0) == R_OK, "stop");
    scn_wait_us(300000);
}

// ---- Command lease -------------------------------------------------------------------

static void lease_running(void)
{
    scn_commission_and_arm(G);
    start_running(300, 1500);
    scn_step("stop sending speed commands");
    scn_wait_us(300000);
    scn_expect_state(ST_DISARMED, F_NONE, AF_LEASE, "after lease expiry while running");
    scn_expect(scn_arm() == R_INHIBITED, "arm inhibited by the application fault");
    scn_expect(scn_disarm() == R_OK, "disarm clears the lease fault");
    scn_expect_state(ST_DISARMED, F_NONE, AF_NONE, "after disarm");
}

static void lease_armed(void)
{
    scn_commission_and_arm(G);
    scn_step("no speed command after arm");
    scn_wait_us(300000);
    scn_expect_state(ST_DISARMED, F_NONE, AF_LEASE, "lease expiry while armed idle");
    uint8_t st[] = {0x00};
    uint8_t r[8];
    scn_cmd(st, 1, r);
    scn_expect(r[4] == AF_LEASE, "status reports the lease fault");
    scn_expect(scn_speed(300) == R_STATE, "speed rejected after lease trip");
    scn_expect(scn_disarm() == R_OK, "disarm");
}

// The drive's own lease check (drive.c:459, PWM ISR) can only act before
// main's (main.c:519) when the main loop is blocked as the lease expires.
// The longest routine block while running is the TMP100 read (about
// 480 us every 150 ms). This scenario times the last speed command so that
// its lease expires inside such a read.
static void lease_drive_fault(void)
{
    scn_commission_and_arm(G);
    start_running(300, 800);
    sim_time_t last = mcu_last_i2c_write();
    scn_expect(last >= 0, "TMP100 has been read");
    sim_time_t read_at = last;
    while (read_at - SIM_MS(250) < sim_now() + SIM_MS(60)) {
        read_at += SIM_MS(150);
    }
    const uint8_t cmd[] = {0x12, 0x2c, 0x01};
    sim_time_t frame = (sim_time_t)can_frame_bits(CAN_CMD_ID, cmd, 3) * can_bit_cycles();
    sim_time_t send_at = read_at + SIM_US(250) - SIM_MS(250) - frame;
    while (sim_now() + SIM_MS(50) < send_at) {
        double next = scn_now_us() + 50000.0;
        scn_expect(scn_speed(300) == R_OK, "keep-alive");
        scn_wait_until_us(next);
    }
    sim_scenario_wait_until(send_at);
    scn_step("last speed command; its lease ends 250 us into the TMP100 read due at %.0f us",
             (double)read_at / SIM_CYCLES_PER_US);
    scn_expect(scn_speed(300) == R_OK, "last speed command");
    scn_wait_until_us((double)(read_at + SIM_MS(5)) / SIM_CYCLES_PER_US);
    dut_obs_t o;
    scn_observe(&o);
    scn_step("after expiry: state %d fault %d app %d", o.drive_state, o.drive_fault, o.app_fault);
    scn_expect(o.drive_state != ST_RUNNING, "drive no longer running");
    scn_wait_us(100000);
    scn_expect(scn_disarm() == R_OK, "disarm");
}

// ---- Faults while running ------------------------------------------------------------

static void stall_blocked(void)
{
    scn_commission_and_arm(G);
    board_block_rotor(true);
    monitor_reset_peaks();
    scn_step("rotor blocked; command 300 rpm");
    run_until_fault(300, 2500);
    scn_expect_state(ST_FAULTED, F_HALL, AF_NONE, "stall detected");
    scn_expect_current_within(G->limit_a);
    board_block_rotor(false);
    scn_expect(scn_disarm() == R_OK, "disarm");
}

static void overcurrent(void)
{
    scn_commission_and_arm(G);
    start_running(300, 1500);
    // A sense offset step after the zero calibration reads as 0.15 A on
    // phase A, above the 0.125 A trip (1.2 x limit + 5 mA).
    scn_step("phase A sense offset +0.75 V");
    board_set_sense_offset(0, 0.75);
    scn_wait_us(2000);
    scn_expect_state(ST_FAULTED, F_CURRENT, AF_NONE, "overcurrent trip");
    board_set_sense_offset(0, 0.0);
    scn_wait_us(1000);
    scn_expect(scn_disarm() == R_OK, "disarm");
}

typedef struct {
    const char *what;
    int kind;     // 0 stuck result, 1 conversion never completes, 2 error flag, 3 sense offset
    int channel;
    double value; // stuck code or offset volts
} adc_case_t;

static void adc_inject(const adc_case_t *c, sim_time_t duration)
{
    switch (c->kind) {
    case 0:
        mcu_inject_adc_stuck(c->channel, (int)c->value);
        break;
    case 1:
        mcu_inject_adc_channel(c->channel);
        mcu_inject_adc_never_ready(sim_now(), sim_now() + duration);
        break;
    case 2:
        mcu_inject_adc_channel(c->channel);
        mcu_inject_adc_error(sim_now(), sim_now() + duration);
        break;
    default:
        board_set_sense_offset(c->channel, c->value);
        break;
    }
}

static void adc_clear(void)
{
    mcu_inject_adc_stuck(0, -1);
    mcu_inject_adc_stuck(1, -1);
    mcu_inject_adc_channel(-1);
    mcu_inject_adc_never_ready(SIM_NEVER, SIM_NEVER);
    mcu_inject_adc_error(SIM_NEVER, SIM_NEVER);
    board_set_sense_offset(0, 0.0);
    board_set_sense_offset(1, 0.0);
}

// The INA241 output stays within 0.2-3.1 V, codes 248-3848, so the 220/3875
// range check in drive.c:366 cannot trip on any real current. Stuck
// converter results stand in for sense-path failures.
static const adc_case_t adc_run_cases[] = {
    {"ADC1 result stuck at 4095", 0, 1, 4095},
    {"ADC0 result stuck at 4095", 0, 0, 4095},
    {"ADC0 result stuck at 100", 0, 0, 100},
    {"ADC1 result stuck at 100", 0, 1, 100},
    {"ADC0 conversion never completes", 1, 0, 0},
    {"ADC1 conversion never completes", 1, 1, 0},
    {"ADC error flag", 2, -1, 0},
};

// The trip level is 1.2 x limit + 5 mA = 0.125 A (drive.c:373). With the
// rotor blocked the phase currents are steady, so a sense-offset step on
// phase B sets the next sampled value precisely: 0.1225 A must not trip,
// 0.1275 A must.
static void overcurrent_threshold(void)
{
    scn_commission_and_arm(G);
    board_block_rotor(true);
    scn_step("rotor blocked; command 300 rpm and let the current reach the limit");
    scn_expect(scn_run(300, 900), "speed commands accepted");
    const double reading[2] = {0.1225, 0.1275};
    for (int k = 0; k < 2; ++k) {
        plant_obs_t p;
        scn_plant(&p);
        // The check takes the largest of |a|, |b| and |a + b|; with ib > 0
        // the offset sets max(b, a + b) to the target.
        double offset_v = (reading[k] - p.ib - (p.ia > 0.0 ? p.ia : 0.0)) * 5.0;
        scn_step("phase currents a %.4f A, b %.4f A; phase B offset step %.4f V reads %.4f A",
                 p.ia, p.ib, offset_v, reading[k]);
        board_set_sense_offset(1, offset_v);
        scn_wait_us(400);
        board_set_sense_offset(1, 0.0);
        if (k == 0) {
            scn_expect_state(ST_RUNNING, F_NONE, AF_NONE, "0.1225 A does not trip");
            scn_expect(scn_run(300, 100), "speed commands accepted");
        } else {
            scn_expect_state(ST_FAULTED, F_CURRENT, AF_NONE, "0.1275 A trips");
        }
    }
    board_block_rotor(false);
    scn_expect(scn_disarm() == R_OK, "disarm");
}

static void adc_faults(void)
{
    scn_commission_and_arm(G);
    for (size_t i = 0; i < sizeof(adc_run_cases) / sizeof(adc_run_cases[0]); ++i) {
        const adc_case_t *c = &adc_run_cases[i];
        if (i > 0) {
            recover_and_arm();
        }
        start_running(300, 300);
        scn_step("while running: %s", c->what);
        adc_inject(c, SIM_MS(1));
        scn_wait_us(2000);
        scn_expect_state(ST_FAULTED, F_ADC, AF_NONE, c->what);
        adc_clear();
    }
    scn_expect(scn_disarm() == R_OK, "disarm");
}

static const adc_case_t adc_zero_cases[] = {
    {"phase A sense offset +0.6 V", 3, 0, 0.6},
    {"phase A sense offset -0.6 V", 3, 0, -0.6},
    {"phase B sense offset +0.6 V", 3, 1, 0.6},
    {"phase B sense offset -0.6 V", 3, 1, -0.6},
    {"ADC0 never completes", 1, 0, 0},
    {"ADC1 never completes", 1, 1, 0},
    {"ADC error flag", 2, -1, 0},
};

static void adc_zero_faults(void)
{
    scn_commission(G);
    scn_wait_us(300000);
    for (size_t i = 0; i < sizeof(adc_zero_cases) / sizeof(adc_zero_cases[0]); ++i) {
        const adc_case_t *c = &adc_zero_cases[i];
        scn_step("arm with %s during the zero measurement", c->what);
        adc_inject(c, SIM_MS(2));
        scn_expect(scn_arm() == R_STATE, "arm rejected");
        scn_expect_state(ST_FAULTED, F_ADC, AF_NONE, c->what);
        adc_clear();
        scn_expect(scn_disarm() == R_OK, "disarm");
    }
    scn_step("normal arm afterwards");
    scn_expect(scn_arm() == R_OK, "arm accepted");
    scn_expect(scn_speed(0) == R_OK, "zero speed disarms");
}

static void overspeed(void)
{
    scn_gains_t g = *G;
    g.max_rpm = 1000.0f;
    scn_commission_and_arm(&g);
    start_running(1000, 4500);
    scn_expect_speed(1000, 0.03);
    // Threshold min(4000 x 1.05, 1000 x 1.10) = 1100 rpm.
    scn_step("external torque +0.3 mN m");
    board_set_external_torque(0.3e-3);
    run_until_fault(1000, 3000);
    scn_expect_state(ST_FAULTED, F_OVERSPEED, AF_NONE, "overspeed");
    plant_obs_t p;
    scn_plant(&p);
    scn_expect(p.rpm > 1100.0 && p.rpm < 1200.0, "tripped at %.0f rpm", p.rpm);
    board_set_external_torque(0.0);
    scn_expect(scn_disarm() == R_OK, "disarm");
}

static void driven_backwards(void)
{
    scn_commission_and_arm(G);
    scn_step("external torque -1.5 mN m against a +300 rpm command");
    board_set_external_torque(-1.5e-3);
    run_until_fault(300, 2000);
    scn_expect_state(ST_FAULTED, F_HALL, AF_NONE, "rotation against the command");
    board_set_external_torque(0.0);
    scn_expect(scn_disarm() == R_OK, "disarm");
}

static const uint8_t forward_order[6] = {5, 1, 3, 2, 6, 4};

static int hall_after(int state, int steps)
{
    for (int i = 0; i < 6; ++i) {
        if (forward_order[i] == state) {
            return forward_order[(i + steps + 600) % 6];
        }
    }
    return 0;
}

static void hall_faults(void)
{
    scn_commission_and_arm(G);
    scn_step("illegal Hall state 0 while armed idle");
    board_force_hall(0);
    scn_wait_us(100);
    scn_expect_state(ST_FAULTED, F_HALL, AF_NONE, "illegal state armed");
    board_force_hall(-1);
    recover_and_arm();
    start_running(300, 1500);
    scn_step("illegal Hall state 7 while running");
    board_force_hall(7);
    scn_wait_us(100);
    scn_expect_state(ST_FAULTED, F_HALL, AF_NONE, "illegal state running");
    board_force_hall(-1);
    recover_and_arm();
    start_running(300, 1500);
    dut_obs_t o;
    scn_observe(&o);
    int skip = hall_after(o.hall_state, 2);
    scn_step("Hall jumps two sectors (%d -> %d) while running", o.hall_state, skip);
    board_force_hall(skip);
    scn_wait_us(100);
    scn_expect_state(ST_FAULTED, F_HALL, AF_NONE, "sequence error");
    board_force_hall(-1);
    scn_expect(scn_disarm() == R_OK, "disarm");
}

static void driver_fault_pin(void)
{
    scn_commission_and_arm(G);
    start_running(300, 1500);
    scn_step("DRV8311 overcurrent: nFAULT low, outputs Hi-Z");
    drv_inject_fault(DRV_STS_OCP, true, true, false);
    scn_wait_us(100);
    scn_expect_state(ST_FAULTED, F_DRIVER, AF_NONE, "nFAULT seen by the PWM ISR");
    recover_and_arm();
    start_running(300, 1500);
    scn_step("DRV8311 overtemperature warning bits without nFAULT");
    drv_inject_fault(DRV_STS_OT, false, false, false);
    scn_wait_us(10000);
    dut_obs_t o;
    scn_observe(&o);
    scn_expect_state(ST_FAULTED, F_DRIVER, AF_NONE, "status word read every 32 cycles");
    scn_expect(o.driver_status == (DRV_STS_OT | DRV_STS_FAULT), "status 0x%04x recorded",
               o.driver_status);
    recover_and_arm();
    start_running(300, 1000);
    scn_expect(scn_speed(0) == R_OK, "stop");
    scn_wait_us(200000);
}

// ---- Temperature -----------------------------------------------------------------------

static void temperature_trip(void)
{
    scn_commission_and_arm(G);
    start_running(300, 1500);
    scn_step("board at 65 C");
    board_set_temperature(65.0);
    run_until_fault(300, 400);
    scn_expect_state(ST_DISARMED, F_NONE, AF_TEMP_HIGH, "temperature trip");
    uint8_t tel[] = {0x01};
    uint8_t r[8];
    scn_cmd(tel, 1, r);
    scn_expect(r[1] == 65, "telemetry 65 C");
    scn_expect(scn_arm() == R_INHIBITED, "arm inhibited");
    board_set_temperature(60.0);
    scn_wait_us(200000);
    scn_expect(scn_disarm() == R_OK, "disarm at 60 C");
    scn_expect_state(ST_DISARMED, F_NONE, AF_TEMP_HIGH, "60 C does not clear the fault");
    board_set_temperature(59.5);
    scn_wait_us(200000);
    scn_expect(scn_disarm() == R_OK, "disarm at 59.5 C");
    scn_expect_state(ST_DISARMED, F_NONE, AF_NONE, "59.5 C clears the fault");
    wait_stopped();
    scn_expect(scn_arm() == R_OK, "re-arm");
    scn_expect(scn_speed(0) == R_OK, "zero speed disarms");
}

static void tmp100_faults(void)
{
    scn_step("TMP100 does not acknowledge at boot");
    board_set_tmp100_mode(TMP100_NACK);
    scn_wait_us(1000);
    scn_expect_state(ST_DISARMED, F_NONE, AF_TEMP_IO, "configuration write failed");
    uint8_t tel[] = {0x01};
    uint8_t r[8];
    scn_cmd(tel, 1, r);
    scn_expect(r[1] == 0x80, "telemetry temperature unavailable");
    board_set_tmp100_mode(TMP100_OK);
    board_set_temperature(-5.0);
    scn_wait_until_us(320000);
    scn_cmd(tel, 1, r);
    scn_expect(r[1] == (uint8_t)-5, "negative temperature -5 C read");
    scn_expect(scn_disarm() == R_OK, "disarm clears the fault once the reading is valid");
    scn_expect_state(ST_DISARMED, F_NONE, AF_NONE, "cleared");
    scn_commission_and_arm(G);
    start_running(300, 500);
    scn_step("TMP100 stops acknowledging while running");
    board_set_tmp100_mode(TMP100_NACK);
    run_until_fault(300, 300);
    scn_expect_state(ST_DISARMED, F_NONE, AF_TEMP_IO, "read failure trips");
    board_set_tmp100_mode(TMP100_OK);
    scn_wait_us(400000);
    scn_expect(scn_disarm() == R_OK, "disarm");
    scn_expect_state(ST_DISARMED, F_NONE, AF_NONE, "cleared");
    scn_step("TMP100 acknowledges the pointer write but not the read");
    board_set_tmp100_mode(TMP100_NACK_READ);
    scn_wait_us(400000);
    scn_expect_state(ST_DISARMED, F_NONE, AF_TEMP_IO, "read NACK trips");
    board_set_tmp100_mode(TMP100_OK);
    scn_wait_us(400000);
    scn_expect(scn_disarm() == R_OK, "disarm");
    scn_step("I2C bus held low: 1 ms timeouts");
    board_set_tmp100_mode(TMP100_BUS_HELD);
    scn_wait_us(400000);
    scn_expect_state(ST_DISARMED, F_NONE, AF_TEMP_IO, "bus timeout trips");
    board_set_tmp100_mode(TMP100_OK);
    scn_wait_us(400000);
    scn_expect(scn_disarm() == R_OK, "disarm");
    scn_step("reading 126 C is outside the valid range");
    board_set_temperature(126.0);
    scn_wait_us(200000);
    scn_expect_state(ST_DISARMED, F_NONE, AF_TEMP_IO, "implausible temperature");
    scn_step("reading -41 C is outside the valid range");
    board_set_temperature(-41.0);
    scn_wait_us(200000);
    scn_expect(scn_disarm() == R_OK, "disarm");
    scn_expect_state(ST_DISARMED, F_NONE, AF_TEMP_IO, "fault stays with an invalid reading");
    board_set_temperature(25.0);
    scn_wait_us(200000);
    scn_expect(scn_disarm() == R_OK, "disarm");
    scn_expect_state(ST_DISARMED, F_NONE, AF_NONE, "cleared");
}

// ---- DRV8311 SPI and arming ------------------------------------------------------------

typedef struct {
    const char *what;
    int kind;  // 0 trigger, 1 read override, 2 oscillator error, 3 persistent status
    drv_trigger_t trig;
    uint8_t reg;
    int value;
    double osc;
    int expect_fault;
} arm_case_t;

#define STALL SIM_US(100)

static const arm_case_t arm_cases[] = {
    {"status read times out", 0, {.rw = 1, .reg = 0x00, .nth = 1, .stall = STALL}, 0, 0, 0, F_SPI},
    {"status shows OT at wake", 3, {0}, 0, DRV_STS_OT, 0, F_SPI},
    {"PWM_CTRL1 read times out", 0, {.rw = 1, .reg = 0x20, .nth = 1, .stall = STALL}, 0, 0, 0, F_SPI},
    {"PWM_CTRL1 reads 5", 1, {0}, 0x20, 5, 0, F_SPI},
    {"PWM_STATE write times out", 0, {.rw = 0, .reg = 0x1c, .nth = 1, .stall = STALL}, 0, 0, 0, F_SPI},
    {"SYS_CTRL write times out", 0, {.rw = 0, .reg = 0x3f, .nth = 1, .stall = STALL}, 0, 0, 0, F_SPI},
    {"SYS_CTRL reads 0", 1, {0}, 0x3f, 0, 0, F_SPI},
    {"SYS_CTRL read parity", 0, {.rw = 1, .reg = 0x3f, .nth = 1, .word = 1, .miso_xor = 1}, 0, 0, 0, F_SPI},
    {"FLT_MODE write times out", 0, {.rw = 0, .reg = 0x10, .nth = 1, .stall = STALL}, 0, 0, 0, F_SPI},
    {"PWMG_PERIOD write times out", 0, {.rw = 0, .reg = 0x18, .nth = 1, .stall = STALL}, 0, 0, 0, F_SPI},
    {"PWMG_CTRL measure write times out", 0, {.rw = 0, .reg = 0x1d, .nth = 1, .stall = STALL}, 0, 0, 0, F_SPI},
    {"PWM_SYNC_PRD read times out", 0, {.rw = 1, .reg = 0x0c, .nth = 1, .stall = STALL}, 0, 0, 0, F_SPI},
    {"DRV oscillator 15 % slow", 2, {0}, 0, 0, -0.15, F_SPI},
    {"DRV oscillator 15 % fast", 2, {0}, 0, 0, 0.15, F_SPI},
    {"PWMG_CTRL lock write times out", 0, {.rw = 0, .reg = 0x1d, .nth = 2, .stall = STALL}, 0, 0, 0, F_SPI},
    {"FLT_CLR write times out", 0, {.rw = 0, .reg = 0x17, .nth = 1, .stall = STALL}, 0, 0, 0, F_SPI},
    {"PWMG_CTRL read times out", 0, {.rw = 1, .reg = 0x1d, .nth = 1, .stall = STALL}, 0, 0, 0, F_SPI},
    {"PWMG_CTRL reads measure mode", 1, {0}, 0x1d, 0x0420, 0, F_SPI},
    {"PWM_STATE read times out", 0, {.rw = 1, .reg = 0x1c, .nth = 1, .stall = STALL}, 0, 0, 0, F_SPI},
    {"PWM_STATE reads 0777", 1, {0}, 0x1c, 0x0777, 0, F_SPI},
    {"final status read parity", 0, {.rw = 1, .reg = 0x00, .nth = 2, .word = 1, .miso_xor = 1}, 0, 0, 0, F_SPI},
    {"fault latched after FLT_CLR", 0, {.rw = 0, .reg = 0x17, .nth = 1, .fault_bits = DRV_STS_UVP}, 0, 0, 0, F_DRIVER},
    {"nFAULT after the final status read", 0, {.rw = 1, .reg = 0x00, .nth = 2, .fault_bits = DRV_STS_OCP}, 0, 0, 0, F_DRIVER},
};

static void arm_spi_failures(void)
{
    scn_commission(G);
    scn_wait_us(300000);
    for (size_t i = 0; i < sizeof(arm_cases) / sizeof(arm_cases[0]); ++i) {
        const arm_case_t *c = &arm_cases[i];
        scn_step("arm with %s", c->what);
        switch (c->kind) {
        case 0:
            drv_arm_trigger(&c->trig);
            break;
        case 1:
            drv_inject_read_override(c->reg, c->value);
            break;
        case 2:
            drv_set_oscillator_error(c->osc);
            break;
        default:
            drv_inject_fault((uint16_t)c->value, false, false, true);
            break;
        }
        scn_expect(scn_arm() == R_STATE, "arm rejected");
        dut_obs_t o;
        scn_observe(&o);
        scn_expect(o.drive_state == ST_FAULTED && o.drive_fault == c->expect_fault,
                   "%s: state %d fault %d", c->what, o.drive_state, o.drive_fault);
        drv_disarm_triggers();
        drv_inject_read_override(c->reg, -1);
        drv_set_oscillator_error(0.0);
        drv_clear_condition();
        scn_expect(scn_disarm() == R_OK, "disarm");
        scn_wait_us(1000);
    }
    scn_step("normal arm after the failures");
    scn_expect(scn_arm() == R_OK, "arm accepted");
    start_running(300, 1000);
    scn_expect(scn_speed(0) == R_OK, "stop");
    scn_wait_us(200000);
}

static const arm_case_t start_cases[] = {
    {"duty preload write times out", 0, {.rw = 0, .reg = 0x19, .nth = 1, .stall = STALL}, 0, 0, 0, F_SPI},
    {"duty preload read parity", 0, {.rw = 1, .reg = 0x19, .nth = 1, .word = 1, .miso_xor = 1}, 0, 0, 0, F_SPI},
    {"duty preload read mismatch", 0, {.rw = 1, .reg = 0x19, .nth = 1, .word = 2, .miso_xor = 3}, 0, 0, 0, F_SPI},
    {"nFAULT after preload", 0, {.rw = 1, .reg = 0x19, .nth = 1, .fault_bits = DRV_STS_OCP}, 0, 0, 0, F_SPI},
    {"PWM_STATE write times out", 0, {.rw = 0, .reg = 0x1c, .nth = 1, .stall = STALL}, 0, 0, 0, F_SPI},
    {"PWM_STATE read parity", 0, {.rw = 1, .reg = 0x1c, .nth = 1, .word = 1, .miso_xor = 1}, 0, 0, 0, F_SPI},
    {"PWM_STATE read mismatch", 0, {.rw = 1, .reg = 0x1c, .nth = 1, .word = 1, .miso_xor = 3}, 0, 0, 0, F_SPI},
};

static void start_spi_failures(void)
{
    scn_commission_and_arm(G);
    for (size_t i = 0; i < sizeof(start_cases) / sizeof(start_cases[0]); ++i) {
        const arm_case_t *c = &start_cases[i];
        scn_step("start with %s", c->what);
        drv_arm_trigger(&c->trig);
        scn_expect(scn_speed(300) == R_STATE, "start rejected");
        scn_expect_state(ST_FAULTED, c->expect_fault, AF_NONE, c->what);
        drv_disarm_triggers();
        recover_and_arm();
    }
    // drive.c:792-795: nFAULT low after the PWM_STATE readback. The drive
    // puts nSLEEP low but stays ARMED_IDLE, so main replies RANGE; the next
    // PWM interrupt then records the driver fault.
    scn_step("start with nFAULT after the PWM_STATE readback");
    drv_trigger_t t = {.rw = 1, .reg = 0x1c, .nth = 1, .fault_bits = DRV_STS_OCP};
    drv_arm_trigger(&t);
    int r = scn_speed(300);
    scn_expect(r == R_RANGE, "start rejected with %d", r);
    scn_expect_state(ST_FAULTED, F_DRIVER, AF_NONE, "driver fault after start");
    drv_disarm_triggers();
    recover_and_arm();
    start_running(300, 1000);
    scn_expect(scn_speed(0) == R_OK, "stop");
    scn_wait_us(200000);
}

static const arm_case_t run_cases[] = {
    {"duty write times out", 0, {.rw = 0, .reg = 0x19, .nth = 1, .stall = STALL}, 0, 0, 0, F_SPI},
    {"duty readback parity", 0, {.rw = 1, .reg = 0x19, .nth = 1, .word = 1, .miso_xor = 1}, 0, 0, 0, F_SPI},
    {"duty readback mismatch", 0, {.rw = 1, .reg = 0x19, .nth = 1, .word = 3, .miso_xor = 3}, 0, 0, 0, F_SPI},
    {"status read parity", 0, {.rw = 1, .reg = 0x00, .nth = 1, .word = 1, .miso_xor = 1}, 0, 0, 0, F_SPI},
};

static void running_spi_failures(void)
{
    scn_commission_and_arm(G);
    for (size_t i = 0; i < sizeof(run_cases) / sizeof(run_cases[0]); ++i) {
        const arm_case_t *c = &run_cases[i];
        start_running(300, 1000);
        scn_step("while running: %s", c->what);
        drv_arm_trigger(&c->trig);
        scn_wait_us(15000);
        scn_expect_state(ST_FAULTED, c->expect_fault, AF_NONE, c->what);
        drv_disarm_triggers();
        recover_and_arm();
    }
    scn_expect(scn_speed(0) == R_OK, "zero speed disarms");
    scn_wait_us(1000);
}

static void timing_faults(void)
{
    scn_commission_and_arm(G);
    start_running(300, 1000);
    // drive.c:341: the second conversion must end before 5 us after the
    // sample-slice wrap; 1 us of interrupt latency leaves no margin.
    scn_step("PWM interrupt latency 1.000 us");
    mcu_inject_pwm_isr_latency(150);
    scn_wait_us(2000);
    scn_expect_state(ST_FAULTED, F_TIMING, AF_NONE, "late second sample");
    mcu_inject_pwm_isr_latency(0);
    recover_and_arm();
    start_running(300, 1000);
    scn_step("PWM interrupt latency 1.007 us");
    mcu_inject_pwm_isr_latency(151);
    scn_wait_us(2000);
    scn_expect_state(ST_FAULTED, F_TIMING, AF_NONE, "late interrupt entry");
    mcu_inject_pwm_isr_latency(0);
    recover_and_arm();
    start_running(300, 1000);
    scn_step("PWM interrupt blocked for 3 ms");
    mcu_inject_pwm_irq_blocked(sim_now(), sim_now() + SIM_MS(3));
    scn_wait_us(5000);
    scn_expect_state(ST_FAULTED, F_TIMING, AF_NONE, "control gap seen by the alarm");
    scn_expect(scn_disarm() == R_OK, "disarm");
}

static void arm_rejections(void)
{
    scn_commission(G);
    scn_wait_until_us(160000);
    scn_step("arm within 250 ms of the commit");
    scn_expect(scn_arm() == R_STATE, "arm rejected: Hall not quiet");
    scn_expect_state(ST_DISARMED, F_NONE, AF_NONE, "no fault");
    scn_wait_us(300000);
    scn_step("arm with an illegal Hall state");
    board_force_hall(7);
    scn_wait_us(100);
    scn_expect(scn_arm() == R_STATE, "arm rejected: illegal Hall state");
    board_force_hall(-1);
    scn_wait_us(300000);
    scn_step("Hall edge while the driver wakes");
    uint8_t arm[] = {0x11, 0xa5};
    scn_send(CAN_CMD_ID, arm, 2);
    scn_wait_us(1500);
    dut_obs_t o;
    scn_observe(&o);
    board_force_hall(hall_after(o.hall_state, 1));
    scn_wait_us(8000);
    scn_expect_state(ST_FAULTED, F_HALL, AF_NONE, "Hall edge during arm");
    scn_drain_replies(5000);
    scn_step("arm again without disarming first");
    scn_expect(scn_arm() == R_STATE, "arm rejected while the drive is faulted");
    scn_expect(scn_disarm() == R_OK, "disarm");
    board_force_hall(-1);
    scn_wait_us(300000);
    scn_step("illegal Hall state while the driver wakes");
    scn_send(CAN_CMD_ID, arm, 2);
    scn_wait_us(1500);
    board_force_hall(0);
    scn_wait_us(8000);
    scn_expect_state(ST_FAULTED, F_HALL, AF_NONE, "illegal Hall state during arm");
    scn_drain_replies(5000);
    scn_expect(scn_disarm() == R_OK, "disarm");
    board_force_hall(-1);
    scn_wait_us(300000);
    scn_step("arm, then a Hall edge before the first speed command");
    scn_expect(scn_arm() == R_OK, "arm accepted");
    scn_expect(scn_arm() == R_STATE, "second arm rejected");
    scn_observe(&o);
    board_force_hall(hall_after(o.hall_state, 1));
    scn_wait_us(1000);
    scn_expect(scn_speed(300) == R_STATE, "start rejected while the shaft moves");
    scn_expect_state(ST_DISARMED, F_NONE, AF_NONE, "coasted");
    board_force_hall(-1);
    scn_wait_us(300000);
    scn_step("arm, then zero speed");
    scn_expect(scn_arm() == R_OK, "arm accepted");
    scn_expect(scn_speed(0) == R_OK, "zero speed accepted");
    scn_expect_state(ST_DISARMED, F_NONE, AF_NONE, "disarmed");
}

// ---- CAN -----------------------------------------------------------------------------

static int cmd_bytes(const uint8_t *d, uint8_t dlc) { return scn_cmd(d, dlc, NULL); }

#define CMD(expect, ...)                                                      \
    do {                                                                      \
        const uint8_t d_[] = {__VA_ARGS__};                                   \
        int r_ = cmd_bytes(d_, sizeof(d_));                                   \
        scn_expect(r_ == (expect), "%s -> %d (expected %d)", #__VA_ARGS__, r_, \
                   (expect));                                                 \
    } while (0)

static void expect_no_reply(uint32_t id, const uint8_t *d, uint8_t dlc, const char *what)
{
    int before = can_tx_count();
    scn_send(id, d, dlc);
    scn_wait_us(3000);
    scn_expect(can_tx_count() == before, "%s ignored", what);
}

static void put_param(uint8_t *d, int index, float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    d[0] = 0x22;
    d[1] = (uint8_t)index;
    for (int i = 0; i < 4; ++i) {
        d[2 + i] = (uint8_t)(bits >> (8 * i));
    }
}

static void can_commands(void)
{
    scn_wait_us(500);
    scn_step("arm before the first temperature reading");
    CMD(R_INHIBITED, 0x11, 0xa5);
    scn_step("status and read-only commands");
    CMD(R_OK, 0x00);
    CMD(R_FORMAT, 0x00, 0x00);
    CMD(R_FORMAT, 0x01, 0x00);
    CMD(R_FORMAT, 0x02, 0x00);
    CMD(R_FORMAT, 0x10, 0x00);
    CMD(R_OK, 0x10);
    CMD(R_FORMAT, 0x11);
    CMD(R_FORMAT, 0x11, 0xa4);
    CMD(R_FORMAT, 0x11, 0xa5, 0x00);
    CMD(R_FORMAT, 0x12, 0x2c);
    CMD(R_STATE, 0x12, 0x2c, 0x01);
    scn_wait_until_us(200000);
    CMD(R_STATE, 0x11, 0xa5);
    scn_step("configuration before reset");
    CMD(R_STATE, 0x21, 0, 5, 0, 0, 1, 0, 0);
    CMD(R_STATE, 0x22, 0, 0, 0, 0x80, 0x3f);
    CMD(R_STATE, 0x23);
    CMD(R_STATE, 0x30);
    CMD(R_FORMAT, 0x20, 0x00);
    CMD(R_OK, 0x20);
    scn_step("malformed configuration");
    CMD(R_FORMAT, 0x21, 0, 5, 0, 0, 1, 0);
    CMD(R_FORMAT, 0x21, 3, 5, 0, 0, 1, 0, 0);
    CMD(R_RANGE, 0x21, 0, 0, 0, 0, 1, 0, 0);
    CMD(R_RANGE, 0x21, 0, 7, 0, 0, 1, 0, 0);
    CMD(R_RANGE, 0x21, 0, 5, 0, 0, 0, 0, 0);
    CMD(R_RANGE, 0x21, 0, 5, 0, 0, 8, 0, 0);
    CMD(R_FORMAT, 0x22, 0, 0, 0, 0x80);
    CMD(R_FORMAT, 0x22, 6, 0, 0, 0x80, 0x3f);
    CMD(R_RANGE, 0x22, 0, 0, 0, 0xc0, 0x7f);  // NaN
    CMD(R_RANGE, 0x22, 0, 0, 0, 0x80, 0x7f);  // +inf
    CMD(R_RANGE, 0x22, 0, 0, 0, 0, 0);        // +0
    CMD(R_RANGE, 0x22, 0, 0, 0, 0x80, 0xbf);  // -1
    CMD(R_FORMAT, 0x23, 0x00);
    CMD(R_INCOMPLETE, 0x23);
    CMD(R_FORMAT, 0x30);
    CMD(R_FORMAT, 0x03);
    scn_step("frames the controller ignores");
    const uint8_t status[] = {0x00};
    expect_no_reply(CAN_CMD_ID + 1, status, 1, "other node's command ID");
    expect_no_reply(CAN_CMD_ID | CAN2040_ID_EFF, status, 1, "extended ID 0x300");
    expect_no_reply(CAN_CMD_ID | CAN2040_ID_RTR, status, 1, "remote frame");
    expect_no_reply(CAN_CMD_ID, status, 0, "empty payload");
    const uint8_t nine[8] = {0};
    expect_no_reply(CAN_CMD_ID, nine, 9, "DLC 9");
    expect_no_reply(CAN_CMD_ID, nine, 15, "DLC 15");
    scn_step("partial configuration is incomplete until every field is set");
    uint8_t states[6];
    double entry[6];
    board_hall_calibration(states, entry);
    scn_expect(scn_config_hall(0, states[0], entry[0], states[1], entry[1]) == R_OK, "pair 0");
    CMD(R_INCOMPLETE, 0x23);
    scn_step("commission with a 1000 rpm ceiling");
    scn_gains_t g = *G;
    g.max_rpm = 1000.0f;
    scn_commission(&g);
    CMD(R_STATE, 0x30);
    scn_wait_us(300000);
    CMD(R_OK, 0x11, 0xa5);
    CMD(R_STATE, 0x11, 0xa5);
    CMD(R_STATE, 0x20);
    CMD(R_RANGE, 0x12, 0xa1, 0x0f);  // 4001
    CMD(R_RANGE, 0x12, 0x5f, 0xf0);  // -4001
    CMD(R_RANGE, 0x12, 0xdc, 0x05);  // 1500 > ceiling
    scn_expect_state(ST_ARMED, F_NONE, AF_NONE, "still armed after range errors");
    start_running(300, 1500);
    uint8_t r[8];
    const uint8_t tel[] = {0x01};
    scn_cmd(tel, 1, r);
    int rpm = (int16_t)(r[2] | (r[3] << 8));
    int target = (int16_t)(r[4] | (r[5] << 8));
    scn_expect(r[1] == 25 && rpm > 280 && rpm < 320 && target == 300,
               "telemetry 25 C, %d rpm, target %d", rpm, target);
    const uint8_t ph[] = {0x02};
    scn_cmd(ph, 1, r);
    int age = r[6] | (r[7] << 8);
    scn_expect(r[1] == 1 && age < 400, "fresh phase sample, age %d us", age);
    CMD(R_OK, 0x00);
    CMD(R_OK, 0x12, 0x2c, 0x01);
    uint8_t p[6];
    put_param(p, 0, 0.05f);
    scn_expect(cmd_bytes(p, 6) == R_STATE, "configuration while running rejected");
    CMD(R_OK, 0x12, 0x00, 0x00);
    scn_expect_state(ST_DISARMED, F_NONE, AF_NONE, "zero speed coasts");
    scn_wait_us(200000);
}

typedef struct {
    const char *what;
    int field;    // 0-5 parameter, 6 Hall
    float value;
    uint8_t states[6];
    double angles_deg[6];
} config_case_t;

static void config_validation(void)
{
    scn_wait_us(1000);
    uint8_t st[6];
    double en[6];
    board_hall_calibration(st, en);
    scn_step("commit with Hall pairs but no parameters");
    scn_expect(scn_config_reset() == R_OK, "reset");
    for (int pair = 0; pair < 3; ++pair) {
        scn_expect(scn_config_hall(pair, st[2 * pair], en[2 * pair], st[2 * pair + 1],
                                   en[2 * pair + 1]) == R_OK,
                   "pair %d", pair);
    }
    scn_expect(scn_config_commit() == R_INCOMPLETE, "incomplete without parameters");
    const config_case_t cases[] = {
        {"current Kp 25", 0, 25.0f, {0}, {0}},
        {"current Ki 20000", 1, 20000.0f, {0}, {0}},
        {"speed Kp 0.02", 2, 0.02f, {0}, {0}},
        {"speed Ki 0.2", 3, 0.2f, {0}, {0}},
        {"limit 0.2 A", 4, 0.2f, {0}, {0}},
        {"limit 0.004 A", 4, 0.004f, {0}, {0}},
        {"ceiling 4500 rpm", 5, 4500.0f, {0}, {0}},
        {"ceiling 0.5 rpm", 5, 0.5f, {0}, {0}},
        {"repeated Hall state", 6, 0, {5, 1, 5, 1, 5, 1}, {30, 90, 150, 210, 270, 330}},
        {"two Hall bits change", 6, 0, {5, 3, 1, 2, 6, 4}, {30, 90, 150, 210, 270, 330}},
        {"sector under 0.5 rad", 6, 0, {5, 1, 3, 2, 6, 4}, {30, 50, 150, 210, 270, 330}},
        {"sector over 1.7 rad", 6, 0, {5, 1, 3, 2, 6, 4}, {30, 130, 150, 210, 270, 330}},
        {"angles out of order (sector 120 deg)", 6, 0, {5, 1, 3, 2, 6, 4}, {30, 90, 210, 150, 270, 330}},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const config_case_t *c = &cases[i];
        scn_step("commit with %s", c->what);
        scn_expect(scn_config_reset() == R_OK, "reset");
        for (int pair = 0; pair < 3; ++pair) {
            uint8_t s0 = st[2 * pair], s1 = st[2 * pair + 1];
            double a0 = en[2 * pair], a1 = en[2 * pair + 1];
            if (c->field == 6) {
                s0 = c->states[2 * pair];
                s1 = c->states[2 * pair + 1];
                a0 = c->angles_deg[2 * pair] * M_PI / 180.0;
                a1 = c->angles_deg[2 * pair + 1] * M_PI / 180.0;
            }
            scn_expect(scn_config_hall(pair, s0, a0, s1, a1) == R_OK, "pair %d", pair);
        }
        const float v[6] = {G->current_kp, G->current_ki, G->speed_kp,
                            G->speed_ki, G->limit_a, G->max_rpm};
        for (int k = 0; k < 6; ++k) {
            float value = c->field == k ? c->value : v[k];
            scn_expect(scn_config_param(k, value) == R_OK, "parameter %d", k);
        }
        scn_expect(scn_config_commit() == R_RANGE, "%s rejected", c->what);
    }
    scn_step("valid configuration after the rejections");
    scn_commission(G);
    uint8_t r[8];
    scn_status(r);
    scn_expect(r[5] & 0x80, "calibrated");
}

static void can_rx_overflow(void)
{
    scn_commission(G);
    scn_wait_us(300000);
    scn_step("arm, then 40 status requests while the driver wakes");
    uint8_t arm[] = {0x11, 0xa5};
    scn_send(CAN_CMD_ID, arm, 2);
    scn_wait_us(300);
    const uint8_t status[] = {0x00};
    for (int i = 0; i < 40; ++i) {
        scn_send(CAN_CMD_ID, status, 1);
    }
    scn_drain_replies(30000);
    scn_expect_state(ST_DISARMED, F_NONE, AF_CAN_OVERFLOW, "receive ring overflow");
    scn_expect(scn_disarm() == R_OK, "disarm");
    scn_expect_state(ST_DISARMED, F_NONE, AF_NONE, "cleared");
    scn_step("PIO receive FIFO overrun while running");
    scn_expect(scn_arm() == R_OK, "arm");
    start_running(300, 1000);
    can_inject_rx_overrun();
    scn_wait_us(1000);
    scn_expect_state(ST_DISARMED, F_NONE, AF_CAN_OVERFLOW, "overrun notification");
    scn_expect(scn_disarm() == R_OK, "disarm");
}

static void can_tx_backlog(void)
{
    scn_commission_and_arm(G);
    start_running(300, 1000);
    // Command frames (0x300) win arbitration over replies (0x380), so a
    // continuous command stream holds every reply in the queues.
    scn_step("30 back-to-back status requests while running");
    const uint8_t status[] = {0x00};
    for (int i = 0; i < 30; ++i) {
        scn_send(CAN_CMD_ID, status, 1);
    }
    scn_drain_replies(30000);
    scn_expect_state(ST_DISARMED, F_NONE, AF_CAN_OVERFLOW, "reply ring overflow");
    scn_expect(scn_disarm() == R_OK, "disarm");
}

// ---- Initialisation failures ---------------------------------------------------------

static void init_failed_common(void)
{
    scn_wait_us(1000);
    scn_expect_state(ST_DISARMED, F_NONE, AF_INIT, "init failure");
    CMD(R_OK, 0x00);
    CMD(R_INHIBITED, 0x20);
    scn_wait_until_us(200000);
    CMD(R_INHIBITED, 0x11, 0xa5);
    CMD(R_STATE, 0x12, 0x2c, 0x01);
    CMD(R_OK, 0x10);
    scn_expect_state(ST_DISARMED, F_NONE, AF_INIT, "disarm does not clear an init failure");
    scn_wait_us(100000);
}

static void init_clock(void)
{
    scn_step("system clock 150.5 MHz");
    mcu_inject_sys_hz(150500000u);
    init_failed_common();
}

static void init_clock_divider(void)
{
    scn_step("system clock 3 GHz: PWM wrap above 65536");
    mcu_inject_sys_hz(3000000000u);
    init_failed_common();
}

static void init_no_alarm(void)
{
    scn_step("no free hardware alarm");
    mcu_inject_no_free_alarm(true);
    init_failed_common();
}

// A Hall glitch pair (two forward edges 50 us apart) produces a speed
// estimate of about 1e5 rpm: drive.c:285 accepts any non-zero interval.
static void hall_glitch(void)
{
    scn_commission(G);
    scn_wait_us(300000);
    dut_obs_t o;
    scn_observe(&o);
    int h0 = o.hall_state;
    scn_step("disarmed: two forward Hall edges 50 us apart");
    board_force_hall(hall_after(h0, 1));
    scn_wait_us(50);
    board_force_hall(hall_after(h0, 2));
    scn_wait_us(1000);
    uint8_t r[8];
    const uint8_t tel[] = {0x01};
    scn_cmd(tel, 1, r);
    int rpm = (int16_t)(r[2] | (r[3] << 8));
    scn_expect(rpm == 32767, "telemetry speed saturates at %d", rpm);
    board_force_hall(-1);
    scn_wait_us(300000);
    scn_step("disarmed: two reverse Hall edges 50 us apart");
    scn_observe(&o);
    h0 = o.hall_state;
    board_force_hall(hall_after(h0, -1));
    scn_wait_us(50);
    board_force_hall(hall_after(h0, -2));
    scn_wait_us(1000);
    scn_cmd(tel, 1, r);
    rpm = (int16_t)(r[2] | (r[3] << 8));
    scn_expect(rpm == -32767, "telemetry speed saturates at %d", rpm);
    board_force_hall(-1);
    scn_wait_us(300000);
    scn_expect(scn_arm() == R_OK, "arm");
    start_running(300, 1500);
    scn_observe(&o);
    h0 = o.hall_state;
    scn_step("running at 300 rpm: two forward Hall edges 50 us apart");
    board_force_hall(hall_after(h0, 1));
    scn_wait_us(50);
    board_force_hall(hall_after(h0, 2));
    scn_wait_us(100);
    scn_expect_state(ST_FAULTED, F_OVERSPEED, AF_NONE, "glitch reads as overspeed");
    board_force_hall(-1);
    scn_expect(scn_disarm() == R_OK, "disarm");
}

// Ramps the bus voltage linearly in 1 ms steps while keeping the speed
// command alive.
static void ramp_vbus(double from, double to, int steps, int rpm)
{
    double next_cmd = scn_now_us();
    for (int k = 1; k <= steps; ++k) {
        if (scn_now_us() >= next_cmd) {
            next_cmd += 50000.0;
            scn_expect(scn_speed(rpm) == R_OK, "keep-alive during the ramp");
        }
        board_set_vbus(from + (to - from) * k / steps);
        scn_wait_until_us(scn_now_us() + 1000.0 - fmod(scn_now_us(), 1000.0));
    }
}

// DRV8311 recommended VM is 3 V to 20 V (SLVSK12 section 6.3). At 2400 rpm
// the line-to-line back-EMF peak is about 2.3 V, so a 3.0 V bus needs more
// than the 0.725 duty span and the current loop saturates (drive.c:407).
// A step change of the bus would drive current through the bridge before
// the current loop reacts and trips the overcurrent check within one
// control cycle; the ramps let the loop follow.
static void bus_sag(void)
{
    scn_commission_and_arm(G);
    start_running(2400, 9000);
    scn_expect_speed(2400, 0.03);
    scn_step("bus voltage ramps 8.4 V -> 3.0 V over 540 ms");
    ramp_vbus(8.4, 3.0, 540, 2400);
    scn_expect(scn_run(2400, 1500), "speed commands accepted at 3.0 V");
    plant_obs_t p;
    scn_plant(&p);
    scn_step("rotor at %.0f rpm on a 3.0 V bus", p.rpm);
    scn_expect_state(ST_RUNNING, F_NONE, AF_NONE, "running");
    scn_step("bus voltage ramps 3.0 V -> 8.4 V over 540 ms");
    ramp_vbus(3.0, 8.4, 540, 2400);
    scn_expect(scn_run(2400, 1500), "speed commands accepted at 8.4 V");
    scn_expect_speed(2400, 0.03);
    scn_expect(scn_speed(0) == R_OK, "stop");
    scn_wait_us(200000);
}

// ---- Long-running and numerical ----------------------------------------------------------

static void timer_wrap(void)
{
    // time_us_32 wraps 1.5 s after reset, while the motor runs.
    sim_set_timer_offset_us(0xffffffffull - 1500000ull);
    scn_commission_and_arm(G);
    start_running(300, 3000);
    scn_expect_speed(300, 0.03);
    scn_expect(scn_speed(0) == R_OK, "stop");
    scn_wait_us(300000);
}

static void adc_noise_1000(void)
{
    board_params()->adc_noise_v = 0.002;
    board_params()->adc_noise_seed = 12345;
    spin(1000, 1500);
}

const scenario_t scenarios[] = {
    {"boot", "power-up, TMP100 configuration, CAN start, status and telemetry", boot},
    {"spin_300", "commission over CAN, arm, 0 -> 300 rpm, stop", spin_300},
    {"spin_1000", "commission over CAN, arm, 0 -> 1000 rpm, stop", spin_1000},
    {"spin_3000", "commission over CAN, arm, 0 -> 3000 rpm, stop", spin_3000},
    {"spin_4000", "4000 rpm ceiling, 0 -> 4000 rpm on 8.4 V, stop", spin_4000},
    {"spin_4000_low_bus", "4000 rpm ceiling, 0 -> 4000 rpm on a 6.0 V bus, stop", spin_4000_low_bus},
    {"spin_reverse_1000", "0 -> -1000 rpm, stop", spin_reverse_1000},
    {"speed_change", "lower target during the ramp, then increase while running", speed_change},
    {"decel_command", "lower speed command at 1000 rpm coasts (drive.c:762)", decel_command},
    {"reverse_command", "reversal command coasts; re-arm and run reversed", reverse_command},
    {"stop_and_rearm", "disarm while running, wait, re-arm, run", stop_and_rearm},
    {"lease_running", "speed commands stop while running: app lease fault", lease_running},
    {"lease_armed", "no speed command after arm: app lease fault", lease_armed},
    {"lease_drive_fault", "lease expires during a TMP100 read: drive lease path", lease_drive_fault},
    {"stall_blocked", "blocked rotor: stall detection after 1.5 s", stall_blocked},
    {"overcurrent", "sense offset step reads above the current trip", overcurrent},
    {"overcurrent_threshold", "sampled current 0.1225 A does not trip, 0.1275 A does", overcurrent_threshold},
    {"adc_faults", "ADC result out of range, conversion timeout, error flag", adc_faults},
    {"adc_zero_faults", "ADC zero out of range, timeout and error at arm", adc_zero_faults},
    {"overspeed", "external torque drives the rotor past 1.1 x ceiling", overspeed},
    {"driven_backwards", "rotor driven against the command", driven_backwards},
    {"hall_faults", "illegal Hall states armed and running, sequence error", hall_faults},
    {"driver_fault_pin", "DRV8311 nFAULT while running; status-only fault", driver_fault_pin},
    {"temperature_trip", "65 C trip, re-arm threshold below 60 C", temperature_trip},
    {"tmp100_faults", "TMP100 NACK, bus timeout, out-of-range readings", tmp100_faults},
    {"arm_spi_failures", "every DRV8311 configuration step failing at arm", arm_spi_failures},
    {"start_spi_failures", "failures in the duty preload and PWM_STATE at start", start_spi_failures},
    {"running_spi_failures", "duty write, readback and status failures while running", running_spi_failures},
    {"timing_faults", "late PWM interrupt and blocked PWM interrupt", timing_faults},
    {"arm_rejections", "arm refused or aborted by Hall activity", arm_rejections},
    {"can_commands", "every CONTROL.md command, malformed and ignored frames", can_commands},
    {"config_validation", "commit rejected for each calibration limit", config_validation},
    {"can_rx_overflow", "receive ring overflow and PIO overrun", can_rx_overflow},
    {"can_tx_backlog", "reply ring overflow under a command flood", can_tx_backlog},
    {"init_clock", "drive_init rejects a 150.5 MHz system clock", init_clock},
    {"init_clock_divider", "drive_init rejects a PWM wrap above 65536", init_clock_divider},
    {"init_no_alarm", "drive_init without a free hardware alarm", init_no_alarm},
    {"hall_glitch", "Hall glitch pair: telemetry clamp; overspeed trip while running", hall_glitch},
    {"bus_sag", "bus ramps to 3.0 V at 2400 rpm: current-loop voltage saturation", bus_sag},
    {"timer_wrap", "time_us_32 wraps during a 300 rpm run", timer_wrap},
    {"adc_noise_1000", "1000 rpm with 2 mV Gaussian ADC noise, seed 12345", adc_noise_1000},
};
const int scenario_count = sizeof(scenarios) / sizeof(scenarios[0]);
