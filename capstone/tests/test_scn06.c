/* capstone/tests/test_scn06.c - SCN-06, rejected command (Session 17).
 *
 * Requirements: SW-TC-04 (malformed or unknown commands rejected with TM[1,2], not executed, fully
 * or partly), SYS-02 (CCSDS/PUS-C telecommands accepted, and only those).
 *
 * The malformed command arrives through the frozen injection interface: `inject FI_BAD_TC 1` makes
 * the ground station send one TC[17,1] whose CRC is corrupted (make_bad_tc() in harness.c, test
 * build only). The negative assertion is the point: a failure report alone does not prove the
 * command was not acted on, so the checks also prove, cycle by cycle, that the `executed` counter
 * did not move for either bad command (harness_stats_at(): the counters at the start of each cycle).
 */
#include "harness.h"

#include "ccsds.h"
#include "verify.h"

#include <stdio.h>

#define SCN06_BAD_CRC  3u
#define SCN06_UNKNOWN  4u
#define SCN06_VALID    5u

static tm_view s_cmd[SIM_CAPTURE_MAX]; /* the command APID's packets only */
static size_t  s_ncmd;

static size_t in_cycle(uint32_t cycle, const tm_view **out, size_t max) {
    size_t k = 0;
    for (size_t i = 0; i < s_ncmd && k < max; ++i) {
        if (s_cmd[i].cycle == cycle) { out[k++] = &s_cmd[i]; }
    }
    return k;
}

/* Condition 1: exactly one TM[1,2] for the command sent in `cycle`, quoting its identity (packet ID
 * and sequence control) and carrying `code`; no TM[17,2], TM[1,1] or TM[1,7] for it. */
static void expect_rejected(const scenario *s, uint32_t cycle, uint8_t code) {
    const tm_view *v[4] = { NULL, NULL, NULL, NULL };
    const sim_event *tc = scenario_uplink_at(s, cycle);
    CHECK(tc != NULL);
    const size_t n = in_cycle(cycle, v, 4);
    CHECK(n == 1u);
    if (tc == NULL || n != 1u) { return; }
    CHECK(v[0]->service == PUS_SERVICE_VERIFICATION && v[0]->subtype == PUS_VER_ACCEPT_FAIL);
    CHECK(v[0]->data_len == 5u);
    if (v[0]->data_len != 5u) { return; }
    CHECK(v[0]->data[0] == tc->frame.data[0] && v[0]->data[1] == tc->frame.data[1]);
    CHECK(v[0]->data[2] == tc->frame.data[2] && v[0]->data[3] == tc->frame.data[3]);
    CHECK(v[0]->data[4] == code);
}

/* The injected frame really is the bad TC[17,1] the frozen scenario names: the same command as the
 * valid one at cycle 5 (same header bytes up to the sequence count), different only in its CRC. */
static void test_scn06_injected_frame(const scenario *s) {
    const sim_event *bad = scenario_uplink_at(s, SCN06_BAD_CRC);
    const sim_event *good = scenario_uplink_at(s, SCN06_VALID);
    CHECK(bad != NULL && good != NULL);
    if (bad == NULL || good == NULL) { return; }
    CHECK(bad->frame.len == good->frame.len && bad->frame.len >= TC_MIN_PACKET_LEN);
    if (bad->frame.len != good->frame.len || bad->frame.len < TC_MIN_PACKET_LEN) { return; }
    CHECK(bad->frame.data[CCSDS_PRI_HDR_LEN + 1u] == PUS_SERVICE_TEST &&
          bad->frame.data[CCSDS_PRI_HDR_LEN + 2u] == PUS_TEST_CONNECTION_TEST);
    const size_t n = bad->frame.len;
    const uint16_t rx = (uint16_t) ((bad->frame.data[n - 2u] << 8) | bad->frame.data[n - 1u]);
    CHECK(tc_crc16(bad->frame.data, n - TC_PEC_LEN) != rx); /* the CRC is wrong, nothing else */
}

/* Condition 1 for both bad commands. */
static void test_scn06_failure_reports(const scenario *s) {
    expect_rejected(s, SCN06_BAD_CRC, VFAIL_BAD_CRC);
    expect_rejected(s, SCN06_UNKNOWN, VFAIL_UNKNOWN_CMD);
}

/* Condition 2, the negative assertion: across each bad command's cycle `executed` (and `accepted`,
 * and the connection tests actually run) is unchanged while `rejected` rises by one. */
static void test_scn06_not_executed(const scenario *s) {
    (void) s;
    for (uint32_t c = SCN06_BAD_CRC; c <= SCN06_UNKNOWN; ++c) {
        app_stats before, after;
        CHECK(harness_stats_at(c, &before) && harness_stats_at(c + 1u, &after));
        CHECK(after.tc_executed == before.tc_executed);
        CHECK(after.tc_accepted == before.tc_accepted && after.conn_tests == before.conn_tests);
        CHECK(after.tc_rejected == before.tc_rejected + 1u);
        CHECK(after.uplink_frames == before.uplink_frames + 1u); /* the frame did arrive */
    }
    app_stats first, last;
    CHECK(harness_stats_at(SCN06_BAD_CRC, &first) && harness_stats_at(SCN06_VALID, &last));
    CHECK(first.tc_executed == 0u && last.tc_executed == 0u);
    CHECK(last.tc_rejected == first.tc_rejected + 2u);
}

/* Condition 3: the valid TC[17,1] after the two rejections is handled exactly as in SCN-02:
 * TM[1,1], TM[17,2], TM[1,7], and it is the only command that ever executed. */
static void test_scn06_valid_after(const scenario *s) {
    (void) s;
    const tm_view *v[4] = { NULL, NULL, NULL, NULL };
    const size_t n = in_cycle(SCN06_VALID, v, 4);
    CHECK(n == 3u);
    if (n != 3u) { return; }
    CHECK(v[0]->service == PUS_SERVICE_VERIFICATION && v[0]->subtype == PUS_VER_ACCEPT_OK);
    CHECK(v[1]->service == PUS_SERVICE_TEST && v[1]->subtype == PUS_TEST_CONNECTION_TEST_REPORT);
    CHECK(v[2]->service == PUS_SERVICE_VERIFICATION && v[2]->subtype == PUS_VER_COMPLETE_OK);
    app_stats st;
    app_get_stats(&st);
    CHECK(st.tc_executed == 1u && st.tc_accepted == 1u && st.tc_rejected == 2u && st.conn_tests == 1u);
    CHECK(s_ncmd == 5u); /* 1 + 1 + 3: no other command report reached the ground */
}

static void scn06_checks(const scenario *s) {
    static tm_view all[SIM_CAPTURE_MAX];
    const size_t n = harness_downlink(all, SIM_CAPTURE_MAX);
    s_ncmd = tm_select_apid(all, n, CCSDS_APID_CMD, s_cmd, SIM_CAPTURE_MAX);
    test_scn06_injected_frame(s);
    test_scn06_failure_reports(s);
    test_scn06_not_executed(s);
    test_scn06_valid_after(s);
}

int main(int argc, char **argv) {
    const char *script = argc > 1 ? argv[1] : "capstone/tests/scenarios/SCN-06.scn";
    return harness_run("SCN-06", script, scn06_checks);
}
