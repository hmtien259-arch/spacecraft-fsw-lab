/* capstone/src/app.c - application tasks and wiring (see app.h). Behaviour lives in the modules;
 * this file only connects them through queues, one mutex and the OBDH router. */
#include "app.h"

#include "fault_inject.h"
#include "fdir_exec.h"
#include "hk_tm.h"
#include "obtime.h"
#include "sensors.h"

#include "queue.h"
#include "semphr.h"

#include <string.h>

static QueueHandle_t     xCommandQueue;
static QueueHandle_t     xDownlinkQueue;
static QueueHandle_t     xStateQueue;   /* 1-slot mailbox: the latest sample, overwritten */
static QueueHandle_t     xFdirQueue;    /* 1-slot: the first sample of each cycle, releases FDIR */
static SemaphoreHandle_t xObdhMutex;

static obdh_ctx   s_obdh;   /* guarded by xObdhMutex */
static fdir_exec  s_fdir;   /* guarded by xObdhMutex: its events and TC[130,1] go through s_obdh */
static app_stats  s_stats;  /* guarded by xObdhMutex */
static watchdog_t s_wd;     /* heartbeats: accessed only inside a critical section */
static uint16_t   s_hk_seq; /* APID_HK sequence count; only the telemetry task uses it */
static app_config s_cfg;
static TickType_t s_cycle_ticks;

/* SW-RT-02, checked while running (Session 17): every place that touches the shared OBDH / FDIR state
 * first confirms that the calling task holds xObdhMutex. The counters themselves are a few words in
 * a critical section. Every scenario asserts lock_violations == 0 and lock_checks > 0 (harness.c),
 * and tools/demo_gates.sh shows a removed xSemaphoreTake() being caught. */
static uint32_t s_lock_checks, s_lock_violations;

static void must_hold_obdh(void) {
    const int held = xSemaphoreGetMutexHolder(xObdhMutex) == xTaskGetCurrentTaskHandle();
    taskENTER_CRITICAL();
    s_lock_checks++;
    if (!held) { s_lock_violations++; }
    taskEXIT_CRITICAL();
}

/* OBDH downlink callback. Runs in the task that called into the OBDH, with xObdhMutex held. */
static void obdh_to_downlink_queue(void *user, const uint8_t *pkt, size_t len) {
    (void) user;
    static packet_buf pb; /* only ever used under xObdhMutex: one producer at a time */
    must_hold_obdh();
    if (len > sizeof(pb.data)) {
        s_stats.downlink_lost++;
        return;
    }
    memcpy(pb.data, pkt, len);
    pb.len = len;
    if (xQueueSend(xDownlinkQueue, &pb, pdMS_TO_TICKS(APP_DOWNLINK_SEND_WAIT_MS)) == pdPASS) {
        s_stats.downlink_queued++;
    } else {
        s_stats.downlink_lost++;
    }
}

/* Command task: every uplinked frame goes to the OBDH router, which hands TCs to the command path
 * (uplink_handle_tc) and routes its reports back to the downlink. */
static void vCommandTask(void *pv) {
    (void) pv;
    static packet_buf in;
    for (;;) {
        if (xQueueReceive(xCommandQueue, &in, portMAX_DELAY) != pdPASS) { continue; }
        (void) xSemaphoreTake(xObdhMutex, portMAX_DELAY);
        must_hold_obdh();
        s_obdh.onboard_time = obt_now(); /* a command can raise an event (TC[130,1]) to store */
        (void) obdh_ingest(&s_obdh, in.data, in.len);
        (void) xSemaphoreGive(xObdhMutex);
    }
}

/* Routes one packet produced on board. Caller holds xObdhMutex. The OBDH's own clock (the stamp
 * it records with a stored packet) is set from the onboard clock first, so the application has
 * one source of time; obdh_tick() stays for the lab 04 unit tests, which have no scheduler. */
static void ingest_produced(const uint8_t *pkt, size_t len) {
    must_hold_obdh();
    s_obdh.onboard_time = obt_now();
    (void) obdh_ingest(&s_obdh, pkt, len);
}

/* Fault entry point FI_STORE_FULL (test builds only; one shot): tops a store up to STORE_CAP, as if
 * a long outage had already filled it, so every packet stored afterwards must overwrite the oldest
 * (SCN-05, SW-OB-04). param 0 fills the housekeeping store, 1 the event store. The filler is the
 * CCSDS idle packet (APID 0x7FF, no secondary header), the standard fill a ground station discards,
 * so it cannot be mistaken for telemetry. Called by the telemetry task with xObdhMutex held. */
