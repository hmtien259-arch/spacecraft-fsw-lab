/* capstone/tests/test_scn05.c - SCN-05, store overflow out of contact (Session 17).
 *
 * Requirements: SW-OB-04 (bounded store, overwrite oldest, cumulative dropped count in housekeeping),
 * SYS-04 (telemetry preserved across a contact gap, as far as the store can hold it), SYS-06 (the
 * telemetry loss is reported to the ground).
 *
 * The HK store is topped up to STORE_CAP with CCSDS idle packets at cycle 2 (FI_STORE_FULL, the
 * product hook in app.c), as if a long outage had filled it. From then on every stored packet must
 * evict the oldest. The checks use what the ground receives (OBDH housekeeping, the drained
 * packets) and, for the fill level between reports, the application's counters recorded at the
 * start of every cycle (harness_stats_at()).
 *
 * Expected numbers, all derived below from the script: the packets stored after the fill are the HK
 * of cycles 2..12 (11) and the OBDH HK of cycles 5 and 10 (2), so 13 packets are overwritten: HK
 * seq 0 and 1, OBDH HK seq 0 (stored before the fill) and 10 of the 13 idle packets. The pass then
 * drains 3 idle packets followed by those 13, oldest first.
 */
#include "harness.h"

#include "ccsds.h"
#include "hk_tm.h"
#include "obdh.h"

#include <stdio.h>

#define SCN05_FILL     2u  /* cycle of `inject FI_STORE_FULL 0`  */
#define SCN05_CONTACT 13u  /* cycle of `contact on`              */
#define OBDH_EVERY     5u  /* APP_OBDH_HK_EVERY_CYCLES           */

static tm_view s_dl[SIM_CAPTURE_MAX];
static size_t  s_n;

static int is_idle(const tm_view *v) {
    return v->len == 7u && v->raw[0] == 0x07u && v->raw[1] == 0xFFu; /* APID 0x7FF, no sec. header */
}

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t) p[0] << 24) | ((uint32_t) p[1] << 16) | ((uint32_t) p[2] << 8) | p[3];
}

/* Packets stored after the fill up to and including what is stored before OBDH HK of `cycle` is
 * built: the HK of cycles FILL..cycle (telemetry runs before the reporter in a cycle) and the OBDH HK
 * of earlier multiples of 5, both only while out of contact. Each one overwrote the oldest packet. */
static uint32_t overwritten_before_obdh_hk(uint32_t cycle) {
    const uint32_t last = cycle < SCN05_CONTACT ? cycle : SCN05_CONTACT - 1u;
    uint32_t n = 0;
    for (uint32_t c = SCN05_FILL; c <= last; ++c) {
        n++;                                                          /* HK of cycle c */
        if (c % OBDH_EVERY == 0u && c < cycle) { n++; }               /* OBDH HK of cycle c */
    }
    return n;
}

/* The pass's drain: the packets received in the contact cycle before that cycle's real-time HK. */
static size_t drained(const tm_view **out, size_t max) {
    const uint32_t cyc = (uint32_t) pdMS_TO_TICKS(HARNESS_CYCLE_MS);
    size_t k = 0;
    for (size_t i = 0; i < s_n && k < max; ++i) {
        const tm_view *v = &s_dl[i];
        if (v->cycle != SCN05_CONTACT) { continue; }
        uint32_t t = 0;
        if (v->apid == APID_HK && hk_tm_time(v->data, v->data_len, &t) && t / cyc >= SCN05_CONTACT) { break; }
        out[k++] = v;
    }
    return k;
}

/* SW-OB-04, condition 1: bounded. From the fill to the pass the store holds exactly STORE_CAP, never
 * more; the newest packet out of contact (HK of cycle 12) is never refused: it is the last one
 * drained. OBDH HK reports the fill level to the ground as well. */
static void test_scn05_bounded(const scenario *s) {
    (void) s;
    for (uint32_t c = SCN05_FILL + 1u; c <= SCN05_CONTACT; ++c) {
        app_stats st;
        CHECK(harness_stats_at(c, &st));
        CHECK(st.hk_store_count == STORE_CAP);
    }
    app_stats st;
    CHECK(harness_stats_at(SCN05_FILL, &st) && st.hk_store_count < STORE_CAP); /* not full before */
    const tm_view *d[SIM_CAPTURE_MAX];
    const size_t nd = drained(d, SIM_CAPTURE_MAX);
    CHECK(nd == STORE_CAP);
    if (nd == 0u) { return; }
    const tm_view *newest = d[nd - 1u];
    uint32_t t = 0;
    CHECK(newest->apid == APID_HK && hk_tm_time(newest->data, newest->data_len, &t));
    CHECK(t / (uint32_t) pdMS_TO_TICKS(HARNESS_CYCLE_MS) == SCN05_CONTACT - 1u);
    for (size_t i = 0; i < s_n; ++i) { /* OBDH HK in the outage: the store full, in the report too */
        if (s_dl[i].apid == APID_OBDH_HK && s_dl[i].data_len == OBDH_HK_PAYLOAD_LEN) {
            const uint32_t prod = (uint32_t) s_dl[i].seq * OBDH_EVERY;
            if (prod > SCN05_FILL && prod < SCN05_CONTACT) { CHECK(s_dl[i].data[0] == STORE_CAP); }
        }
    }
}

