/* capstone/tests/test_scn01.c - SCN-01, the nominal orbit, end to end.
 *
 * Runs the real application (sampler, telemetry and reporter tasks, OBDH router and HK store,
 * downlink task) with the simulated ground station playing capstone/tests/scenarios/SCN-01.scn,
 * and asserts the frozen pass conditions of capstone/scenarios.md on what the ground received.
 * Verifies SYS-03, SW-OB-02, SW-OB-03 and contributes to SW-TM-01, SW-TM-02 (capstone/traceability.md).
 *
 * Which HK packets count: the application keeps running for the two settling cycles after the
 * script's end, so the ground may also receive HK from cycles 21-22. The scenario is about the
 * cycles 0..end, and each HK packet says which cycle produced it (its onboard time stamp, SW-OB-03),
 * so the checks take exactly the packets stamped in cycles 0..end. That is what a ground operator
 * would do too: select by time, not by arrival.
 */
#include "harness.h"

#include "ccsds.h"
#include "hk_tm.h"
#include "obdh.h"

#include <stdio.h>

#define SCN01_LOS_CYCLE 5u  /* contact off */
#define SCN01_AOS_CYCLE 15u /* contact on again: the pass */

typedef struct {
    tm_view  v;
    uint32_t stamp;      /* production time carried in the packet */
    uint32_t prod_cycle; /* stamp / cycle length */
    size_t   order;      /* position in the whole downlink, all APIDs */
} hk_seen;

static tm_view s_dl[SIM_CAPTURE_MAX];
static size_t  s_n;
static hk_seen s_hk[SIM_CAPTURE_MAX]; /* HK produced in cycles 0..end, in downlink order */
static size_t  s_nhk;
static size_t  s_hk_malformed;        /* HK packets whose time stamp could not be read */

static void collect_hk(const scenario *s) {
    const uint32_t cyc = (uint32_t) pdMS_TO_TICKS(s->plan.cycle_ms);
    s_nhk = 0;
    s_hk_malformed = 0;
    for (size_t i = 0; i < s_n; ++i) {
        if (s_dl[i].type != 0u || s_dl[i].apid != APID_HK) { continue; }
        uint32_t t = 0;
        if (!hk_tm_time(s_dl[i].data, s_dl[i].data_len, &t)) { s_hk_malformed++; continue; }
        if (t / cyc > s->plan.end_cycle) { continue; } /* produced while settling, after the script */
        s_hk[s_nhk++] = (hk_seen) { .v = s_dl[i], .stamp = t, .prod_cycle = t / cyc, .order = i };
    }
}

/* Pass condition 1 (SYS-03, SW-TM-01): one HK packet per cycle, 21 in total for cycles 0-20, each
 * a Service 3 subtype 25 TM on the housekeeping APID; no telecommand was involved. */
static void test_scn01_hk_per_cycle(const scenario *s) {
    CHECK(s_hk_malformed == 0u);
    CHECK(s_nhk == s->plan.end_cycle + 1u);
    for (uint32_t k = 0; k <= s->plan.end_cycle; ++k) {
        unsigned in_k = 0;
        for (size_t i = 0; i < s_nhk; ++i) { in_k += s_hk[i].prod_cycle == k; }
        CHECK(in_k == 1u);
    }
    for (size_t i = 0; i < s_nhk; ++i) {
        CHECK(s_hk[i].v.service == PUS_SERVICE_HOUSEKEEPING && s_hk[i].v.subtype == PUS_HK_SUBTYPE);
        CHECK(s_hk[i].v.len == HK_TM_LEN);
    }
    app_stats st;
    app_get_stats(&st);
    CHECK(st.uplink_frames == 0u && st.tc_accepted == 0u && st.tc_rejected == 0u);
    CHECK(st.hk_no_sample == 0u);
}

/* Pass condition 3, sequence part (SW-TM-02 in the integrated stack): on the downlink the HK
 * sequence counts are 0..20 in order, no gap, no duplicate, so each packet arrived exactly once. */
static void test_scn01_seq_no_gap(const scenario *s) {
    (void) s;
    for (size_t i = 0; i < s_nhk; ++i) { CHECK(s_hk[i].v.seq == i); }
}

/* Pass condition 2, first half (SW-OB-02): HK produced out of contact (cycles 5-14) does not
 * reach the ground during the outage; HK produced in contact reaches it in the cycle it was
 * produced (in real time), including after the drain (Session 15 stretch goal). */