static void fi_store_full(void) {
    // cppcheck-suppress variableScope ; nominal build: FI_ACTIVE() is the constant 0, the frozen hook pattern (fault_inject.h)
    int which = 0;
    must_hold_obdh();
    if (FI_ACTIVE(FI_STORE_FULL, &which)) {
        static const uint8_t idle[7] = { 0x07u, 0xFFu, 0xC0u, 0x00u, 0x00u, 0x00u, 0x55u };
        packet_store *ps = (which == 1) ? &s_obdh.ev_store : &s_obdh.hk_store;
        while (ps->count < STORE_CAP) { (void) store_put_at(ps, idle, sizeof(idle), obt_now()); }
    }
}

/* A monitored task's heartbeat (SW-FD-02). The counters are written by three tasks and read by the
 * FDIR task, so every access is in a critical section (a few instructions). Fault entry point
 * FI_TASK_STALL (test builds only): the named task's kicks are suppressed, as if it had hung. */
static void kick(int task) {
    int fi_task = -1;
    if (FI_ACTIVE(FI_TASK_STALL, &fi_task) && fi_task == task) { return; }
    taskENTER_CRITICAL();
    wd_kick(&s_wd, task);
    taskEXIT_CRITICAL();
}

/* Sampler task (+5, highest application task): reads the sensors APP_SAMPLES_PER_CYCLE times per
 * cycle and publishes the latest sample. A mailbox, not a FIFO: housekeeping wants the newest
 * state, and the sampler must never block on a slow consumer. The first sample of each cycle also
 * releases the FDIR task, so FDIR always judges a sample taken in the current cycle. */
static void vSamplerTask(void *pv) {
    (void) pv;
    const TickType_t period = s_cycle_ticks / APP_SAMPLES_PER_CYCLE;
    TickType_t last = APP_EPOCH; /* phase anchored to the common epoch, see app.h */
    for (uint32_t n = 0;; ++n) {
        spacecraft_state st;
        sensors_read(&st);
        st.mode = MODE_NOMINAL; /* not the sampler's to decide: the telemetry task fills it in */
        kick(TASK_SAMPLER);
        (void) xQueueOverwrite(xStateQueue, &st); /* never blocks, takes no mutex */
        if (n % APP_SAMPLES_PER_CYCLE == 0u) { (void) xQueueOverwrite(xFdirQueue, &st); }
        vTaskDelayUntil(&last, period);
    }
}

/* FDIR task (+4): one FDIR cycle per housekeeping cycle, released by that cycle's first sample.
 * Runs the watchdog check and the monitors, steps the generated state machine and carries out its
 * effects (fdir_exec.c); events go through the OBDH router like all telemetry. The first release
 * only takes the heartbeat snapshot: the telemetry and reporter tasks have not run yet then. */
static void vFdirTask(void *pv) {
    (void) pv;
    int first = 1;
    for (;;) {
        spacecraft_state st;
        if (xQueueReceive(xFdirQueue, &st, portMAX_DELAY) != pdPASS) { continue; }
        health_t wd = HEALTH_OK;
        uint8_t stalled = 0;
        taskENTER_CRITICAL();
        if (first) {
            wd_init(&s_wd);
            first = 0;
        } else {
            wd = watchdog_check(&s_wd, &stalled);
        }
        taskEXIT_CRITICAL();
        (void) xSemaphoreTake(xObdhMutex, portMAX_DELAY);
        must_hold_obdh();
        s_obdh.onboard_time = obt_now();
        (void) fdir_exec_cycle(&s_fdir, &st, wd, stalled);
        s_stats.fdir_cycles++;
        (void) xSemaphoreGive(xObdhMutex);
    }
}

/* Telemetry task (+2): once per cycle, one Service 3 HK packet from the latest sample, stamped
 * with onboard time at production (SW-OB-03), into the OBDH router: downlinked in contact, stored
 * out of contact (SW-OB-02). */
static void vTelemetryTask(void *pv) {
    (void) pv;
    static uint8_t tm[HK_TM_LEN];
    TickType_t last = APP_EPOCH; /* phase anchored to the common epoch, see app.h */
    for (;;) {
        spacecraft_state st;
        kick(TASK_TELEMETRY);
        const int have = xQueuePeek(xStateQueue, &st, 0) == pdPASS;
        (void) xSemaphoreTake(xObdhMutex, portMAX_DELAY);
        fi_store_full();
        if (have) {
            /* The vehicle mode is FDIR's, read under the mutex FDIR changes it under: no task
             * keeps its own copy (Session 15 review: no unprotected shared mode variable). */
            must_hold_obdh();
            st.mode = fdir_exec_mode(&s_fdir);
            /* stamped with the cycle's scheduled release (`last` is this iteration's release tick):
             * deterministic, unlike the tick at which this task got the CPU (obtime.h) */
            const size_t n = hk_tm_build(tm, sizeof(tm), &s_hk_seq, obt_at_tick((uint32_t) last), &st);
            ingest_produced(tm, n);
            s_stats.hk_produced++;
        } else {
            s_stats.hk_no_sample++; /* visible, never silent; the phase alignment rules it out */
        }
        (void) xSemaphoreGive(xObdhMutex);
        vTaskDelayUntil(&last, s_cycle_ticks);
    }
}

