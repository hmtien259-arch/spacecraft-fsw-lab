/* capstone/tests/test_tmtc.c - TM/TC unit tests for the Session 18 coverage closure, no scheduler.
 *
 * SCN-02, SCN-06 and tc_reject.scn drive the command path end to end, but a scenario only reaches
 * the malformed packets the harness can describe in a script. These tests call the TM/TC layer
 * directly and pin down what is left:
 *   - malformed headers: each term of the primary-header check on its own (version, type,
 *     secondary-header flag, sequence flags), the PUS version, every NULL argument, the size bounds
 *     either side of the minimum and maximum packet length;
 *   - boundary sequence counts: TC sequence counts 0, 16383 and 16384 (masked), and the report
 *     counter wrapping 16383 -> 0;
 *   - builder guards (tc_build, build_verification, build_service_report, build_conn_test_report,
 *     hk_tm_build, hk_tm_time) and the command handlers with no hook wired.
 * Every rejection is also checked for the absence of side effects: nothing executed, no counter
 * advanced, no report for a packet that cannot be identified.
 */
#include "harness.h"

#include "ccsds.h"
#include "hk_tm.h"
#include "pus.h"
#include "store.h"
#include "tc.h"
#include "uplink.h"
#include "verify.h"

#include <string.h>

static const pus_tc_hdr k_conn = { PUS_ACK_ACCEPT | PUS_ACK_COMPLETE, PUS_SERVICE_TEST, PUS_TEST_CONNECTION_TEST, 0x0042u };

/* Rewrites the packet error control field so that a deliberately corrupted header reaches the
 * header checks instead of failing the CRC first (tc_parse checks the CRC before any field). */
static void reseal(uint8_t *pkt, size_t n) {
    const uint16_t crc = tc_crc16(pkt, n - TC_PEC_LEN);
    pkt[n - 2u] = (uint8_t) (crc >> 8);
    pkt[n - 1u] = (uint8_t) (crc & 0xFFu);
}

static uint16_t be16(const uint8_t *p) { return (uint16_t) (((uint16_t) p[0] << 8) | p[1]); }

/* Offsets in a Service 1 report: primary header, PUS TM secondary header, then the command's
 * packet id and sequence control, then (failure reports only) the failure code. */
#define REP_SUBTYPE   (CCSDS_PRI_HDR_LEN + 2u)
#define REP_COUNTER   (CCSDS_PRI_HDR_LEN + 3u)
#define REP_PKT_ID    (CCSDS_PRI_HDR_LEN + PUS_TM_SEC_HDR_LEN)
#define REP_SEQ_CTRL  (REP_PKT_ID + 2u)
#define REP_CODE      (REP_PKT_ID + 4u)

/* One malformed primary header per term of tc_parse's type check, each with a valid CRC: every one
 * is TC_ERR_TYPE, is answered with TM[1,2] code VFAIL_BAD_HEADER quoting the packet's own id, and
 * executes nothing. */
static void test_malformed_primary_header(void) {
    static const struct { const char *what; size_t byte; uint8_t clear, set; } k_bad[] = {
        { "version 1",             0u, 0x00u, 0x20u }, /* bits 7-5 of octet 0: version 0 -> 1 */
        { "version 7",             0u, 0x00u, 0xE0u },
        { "type TM",               0u, 0x10u, 0x00u }, /* bit 4: TC -> TM                      */
        { "no secondary header",   0u, 0x08u, 0x00u }, /* bit 3: secondary-header flag 1 -> 0  */
        { "first segment",         2u, 0xC0u, 0x40u }, /* bits 7-6 of octet 2: flags 3 -> 1     */
        { "continuation segment",  2u, 0xC0u, 0x00u }, /* flags 3 -> 0                         */
        { "last segment",          2u, 0xC0u, 0x80u }, /* flags 3 -> 2                         */
    };
    for (size_t i = 0; i < sizeof(k_bad) / sizeof(k_bad[0]); ++i) {
        uint8_t pkt[TC_MAX_PACKET_LEN];
        const size_t n = tc_build(pkt, 7u, &k_conn, NULL, 0u);
        CHECK(n == TC_MIN_PACKET_LEN);
        pkt[k_bad[i].byte] = (uint8_t) ((pkt[k_bad[i].byte] & (uint8_t) ~k_bad[i].clear) | k_bad[i].set);
        reseal(pkt, n);

        ccsds_pri_hdr pri;
        pus_tc_hdr tc;
        const uint8_t *app = NULL;
        size_t app_len = 0;
        const int st = tc_parse(pkt, n, &pri, &tc, &app, &app_len);
        harness_check_in(st == TC_ERR_TYPE, k_bad[i].what, __FILE__, __LINE__, __func__);

        uplink_ctx ctx;
        uplink_init(&ctx);
        tm_out out;
        CHECK(uplink_handle_tc(&ctx, pkt, n, &out) == TC_ERR_TYPE);
        CHECK(ctx.rejected == 1u && ctx.accepted == 0u && ctx.executed == 0u && ctx.conn_tests == 0u);
        CHECK(out.count == 1u);
        if (out.count != 1u) { continue; }
        CHECK(out.pkt[0][REP_SUBTYPE] == PUS_VER_ACCEPT_FAIL);
        CHECK(out.pkt[0][REP_CODE] == VFAIL_BAD_HEADER);
        CHECK(be16(out.pkt[0] + REP_PKT_ID) == be16(pkt) && be16(out.pkt[0] + REP_SEQ_CTRL) == be16(pkt + 2u));
    }
}

