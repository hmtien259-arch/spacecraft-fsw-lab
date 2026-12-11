/* capstone/tests/test_hk_tm.c - unit-level tests of the Session 15 producing path, no scheduler.
 *
 * The HK packet builder (SW-TM-01, SW-TM-02, SW-OB-03), the OBDH routing table (SW-OB-01) and the
 * nominal sensor profile, called directly. SCN-01 (test_scn01.c) checks the same properties end to
 * end; these tests pin down the cases a 21-cycle scenario never reaches: the 16383 -> 0 wrap, the
 * exact header bits, every routing row, a buffer too small.
 */
#include "harness.h"

#include "ccsds.h"
#include "hk_tm.h"
#include "obdh.h"
#include "obtime.h"
#include "sensors.h"

#include <string.h>

static spacecraft_state nominal_state(void) {
    spacecraft_state st;
    memset(&st, 0, sizeof(st));
    sensors_profile(0, &st);
    st.mode = MODE_NOMINAL;
    return st;
}

/* SW-TM-01: a CCSDS TM packet, secondary header flag set, standalone, on the HK APID, with a PUS
 * Service 3 subtype 25 secondary header, and data_length = octets after the primary header - 1. */
static void test_hk_packet_header(void) {
    const spacecraft_state st = nominal_state();
    uint8_t pkt[64];
    uint16_t seq = 0x1A5u;
    const size_t n = hk_tm_build(pkt, sizeof(pkt), &seq, 0u, &st);
    CHECK(n == HK_TM_LEN);
    if (n != HK_TM_LEN) { return; }
    ccsds_pri_hdr h;
    ccsds_parse_primary(pkt, &h);
    CHECK(h.version == 0u && h.type == 0u && h.sec_hdr_flag == 1u && h.seq_flags == 3u);
    CHECK(h.apid == APID_HK && h.seq_count == 0x1A5u);
    CHECK((size_t) h.data_length + 1u + CCSDS_PRI_HDR_LEN == n);
    CHECK(pkt[CCSDS_PRI_HDR_LEN] == PUS_TM_VERSION);
    CHECK(pkt[CCSDS_PRI_HDR_LEN + 1u] == PUS_SERVICE_HOUSEKEEPING && pkt[CCSDS_PRI_HDR_LEN + 2u] == PUS_HK_SUBTYPE);
    /* the payload after the time stamp is exactly the lab 03 HK payload of this state */
    uint8_t want[PUS_HK_PAYLOAD_LEN];
    (void) pus_serialize_hk_payload(want, st.bus_voltage, st.battery_pct, st.temp_obc, st.temp_batt, (uint8_t) st.mode);
    CHECK(memcmp(pkt + CCSDS_PRI_HDR_LEN + PUS_TM_SEC_HDR_LEN + HK_TM_TIME_LEN, want, sizeof(want)) == 0);
}

/* SW-TM-02: the count rises by one per packet and wraps 16383 -> 0; each APID keeps its own
 * counter, so building HK packets does not move the OBDH housekeeping APID's count. */
static void test_seq_wrap_per_apid(void) {
    const spacecraft_state st = nominal_state();
    uint8_t pkt[64];
    uint16_t seq = 16382u;
    static const uint16_t want[4] = { 16382u, 16383u, 0u, 1u };
    for (size_t i = 0; i < 4u; ++i) {
        CHECK(hk_tm_build(pkt, sizeof(pkt), &seq, (uint32_t) i, &st) == HK_TM_LEN);
        ccsds_pri_hdr h;
        ccsds_parse_primary(pkt, &h);
        CHECK(h.seq_count == want[i]);
        CHECK(((uint16_t) pkt[CCSDS_PRI_HDR_LEN + 3u] << 8 | pkt[CCSDS_PRI_HDR_LEN + 4u]) == want[i]); /* PUS counter */
    }
    CHECK(seq == 2u);

    static obdh_ctx c;
    obdh_init(&c, NULL, NULL, 1);
    const size_t n = obdh_build_hk(&c, pkt, sizeof(pkt));
    CHECK(n != 0u);
    ccsds_pri_hdr h;
    ccsds_parse_primary(pkt, &h);
    CHECK(h.apid == APID_OBDH_HK && h.seq_count == 0u); /* untouched by the four HK packets */
}

/* SW-OB-03: the production time is carried in the packet (first payload field, big endian) and
 * read back by hk_tm_time(). */
static void test_stamp_in_payload(void) {
    const spacecraft_state st = nominal_state();
    uint8_t pkt[64];
    uint16_t seq = 0;
    CHECK(hk_tm_build(pkt, sizeof(pkt), &seq, 0x12345678u, &st) == HK_TM_LEN);
    const uint8_t *pl = pkt + CCSDS_PRI_HDR_LEN + PUS_TM_SEC_HDR_LEN;
    CHECK(pl[0] == 0x12u && pl[1] == 0x34u && pl[2] == 0x56u && pl[3] == 0x78u);
    uint32_t t = 0;
    CHECK(hk_tm_time(pl, HK_TM_PAYLOAD_LEN, &t) == 1 && t == 0x12345678u);
    CHECK(hk_tm_time(pl, HK_TM_TIME_LEN - 1u, &t) == 0);
}

