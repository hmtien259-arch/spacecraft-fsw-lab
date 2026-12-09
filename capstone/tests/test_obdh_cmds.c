/* capstone/tests/test_obdh_cmds.c - the OBDH telecommands (Session 17).
 *
 * Requirements: SW-OB-06 (packet store clearable, and fill level reportable, by telecommand) and
 * SW-OB-07 (onboard time settable by telecommand). Commands, in the mission-specific range like
 * TC[130,1] (uplink.h): TC[131,1] clear store <id>, TC[131,2] report store status -> TM[131,3],
 * TC[132,1] set onboard time <u32>.
 *
 * Unit level first, through obdh_ingest() with no scheduler (every report and its exact bytes,
 * argument rejection, the "not wired" failure), then the same commands through the running
 * application (script obdh_cmds.scn): the store really empties, the clear is not counted as a loss,
 * and HK time stamps follow the new onboard time.
 */
#include "harness.h"

#include "ccsds.h"
#include "hk_tm.h"
#include "obdh.h"
#include "tc.h"
#include "uplink.h"
#include "verify.h"

#include <stdio.h>
#include <string.h>

/* ---- Unit level: an OBDH with a recording downlink ------------------------------------------- */

typedef struct { uint8_t pkt[8][MAX_PKT]; size_t len[8]; size_t n; } rec_t;

static void record(void *user, const uint8_t *pkt, size_t len) {
    rec_t *r = (rec_t *) user;
    if (r->n < 8u && len <= MAX_PKT) { memcpy(r->pkt[r->n], pkt, len); r->len[r->n] = len; r->n++; }
}

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t) p[0] << 24) | ((uint32_t) p[1] << 16) | ((uint32_t) p[2] << 8) | p[3];
}

static uint8_t svc(const rec_t *r, size_t i) { return r->pkt[i][CCSDS_PRI_HDR_LEN + 1u]; }
static uint8_t sub(const rec_t *r, size_t i) { return r->pkt[i][CCSDS_PRI_HDR_LEN + 2u]; }
static const uint8_t *data(const rec_t *r, size_t i) { return r->pkt[i] + CCSDS_PRI_HDR_LEN + PUS_TM_SEC_HDR_LEN; }

static void send_tc(obdh_ctx *o, rec_t *r, uint8_t service, uint8_t subtype, const uint8_t *app, size_t n) {
    static uint16_t seq = 0x20u;
    const pus_tc_hdr h = { .ack_flags = PUS_ACK_ACCEPT | PUS_ACK_COMPLETE, .service = service,
                           .subtype = subtype, .source_id = 0 };
    uint8_t tc[TC_MAX_PACKET_LEN];
    const size_t len = tc_build(tc, seq++, &h, app, n);
    r->n = 0;
    CHECK(len > 0u && obdh_ingest(o, tc, len) == DEST_DISPATCH);
}

/* An OBDH out of contact with `n_hk` HK packets stored and `drops` overwrites already counted. */
static void setup(obdh_ctx *o, rec_t *r, unsigned n_hk, unsigned drops) {
    memset(r, 0, sizeof(*r));
    obdh_init(o, record, r, 0);
    uint8_t tm[MAX_PKT];
    for (unsigned i = 0; i < n_hk + drops; ++i) {
        const size_t n = obdh_pack_tm(tm, sizeof(tm), APID_HK, (uint16_t) i, 3u, 25u, NULL, 0);
        CHECK(n > 0u && obdh_ingest(o, tm, n) == DEST_STORE);
    }
    CHECK(o->hk_store.dropped == drops);
}

/* SW-OB-06: TC[131,2] answers TM[1,1], TM[131,3], TM[1,7]; TM[131,3] carries both fill levels and
 * both cumulative drop counts, big endian, and nothing is changed by asking. */
static void test_store_fill_report_tc(void) {
    obdh_ctx o; rec_t r;
    setup(&o, &r, STORE_CAP, 3u); /* full, 3 overwritten */
    send_tc(&o, &r, CMD_SERVICE_STORE_CTRL, CMD_STORE_REPORT, NULL, 0);
    CHECK(r.n == 3u);
    if (r.n != 3u) { return; }
    CHECK(svc(&r, 0) == PUS_SERVICE_VERIFICATION && sub(&r, 0) == PUS_VER_ACCEPT_OK);
    CHECK(svc(&r, 1) == CMD_SERVICE_STORE_CTRL && sub(&r, 1) == CMD_STORE_STATUS_REPORT);
    CHECK(r.len[1] == CCSDS_PRI_HDR_LEN + PUS_TM_SEC_HDR_LEN + CMD_STORE_STATUS_LEN);
    CHECK(data(&r, 1)[0] == STORE_CAP && data(&r, 1)[1] == 0u);
    CHECK(be32(data(&r, 1) + 2) == 3u && be32(data(&r, 1) + 6) == 0u);
    CHECK(svc(&r, 2) == PUS_SERVICE_VERIFICATION && sub(&r, 2) == PUS_VER_COMPLETE_OK);
    CHECK(o.hk_store.count == STORE_CAP && o.uplink.executed == 1u);
}

