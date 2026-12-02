/* capstone/src/main.c - the capstone application, nominal host build.
 *
 * Wiring only (Session 14 "keep main thin"): create the simulated link and the application, give
 * the ground station a short plan (contact at cycle 0, one TC[17,1] connection test at cycle 1,
 * contact lost at cycle 2 and regained at cycle 4), run the scheduler, print what the ground
 * received (housekeeping in real time, the stored cycles 2-3 drained in order at cycle 4), and stop. Test assertions do not live here: the same wiring is
 * driven and checked by the scenario tests in capstone/tests/ (built with -DFSW_TEST).
 */
#include "app.h"
#include "sim_link.h"
#include "tc.h"
#include "verify.h"

#include <stdio.h>

#define DEMO_CYCLE_MS 100u

static sim_event s_events[4];
static sim_plan  s_plan;
static int       s_status = 1;

static void vReportTask(void *pv) {
    (void) pv;
    while (!sim_done()) { vTaskDelay(pdMS_TO_TICKS(DEMO_CYCLE_MS)); }
    vTaskDelay(pdMS_TO_TICKS(DEMO_CYCLE_MS)); /* let the last cycle's packets reach the ground */

    size_t n = sim_capture_count();
    printf("capstone: ground received %zu packet(s)\n", n);
    for (size_t i = 0; i < n; ++i) {
        sim_capture_entry e;
        if (!sim_capture_get(i, &e) || e.pkt.len < CCSDS_PRI_HDR_LEN + 3u) { continue; }
        ccsds_pri_hdr h;
        ccsds_parse_primary(e.pkt.data, &h);
        printf("  cycle %u  APID %u  seq %u  TM[%u,%u]  %zu bytes\n", (unsigned) e.cycle,
               (unsigned) h.apid, (unsigned) h.seq_count, (unsigned) e.pkt.data[CCSDS_PRI_HDR_LEN + 1u],
               (unsigned) e.pkt.data[CCSDS_PRI_HDR_LEN + 2u], e.pkt.len);
    }
    app_stats st;
    app_get_stats(&st);
    printf("capstone: HK produced %u, OBDH HK %u; TCs accepted %u, rejected %u, executed %u; "
           "downlink sent %u, lost %u; HK store dropped %u\n",
           (unsigned) st.hk_produced, (unsigned) st.obdh_hk_produced, (unsigned) st.tc_accepted,
           (unsigned) st.tc_rejected, (unsigned) st.tc_executed, (unsigned) st.downlink_sent,
           (unsigned) (st.downlink_lost + sim_capture_lost()), (unsigned) st.hk_store_dropped);
    s_status = 0;
    vTaskEndScheduler();
}

int main(void) {
    const pus_tc_hdr conn_test = { .ack_flags = PUS_ACK_ACCEPT | PUS_ACK_COMPLETE,
                                   .service = PUS_SERVICE_TEST, .subtype = PUS_TEST_CONNECTION_TEST,
                                   .source_id = 0 };
    s_events[0] = (sim_event) { .cycle = 0, .kind = SIM_EV_CONTACT, .contact = 1 };
    s_events[1] = (sim_event) { .cycle = 1, .kind = SIM_EV_UPLINK };
    s_events[1].frame.len = tc_build(s_events[1].frame.data, 0, &conn_test, NULL, 0);
    s_events[2] = (sim_event) { .cycle = 2, .kind = SIM_EV_CONTACT, .contact = 0 };
    s_events[3] = (sim_event) { .cycle = 4, .kind = SIM_EV_CONTACT, .contact = 1 };
    s_plan = (sim_plan) { .events = s_events, .n_events = 4, .end_cycle = 5, .cycle_ms = DEMO_CYCLE_MS };

    const app_config cfg = { .radio_tx = sim_radio_tx, .radio_user = NULL, .in_contact = 0,
                             .cycle_ms = DEMO_CYCLE_MS };
    if (sim_link_init() != pdPASS || app_create(&cfg) != pdPASS || sim_start(&s_plan) != pdPASS ||
        xTaskCreate(vReportTask, "report", APP_STACK_WORDS, NULL, APP_PRIO_SIM, NULL) != pdPASS) {
        fprintf(stderr, "capstone: start-up failed\n");
        return 1;
    }
    vTaskStartScheduler();
    return s_status;
}