/* The PUS secondary header's version nibble: only PUS-C (2) is accepted. */
static void test_malformed_pus_version(void) {
    static const uint8_t k_ver[] = { 0u, 1u, 3u, 15u };
    for (size_t i = 0; i < sizeof(k_ver); ++i) {
        uint8_t pkt[TC_MAX_PACKET_LEN];
        const size_t n = tc_build(pkt, 1u, &k_conn, NULL, 0u);
        pkt[CCSDS_PRI_HDR_LEN] = (uint8_t) (((unsigned) k_ver[i] << 4) | (pkt[CCSDS_PRI_HDR_LEN] & 0x0Fu));
        reseal(pkt, n);
        uplink_ctx ctx;
        uplink_init(&ctx);
        tm_out out;
        CHECK(uplink_handle_tc(&ctx, pkt, n, &out) == TC_ERR_PUS_VERSION);
        CHECK(ctx.executed == 0u && out.count == 1u && out.pkt[0][REP_CODE] == VFAIL_BAD_HEADER);
    }
}

/* Every NULL argument of tc_parse is TC_ERR_ARG; a NULL or sub-4-octet buffer cannot be identified,
 * so uplink_handle_tc drops it without a report. */
static void test_null_and_unidentifiable(void) {
    uint8_t pkt[TC_MAX_PACKET_LEN];
    const size_t n = tc_build(pkt, 1u, &k_conn, NULL, 0u);
    ccsds_pri_hdr pri;
    pus_tc_hdr tc;
    const uint8_t *app = NULL;
    size_t app_len = 0;
    CHECK(tc_parse(NULL, n, &pri, &tc, &app, &app_len) == TC_ERR_ARG);
    CHECK(tc_parse(pkt, n, NULL, &tc, &app, &app_len) == TC_ERR_ARG);
    CHECK(tc_parse(pkt, n, &pri, NULL, &app, &app_len) == TC_ERR_ARG);
    CHECK(tc_parse(pkt, n, &pri, &tc, NULL, &app_len) == TC_ERR_ARG);
    CHECK(tc_parse(pkt, n, &pri, &tc, &app, NULL) == TC_ERR_ARG);
    CHECK(tc_parse(pkt, n, &pri, &tc, &app, &app_len) == TC_OK);

    uplink_ctx ctx;
    uplink_init(&ctx);
    tm_out out;
    CHECK(uplink_handle_tc(&ctx, NULL, n, &out) == TC_ERR_ARG);
    CHECK(out.count == 0u && ctx.dropped == 1u && ctx.rejected == 0u);
    CHECK(uplink_handle_tc(&ctx, pkt, 3u, &out) == TC_ERR_TOO_SHORT);
    CHECK(out.count == 0u && ctx.dropped == 2u && ctx.rejected == 0u);
    CHECK(uplink_handle_tc(&ctx, pkt, 4u, &out) == TC_ERR_TOO_SHORT); /* identifiable: reported */
    CHECK(out.count == 1u && ctx.rejected == 1u && out.pkt[0][REP_CODE] == VFAIL_ILLEGAL_LEN);
    CHECK(ctx.executed == 0u);
}

