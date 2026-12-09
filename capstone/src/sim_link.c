/* capstone/src/sim_link.c - simulated RF link and ground station (see sim_link.h). */
#include "sim_link.h"

#include "semphr.h"

#include <string.h>

static SemaphoreHandle_t xCaptureMutex;
static sim_capture_entry s_log[SIM_CAPTURE_MAX]; /* guarded by xCaptureMutex */
static size_t            s_count;
static uint32_t          s_lost;

static const sim_plan   *s_plan;
static volatile uint32_t s_cycle;
static volatile int      s_done;

BaseType_t sim_link_init(void) {
    s_count = 0;
    s_lost = 0;
    s_cycle = 0;
    s_done = 0;
    xCaptureMutex = xSemaphoreCreateMutex();
    return xCaptureMutex != NULL ? pdPASS : pdFAIL;
}

void sim_radio_tx(void *user, const uint8_t *pkt, size_t len) {
    (void) user;
    (void) xSemaphoreTake(xCaptureMutex, portMAX_DELAY);
    if (s_count < SIM_CAPTURE_MAX && len <= sizeof(s_log[0].pkt.data)) {
        memcpy(s_log[s_count].pkt.data, pkt, len);
        s_log[s_count].pkt.len = len;
        s_log[s_count].cycle = s_cycle;
        s_count++;
    } else {
        s_lost++;
    }
    (void) xSemaphoreGive(xCaptureMutex);
}

/* The ground station: at each cycle boundary, performs that cycle's events in plan order. */
static void vUplinkTask(void *pv) {
    (void) pv;
    const sim_plan *p = s_plan;
    size_t next = 0;
    TickType_t last = APP_EPOCH; /* same time origin as the application tasks (app.h) */
    for (uint32_t cyc = 0;; ++cyc) {
        s_cycle = cyc;
        if (p->on_cycle != NULL) { p->on_cycle(cyc); }
        while (next < p->n_events && p->events[next].cycle == cyc) {
            const sim_event *e = &p->events[next++];
            if (e->kind == SIM_EV_CONTACT) {
                app_set_contact(e->contact);
            } else if (e->kind == SIM_EV_CALL) {
                if (e->call != NULL) { e->call(e->arg_a, e->arg_b); }
            } else {
                (void) app_uplink_receive(e->frame.data, e->frame.len); /* refusals are counted */
            }
        }
        if (cyc >= p->end_cycle) { break; }
        vTaskDelayUntil(&last, pdMS_TO_TICKS(p->cycle_ms));
    }
    s_done = 1;
    vTaskDelete(NULL);
}

BaseType_t sim_start(const sim_plan *plan) {
    if (plan == NULL || plan->cycle_ms == 0u) { return pdFAIL; }
    for (size_t i = 1; i < plan->n_events; ++i) {
        if (plan->events[i].cycle < plan->events[i - 1].cycle) { return pdFAIL; } /* must be sorted */
    }
    s_plan = plan;
    return xTaskCreate(vUplinkTask, "uplink", APP_STACK_WORDS, NULL, APP_PRIO_SIM, NULL);
}

uint32_t sim_cycle(void) { return s_cycle; }
int      sim_done(void)  { return s_done; }

size_t sim_capture_count(void) {
    (void) xSemaphoreTake(xCaptureMutex, portMAX_DELAY);
    size_t n = s_count;
    (void) xSemaphoreGive(xCaptureMutex);
    return n;
}

uint32_t sim_capture_lost(void) {
    (void) xSemaphoreTake(xCaptureMutex, portMAX_DELAY);
    uint32_t n = s_lost;
    (void) xSemaphoreGive(xCaptureMutex);
    return n;
}

int sim_capture_get(size_t i, sim_capture_entry *out) {
    int ok = 0;
    (void) xSemaphoreTake(xCaptureMutex, portMAX_DELAY);
    if (i < s_count) {
        *out = s_log[i];
        ok = 1;
    }
    (void) xSemaphoreGive(xCaptureMutex);
    return ok;
}
