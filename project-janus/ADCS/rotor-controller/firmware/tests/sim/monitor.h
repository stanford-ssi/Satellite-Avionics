// Run-time physical checks applied to every scenario.
#ifndef SIM_MONITOR_H
#define SIM_MONITOR_H

#include <stdint.h>

#include "../dut/dut.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    long duty_frames;        // duty writes seen while the bridge was switching
    double duty_min, duty_max; // as a fraction of the DRV8311 half period
    long duty_violations;    // outside [0.27, 0.995] by more than half a count
    double i_peak_running;   // largest true phase current while RUNNING, A
    double i_peak_any;       // largest true phase current at any time, A
    double iq_meas_running;  // largest |iq| measured by the firmware while RUNNING, A
    long sleep_checks, sleep_failures;
} monitor_stats_t;

void monitor_state_change(int previous_state, int new_state);
void monitor_control_cycle(const dut_obs_t *obs);
void monitor_duty_frame(const uint16_t duty[3]);
void monitor_poll(void);
void monitor_finish(void);
void monitor_get(monitor_stats_t *out);
// Restart the peak-current statistics (scenarios call this before a phase
// whose current they want to bound).
void monitor_reset_peaks(void);

#ifdef __cplusplus
}
#endif

#endif
