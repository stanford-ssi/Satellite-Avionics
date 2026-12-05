// Scenario helpers: bench-operator actions over CAN (CONTROL.md), waits in
// simulated time, and checks. Scenarios run in their own coroutine and only
// ever wait with these helpers.
#ifndef SCN_H
#define SCN_H

#include <stdbool.h>
#include <stdint.h>

#include "../sim/board.h"
#include "../sim/canbus.h"
#include "../sim/hw.h"
#include "../sim/monitor.h"
#include "../sim/sim.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    CAN_CMD_ID = 0x300,
    CAN_REPLY_ID = 0x380,
    // Reply result codes (CONTROL.md, Replies).
    R_OK = 0,
    R_FORMAT = 1,
    R_STATE = 2,
    R_RANGE = 3,
    R_INCOMPLETE = 4,
    R_INHIBITED = 5,
    R_NONE = -1,  // no reply within the wait
    // Drive states and faults (drive.h).
    ST_DISARMED = 0,
    ST_ARMED = 1,
    ST_RUNNING = 2,
    ST_FAULTED = 3,
    F_NONE = 0,
    F_DRIVER,
    F_SPI,
    F_HALL,
    F_ADC,
    F_CURRENT,
    F_OVERSPEED,
    F_TIMING,
    F_LEASE,
    AF_NONE = 0,
    AF_INIT,
    AF_TEMP_IO,
    AF_TEMP_HIGH,
    AF_CAN_OVERFLOW,
    AF_LEASE,
};

typedef struct {
    float current_kp;  // fraction of bus per A
    float current_ki;  // fraction of bus per A s
    float speed_kp;    // A per rpm
    float speed_ki;    // A per rpm s
    float limit_a;     // phase peak limit
    float max_rpm;     // speed ceiling
} scn_gains_t;

// Gains used by every scenario unless it says otherwise. See README.
extern const scn_gains_t scn_default_gains;

// ---- Time ------------------------------------------------------------------
double scn_now_us(void);
void scn_wait_us(double us);
void scn_wait_until_us(double t_us);
// "M <t> scn: ..." line in the trace.
void scn_step(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

// ---- CAN -----------------------------------------------------------------------
// Sends a command frame now and waits up to 20 ms for the reply whose byte 0
// echoes the opcode. Returns the result byte (status layout) or R_NONE;
// copies the reply into `reply` if non-NULL.
int scn_cmd(const uint8_t *data, uint8_t dlc, uint8_t reply[8]);
// Sends a frame and does not wait for a reply.
void scn_send(uint32_t id, const uint8_t *data, uint8_t dlc);
// Waits until the controller has transmitted frames up to now and returns
// how many it sent since the previous call (draining them).
int scn_drain_replies(double max_wait_us);
int scn_status(uint8_t reply[8]);
int scn_arm(void);
int scn_disarm(void);
int scn_speed(int rpm);
int scn_config_reset(void);
int scn_config_hall(int pair, uint8_t s0, double a0, uint8_t s1, double a1);
int scn_config_param(int index, float value);
int scn_config_commit(void);
uint16_t scn_angle_code(double rad);
// Full commissioning with the board's true Hall boundaries; checks every
// reply.
void scn_commission(const scn_gains_t *g);
// Commission, then wait until the Hall line has been quiet for 250 ms and
// the TMP100 has been read, and arm. Checks the reply.
void scn_commission_and_arm(const scn_gains_t *g);
// Repeats a speed command every 50 ms (20 Hz, as CONTROL.md suggests) for
// the given time. Returns false if a command was not accepted.
bool scn_run(int rpm, double ms);

// ---- Observation and checks ---------------------------------------------------
void scn_observe(dut_obs_t *o);
void scn_plant(plant_obs_t *p);
void scn_expect(bool ok, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
// Checks drive state, fault and app fault together.
void scn_expect_state(int state, int fault, int app_fault, const char *what);
// Checks the plant speed is within tol (fraction) of rpm and the firmware's
// estimate within tol of the plant.
void scn_expect_speed(double rpm, double tol);
// Checks the largest true phase current since monitor_reset_peaks.
void scn_expect_current_within(double limit_a);

// ---- Scenario table ---------------------------------------------------------------
typedef struct {
    const char *name;
    const char *summary;
    void (*run)(void);
} scenario_t;

extern const scenario_t scenarios[];
extern const int scenario_count;

#ifdef __cplusplus
}
#endif

#endif
