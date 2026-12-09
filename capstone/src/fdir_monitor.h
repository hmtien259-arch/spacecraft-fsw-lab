/* capstone/src/fdir_monitor.h (split out of labs/05-fdir/fdir.h in Session 16)
 *
 * The parts of the Session 10 FDIR that are flight code of the capstone:
 *   - the health monitors (power, thermal, battery) and fdir_evaluate()     SW-FD-01
 *   - the liveness watchdog (task heartbeats)                              SW-FD-02
 *   - the FDIR interface constants shared by every implementation of the state machine:
 *     thresholds, escalation policy, health levels, event IDs and severities, recovery rungs.
 *
 * The state machine itself is not here. The capstone runs the step generated from the lab 06
 * model (fdir_step_gen.c), executed by fdir_exec.c. The Session 10 hand-written state machine
 * stays in labs/05-fdir/fdir.c as the reference the generated step is tested against back to back.
 *
 * Event subtypes (Service 5, by severity) and the TC service number are lab values: confirm
 * against ECSS-E-ST-70-41 before real use (see docs/08-fdir.md).
 */
#ifndef FDIR_MONITOR_H
#define FDIR_MONITOR_H

#include "hk_state.h"

#include <stddef.h>

#include <stdint.h>

/* ---- Thresholds (lab values; a real mission derives these from its power
 * and thermal budgets and from how fast each fault becomes critical). ------- */
#define V_FAULT                BUS_VOLTAGE_MIN /* 6.0 V: the Session 3 SAFE limit, now "fault" */
#define V_WARN                 7.0f
#define OBC_TEMP_WARN_C        60.0f
#define OBC_TEMP_FAULT_C       75.0f
#define BATT_TEMP_HIGH_WARN_C  40.0f
#define BATT_TEMP_HIGH_FAULT_C 50.0f
#define BATT_TEMP_LOW_WARN_C   0.0f
#define BATT_TEMP_LOW_FAULT_C  (-10.0f)
#define BATT_SOC_WARN_PCT      30u
#define BATT_SOC_FAULT_PCT     15u

/* ---- Escalation policy ------------------------------------------------------ */
#define FDIR_MAX_ATTEMPTS    3u /* local recovery actions before safe mode (rationale: docs/08-fdir.md) */
#define FDIR_CONFIRM_CYCLES  2u /* consecutive FAULT cycles before acting (stretch goal) */

typedef enum { HEALTH_OK, HEALTH_WARN, HEALTH_FAULT } health_t;

/* ---- Health monitors (Step 1) ------------------------------------------------
 * Each returns a severity, not a boolean, so the response can be proportionate.
 * Comparisons are strict (< and >), matching apply_limits(): exactly V_FAULT is
 * WARN, not FAULT. */
health_t monitor_power(const spacecraft_state *s);   /* bus voltage        */
health_t monitor_thermal(const spacecraft_state *s); /* OBC and battery temperature */
health_t monitor_battery(const spacecraft_state *s); /* state of charge    */
health_t health_worst(health_t a, health_t b);

/* Which monitor(s) produced a severity: bit mask, carried in events and HK. */
#define FDIR_SRC_POWER     0x01u
#define FDIR_SRC_THERMAL   0x02u
#define FDIR_SRC_BATTERY   0x04u
#define FDIR_SRC_WATCHDOG  0x08u

/* Runs all monitors and the watchdog result; returns the worst severity.
 * *sources (may be NULL) is set to the monitors AT that worst severity: the
 * isolation answer to "what is the fault coming from". 0 when worst == OK. */
health_t fdir_evaluate(const spacecraft_state *s, health_t watchdog_result, uint8_t *sources);

/* ---- Liveness watchdog (Step 2) ----------------------------------------------
 * Monitored tasks are the PERIODIC ones of the Session 6 system. vSafeModeTask
 * is deliberately not listed: it blocks on a semaphore and only runs on SAFE
 * entry, so "did its heartbeat advance" would flag a healthy task as stalled
 * forever. (An aperiodic task can be monitored by blocking with a timeout and
 * kicking on the timeout.) */
enum { TASK_SAMPLER, TASK_TELEMETRY, TASK_REPORTER, N_TASKS };

typedef struct {
    volatile uint32_t heartbeat[N_TASKS]; /* each task bumps only its own */
    uint32_t          last[N_TASKS];      /* snapshot at the previous check */
} watchdog_t;

/* Snapshots the current heartbeats. Call once all monitored tasks are started;
 * the first watchdog_check() then compares against this snapshot. */
void wd_init(watchdog_t *w);
/* Called by task `id` once per cycle (cheap: one increment, no lock). */
void wd_kick(watchdog_t *w, int id);
/* Compares every heartbeat with the previous snapshot. HEALTH_FAULT if any
 * advanced zero times since the last check. *stalled_mask (may be NULL) gets
 * bit i for each stalled task. The check interval must be longer than the
 * slowest monitored task's period. Wrap-around of the 32-bit counters is
 * harmless: only inequality is tested. */
health_t watchdog_check(watchdog_t *w, uint8_t *stalled_mask);

/* ---- Graduated state machine (Step 3) ---------------------------------------- */
typedef enum { FDIR_NOMINAL, FDIR_RECOVERING, FDIR_SAFE } fdir_state_t;

/* Local recovery ladder, one rung per attempt (the session's three examples:
 * retry an operation, reset a device, switch to a redundant unit). */
typedef enum {
    RECOVERY_RETRY = 1,
    RECOVERY_RESET_DEVICE = 2,
    RECOVERY_SWITCH_REDUNDANT = 3
} recovery_action_t;

/* Events (Step 3 / design principle "observable"). */
typedef enum { SEV_INFO = 1, SEV_LOW, SEV_MEDIUM, SEV_HIGH } fdir_sev_t;
enum {
    EVT_WARN            = 0x1001, /* OK -> WARN edge                         (LOW)    */
    EVT_FAULT           = 0x1002, /* fault confirmed, recovery starts        (MEDIUM) */
    EVT_RECOVERY_ACTION = 0x1003, /* one local recovery attempt              (INFO)   */
    EVT_RECOVERED       = 0x1004, /* fault cleared during recovery           (LOW)    */
    EVT_SAFE_ENTER      = 0x1005, /* recovery exhausted, safe mode           (HIGH)   */
    EVT_SAFE_EXIT       = 0x1006  /* ground commanded exit from safe mode    (INFO)   */
};

#define PUS_SERVICE_EVENT       5u
/* Service 5 report subtypes by severity: 1 informative, 2 low, 3 medium,
 * 4 high severity - lab values, to be confirmed against ECSS-E-ST-70-41. */
uint8_t fdir_event_subtype(fdir_sev_t sev);
const char *fdir_event_name(uint16_t evt_id);

#endif /* FDIR_MONITOR_H */