/* Reporter task (+1, lowest application task): runs every cycle, so its heartbeat can be watched
 * at the FDIR's one-cycle check interval, and sends OBDH housekeeping every
 * APP_OBDH_HK_EVERY_CYCLES cycles, so store levels and losses reach the ground (SW-OB-04). */
static void vReporterTask(void *pv) {
    (void) pv;
    static uint8_t tm[MAX_PKT];
    TickType_t last = APP_EPOCH; /* phase anchored to the common epoch, see app.h */
    for (uint32_t k = 0;; ++k) {
        kick(TASK_REPORTER);
        if (k % APP_OBDH_HK_EVERY_CYCLES == 0u) {
            (void) xSemaphoreTake(xObdhMutex, portMAX_DELAY);
            const size_t n = obdh_build_hk(&s_obdh, tm, sizeof(tm));
            if (n != 0u) {
                ingest_produced(tm, n);
                s_stats.obdh_hk_produced++;
            }
            (void) xSemaphoreGive(xObdhMutex);
        }
        vTaskDelayUntil(&last, s_cycle_ticks);
    }
}

/* Downlink task: the transmitter. Sends queued packets to the radio in order.
 *
 * It must never wait for xObdhMutex. A producer that fills the downlink queue (a contact-start
 * drain of up to 2 x STORE_CAP packets into a 16-slot queue) blocks in obdh_to_downlink_queue()
 * WITH the mutex held, waiting for this task to make room. Until Session 16 this task took the
 * mutex to count what it sent, so it stopped after one packet and every further packet of the
 * drain timed out as lost. SCN-03's drain (5 events + 16 HK) found it; SCN-01's 12 packets fit in
 * the queue and never did. Its counter now has its own critical section. */
static uint32_t s_downlink_sent; /* written by this task only; read in a critical section */

static void vDownlinkTask(void *pv) {
    (void) pv;
    static packet_buf out;
    for (;;) {
        if (xQueueReceive(xDownlinkQueue, &out, portMAX_DELAY) != pdPASS) { continue; }
        if (s_cfg.radio_tx != NULL) { s_cfg.radio_tx(s_cfg.radio_user, out.data, out.len); }
        taskENTER_CRITICAL();
        s_downlink_sent++;
        taskEXIT_CRITICAL();
    }
}

/* The task set (SW-RT-01), the one place priorities and release rates are written: app_create()
 * creates the tasks from it and app_task_table() reports it with each task's LIVE priority, so the
 * rate-monotonic test checks the tasks that really run. per_cycle: releases per HK cycle (period =
 * cycle / per_cycle), 0 = aperiodic, placed by urgency with the reason given. FDIR is released by
 * the sampler's first sample of each cycle, so it runs at a fixed rate of once per cycle. */
static const struct {
    TaskFunction_t fn;
    const char    *name;
    UBaseType_t    priority;
    uint32_t       per_cycle;
    const char    *reason;
} k_tasks[APP_N_TASKS] = {
    { vSamplerTask,   "sampler",   APP_PRIO_SAMPLER,   APP_SAMPLES_PER_CYCLE, "periodic" },
    { vFdirTask,      "fdir",      APP_PRIO_FDIR,      1u, "once per cycle, released by the sampler; above every task that could delay fault handling" },
    { vCommandTask,   "command",   APP_PRIO_COMMAND,   0u, "aperiodic: below FDIR (a TC flood cannot delay fault response), above HK (a command is verified without waiting behind HK)" },
    { vTelemetryTask, "telemetry", APP_PRIO_TELEMETRY, 1u, "periodic" },
    { vDownlinkTask,  "downlink",  APP_PRIO_DOWNLINK,  0u, "aperiodic: runs only when packets are queued; producers block on a full queue, so it must not starve" },
    { vReporterTask,  "reporter",  APP_PRIO_REPORTER,  1u, "periodic" },
};
static TaskHandle_t s_task_handle[APP_N_TASKS];