static void test_scn01_stored_not_live(const scenario *s) {
    (void) s;
    unsigned stored = 0;
    for (size_t i = 0; i < s_nhk; ++i) {
        const uint32_t pc = s_hk[i].prod_cycle;
        if (pc >= SCN01_LOS_CYCLE && pc < SCN01_AOS_CYCLE) {
            CHECK(s_hk[i].v.cycle >= SCN01_AOS_CYCLE);
            stored++;
        } else {
            CHECK(s_hk[i].v.cycle == pc);
        }
    }
    CHECK(stored == SCN01_AOS_CYCLE - SCN01_LOS_CYCLE); /* all 10, fewer than STORE_CAP */
}

/* Pass condition 2, second half (SW-OB-02): on the pass the 10 stored packets drain in FIFO
 * order, BEFORE the cycle 15 real-time HK. Order is the real assertion: arriving is not enough. */
static void test_store_forward_order(const scenario *s) {
    (void) s;
    size_t first_live = SIZE_MAX, last_stored = 0;
    uint32_t prev_pc = 0;
    int have_prev = 0;
    for (size_t i = 0; i < s_nhk; ++i) {
        const uint32_t pc = s_hk[i].prod_cycle;
        if (pc >= SCN01_LOS_CYCLE && pc < SCN01_AOS_CYCLE) {
            last_stored = s_hk[i].order;
            if (have_prev) { CHECK(pc == prev_pc + 1u); } /* FIFO: produced order, nothing skipped */
            prev_pc = pc;
            have_prev = 1;
        } else if (pc == SCN01_AOS_CYCLE) {
            first_live = s_hk[i].order;
        }
    }
    CHECK(have_prev && first_live != SIZE_MAX);
    CHECK(last_stored < first_live);
}

/* Pass condition 3, time part (SW-OB-03): every HK packet carries its production time, and the
 * stamps strictly increase in downlink order. The stored packets carry the time they were
 * produced (cycles 5-14), not the time they were drained (cycle 15): stamped at production. */
static void test_scn01_stamp_at_production(const scenario *s) {
    const uint32_t cyc = (uint32_t) pdMS_TO_TICKS(s->plan.cycle_ms);
    for (size_t i = 1; i < s_nhk; ++i) { CHECK(s_hk[i].stamp > s_hk[i - 1u].stamp); }
    for (size_t i = 0; i < s_nhk; ++i) {
        if (s_hk[i].v.cycle != s_hk[i].prod_cycle) {        /* a stored packet */
            CHECK(s_hk[i].stamp < SCN01_AOS_CYCLE * cyc);   /* older than its delivery */
        }
    }
}

/* Pass condition 4: no FDIR event is downlinked (none injected), and OBDH housekeeping shows no
 * HK store loss; nothing was lost on the downlink either. */
static void test_scn01_no_loss(const scenario *s) {
    (void) s;
    static tm_view v[SIM_CAPTURE_MAX];
    CHECK(tm_select_apid(s_dl, s_n, APID_EVENT, v, SIM_CAPTURE_MAX) == 0u);
    const size_t nobdh = tm_select_apid(s_dl, s_n, APID_OBDH_HK, v, SIM_CAPTURE_MAX);
    CHECK(nobdh >= 4u); /* cycles 0, 5, 10, 15 (and 20): two of them stored and drained */
    for (size_t i = 0; i < nobdh; ++i) {
        CHECK(v[i].data_len == OBDH_HK_PAYLOAD_LEN);
        if (v[i].data_len != OBDH_HK_PAYLOAD_LEN) { continue; }
        const uint32_t hk_dropped = ((uint32_t) v[i].data[2] << 24) | ((uint32_t) v[i].data[3] << 16) |
                                    ((uint32_t) v[i].data[4] << 8) | (uint32_t) v[i].data[5];
        CHECK(hk_dropped == 0u);
    }
    app_stats st;
    app_get_stats(&st);
    CHECK(st.hk_store_dropped == 0u && st.downlink_lost == 0u);
    CHECK(st.obdh_drop_unknown == 0u && st.obdh_drop_malformed == 0u);
}

static void scn01_checks(const scenario *s) {
    s_n = harness_downlink(s_dl, SIM_CAPTURE_MAX);
    collect_hk(s);
    test_scn01_hk_per_cycle(s);
    test_scn01_seq_no_gap(s);
    test_scn01_stored_not_live(s);
    test_store_forward_order(s);
    test_scn01_stamp_at_production(s);
    test_scn01_no_loss(s);
}

int main(int argc, char **argv) {
    const char *script = argc > 1 ? argv[1] : "capstone/tests/scenarios/SCN-01.scn";
    return harness_run("SCN-01", script, scn01_checks);
}
