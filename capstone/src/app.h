/* capstone/src/app.h - the flight application: tasks, queues and the one OBDH data flow.
 *
 * Session 14 walking skeleton (SCN-02, the command round trip):
 *
 *   radio receiver --app_uplink_receive()--> xCommandQueue --> vCommandTask
 *        (simulated: sim_link.c)                                  |
 *                                         obdh_ingest(): TC -> uplink_handle_tc() (parse, dispatch,
 *                                         execute, Service 1 reports) -> reports re-enter the router
 *                                                                 |
 *   radio transmitter <-- cfg.radio_tx -- vDownlinkTask <-- xDownlinkQueue <-- OBDH downlink callback
 *
 * Session 15 adds the producing half (SCN-01, nominal orbit):
 *
 *   vSamplerTask --xStateQueue (1-slot mailbox)--> vTelemetryTask --obdh_ingest()--> in contact: downlink
 *   (5 x per HK cycle)       latest sample        (1 HK TM per cycle,               out of contact: HK store
 *                                                  stamped with obt_now())           (drained on contact)
 *   vReporterTask --obdh_build_hk() + obdh_ingest()--> OBDH housekeeping (store levels, drop counts)
 *
 * Session 16 adds fault management (SCN-03, fault to safe mode):
 *
 *   vSamplerTask --xFdirQueue (first sample of each cycle)--> vFdirTask (+4): watchdog check +
 *   monitors -> generated FDIR step (fdir_exec.c) -> Service 5 events --obdh_ingest()--> downlink, or
 *   the event store out of contact (drained before HK). Mode SAFE/NOMINAL is FDIR's; the telemetry
 *   task reads it under the OBDH mutex. TC[130,1] (command path) -> fdir_exec_exit_safe().
 *   Heartbeats: sampler, telemetry and reporter kick the watchdog every cycle.
 *
 * The command task does not parse or dispatch anything itself: obdh_ingest() and
 * uplink_handle_tc() (moved from labs 03 and 04) already do, and have unit tests. Re-implementing
 * them here, as the session sketch does, would create a second copy of the command path. For the
 * same reason there is no obdh_emit()/set_contact() pair as in the Session 15 sketch: the router
 * (obdh_route) and the in-order drain (obdh_set_contact) already exist in obdh.c.
 *
 * Shared state: the OBDH context (router, stores, command counters) is used by every task that
 * produces or consumes packets, so it is accessed only while holding xObdhMutex (SW-RT-02).
 */
#ifndef APP_H
#define APP_H

#include "FreeRTOS.h"
#include "task.h"

#include "obdh.h"
#include "tc.h"

#include <stddef.h>
#include <stdint.h>

/* A packet moves between tasks by value in one fixed buffer, no dynamic allocation. Sized for the
 * largest legal telecommand (TC_MAX_PACKET_LEN = 256), not the store slot (MAX_PKT = 64): a legal
 * TC longer than 64 bytes must reach tc_parse() whole, or it would be rejected for the wrong
 * reason. Seam found while wiring: see docs/13-capstone-integration.md. */
#define APP_PKT_MAX TC_MAX_PACKET_LEN
typedef struct {
    uint8_t data[APP_PKT_MAX];
    size_t  len;
} packet_buf;

#define APP_COMMAND_QUEUE_LEN      8u
#define APP_DOWNLINK_QUEUE_LEN     16u
/* The OBDH downlink callback runs inside the producing task (command task today; telemetry and
 * FDIR later). If the downlink queue is full it waits this long for the lower-priority downlink
 * task to drain it, then counts the packet as lost. A contact start drains up to 2 x STORE_CAP
 * stored packets in one call, more than the queue holds, so waiting is the normal case there. */
#define APP_DOWNLINK_SEND_WAIT_MS  100u

/* Priorities: the actual FreeRTOS values, larger = higher (docs/12-capstone-baseline.md task
 * table). Periodic tasks are rate monotonic (SW-RT-01): sampler (cycle / 5) > telemetry and
 * reporter (cycle). FDIR is released by the sampler, once per cycle, and ranks above everything
 * but the sampler, so no telecommand or HK build can delay fault handling. */
#define APP_PRIO_SAMPLER   ( tskIDLE_PRIORITY + 5 )
#define APP_PRIO_FDIR      ( tskIDLE_PRIORITY + 4 )
#define APP_PRIO_COMMAND   ( tskIDLE_PRIORITY + 3 )
#define APP_PRIO_TELEMETRY ( tskIDLE_PRIORITY + 2 )
#define APP_PRIO_DOWNLINK  ( tskIDLE_PRIORITY + 2 )
#define APP_PRIO_REPORTER  ( tskIDLE_PRIORITY + 1 )
#define APP_PRIO_SIM       ( tskIDLE_PRIORITY + 6 ) /* host-only simulation / test tasks */

/* The common time origin of every periodic task (and of the simulated ground station): tick 0,
 * when the scheduler starts. Each task anchors vTaskDelayUntil() to it, NOT to the tick at which
 * it first happened to run. On the POSIX port start-up can take more than one tick, and a task
 * anchored to "now" then ran one tick out of phase for the whole run: the sampler and FDIR fell
 * one tick behind the ground station, and a telecommand at a cycle boundary could execute before
 * that cycle's FDIR step. Found by SCN-03 in Session 16 (docs/15-capstone-scn03.md, seam 3). */