/* Defensive paths: a buffer too small writes nothing and leaves the count alone. */
static void test_hk_tm_too_small(void) {
    const spacecraft_state st = nominal_state();
    uint8_t pkt[HK_TM_LEN - 1u];
    uint16_t seq = 7u;
    CHECK(hk_tm_build(pkt, sizeof(pkt), &seq, 0u, &st) == 0u && seq == 7u);
    CHECK(hk_tm_build(NULL, 64u, &seq, 0u, &st) == 0u && seq == 7u);
}

static unsigned s_downlinked;
static void count_downlink(void *user, const uint8_t *pkt, size_t len) {
    (void) user; (void) pkt; (void) len;
    s_downlinked++;
}

/* SW-OB-01: every row of the routing table, by APID, packet type and contact; an unmapped APID is
 * dropped AND counted, and reaches neither the downlink nor a store. */
static void test_route_table(void) {
    static const uint16_t tm_apids[4] = { APID_HK, APID_OBDH_HK, APID_FDIR_HK, APID_EVENT };
    for (size_t i = 0; i < 4u; ++i) {
        CHECK(obdh_route(tm_apids[i], 0u, 1) == DEST_DOWNLINK);
        CHECK(obdh_route(tm_apids[i], 0u, 0) == DEST_STORE);
    }
    CHECK(obdh_route(CCSDS_APID_CMD, 0u, 0) == DEST_DOWNLINK && obdh_route(CCSDS_APID_CMD, 0u, 1) == DEST_DOWNLINK);
    CHECK(obdh_route(CCSDS_APID_CMD, 1u, 0) == DEST_DISPATCH && obdh_route(0x7FFu, 1u, 1) == DEST_DISPATCH);
    CHECK(obdh_route(0x123u, 0u, 1) == DEST_DROP && obdh_route(0x123u, 0u, 0) == DEST_DROP);

    static obdh_ctx c;
    uint8_t pkt[64];
    obdh_init(&c, count_downlink, NULL, 1);
    s_downlinked = 0;
    const size_t n = obdh_pack_tm(pkt, sizeof(pkt), 0x123u, 0u, PUS_SERVICE_HOUSEKEEPING, PUS_HK_SUBTYPE, NULL, 0);
    CHECK(obdh_ingest(&c, pkt, n) == DEST_DROP);
    CHECK(c.n_drop_unknown == 1u && s_downlinked == 0u && c.hk_store.count == 0u && c.n_stored == 0u);
    /* and the same packet on the HK APID goes where the table says, in both contact states */
    const spacecraft_state st = nominal_state();
    uint16_t seq = 0;
    const size_t m = hk_tm_build(pkt, sizeof(pkt), &seq, 0u, &st);
    CHECK(obdh_ingest(&c, pkt, m) == DEST_DOWNLINK && s_downlinked == 1u);
    obdh_set_contact(&c, 0);
    CHECK(obdh_ingest(&c, pkt, m) == DEST_STORE && c.hk_store.count == 1u && s_downlinked == 1u);
}

/* The nominal profile stays inside the limits (no fault without the injector), is deterministic,
 * and sensors_read() steps through it. */
static void test_sensors_nominal(void) {
    for (uint32_t i = 0; i < 20u; ++i) {
        spacecraft_state st;
        sensors_profile(i, &st);
        CHECK(st.bus_voltage >= SENSORS_BUS_V_MIN && st.bus_voltage <= SENSORS_BUS_V_MAX);
        CHECK(st.bus_voltage > BUS_VOLTAGE_MIN);
    }
    for (uint32_t i = 0; i < 2u; ++i) { /* first reads in this process: profile samples 0, 1 */
        spacecraft_state a, b;
        sensors_read(&a);
        sensors_profile(i, &b);
        CHECK(a.bus_voltage == b.bus_voltage && a.battery_pct == b.battery_pct);
        CHECK(a.temp_obc == b.temp_obc && a.temp_batt == b.temp_batt);
    }
}

/* The onboard clock interface (obt_set() is the action of the time-set TC[132,1], SW-OB-07, tested
 * end to end in test_obdh_cmds.c). No scheduler runs here, so the tick count is 0 throughout and
 * obt_now() must read back exactly what obt_set() set, including across the 32-bit wrap;
 * obt_at_tick() applies the same offset to any tick (the HK stamp of a cycle's release). */
static void test_obt_set(void) {
    CHECK(obt_now() == 0u && obt_at_tick(20u) == 20u);
    obt_set(1000u);
    CHECK(obt_now() == 1000u && obt_at_tick(20u) == 1020u);
    obt_set(0xFFFFFFF0u);
    CHECK(obt_now() == 0xFFFFFFF0u);
    obt_set(0u);
    CHECK(obt_now() == 0u);
}

int main(void) {
    test_sensors_nominal(); /* first: it relies on sensors_read() starting at sample 0 */
    test_hk_packet_header();
    test_seq_wrap_per_apid();
    test_stamp_in_payload();
    test_hk_tm_too_small();
    test_route_table();
    test_obt_set();
    return harness_summary("HK-TM unit tests");
}