/* Size bounds either side of the smallest (13 octets) and largest (256 octets) legal packet. */
static void test_length_bounds(void) {
    static const uint8_t data[TC_MAX_PACKET_LEN] = { 0u };
    uint8_t pkt[TC_MAX_PACKET_LEN + 1u];
    ccsds_pri_hdr pri;
    pus_tc_hdr tc;
    const uint8_t *app = NULL;
    size_t app_len = 0;

    size_t n = tc_build(pkt, 1u, &k_conn, NULL, 0u);
    CHECK(n == TC_MIN_PACKET_LEN);
    CHECK(tc_parse(pkt, n, &pri, &tc, &app, &app_len) == TC_OK && app_len == 0u);
    CHECK(tc_parse(pkt, n - 1u, &pri, &tc, &app, &app_len) == TC_ERR_TOO_SHORT);

    const size_t max_app = TC_MAX_PACKET_LEN - TC_MIN_PACKET_LEN;
    n = tc_build(pkt, 1u, &k_conn, data, max_app);
    CHECK(n == TC_MAX_PACKET_LEN);
    CHECK(tc_parse(pkt, n, &pri, &tc, &app, &app_len) == TC_OK && app_len == max_app);
    CHECK(tc_build(pkt, 1u, &k_conn, data, max_app + 1u) == 0u);  /* one octet over: refused */
    pkt[TC_MAX_PACKET_LEN] = 0u;
    CHECK(tc_parse(pkt, TC_MAX_PACKET_LEN + 1u, &pri, &tc, &app, &app_len) == TC_ERR_TOO_LONG);

    /* data_length one too large and one too small for the bytes received */
    n = tc_build(pkt, 1u, &k_conn, NULL, 0u);
    pkt[5]++;
    CHECK(tc_parse(pkt, n, &pri, &tc, &app, &app_len) == TC_ERR_LENGTH);
    pkt[5] = (uint8_t) (pkt[5] - 2u);
    CHECK(tc_parse(pkt, n, &pri, &tc, &app, &app_len) == TC_ERR_LENGTH);
}

/* tc_build refuses arguments that cannot form a packet, and writes nothing it returns 0 for. */
static void test_tc_build_guards(void) {
    uint8_t pkt[TC_MAX_PACKET_LEN];
    static const uint8_t one = 1u;
    CHECK(tc_build(NULL, 1u, &k_conn, NULL, 0u) == 0u);
    CHECK(tc_build(pkt, 1u, NULL, NULL, 0u) == 0u);
    CHECK(tc_build(pkt, 1u, &k_conn, NULL, 1u) == 0u);  /* data length without data */
    CHECK(tc_build(pkt, 1u, &k_conn, &one, 1u) == TC_MIN_PACKET_LEN + 1u);
}

/* Boundary TC sequence counts: 0 and 16383 survive the round trip and are quoted back in the
 * reports (sequence control = flags 0b11 | count); 16384 does not fit 14 bits and is masked to 0. */
static void test_tc_seq_boundaries(void) {
    static const struct { uint16_t in, want; } k_seq[] = { { 0u, 0u }, { 1u, 1u }, { 16383u, 16383u }, { 16384u, 0u }, { 0xFFFFu, 16383u } };
    for (size_t i = 0; i < sizeof(k_seq) / sizeof(k_seq[0]); ++i) {
        uint8_t pkt[TC_MAX_PACKET_LEN];
        const size_t n = tc_build(pkt, k_seq[i].in, &k_conn, NULL, 0u);
        ccsds_pri_hdr pri;
        pus_tc_hdr tc;
        const uint8_t *app = NULL;
        size_t app_len = 0;
        CHECK(tc_parse(pkt, n, &pri, &tc, &app, &app_len) == TC_OK);
        CHECK(pri.seq_count == k_seq[i].want && pri.seq_flags == 3u);

        uplink_ctx ctx;
        uplink_init(&ctx);
        tm_out out;
        CHECK(uplink_handle_tc(&ctx, pkt, n, &out) == TC_OK);
        CHECK(out.count == 3u); /* TM[1,1], TM[17,2], TM[1,7] */
        if (out.count != 3u) { continue; }
        const uint16_t seq_ctrl = (uint16_t) (0xC000u | k_seq[i].want);
        CHECK(be16(out.pkt[0] + REP_SEQ_CTRL) == seq_ctrl && be16(out.pkt[2] + REP_SEQ_CTRL) == seq_ctrl);
    }
}

/* The command-report counter (APID 101) wraps 16383 -> 0, in the primary header and the PUS
 * counter alike, across the reports of one command. */
