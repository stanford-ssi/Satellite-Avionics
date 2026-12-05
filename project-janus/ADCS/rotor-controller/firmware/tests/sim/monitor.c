// Run-time physical checks applied to every scenario.
//
// 1. Whenever the drive leaves ARMED_IDLE or RUNNING, nSLEEP (GP21) must be
//    low at that instant, and 300 us later the bridge must have stopped
//    driving (DRV8311 tSLEEP is 100 us typical, 200 us maximum).
// 2. Every duty write while the drive runs must lie inside the firmware's
//    27 % to 99.5 % window of the DRV8311 half period (PWM_SYNC_PRD / 2).
// 3. Peak true phase current is recorded for RUNNING and for all time so
//    scenarios can bound it against the configured limit.
#include "monitor.h"

#include <math.h>
#include <string.h>

#include "hw.h"
#include "sim.h"

static monitor_stats_t stats = {.duty_min = 1e9, .duty_max = -1e9};
static sim_time_t sleep_check_due = SIM_NEVER;
static int sleep_check_from;
static int current_state;

void monitor_state_change(int previous_state, int new_state)
{
    current_state = new_state;
    if (previous_state == new_state) {
        return;
    }
    bool was_active = previous_state == 1 || previous_state == 2;
    bool now_inactive = new_state == 0 || new_state == 3;
    if (was_active && now_inactive) {
        bool asleep = !mcu_pin_level(21);
        ++stats.sleep_checks;
        if (!asleep) {
            ++stats.sleep_failures;
        }
        sim_check(asleep, "nSLEEP low when drive state went %d->%d", previous_state, new_state);
        sleep_check_due = sim_now() + SIM_US(300);
        sleep_check_from = previous_state;
    }
}

static void track_current(void)
{
    double peak = plant_take_peak_current();
    if (peak > stats.i_peak_any) {
        stats.i_peak_any = peak;
    }
    if (current_state == 2 && peak > stats.i_peak_running) {
        stats.i_peak_running = peak;
    }
}

void monitor_control_cycle(const dut_obs_t *obs)
{
    track_current();
    if (obs->drive_state == 2 && fabs((double)obs->iq_a) > stats.iq_meas_running) {
        stats.iq_meas_running = fabs((double)obs->iq_a);
    }
}

void monitor_duty_frame(const uint16_t duty[3])
{
    unsigned counts = drv_sync_counts();
    if (current_state != 2 || counts == 0) {
        return;
    }
    double half = 0.5 * counts;
    for (int i = 0; i < 3; ++i) {
        double f = duty[i] / half;
        if (f < stats.duty_min) {
            stats.duty_min = f;
        }
        if (f > stats.duty_max) {
            stats.duty_max = f;
        }
        if (f < 0.27 - 0.5 / half || f > 0.995 + 0.5 / half) {
            ++stats.duty_violations;
        }
    }
    ++stats.duty_frames;
}

void monitor_poll(void)
{
    if (sim_now() >= sleep_check_due) {
        sleep_check_due = SIM_NEVER;
        plant_obs_t p;
        plant_observe(&p);
        bool restarted = current_state == 1 || current_state == 2;
        if (!restarted) {
            ++stats.sleep_checks;
            if (p.bridge_driving) {
                ++stats.sleep_failures;
            }
            sim_check(!p.bridge_driving, "bridge outputs off 300 us after leaving state %d",
                      sleep_check_from);
        }
    }
}

void monitor_reset_peaks(void)
{
    plant_take_peak_current();
    stats.i_peak_running = 0.0;
    stats.i_peak_any = 0.0;
    stats.iq_meas_running = 0.0;
}

void monitor_get(monitor_stats_t *out)
{
    track_current();
    *out = stats;
}

void monitor_finish(void)
{
    track_current();
    if (stats.duty_frames) {
        sim_trace_line("STAT duty_frames=%ld duty_min~%.9g duty_max~%.9g duty_violations=%ld",
                       stats.duty_frames, stats.duty_min, stats.duty_max, stats.duty_violations);
        sim_check(stats.duty_violations == 0, "all %ld duty writes inside 27%%..99.5%%",
                  stats.duty_frames);
    }
    sim_trace_line("STAT i_peak_running~%.9g i_peak_any~%.9g iq_meas_running~%.9g sleep_checks=%ld",
                   stats.i_peak_running, stats.i_peak_any, stats.iq_meas_running,
                   stats.sleep_checks);
}