/* SW-OB-06: TC[131,1] empties the named store and only that one; the cumulative drop count is kept
 * (a deliberate clear is not a loss, SW-OB-04); the store works normally afterwards. */
static void test_store_clear_tc(void) {
    obdh_ctx o; rec_t r;
    setup(&o, &r, STORE_CAP, 2u);
    uint8_t tm[MAX_PKT];
    const size_t ne = obdh_pack_tm(tm, sizeof(tm), APID_EVENT, 0u, 5u, 1u, NULL, 0);
    CHECK(obdh_ingest(&o, tm, ne) == DEST_STORE && o.ev_store.count == 1u);
    const uint8_t hk = CMD_STORE_ID_HK;
    send_tc(&o, &r, CMD_SERVICE_STORE_CTRL, CMD_STORE_CLEAR, &hk, 1u);
    CHECK(r.n == 2u && sub(&r, 0) == PUS_VER_ACCEPT_OK && sub(&r, 1) == PUS_VER_COMPLETE_OK);
    CHECK(o.hk_store.count == 0u && o.hk_store.dropped == 2u);
    CHECK(o.ev_store.count == 1u); /* the other store is untouched */
    const uint8_t ev = CMD_STORE_ID_EVENT;
    send_tc(&o, &r, CMD_SERVICE_STORE_CTRL, CMD_STORE_CLEAR, &ev, 1u);
    CHECK(o.ev_store.count == 0u && o.uplink.executed == 2u);
    const size_t n = obdh_pack_tm(tm, sizeof(tm), APID_HK, 99u, 3u, 25u, NULL, 0);
    CHECK(obdh_ingest(&o, tm, n) == DEST_STORE && o.hk_store.count == 1u);
    obdh_set_contact(&o, 1); /* the one packet stored after the clear is all that drains */
    CHECK(r.n == 3u && ((r.pkt[2][2] & 0x3Fu) << 8 | r.pkt[2][3]) == 99u);
}

/* SW-TC-04 for the new commands: a store id that does not exist, or data of the wrong length, is
 * rejected at acceptance (TM[1,2], VFAIL_BAD_APP_DATA) and nothing is cleared or executed. */
static void test_store_cmd_bad_args(void) {
    obdh_ctx o; rec_t r;
    setup(&o, &r, 4u, 0u);
    const uint8_t bad = 7u, two[2] = { 0u, 0u };
    send_tc(&o, &r, CMD_SERVICE_STORE_CTRL, CMD_STORE_CLEAR, &bad, 1u);
    CHECK(r.n == 1u && sub(&r, 0) == PUS_VER_ACCEPT_FAIL && data(&r, 0)[4] == VFAIL_BAD_APP_DATA);
    send_tc(&o, &r, CMD_SERVICE_STORE_CTRL, CMD_STORE_CLEAR, two, 2u);
    CHECK(r.n == 1u && sub(&r, 0) == PUS_VER_ACCEPT_FAIL && data(&r, 0)[4] == VFAIL_BAD_APP_DATA);
    send_tc(&o, &r, CMD_SERVICE_TIME_CTRL, CMD_TIME_SET, two, 2u);
    CHECK(r.n == 1u && sub(&r, 0) == PUS_VER_ACCEPT_FAIL && data(&r, 0)[4] == VFAIL_BAD_APP_DATA);
    CHECK(o.hk_store.count == 4u && o.uplink.executed == 0u && o.uplink.rejected == 3u);
}

static uint32_t s_time_set;
static unsigned s_time_calls;
static void fake_time_set(uint32_t t) { s_time_set = t; s_time_calls++; }

/* SW-OB-07: TC[132,1] hands its big-endian u32 to the time-set hook exactly once and completes
 * (TM[1,7]); with no hook wired the command fails with TM[1,8], never silently. */
static void test_time_set_tc(void) {
    obdh_ctx o; rec_t r;
    setup(&o, &r, 0u, 0u);
    const uint8_t t[4] = { 0x12u, 0x34u, 0x56u, 0x78u };
    send_tc(&o, &r, CMD_SERVICE_TIME_CTRL, CMD_TIME_SET, t, 4u);
    CHECK(r.n == 2u && sub(&r, 0) == PUS_VER_ACCEPT_OK && sub(&r, 1) == PUS_VER_COMPLETE_FAIL);
    CHECK(r.n == 2u && data(&r, 1)[4] == VFAIL_EXEC_ERROR); /* not wired: TM[1,8] */
    o.uplink.time_set_hook = fake_time_set;
    send_tc(&o, &r, CMD_SERVICE_TIME_CTRL, CMD_TIME_SET, t, 4u);
    CHECK(r.n == 2u && sub(&r, 1) == PUS_VER_COMPLETE_OK);
    CHECK(s_time_calls == 1u && s_time_set == 0x12345678u);
}

