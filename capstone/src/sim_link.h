/* capstone/src/sim_link.h - the simulated RF link and ground station (host only).
 *
 * Simulated, not verified (Session 13 scope boundaries): the RF link is in-process.
 *   uplink:   vUplinkTask plays a plan of timed events (a frame to uplink, a contact change) into
 *             the application at their cycle, like a ground station working a pass schedule;
 *   downlink: sim_radio_tx() is the application's radio_tx sink and records every downlinked
 *             packet, with the cycle it arrived in, in a capture log for the test to assert on.
 *
 * A "cycle" is the housekeeping cycle (capstone/scenarios.md): the plan's cycle_ms long.
 */
#ifndef SIM_LINK_H
#define SIM_LINK_H

#include "app.h"

#include <stddef.h>
#include <stdint.h>

typedef enum { SIM_EV_UPLINK, SIM_EV_CONTACT, SIM_EV_CALL } sim_event_kind;

/* SIM_EV_CALL: a test action run by the ground station task at the event's cycle (the harness uses
 * it for `inject` / `clear`). The link itself knows nothing about fault injection, so this file
 * stays the same in nominal and test builds. */
typedef void (*sim_call_fn)(int a, int b);

typedef struct {
    uint32_t       cycle;  /* when: events of one cycle run in plan order */
    sim_event_kind kind;
    int            contact;               /* SIM_EV_CONTACT: 1 on, 0 off */
    packet_buf     frame;                 /* SIM_EV_UPLINK: the bytes to uplink */
    sim_call_fn    call;                  /* SIM_EV_CALL: call(arg_a, arg_b) */
    int            arg_a;
    int            arg_b;
} sim_event;

/* Optional observer, called by the ground station at the start of every cycle, before that cycle's
 * events (the harness records the application's counters with it: SCN-06's negative assertion). */
typedef void (*sim_cycle_fn)(uint32_t cycle);

typedef struct {
    const sim_event *events;     /* sorted by cycle */
    size_t           n_events;
    uint32_t         end_cycle;  /* the plan is complete when this cycle has started */
    uint32_t         cycle_ms;   /* length of one cycle */
    sim_cycle_fn     on_cycle;   /* may be NULL */
} sim_plan;

#define SIM_CAPTURE_MAX 128u

typedef struct {
    packet_buf pkt;
    uint32_t   cycle; /* the cycle in which the ground received it */
} sim_capture_entry;

/* Creates the capture mutex. Call before app_create() and sim_start(). pdPASS / pdFAIL. */
BaseType_t sim_link_init(void);

/* app_config.radio_tx: appends the packet to the capture log (counted as lost when full). */
void sim_radio_tx(void *user, const uint8_t *pkt, size_t len);

/* Creates vUplinkTask (priority APP_PRIO_SIM) to play `plan`, which must stay valid for the run. */
BaseType_t sim_start(const sim_plan *plan);

uint32_t sim_cycle(void);    /* the current cycle */
int      sim_done(void);     /* 1 once end_cycle has started */

/* Capture log access, under the capture mutex. sim_capture_get copies entry i; returns 0 if i is
 * out of range. */
size_t   sim_capture_count(void);
uint32_t sim_capture_lost(void);
int      sim_capture_get(size_t i, sim_capture_entry *out);

#endif /* SIM_LINK_H */