static void test_report_seq_wrap(void) {
    uint8_t pkt[TC_MAX_PACKET_LEN];
    const size_t n = tc_build(pkt, 5u, &k_conn, NULL, 0u);
    uplink_ctx ctx;
    uplink_init(&ctx);
    ctx.tm_seq = 16382u;
    tm_out out;
    CHECK(uplink_handle_tc(&ctx, pkt, n, &out) == TC_OK);
    CHECK(out.count == 3u);
    static const uint16_t want[3] = { 16382u, 16383u, 0u };
    for (size_t i = 0; i < out.count && i < 3u; ++i) {
        ccsds_pri_hdr h;
        ccsds_parse_primary(out.pkt[i], &h);
        CHECK(h.apid == CCSDS_APID_CMD && h.seq_count == want[i]);
        CHECK(be16(out.pkt[i] + REP_COUNTER) == want[i]);
    }
    CHECK(ctx.tm_seq == 1u);
}

/* Report builders: invalid arguments return 0 and leave the counter alone; the capacity check is
 * exact (a buffer of exactly the packet length is enough, one octet less is not). */
static void test_report_builder_guards(void) {
    uint8_t buf[VERIFY_REPORT_MAX_LEN + 16u];
    uint16_t seq = 9u;
    CHECK(build_verification(NULL, CCSDS_APID_CMD, &seq, PUS_VER_ACCEPT_OK, 0u, 0u, 0u) == 0u);
    CHECK(build_verification(buf, CCSDS_APID_CMD, NULL, PUS_VER_ACCEPT_OK, 0u, 0u, 0u) == 0u);
    CHECK(build_verification(buf, CCSDS_APID_CMD, &seq, 0u, 0u, 0u, 0u) == 0u);
    CHECK(build_verification(buf, CCSDS_APID_CMD, &seq, PUS_VER_COMPLETE_FAIL + 1u, 0u, 0u, 0u) == 0u);
    CHECK(seq == 9u);
    CHECK(build_verification(buf, CCSDS_APID_CMD, &seq, PUS_VER_ACCEPT_OK, 0u, 0u, 0u) == VERIFY_REPORT_MAX_LEN - 1u);
    CHECK(build_verification(buf, CCSDS_APID_CMD, &seq, PUS_VER_COMPLETE_FAIL, 0u, 0u, 7u) == VERIFY_REPORT_MAX_LEN);
    CHECK(seq == 11u);

    static const uint8_t data[4] = { 1u, 2u, 3u, 4u };
    const size_t full = CCSDS_PRI_HDR_LEN + PUS_TM_SEC_HDR_LEN + sizeof(data);
    CHECK(build_service_report(NULL, sizeof(buf), CCSDS_APID_CMD, &seq, 131u, 3u, data, sizeof(data)) == 0u);
    CHECK(build_service_report(buf, sizeof(buf), CCSDS_APID_CMD, NULL, 131u, 3u, data, sizeof(data)) == 0u);
    CHECK(build_service_report(buf, sizeof(buf), CCSDS_APID_CMD, &seq, 131u, 3u, NULL, sizeof(data)) == 0u);
    CHECK(build_service_report(buf, full - 1u, CCSDS_APID_CMD, &seq, 131u, 3u, data, sizeof(data)) == 0u);
    CHECK(seq == 11u);
    CHECK(build_service_report(buf, full, CCSDS_APID_CMD, &seq, 131u, 3u, data, sizeof(data)) == full);
    CHECK(memcmp(buf + full - sizeof(data), data, sizeof(data)) == 0);
    CHECK(build_service_report(buf, sizeof(buf), CCSDS_APID_CMD, &seq, 131u, 3u, NULL, 0u) == full - sizeof(data));

    CHECK(build_conn_test_report(NULL, CCSDS_APID_CMD, &seq) == 0u);
    CHECK(build_conn_test_report(buf, CCSDS_APID_CMD, NULL) == 0u);
    CHECK(build_conn_test_report(buf, CCSDS_APID_CMD, &seq) == TEST_REPORT_LEN);
}

/* Dispatch is a pure lookup: a NULL header is unknown; a command whose argument check needs data
 * gets none, or a store id that does not exist, and is refused without executing. */
static void test_dispatch_guards(void) {
    static const uint8_t bad_id = 2u, hk = CMD_STORE_ID_HK, ev = CMD_STORE_ID_EVENT;
    const pus_tc_hdr clear = { 0u, CMD_SERVICE_STORE_CTRL, CMD_STORE_CLEAR, 0u };
    CHECK(dispatch(NULL, NULL, 0u) == CMD_UNKNOWN);
    CHECK(dispatch(&clear, NULL, 1u) == CMD_BAD_ARGS);
    CHECK(dispatch(&clear, &bad_id, 1u) == CMD_BAD_ARGS);
    CHECK(dispatch(&clear, &hk, 1u) == CMD_OK);
    CHECK(dispatch(&clear, &ev, 1u) == CMD_OK);
    CHECK(dispatch(&clear, &hk, 0u) == CMD_BAD_ARGS);
}