/* ---- Integrated: the same commands through the running application ---------------------------- */

static tm_view s_dl[SIM_CAPTURE_MAX];
static size_t  s_n;

static const tm_view *report_at(uint32_t cycle, uint8_t service, uint8_t subtype) {
    for (size_t i = 0; i < s_n; ++i) {
        if (s_dl[i].apid == CCSDS_APID_CMD && s_dl[i].cycle == cycle && s_dl[i].service == service &&
            s_dl[i].subtype == subtype) { return &s_dl[i]; }
    }
    return NULL;
}

/* SW-OB-06 in the application: the status report at cycle 4 counts what was stored (HK 0-3, OBDH HK
 * 0); after the clear at 5 it counts only what came since (HK 5, OBDH HK 1). The cleared packets never
 * reach the ground, the clear is not reported as a loss, and the bad store id at 7 changed nothing. */
static void test_obdh_cmds_store_integrated(const scenario *s) {
    (void) s;
    const tm_view *r4 = report_at(4u, CMD_SERVICE_STORE_CTRL, CMD_STORE_STATUS_REPORT);
    const tm_view *r6 = report_at(6u, CMD_SERVICE_STORE_CTRL, CMD_STORE_STATUS_REPORT);
    CHECK(r4 != NULL && r6 != NULL);
    if (r4 == NULL || r6 == NULL) { return; }
    CHECK(r4->data_len == CMD_STORE_STATUS_LEN && r4->data[0] == 5u && be32(r4->data + 2) == 0u);
    CHECK(r6->data_len == CMD_STORE_STATUS_LEN && r6->data[0] == 2u && be32(r6->data + 2) == 0u);
    CHECK(report_at(5u, PUS_SERVICE_VERIFICATION, PUS_VER_COMPLETE_OK) != NULL);
    const tm_view *bad = report_at(7u, PUS_SERVICE_VERIFICATION, PUS_VER_ACCEPT_FAIL);
    CHECK(bad != NULL && bad->data_len == 5u && bad->data[4] == VFAIL_BAD_APP_DATA);
    for (size_t i = 0; i < s_n; ++i) {
        if (s_dl[i].apid == APID_HK) { CHECK(s_dl[i].seq >= 5u); }        /* HK 0-4: cleared */
        if (s_dl[i].apid == APID_OBDH_HK) {
            CHECK(s_dl[i].seq >= 1u);                                       /* OBDH HK 0: cleared */
            CHECK(s_dl[i].data_len == OBDH_HK_PAYLOAD_LEN && be32(s_dl[i].data + 2) == 0u); /* no loss */
        }
    }
    app_stats st;
    app_get_stats(&st);
    CHECK(st.hk_store_dropped == 0u && st.tc_executed == 4u && st.tc_rejected == 1u);
}

/* SW-OB-07 in the application: from cycle 8, HK stamps continue from the new time, one cycle apart. */
static void test_obdh_cmds_time_integrated(const scenario *s) {
    (void) s;
    const uint32_t cyc = (uint32_t) pdMS_TO_TICKS(HARNESS_CYCLE_MS), T = 10000000u;
    CHECK(report_at(8u, PUS_SERVICE_VERIFICATION, PUS_VER_COMPLETE_OK) != NULL);
    uint32_t prev = 0;
    unsigned after = 0;
    for (size_t i = 0; i < s_n; ++i) {
        if (s_dl[i].apid != APID_HK) { continue; }
        uint32_t t = 0;
        CHECK(hk_tm_time(s_dl[i].data, s_dl[i].data_len, &t));
        if (s_dl[i].seq < 8u) { CHECK(t < T); continue; }
        if (s_dl[i].seq == 8u) { CHECK(t >= T && t < T + cyc); }
        else { CHECK(t == prev + cyc); }
        prev = t;
        after++;
    }
    CHECK(after >= 4u);
}

static void obdh_cmds_checks(const scenario *s) {
    s_n = harness_downlink(s_dl, SIM_CAPTURE_MAX);
    test_obdh_cmds_store_integrated(s);
    test_obdh_cmds_time_integrated(s);
}

int main(int argc, char **argv) {
    test_store_fill_report_tc();
    test_store_clear_tc();
    test_store_cmd_bad_args();
    test_time_set_tc();
    const char *script = argc > 1 ? argv[1] : "capstone/tests/scenarios/obdh_cmds.scn";
    return harness_run("OBDH-CMDS", script, obdh_cmds_checks);
}
