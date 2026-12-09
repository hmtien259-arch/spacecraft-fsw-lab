/* capstone/tests/test_tc_reject.c - rejected telecommands through the integrated application.
 *
 * Session 14 stretch goal and an early start on SCN-06: a TC with a bad CRC and a well-formed TC
 * with no handler must each produce exactly one TM[1,2] with the right failure code and must not
 * execute; a valid command afterwards must still work. Script: capstone/tests/scenarios/tc_reject.scn.
 * Verifies SW-TC-04 and contributes to SW-TC-01 (capstone/traceability.md).
 */
#include "harness.h"

#include "ccsds.h"
#include "verify.h"

#include <stdio.h>

static tm_view s_dl[SIM_CAPTURE_MAX]; /* the command APID's packets only (Session 15: HK also flows) */
static size_t  s_n;

/* The command-APID packets the ground received in one cycle, copied to out[]; returns how many. */
static size_t in_cycle(uint32_t cycle, const tm_view **out, size_t max) {
    size_t k = 0;
    for (size_t i = 0; i < s_n && k < max; ++i) {
        if (s_dl[i].cycle == cycle) { out[k++] = &s_dl[i]; }
    }
    return k;
}

/* One TM[1,2] that quotes the rejected frame's identity and carries `code`. */
static void expect_accept_fail(const scenario *s, uint32_t cycle, uint8_t code) {
    const tm_view *v[4] = { NULL, NULL, NULL, NULL };
    const sim_event *tc = scenario_uplink_at(s, cycle);
    CHECK(tc != NULL);
    CHECK(in_cycle(cycle, v, 4) == 1u);
    if (tc == NULL || in_cycle(cycle, v, 4) != 1u) { return; }
    CHECK(v[0]->service == PUS_SERVICE_VERIFICATION && v[0]->subtype == PUS_VER_ACCEPT_FAIL);
    CHECK(v[0]->data_len == 5u);
    if (v[0]->data_len != 5u) { return; }
    CHECK(v[0]->data[0] == tc->frame.data[0] && v[0]->data[1] == tc->frame.data[1]);
    CHECK(v[0]->data[2] == tc->frame.data[2] && v[0]->data[3] == tc->frame.data[3]);
    CHECK(v[0]->data[4] == code);
}

/* Cycle 2: a TC[17,1] with an inverted CRC is refused before dispatch. */
static void test_reject_malformed(const scenario *s) { expect_accept_fail(s, 2u, VFAIL_BAD_CRC); }

/* Cycle 3: a well-formed TC[99,99] has no handler for its (service, subtype) pair. */
static void test_reject_unknown(const scenario *s) { expect_accept_fail(s, 3u, VFAIL_UNKNOWN_CMD); }

/* Session 17 stretch goal: the other malformed variants of FI_BAD_TC (truncated, length field
 * inconsistent, wrong APID, wrong PUS version) are rejected the same way, each with its own code, and
 * none executes. Variants 4 and 5 carry a valid CRC, so the check that fires is the one named. */
static void test_reject_bad_tc_variants(const scenario *s) {
    expect_accept_fail(s, 6u, VFAIL_ILLEGAL_LEN);
    expect_accept_fail(s, 7u, VFAIL_ILLEGAL_LEN);
    expect_accept_fail(s, 8u, VFAIL_BAD_APID);
    expect_accept_fail(s, 9u, VFAIL_BAD_HEADER);
    for (uint32_t c = 6u; c <= 9u; ++c) {
        app_stats before, after;
        CHECK(harness_stats_at(c, &before) && harness_stats_at(c + 1u, &after));
        CHECK(after.tc_executed == before.tc_executed && after.tc_rejected == before.tc_rejected + 1u);
    }
}

/* Neither bad command executed: only the valid one at cycle 4 did, and no TM[17,2] appeared before
 * it. */
static void test_reject_not_executed(const scenario *s) {
    (void) s;
    app_stats st;
    app_get_stats(&st);
    CHECK(st.tc_rejected == 6u && st.tc_accepted == 1u); /* 2 here + 4 variants */
    CHECK(st.tc_executed == 1u && st.conn_tests == 1u);
    for (size_t i = 0; i < s_n; ++i) {
        if (s_dl[i].service == PUS_SERVICE_TEST) { CHECK(s_dl[i].cycle >= 4u); }
    }
}

/* Cycle 4: after two rejections the command path still answers a valid TC[17,1] in full. */
static void test_reject_then_valid(const scenario *s) {
    (void) s;
    const tm_view *v[4] = { NULL, NULL, NULL, NULL };
    CHECK(in_cycle(4u, v, 4) == 3u);
    if (in_cycle(4u, v, 4) != 3u) { return; }
    CHECK(v[0]->service == PUS_SERVICE_VERIFICATION && v[0]->subtype == PUS_VER_ACCEPT_OK);
    CHECK(v[1]->service == PUS_SERVICE_TEST && v[1]->subtype == PUS_TEST_CONNECTION_TEST_REPORT);
    CHECK(v[2]->service == PUS_SERVICE_VERIFICATION && v[2]->subtype == PUS_VER_COMPLETE_OK);
    CHECK(s_n == 9u); /* 1 + 1 + 3 + 4 variants: no other command report reached the ground */
}

static void reject_checks(const scenario *s) {
    static tm_view all[SIM_CAPTURE_MAX];
    const size_t n = harness_downlink(all, SIM_CAPTURE_MAX);
    s_n = tm_select_apid(all, n, CCSDS_APID_CMD, s_dl, SIM_CAPTURE_MAX);
    test_reject_malformed(s);
    test_reject_unknown(s);
    test_reject_not_executed(s);
    test_reject_then_valid(s);
    test_reject_bad_tc_variants(s);
}

int main(int argc, char **argv) {
    const char *script = argc > 1 ? argv[1] : "capstone/tests/scenarios/tc_reject.scn";
    return harness_run("TC-REJECT", script, reject_checks);
}