BaseType_t app_create(const app_config *cfg) {
    if (cfg == NULL) { return pdFAIL; }
    const TickType_t cycle = pdMS_TO_TICKS(cfg->cycle_ms);
    if (cycle == 0u || cycle % APP_SAMPLES_PER_CYCLE != 0u) { return pdFAIL; }
    s_cfg = *cfg;
    s_cycle_ticks = cycle;
    s_hk_seq = 0;
    memset(&s_stats, 0, sizeof(s_stats));
    s_downlink_sent = 0;
    obdh_init(&s_obdh, obdh_to_downlink_queue, NULL, cfg->in_contact);
    s_obdh.uplink.time_set_hook = obt_set; /* TC[132,1], SW-OB-07: runs in the command task, mutex held */
    fdir_exec_init(&s_fdir, &s_obdh, obt_now); /* also wires TC[130,1] to the FDIR */
    memset(&s_wd, 0, sizeof(s_wd));

    xObdhMutex     = xSemaphoreCreateMutex();
    xCommandQueue  = xQueueCreate(APP_COMMAND_QUEUE_LEN, sizeof(packet_buf));
    xDownlinkQueue = xQueueCreate(APP_DOWNLINK_QUEUE_LEN, sizeof(packet_buf));
    xStateQueue    = xQueueCreate(1, sizeof(spacecraft_state));
    xFdirQueue     = xQueueCreate(1, sizeof(spacecraft_state));
    if (xObdhMutex == NULL || xCommandQueue == NULL || xDownlinkQueue == NULL || xStateQueue == NULL ||
        xFdirQueue == NULL) {
        return pdFAIL;
    }

    s_lock_checks = 0;
    s_lock_violations = 0;
    for (size_t i = 0; i < APP_N_TASKS; ++i) {
        if (xTaskCreate(k_tasks[i].fn, k_tasks[i].name, APP_STACK_WORDS, NULL, k_tasks[i].priority,
                        &s_task_handle[i]) != pdPASS) {
            return pdFAIL;
        }
    }
    return pdPASS;
}

size_t app_task_table(app_task_info *out, size_t max) {
    size_t n = 0;
    for (; n < APP_N_TASKS && n < max; ++n) {
        out[n].name = k_tasks[n].name;
        out[n].priority = s_task_handle[n] != NULL ? uxTaskPriorityGet(s_task_handle[n]) : 0u;
        out[n].period = k_tasks[n].per_cycle == 0u ? 0u : s_cycle_ticks / k_tasks[n].per_cycle;
        out[n].reason = k_tasks[n].reason;
    }
    return n;
}

BaseType_t app_uplink_receive(const uint8_t *frame, size_t len) {
    static packet_buf pb; /* callers: the single radio receiver task */
    BaseType_t ok = pdFAIL;
    if (frame != NULL && len > 0u && len <= sizeof(pb.data)) {
        memcpy(pb.data, frame, len);
        pb.len = len;
        ok = xQueueSend(xCommandQueue, &pb, 0);
    }
    (void) xSemaphoreTake(xObdhMutex, portMAX_DELAY);
    s_stats.uplink_frames++;
    if (ok != pdPASS) { s_stats.uplink_rejected++; }
    (void) xSemaphoreGive(xObdhMutex);
    return ok;
}

void app_set_contact(int in_contact) {
    (void) xSemaphoreTake(xObdhMutex, portMAX_DELAY);
    must_hold_obdh();
    obdh_set_contact(&s_obdh, in_contact);
    (void) xSemaphoreGive(xObdhMutex);
}

void app_get_stats(app_stats *out) {
    (void) xSemaphoreTake(xObdhMutex, portMAX_DELAY);
    *out = s_stats;
    out->tc_accepted         = s_obdh.uplink.accepted;
    out->tc_rejected         = s_obdh.uplink.rejected;
    out->tc_dropped          = s_obdh.uplink.dropped;
    out->tc_executed         = s_obdh.uplink.executed;
    out->conn_tests          = s_obdh.uplink.conn_tests;
    taskENTER_CRITICAL();
    out->downlink_sent       = s_downlink_sent;
    out->lock_checks         = s_lock_checks;
    out->lock_violations     = s_lock_violations;
    taskEXIT_CRITICAL();
    out->fdir_state          = (uint8_t) s_fdir.gen.state;
    out->fdir_events         = s_fdir.n_events;
    out->fdir_event_lost     = s_fdir.n_event_lost + s_fdir.n_effect_overflow;
    out->fdir_faults         = s_fdir.gen.n_faults;
    out->fdir_safe_entries   = s_fdir.gen.n_safe_entries;
    out->fdir_filtered       = s_fdir.gen.n_filtered;
    out->fdir_recoveries     = s_fdir.n_recoveries;
    out->ev_store_dropped    = s_obdh.ev_store.dropped;
    out->hk_store_count      = s_obdh.hk_store.count;
    out->hk_store_dropped    = s_obdh.hk_store.dropped;
    out->obdh_stored         = s_obdh.n_stored;
    out->obdh_dispatched     = s_obdh.n_dispatched;
    out->obdh_drop_unknown   = s_obdh.n_drop_unknown;
    out->obdh_drop_malformed = s_obdh.n_drop_malformed;
    (void) xSemaphoreGive(xObdhMutex);
}