/* SW-OB-04, condition 2: every overwrite is counted, the count reaches the ground in OBDH
 * housekeeping, and it is cumulative: the report after the drain still carries it. No event and no
 * unknown-APID packet was lost. */
static void test_scn05_dropped_count(const scenario *s) {
    (void) s;
    unsigned reports = 0, after_drain = 0;
    for (size_t i = 0; i < s_n; ++i) {
        if (s_dl[i].apid != APID_OBDH_HK || s_dl[i].data_len != OBDH_HK_PAYLOAD_LEN) { continue; }
        const uint32_t prod = (uint32_t) s_dl[i].seq * OBDH_EVERY;
        const uint8_t *d = s_dl[i].data;
        reports++;
        if (prod < SCN05_FILL) { CHECK(be32(d + 2) == 0u); continue; } /* would have been overwritten */
        CHECK(be32(d + 2) == overwritten_before_obdh_hk(prod));
        CHECK(be32(d + 6) == 0u && be32(d + 10) == 0u);
        if (prod >= SCN05_CONTACT) { after_drain++; CHECK(d[0] == 0u); } /* emptied by the pass */
    }
    CHECK(reports >= 3u && after_drain >= 1u);
    app_stats st;
    app_get_stats(&st);
    CHECK(st.hk_store_dropped == overwritten_before_obdh_hk(SCN05_CONTACT));
    CHECK(st.hk_store_dropped == 13u); /* the number worked out in the header comment */
}

/* SW-OB-04 condition 3, and the stretch goal (the OLDEST are the ones lost): the pass drains the 16
 * newest packets in FIFO order: the 3 idle packets still left, then every packet produced from
 * cycle 2 to 12, in production order, with consecutive sequence counts. The packets stored before
 * the fill (HK seq 0 and 1, OBDH HK seq 0) never reach the ground. */
static void test_scn05_newest_fifo(const scenario *s) {
    (void) s;
    const uint32_t cyc = (uint32_t) pdMS_TO_TICKS(HARNESS_CYCLE_MS);
    const tm_view *d[SIM_CAPTURE_MAX];
    const size_t nd = drained(d, SIM_CAPTURE_MAX);
    const uint32_t lost = overwritten_before_obdh_hk(SCN05_CONTACT);
    const size_t idle_left = STORE_CAP - lost;
    CHECK(nd == STORE_CAP && idle_left == 3u);
    if (nd != STORE_CAP) { return; }
    for (size_t i = 0; i < idle_left; ++i) { CHECK(is_idle(d[i])); }
    uint32_t want_hk = SCN05_FILL, want_obdh = 1u; /* next expected sequence counts */
    for (size_t i = idle_left; i < nd; ++i) {
        const tm_view *v = d[i];
        CHECK(!is_idle(v));
        if (v->apid == APID_HK) {
            uint32_t t = 0;
            CHECK(v->seq == want_hk && hk_tm_time(v->data, v->data_len, &t) && t / cyc == want_hk);
            want_hk++;
        } else {
            /* OBDH HK of cycle 5k comes right after the HK of cycle 5k (telemetry runs first) */
            CHECK(v->apid == APID_OBDH_HK && v->seq == want_obdh && want_hk == want_obdh * OBDH_EVERY + 1u);
            want_obdh++;
        }
    }
    CHECK(want_hk == SCN05_CONTACT && want_obdh == 3u);
    for (size_t i = 0; i < s_n; ++i) { /* the oldest were the ones overwritten */
        if (s_dl[i].apid == APID_HK) { CHECK(s_dl[i].seq >= SCN05_FILL); }
        if (s_dl[i].apid == APID_OBDH_HK) { CHECK(s_dl[i].seq >= 1u); }
    }
}

static void scn05_checks(const scenario *s) {
    s_n = harness_downlink(s_dl, SIM_CAPTURE_MAX);
    test_scn05_bounded(s);
    test_scn05_dropped_count(s);
    test_scn05_newest_fifo(s);
}

int main(int argc, char **argv) {
    const char *script = argc > 1 ? argv[1] : "capstone/tests/scenarios/SCN-05.scn";
    return harness_run("SCN-05", script, scn05_checks);
}
