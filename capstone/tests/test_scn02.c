/* capstone/tests/test_scn02.c - SCN-02, the command round trip, end to end.
 *
 * Runs the real application (command task, OBDH router, command path, downlink task) with the
 * simulated ground station playing capstone/tests/scenarios/SCN-02.scn, and asserts the frozen pass
 * conditions of capstone/scenarios.md on what the ground received. Verifies SW-TC-01, SW-TC-02,
 * SW-TC-03 (capstone/traceability.md).
 */
#include "harness.h"

#include "ccsds.h"
#include "verify.h"

#include <stdio.h>

#define SCN02_TC_CYCLE 3u

static tm_view s_dl[SIM_CAPTURE_MAX];
static size_t  s_n;

/* Pass condition: the downlink after cycle 3 contains, in this order, TM[1,1] acceptance success,
 * TM[17,2], TM[1,7] completion success, all on the command APID; nothing is downlinked before the
 * command is sent. */
static void test_scn02_round_trip(const scenario *s) {
    (void) s;
    CHECK(s_n == 3u);
    if (s_n != 3u) { return; }
    static const uint8_t want[3][2] = { { PUS_SERVICE_VERIFICATION, PUS_VER_ACCEPT_OK },
                                        { PUS_SERVICE_TEST, PUS_TEST_CONNECTION_TEST_REPORT },
                                        { PUS_SERVICE_VERIFICATION, PUS_VER_COMPLETE_OK } };
    for (size_t i = 0; i < 3u; ++i) {
        CHECK(s_dl[i].cycle >= SCN02_TC_CYCLE);
        CHECK(s_dl[i].type == 0u && s_dl[i].apid == CCSDS_APID_CMD);
        CHECK(s_dl[i].service == want[i][0] && s_dl[i].subtype == want[i][1]);
    }
}

/* Stretch goal: the Service 1 reports name THIS command (its packet ID and sequence control are
 * quoted back), and the command app's TM sequence count runs 0, 1, 2 with no gap. */
static void test_scn02_report_identity(const scenario *s) {
    const sim_event *tc = scenario_uplink_at(s, SCN02_TC_CYCLE);
    CHECK(tc != NULL);
    if (tc == NULL || s_n != 3u) { return; }
    for (size_t i = 0; i < 3u; i += 2u) { /* the two Service 1 reports */
        CHECK(s_dl[i].data_len == 4u);
        CHECK(s_dl[i].data_len >= 4u && s_dl[i].data[0] == tc->frame.data[0] && s_dl[i].data[1] == tc->frame.data[1]);
        CHECK(s_dl[i].data_len >= 4u && s_dl[i].data[2] == tc->frame.data[2] && s_dl[i].data[3] == tc->frame.data[3]);
    }
    for (size_t i = 0; i < 3u; ++i) { CHECK(s_dl[i].seq == i); }
}

/* Pass condition: the command was dispatched by its (service, subtype) pair and executed exactly
 * once; nothing was rejected, dropped or lost on the way. */
static void test_scn02_executed_once(const scenario *s) {
    (void) s;
    app_stats st;
    app_get_stats(&st);
    CHECK(st.uplink_frames == 1u && st.uplink_rejected == 0u);
    CHECK(st.tc_accepted == 1u && st.tc_executed == 1u && st.conn_tests == 1u);
    CHECK(st.tc_rejected == 0u && st.tc_dropped == 0u);
    CHECK(st.downlink_sent == 3u && st.downlink_lost == 0u);
}

static void scn02_checks(const scenario *s) {
    s_n = harness_downlink(s_dl, SIM_CAPTURE_MAX);
    test_scn02_round_trip(s);
    test_scn02_report_identity(s);
    test_scn02_executed_once(s);
}

int main(int argc, char **argv) {
    const char *script = argc > 1 ? argv[1] : "capstone/tests/scenarios/SCN-02.scn";
    return harness_run("SCN-02", script, scn02_checks);
}