#define APP_EPOCH ( ( TickType_t ) 0 )

/* Rates, relative to the housekeeping cycle (app_config.cycle_ms; 1 s in flight). */
#define APP_SAMPLES_PER_CYCLE     5u /* sampler: 200 ms at a 1 s cycle, as in lab 02 */
/* OBDH housekeeping every 5 cycles, not every cycle: both HK APIDs share the 16-slot HK store, and
 * at one OBDH HK per cycle a 10-cycle outage (SCN-01) would need 20 slots and overwrite data. The
 * reporter task itself runs every cycle (its watchdog heartbeat, Session 16). */
#define APP_OBDH_HK_EVERY_CYCLES  5u
#define APP_STACK_WORDS    ( configMINIMAL_STACK_SIZE * 2 )

/* Where downlinked packets go: the radio transmitter (simulated on the host). Called from the
 * downlink task only, one packet at a time, in downlink order. */
typedef void (*app_radio_tx_fn)(void *user, const uint8_t *pkt, size_t len);

typedef struct {
    app_radio_tx_fn radio_tx;
    void           *radio_user;
    int             in_contact; /* ground contact at start-up */
    uint32_t        cycle_ms;   /* housekeeping cycle; a multiple of APP_SAMPLES_PER_CYCLE ticks */
} app_config;

typedef struct {
    uint32_t uplink_frames;     /* frames handed to app_uplink_receive()           */
    uint32_t uplink_rejected;   /* longer than APP_PKT_MAX, or command queue full  */
    uint32_t tc_accepted;       /* uplink_ctx counters, see uplink.h               */
    uint32_t tc_rejected;
    uint32_t tc_dropped;
    uint32_t tc_executed;
    uint32_t conn_tests;
    uint32_t downlink_queued;   /* packets the OBDH handed to the downlink queue   */
    uint32_t downlink_lost;     /* downlink queue still full after the wait        */
    uint32_t downlink_sent;     /* packets given to the radio                      */
    uint32_t hk_produced;       /* HK TM packets built by the telemetry task       */
    uint32_t hk_no_sample;      /* HK cycles with no sample yet (none expected)    */
    uint32_t obdh_hk_produced;  /* OBDH HK packets built by the reporter           */
    uint8_t  fdir_state;        /* fdir_gen_state_t                                */
    uint32_t fdir_cycles;       /* FDIR steps run                                  */
    uint32_t fdir_events;       /* Service 5 events emitted                        */
    uint32_t fdir_event_lost;   /* events refused or not built (stays 0)           */
    uint32_t fdir_faults;       /* episodes confirmed                              */
    uint32_t fdir_safe_entries;
    uint32_t fdir_filtered;     /* FAULT readings held back by the persistence filter */
    uint32_t fdir_recoveries;   /* local recovery actions run                      */
    uint32_t ev_store_dropped;  /* event store losses, cumulative                  */
    uint32_t hk_store_count;    /* HK store fill level now                         */
    uint32_t hk_store_dropped;  /* HK store losses, cumulative (SW-OB-04)          */
    uint32_t obdh_stored;
    uint32_t obdh_dispatched;
    uint32_t obdh_drop_unknown;
    uint32_t obdh_drop_malformed;
    uint32_t lock_checks;       /* SW-RT-02: shared-state accesses checked for the mutex  */
    uint32_t lock_violations;   /* ... of which without holding xObdhMutex (must be 0)   */
} app_stats;

/* The application's task set, as running (SW-RT-01, Session 17). */
#define APP_N_TASKS 6u
typedef struct {
    const char *name;
    UBaseType_t priority; /* live, from uxTaskPriorityGet() */
    TickType_t  period;   /* release period in ticks; 0 = aperiodic */
    const char *reason;   /* why an aperiodic task sits where it does */
} app_task_info;

/* Fills out[] with up to max tasks (after app_create()); returns how many. */
size_t app_task_table(app_task_info *out, size_t max);

/* Creates the mutex, queues, OBDH context and the application tasks. Call once, before
 * vTaskStartScheduler(). Returns pdPASS, or pdFAIL if the configuration is invalid (cycle_ms not
 * a positive multiple of APP_SAMPLES_PER_CYCLE ticks) or any kernel object could not be created.
 *
 * All periodic tasks are anchored to APP_EPOCH with periods that divide the cycle, so their
 * releases are phase aligned: at a cycle boundary the sampler runs before the telemetry task (higher priority),
 * and the HK packet of cycle k is always built from a sample taken in cycle k. */
BaseType_t app_create(const app_config *cfg);

/* The radio receiver's hand-off of one uplinked frame. Copies it onto the command queue without
 * blocking. Returns pdPASS if queued; pdFAIL (counted in uplink_rejected) if the frame is longer
 * than APP_PKT_MAX or the queue is full. Never parses the frame: that is the command task's job. */
BaseType_t app_uplink_receive(const uint8_t *frame, size_t len);

/* Sets the ground contact state. Entering contact drains the stores to the downlink. */
void app_set_contact(int in_contact);

/* Consistent snapshot of the counters, taken under the OBDH mutex. */
void app_get_stats(app_stats *out);

#endif /* APP_H */
