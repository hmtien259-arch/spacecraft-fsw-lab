/* capstone/src/app.c - application tasks and wiring (see app.h). Behaviour lives in the modules;
 * this file only connects them through queues, one mutex and the OBDH router. */
#include "app.h"

#include "hk_tm.h"
#include "obtime.h"
#include "sensors.h"

#include "queue.h"
#include "semphr.h"

#include <string.h>

static QueueHandle_t     xCommandQueue;
static QueueHandle_t     xDownlinkQueue;
static QueueHandle_t     xStateQueue;   /* 1-slot mailbox: the latest sample, overwritten */
static SemaphoreHandle_t xObdhMutex;

static obdh_ctx   s_obdh;   /* guarded by xObdhMutex */
static app_stats  s_stats;  /* guarded by xObdhMutex */
static uint16_t   s_hk_seq; /* APID_HK sequence count; only the telemetry task uses it */
static sc_mode_t  s_mode = MODE_NOMINAL; /* vehicle mode; set by the FDIR from Session 16 */
static app_config s_cfg;
static TickType_t s_cycle_ticks;

/* OBDH downlink callback. Runs in the task that called into the OBDH, with xObdhMutex held. */
static void obdh_to_downlink_queue(void *user, const uint8_t *pkt, size_t len) {
    (void) user;
    static packet_buf pb; /* only ever used under xObdhMutex: one producer at a time */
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
        (void) obdh_ingest(&s_obdh, in.data, in.len);
        (void) xSemaphoreGive(xObdhMutex);
    }
}

/* Routes one packet produced on board. Caller holds xObdhMutex. The OBDH's own clock (the stamp
 * it records with a stored packet) is set from the onboard clock first, so the application has
 * one source of time; obdh_tick() stays for the lab 04 unit tests, which have no scheduler. */
static void ingest_produced(const uint8_t *pkt, size_t len) {
    s_obdh.onboard_time = obt_now();
    (void) obdh_ingest(&s_obdh, pkt, len);
}

/* Sampler task (+5, highest application task): reads the sensors APP_SAMPLES_PER_CYCLE times per
 * cycle and publishes the latest sample. A mailbox, not a FIFO: housekeeping wants the newest
 * state, and the sampler must never block on a slow consumer. */
static void vSamplerTask(void *pv) {
    (void) pv;
    const TickType_t period = s_cycle_ticks / APP_SAMPLES_PER_CYCLE;
    TickType_t last = xTaskGetTickCount();
    for (;;) {
        spacecraft_state st;
        sensors_read(&st);
        st.mode = s_mode;
        (void) xQueueOverwrite(xStateQueue, &st); /* never blocks, takes no mutex */
        vTaskDelayUntil(&last, period);
    }
}

/* Telemetry task (+2): once per cycle, one Service 3 HK packet from the latest sample, stamped
 * with onboard time at production (SW-OB-03), into the OBDH router: downlinked in contact, stored
 * out of contact (SW-OB-02). */
static void vTelemetryTask(void *pv) {
    (void) pv;
    static uint8_t tm[HK_TM_LEN];
    TickType_t last = xTaskGetTickCount();
    for (;;) {
        spacecraft_state st;
        const int have = xQueuePeek(xStateQueue, &st, 0) == pdPASS;
        (void) xSemaphoreTake(xObdhMutex, portMAX_DELAY);
        if (have) {
            const size_t n = hk_tm_build(tm, sizeof(tm), &s_hk_seq, obt_now(), &st);
            ingest_produced(tm, n);
            s_stats.hk_produced++;
        } else {
            s_stats.hk_no_sample++; /* visible, never silent; the phase alignment rules it out */
        }
        (void) xSemaphoreGive(xObdhMutex);
        vTaskDelayUntil(&last, s_cycle_ticks);
    }
}

/* Reporter task (+1, lowest application task): OBDH housekeeping every APP_OBDH_HK_EVERY_CYCLES
 * cycles, so store levels and losses reach the ground (SW-OB-04). */
