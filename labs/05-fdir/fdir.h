/* labs/05-fdir/fdir.h
 *
 * Session 10: Fault Detection, Isolation and Recovery over the Session 3-9
 * stack. The monitors, the watchdog and the shared constants are in
 * capstone/src/fdir_monitor.h since Session 16; this file keeps the hand-written
 * state machine, the reference for the generated step. Reuses the OBDH
 * router for every event (labs/04-obdh), and the Session 8 dispatcher for the
 * ground's way out of safe mode (TC[130,1]).
 *
 *   monitors (power / thermal / battery) --\
 *   watchdog (task heartbeats) ------------+--> worst severity + source mask
 *                                                   |
 *   NOMINAL --fault confirmed--> RECOVERING --attempts exhausted--> SAFE
 *      ^                             |                                |
 *      +-------- fault clears -------+      ground TC[130,1] --------+
 *
 *   every transition and every recovery action -> PUS Service 5 event
 *   -> obdh_ingest() -> downlink (in contact) or event store (out of contact)
 *
 * Event subtypes (Service 5, by severity) and the TC service number are lab
 * values: confirm against ECSS-E-ST-70-41 before real use (see
 * docs/08-fdir.md).
 */
#ifndef FDIR_H
#define FDIR_H

#include "../../capstone/src/fdir_monitor.h" /* monitors, watchdog, shared constants (Session 16) */
#include "../../capstone/src/obdh.h"

#include <stddef.h>
#include <stdint.h>

typedef struct {
    /* Called for each local recovery attempt. */
    void (*recover)(void *user, recovery_action_t action, uint8_t sources);
    /* Called once on entry to SAFE: put the vehicle in its known, minimal,
     * power-positive configuration (sun-pointing, loads shed, radio on). */
    void (*enter_safe)(void *user, uint8_t sources);
    void *user;
} fdir_hooks;

/* Event payload, big endian (lab 05; the capstone's adds the production time, see
 * capstone/src/fdir_exec.h):
 *   event_id u16 | fdir_state u8 | attempts u8 | worst_health u8 | source_mask u8 |
 *   task_mask u8
 * source_mask names the monitors behind the episode (FDIR_SRC_*); task_mask
 * names WHICH tasks stalled (bit i = task i, see N_TASKS), 0 if the watchdog
 * is not involved. Both are the episode's cause, kept until it ends. */
#define FDIR_EVT_PAYLOAD_LEN 7u
#define FDIR_HK_PAYLOAD_LEN  10u

typedef struct {
    obdh_ctx    *obdh;            /* every event goes through this router */
    fdir_hooks   hooks;
    fdir_state_t state;
    uint8_t      attempts;        /* recovery actions performed in this episode */
    uint8_t      fault_streak;    /* consecutive raw FAULT cycles (persistence filter) */
    uint8_t      confirm_cycles;  /* streak needed to act; default FDIR_CONFIRM_CYCLES */
    health_t     prev_worst;      /* previous cycle's raw severity (for the WARN edge) */
    uint8_t      source_mask;     /* monitors behind the current episode */
    uint8_t      task_mask;       /* stalled tasks behind the current episode */
    uint8_t      stalled_now;     /* stalled tasks seen by this cycle's watchdog check */
    uint16_t     ev_seq;          /* 14-bit sequence count of FDIR events (APID_EVENT) */
    uint16_t     hk_seq;          /* sequence count of FDIR HK (APID_FDIR_HK) */
    uint32_t     n_events;        /* events emitted */
    uint32_t     n_event_lost;    /* events the router refused (should stay 0) */
    uint16_t     n_faults;        /* episodes started (fault confirmed) */
    uint16_t     n_safe_entries;
    uint16_t     n_filtered;      /* FAULT readings rejected by the persistence filter */
} fdir_ctx;

void fdir_init(fdir_ctx *c, obdh_ctx *obdh, const fdir_hooks *hooks);

/* One state-machine step on an already-evaluated severity. Emits the events
 * and calls the hooks; returns the new state. Differs from the session's
 * sketch (fdir_step(state, worst, &attempts)) because it must emit events and
 * run recovery, which need context; see docs/08-fdir.md. */
fdir_state_t fdir_step(fdir_ctx *c, health_t worst, uint8_t sources);

/* One full FDIR cycle: watchdog + monitors -> worst -> fdir_step -> mode.
 * Sets s->mode (SAFE while in FDIR_SAFE, NOMINAL otherwise): in labs that use
 * FDIR this replaces apply_limits(), whose single-reading latch to SAFE cannot
 * coexist with graduated recovery. Returns the new state. */
fdir_state_t fdir_cycle(fdir_ctx *c, spacecraft_state *s, watchdog_t *w);

/* Ground exit from SAFE (what TC[130,1] ends up calling). Returns 1 and
 * returns to NOMINAL if the state was SAFE; returns 0 and changes nothing
 * otherwise. A persisting fault is re-detected by the normal path. */
int fdir_exit_safe(fdir_ctx *c);

/* Wires TC[130,1] in the OBDH's command dispatcher to this FDIR instance. */
void fdir_attach_uplink(fdir_ctx *c);

/* FDIR housekeeping (stretch goal): Service 3 report on APID_FDIR_HK,
 *   state u8 | attempts u8 | last_worst u8 | source_mask u8 |
 *   n_faults u16 | n_safe_entries u16 | n_filtered u16
 * Returns the packet length (0 if `cap` is too small); route it with
 * obdh_ingest() like any other packet. */
size_t fdir_build_hk(fdir_ctx *c, uint8_t *out, size_t cap);

#endif /* FDIR_H */