/* A valid OBDH command arriving before its hook is wired is accepted, executed, and fails with
 * TM[1,8] VFAIL_EXEC_ERROR: never silently ignored. */
static void test_unwired_hooks(void) {
    static const uint8_t store_id = CMD_STORE_ID_HK;
    static const uint8_t t[4] = { 0u, 0u, 1u, 0u };
    static const struct { uint8_t svc, sub; const uint8_t *app; size_t len; } k_cmd[] = {
        { CMD_SERVICE_STORE_CTRL, CMD_STORE_CLEAR,  &store_id, 1u },
        { CMD_SERVICE_STORE_CTRL, CMD_STORE_REPORT, NULL,      0u },
        { CMD_SERVICE_TIME_CTRL,  CMD_TIME_SET,     t,         4u },
        { CMD_SERVICE_FDIR_CTRL,  CMD_EXIT_SAFE_MODE, NULL,    0u },
    };
    for (size_t i = 0; i < sizeof(k_cmd) / sizeof(k_cmd[0]); ++i) {
        const pus_tc_hdr h = { PUS_ACK_ACCEPT | PUS_ACK_COMPLETE, k_cmd[i].svc, k_cmd[i].sub, 0u };
        uint8_t pkt[TC_MAX_PACKET_LEN];
        const size_t n = tc_build(pkt, (uint16_t) i, &h, k_cmd[i].app, k_cmd[i].len);
        uplink_ctx ctx;
        uplink_init(&ctx);
        tm_out out;
        CHECK(uplink_handle_tc(&ctx, pkt, n, &out) == TC_OK);
        CHECK(ctx.accepted == 1u && ctx.executed == 1u);
        CHECK(out.count == 2u); /* TM[1,1] then TM[1,8], no service report */
        if (out.count != 2u) { continue; }
        CHECK(out.pkt[1][REP_SUBTYPE] == PUS_VER_COMPLETE_FAIL && out.pkt[1][REP_CODE] == VFAIL_EXEC_ERROR);
    }
}

/* HK packet and time-stamp guards, and the store's NULL guards. */
static void test_hk_and_store_guards(void) {
    spacecraft_state st;
    memset(&st, 0, sizeof(st));
    uint8_t pkt[HK_TM_LEN];
    uint16_t seq = 3u;
    CHECK(hk_tm_build(NULL, sizeof(pkt), &seq, 0u, &st) == 0u);
    CHECK(hk_tm_build(pkt, sizeof(pkt), NULL, 0u, &st) == 0u);
    CHECK(hk_tm_build(pkt, sizeof(pkt), &seq, 0u, NULL) == 0u);
    CHECK(seq == 3u);
    CHECK(hk_tm_build(pkt, sizeof(pkt), &seq, 0x01020304u, &st) == HK_TM_LEN);
    uint32_t obt = 0u;
    const uint8_t *payload = pkt + CCSDS_PRI_HDR_LEN + PUS_TM_SEC_HDR_LEN;
    CHECK(hk_tm_time(NULL, HK_TM_PAYLOAD_LEN, &obt) == 0);
    CHECK(hk_tm_time(payload, HK_TM_PAYLOAD_LEN, NULL) == 0);
    CHECK(hk_tm_time(payload, HK_TM_TIME_LEN - 1u, &obt) == 0 && obt == 0u);
    CHECK(hk_tm_time(payload, HK_TM_TIME_LEN, &obt) == 1 && obt == 0x01020304u);

    static packet_store s;
    store_init(&s);
    uint8_t out[MAX_PKT];
    size_t n = 0;
    CHECK(store_clear(NULL) == 0u);
    CHECK(store_get(NULL, out, &n) == 0);
    CHECK(store_get(&s, out, &n) == 0); /* empty */
    CHECK(store_put(&s, pkt, HK_TM_LEN) == STORE_OK);
    CHECK(store_get(&s, NULL, &n) == 0);
    CHECK(store_get(&s, out, NULL) == 0);
    CHECK(store_get(&s, out, &n) == 1 && n == HK_TM_LEN);
}

int main(void) {
    test_malformed_primary_header();
    test_malformed_pus_version();
    test_null_and_unidentifiable();
    test_length_bounds();
    test_tc_build_guards();
    test_tc_seq_boundaries();
    test_report_seq_wrap();
    test_report_builder_guards();
    test_dispatch_guards();
    test_unwired_hooks();
    test_hk_and_store_guards();
    return harness_summary("TM/TC unit tests");
}