static void vReporterTask(void *pv) {
    (void) pv;
    static uint8_t tm[MAX_PKT];
    TickType_t last = xTaskGetTickCount();
    for (;;) {
        (void) xSemaphoreTake(xObdhMutex, portMAX_DELAY);
        const size_t n = obdh_build_hk(&s_obdh, tm, sizeof(tm));
        if (n != 0u) {
            ingest_produced(tm, n);
            s_stats.obdh_hk_produced++;
        }
        (void) xSemaphoreGive(xObdhMutex);
        vTaskDelayUntil(&last, s_cycle_ticks * APP_OBDH_HK_EVERY_CYCLES);
    }
}

/* Downlink task: the transmitter. Sends queued packets to the radio in order. */
static void vDownlinkTask(void *pv) {
    (void) pv;
    static packet_buf out;
    for (;;) {
        if (xQueueReceive(xDownlinkQueue, &out, portMAX_DELAY) != pdPASS) { continue; }
        if (s_cfg.radio_tx != NULL) { s_cfg.radio_tx(s_cfg.radio_user, out.data, out.len); }
        (void) xSemaphoreTake(xObdhMutex, portMAX_DELAY);
        s_stats.downlink_sent++;
        (void) xSemaphoreGive(xObdhMutex);
    }
}

BaseType_t app_create(const app_config *cfg) {
    if (cfg == NULL) { return pdFAIL; }
    const TickType_t cycle = pdMS_TO_TICKS(cfg->cycle_ms);
    if (cycle == 0u || cycle % APP_SAMPLES_PER_CYCLE != 0u) { return pdFAIL; }
    s_cfg = *cfg;
    s_cycle_ticks = cycle;
    s_hk_seq = 0;
    memset(&s_stats, 0, sizeof(s_stats));
    obdh_init(&s_obdh, obdh_to_downlink_queue, NULL, cfg->in_contact);

    xObdhMutex     = xSemaphoreCreateMutex();
    xCommandQueue  = xQueueCreate(APP_COMMAND_QUEUE_LEN, sizeof(packet_buf));
    xDownlinkQueue = xQueueCreate(APP_DOWNLINK_QUEUE_LEN, sizeof(packet_buf));
    xStateQueue    = xQueueCreate(1, sizeof(spacecraft_state));
    if (xObdhMutex == NULL || xCommandQueue == NULL || xDownlinkQueue == NULL || xStateQueue == NULL) {
        return pdFAIL;
    }

    if (xTaskCreate(vSamplerTask, "sampler", APP_STACK_WORDS, NULL, APP_PRIO_SAMPLER, NULL) != pdPASS ||
        xTaskCreate(vCommandTask, "command", APP_STACK_WORDS, NULL, APP_PRIO_COMMAND, NULL) != pdPASS ||
        xTaskCreate(vTelemetryTask, "telemetry", APP_STACK_WORDS, NULL, APP_PRIO_TELEMETRY, NULL) != pdPASS ||
        xTaskCreate(vDownlinkTask, "downlink", APP_STACK_WORDS, NULL, APP_PRIO_DOWNLINK, NULL) != pdPASS ||
        xTaskCreate(vReporterTask, "reporter", APP_STACK_WORDS, NULL, APP_PRIO_REPORTER, NULL) != pdPASS) {
        return pdFAIL;
    }
    return pdPASS;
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
    out->hk_store_count      = s_obdh.hk_store.count;
    out->hk_store_dropped    = s_obdh.hk_store.dropped;
    out->obdh_stored         = s_obdh.n_stored;
    out->obdh_dispatched     = s_obdh.n_dispatched;
    out->obdh_drop_unknown   = s_obdh.n_drop_unknown;
    out->obdh_drop_malformed = s_obdh.n_drop_malformed;
    (void) xSemaphoreGive(xObdhMutex);
}
