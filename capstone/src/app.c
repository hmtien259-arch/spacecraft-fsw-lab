/* capstone/src/app.c - application tasks and wiring (see app.h). Behaviour lives in the modules;
 * this file only connects them through queues, one mutex and the OBDH router. */
#include "app.h"

#include "queue.h"
#include "semphr.h"

#include <string.h>

static QueueHandle_t     xCommandQueue;
static QueueHandle_t     xDownlinkQueue;
static SemaphoreHandle_t xObdhMutex;

static obdh_ctx   s_obdh;   /* guarded by xObdhMutex */
static app_stats  s_stats;  /* guarded by xObdhMutex */
static app_config s_cfg;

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
    s_cfg = *cfg;
    memset(&s_stats, 0, sizeof(s_stats));
    obdh_init(&s_obdh, obdh_to_downlink_queue, NULL, cfg->in_contact);

    xObdhMutex     = xSemaphoreCreateMutex();
    xCommandQueue  = xQueueCreate(APP_COMMAND_QUEUE_LEN, sizeof(packet_buf));
    xDownlinkQueue = xQueueCreate(APP_DOWNLINK_QUEUE_LEN, sizeof(packet_buf));
    if (xObdhMutex == NULL || xCommandQueue == NULL || xDownlinkQueue == NULL) { return pdFAIL; }

    if (xTaskCreate(vCommandTask, "command", APP_STACK_WORDS, NULL, APP_PRIO_COMMAND, NULL) != pdPASS ||
        xTaskCreate(vDownlinkTask, "downlink", APP_STACK_WORDS, NULL, APP_PRIO_DOWNLINK, NULL) != pdPASS) {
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
    out->obdh_dispatched     = s_obdh.n_dispatched;
    out->obdh_drop_unknown   = s_obdh.n_drop_unknown;
    out->obdh_drop_malformed = s_obdh.n_drop_malformed;
    (void) xSemaphoreGive(xObdhMutex);
}
