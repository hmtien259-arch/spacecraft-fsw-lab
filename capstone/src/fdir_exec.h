/* capstone/src/fdir_exec.h - runs the generated FDIR step in the capstone (Session 16).
 *
 * The decision logic is the step generated from the lab 06 model (fdir_step_gen.c): one source of
 * truth for the state machine. The generated component performs no I/O; it returns a list of
 * effects. This module is the integrator that carries them out on the capstone:
 *
 *   monitors + watchdog result --> fdir_step_gen() --> effects, in order:
 *       EVENT       -> PUS Service 5 report on APID_EVENT -> obdh_ingest() (downlink, or the
 *                      event store out of contact, drained before housekeeping: SW-OB-05)
 *       RECOVER     -> one local recovery action (simulated: there are no devices to reset; the
 *                      rung is recorded and reported in the event)
 *       ENTER_SAFE  -> the vehicle mode becomes SAFE (fdir_exec_mode)
 *   TC[130,1] --> uplink exit_safe_hook --> fdir_exit_safe_gen() --> EVENT (EVT_SAFE_EXIT)
 *
 * Capstone event payload, big endian (12 bytes). The lab 05 payload with the production time in
 * front (SW-OB-03 applied to events, so the ground can tell WHEN each transition happened even
 * for events that were stored and drained later) and the recovery rung at the end:
 *
 *   obt u32 | event_id u16 | state u8 | attempts u8 | worst u8 | source_mask u8 | task_mask u8 |
 *   action u8 (recovery_action_t for EVT_RECOVERY_ACTION, else 0)
 *
 * Concurrency: the caller serialises every call on one fdir_exec (the application holds the
 * OBDH mutex, which also guards the router the events go through, and the exit hook runs inside
 * obdh_ingest() under that same mutex).
 */
#ifndef FDIR_EXEC_H
#define FDIR_EXEC_H

#include "fdir_monitor.h"
#include "fdir_step_gen.h"
#include "obdh.h"

#include <stddef.h>
#include <stdint.h>

#define FDIR_EXEC_EVT_PAYLOAD_LEN 12u

typedef uint32_t (*fdir_time_fn)(void);

typedef struct {
    fdir_gen_ctx gen;            /* the generated component's state                     */
    obdh_ctx    *obdh;           /* every event goes through this router                 */
    fdir_time_fn now;            /* onboard clock, stamped into each event               */
    uint16_t     ev_seq;         /* APID_EVENT sequence count (SW-TM-02)                 */
    uint8_t      last_worst;     /* this cycle's worst severity                          */
    uint8_t      last_action;    /* last recovery rung run (0 = none yet)                */
    uint32_t     n_events;       /* events emitted                                       */
    uint32_t     n_event_lost;   /* events refused by the router or not built (stays 0)  */
    uint32_t     n_recoveries;   /* local recovery actions run                           */
    uint32_t     n_effect_overflow; /* the generated step reported an effect overflow    */
} fdir_exec;

/* Initial state (NOMINAL, persistence FDIR_CONFIRM_CYCLES), and wires TC[130,1] in the OBDH's
 * command path to fdir_exec_exit_safe(). `now` may be NULL (events then carry time 0). */
void fdir_exec_init(fdir_exec *x, obdh_ctx *obdh, fdir_time_fn now);

/* One FDIR cycle on a fresh sample: runs the monitors, combines them with the watchdog result
 * (`wd`, and `stalled` = the stalled-task mask), steps the generated state machine and carries
 * out its effects. Returns the new state. */
fdir_gen_state_t fdir_exec_cycle(fdir_exec *x, const spacecraft_state *s, health_t wd, uint8_t stalled);

/* Ground exit from SAFE (TC[130,1]). Returns 1 if the vehicle was in SAFE and is now NOMINAL
 * (EVT_SAFE_EXIT emitted), 0 otherwise (the command then completes with a failure report). */
int fdir_exec_exit_safe(fdir_exec *x);

/* The vehicle mode FDIR imposes: SAFE while in the SAFE state, NOMINAL otherwise. */
sc_mode_t fdir_exec_mode(const fdir_exec *x);

#endif /* FDIR_EXEC_H */
