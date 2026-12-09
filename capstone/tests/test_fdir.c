/* capstone/tests/test_fdir.c - unit-level tests of the capstone FDIR, no scheduler (Session 16).
 *
 * The monitors and watchdog (fdir_monitor.c) and the generated step as the capstone runs it
 * (fdir_exec.c), with a real OBDH router whose downlink is captured here. SCN-03 (test_scn03.c)
 * checks one fault episode end to end; these tests pin down every threshold edge, the watchdog
 * mask, the escalation count and the persistence filter's corner cases (an interrupted streak).
 */
#include "harness.h"

#include "ccsds.h"
#include "fdir_exec.h"
#include "obdh.h"
#include "sensors.h"
#include "tc.h"
#include "uplink.h"

#include <string.h>

/* ---- capture of what the FDIR sends through the router ---------------------------------------- */

typedef struct { uint8_t subtype; uint16_t id; uint8_t state, attempts, action; uint32_t obt; } ev_rec;
static ev_rec   s_ev[64];
static unsigned s_nev;
static uint32_t s_clock;

static void capture(void *user, const uint8_t *p, size_t n) {
    (void) user;
    ccsds_pri_hdr h;
    ccsds_parse_primary(p, &h);
    if (h.apid != APID_EVENT || n != CCSDS_PRI_HDR_LEN + PUS_TM_SEC_HDR_LEN + FDIR_EXEC_EVT_PAYLOAD_LEN || s_nev >= 64u) { return; }
    const uint8_t *d = p + CCSDS_PRI_HDR_LEN + PUS_TM_SEC_HDR_LEN;
    s_ev[s_nev++] = (ev_rec) { .subtype = p[CCSDS_PRI_HDR_LEN + 2u], .id = (uint16_t) ((d[4] << 8) | d[5]),
                               .state = d[6], .attempts = d[7], .action = d[11],
                               .obt = ((uint32_t) d[0] << 24) | ((uint32_t) d[1] << 16) | ((uint32_t) d[2] << 8) | d[3] };
}
static uint32_t fake_now(void) { return s_clock; }

static obdh_ctx  s_obdh;
static fdir_exec s_x;

static void start(void) {
    obdh_init(&s_obdh, capture, NULL, 1);
    fdir_exec_init(&s_x, &s_obdh, fake_now);
    s_nev = 0;
    s_clock = 0;
}

static spacecraft_state nominal(void) {
    spacecraft_state s;
    memset(&s, 0, sizeof(s));
    sensors_profile(0, &s);
    return s;
}

/* One FDIR cycle on a state with the given bus voltage, watchdog OK. */
static fdir_gen_state_t cycle_v(float v) {
    spacecraft_state s = nominal();
    s.bus_voltage = v;
    s_clock += 20u;
    return fdir_exec_cycle(&s_x, &s, HEALTH_OK, 0u);
}

/* SW-FD-01: each monitor classifies OK / WARN / FAULT, with strict comparisons at the thresholds,
 * and fdir_evaluate() names the monitors at the worst severity. */
static void test_monitor_classification(void) {
    spacecraft_state s = nominal();
    CHECK(monitor_power(&s) == HEALTH_OK && monitor_thermal(&s) == HEALTH_OK && monitor_battery(&s) == HEALTH_OK);
    s.bus_voltage = V_WARN;          CHECK(monitor_power(&s) == HEALTH_OK);
    s.bus_voltage = V_WARN - 0.01f;  CHECK(monitor_power(&s) == HEALTH_WARN);
    s.bus_voltage = V_FAULT;         CHECK(monitor_power(&s) == HEALTH_WARN); /* exactly 6.0 V is WARN */
    s.bus_voltage = V_FAULT - 0.01f; CHECK(monitor_power(&s) == HEALTH_FAULT);
    s = nominal();
    s.temp_obc = OBC_TEMP_WARN_C + 0.1f;  CHECK(monitor_thermal(&s) == HEALTH_WARN);
    s.temp_obc = OBC_TEMP_FAULT_C + 0.1f; CHECK(monitor_thermal(&s) == HEALTH_FAULT);
    s = nominal();
    s.temp_batt = BATT_TEMP_HIGH_WARN_C + 0.1f;  CHECK(monitor_thermal(&s) == HEALTH_WARN);
    s.temp_batt = BATT_TEMP_HIGH_FAULT_C + 0.1f; CHECK(monitor_thermal(&s) == HEALTH_FAULT);
    s.temp_batt = BATT_TEMP_LOW_WARN_C - 0.1f;   CHECK(monitor_thermal(&s) == HEALTH_WARN);
    s.temp_batt = BATT_TEMP_LOW_FAULT_C - 0.1f;  CHECK(monitor_thermal(&s) == HEALTH_FAULT);
    s = nominal();
    s.battery_pct = BATT_SOC_WARN_PCT;       CHECK(monitor_battery(&s) == HEALTH_OK);
    s.battery_pct = BATT_SOC_WARN_PCT - 1u;  CHECK(monitor_battery(&s) == HEALTH_WARN);
    s.battery_pct = BATT_SOC_FAULT_PCT - 1u; CHECK(monitor_battery(&s) == HEALTH_FAULT);
    /* isolation: the worst severity and the monitors that produced it */
    uint8_t src = 0xFFu;
    s = nominal();
    CHECK(fdir_evaluate(&s, HEALTH_OK, &src) == HEALTH_OK && src == 0u);
    s.bus_voltage = 5.5f;
    s.temp_obc = OBC_TEMP_WARN_C + 1.0f;
    CHECK(fdir_evaluate(&s, HEALTH_OK, &src) == HEALTH_FAULT && src == FDIR_SRC_POWER);
    CHECK(fdir_evaluate(&s, HEALTH_FAULT, &src) == HEALTH_FAULT && src == (FDIR_SRC_POWER | FDIR_SRC_WATCHDOG));
}

/* SW-FD-02: a task whose heartbeat did not advance within one check interval is a FAULT, and the
 * mask names exactly that task; it clears as soon as the task kicks again. */
static void test_watchdog_stall(void) {
    watchdog_t w;
    memset(&w, 0, sizeof(w));
    wd_init(&w);
    uint8_t mask = 0xFFu;
    for (int t = 0; t < N_TASKS; ++t) { wd_kick(&w, t); }
    CHECK(watchdog_check(&w, &mask) == HEALTH_OK && mask == 0u);
    wd_kick(&w, TASK_TELEMETRY);
    wd_kick(&w, TASK_REPORTER); /* the sampler did not kick */
    CHECK(watchdog_check(&w, &mask) == HEALTH_FAULT && mask == (1u << TASK_SAMPLER));
    for (int t = 0; t < N_TASKS; ++t) { wd_kick(&w, t); }
    CHECK(watchdog_check(&w, &mask) == HEALTH_OK && mask == 0u);
    wd_kick(&w, -1); /* out of range: ignored, no crash */
    wd_kick(&w, N_TASKS);
    CHECK(watchdog_check(&w, &mask) == HEALTH_FAULT && mask == 0x07u);
    /* through the executor: a watchdog FAULT confirmed twice names the watchdog and the task */
    start();
    spacecraft_state s = nominal();
    (void) fdir_exec_cycle(&s_x, &s, HEALTH_FAULT, 1u << TASK_SAMPLER);
    CHECK(fdir_exec_cycle(&s_x, &s, HEALTH_FAULT, 1u << TASK_SAMPLER) == FDIR_GEN_STATE_RECOVERING);
    CHECK(s_x.gen.source_mask == FDIR_SRC_WATCHDOG && s_x.gen.task_mask == (1u << TASK_SAMPLER));
}

/* SW-FD-03: one action per cycle, retry -> reset -> switch, then SAFE after FDIR_MAX_ATTEMPTS
 * failed attempts; SAFE is absorbing (a cleared fault does not leave it) until TC[130,1]; the exit
 * command outside SAFE does nothing and reports failure. */
static void test_escalate_safe(void) {
    start();
    CHECK(fdir_exec_exit_safe(&s_x) == 0 && s_nev == 0u);         /* not in SAFE: no effect */
    CHECK(cycle_v(5.5f) == FDIR_GEN_STATE_NOMINAL);
    CHECK(cycle_v(5.5f) == FDIR_GEN_STATE_RECOVERING);
    for (unsigned k = 1; k <= FDIR_MAX_ATTEMPTS; ++k) {
        CHECK(cycle_v(5.5f) == FDIR_GEN_STATE_RECOVERING);
        CHECK(s_x.last_action == k && s_x.n_recoveries == k);      /* rung k: 1 retry, 2 reset, 3 switch */
    }
    CHECK(cycle_v(5.5f) == FDIR_GEN_STATE_SAFE && fdir_exec_mode(&s_x) == MODE_SAFE);
    for (int i = 0; i < 5; ++i) { CHECK(cycle_v(8.0f) == FDIR_GEN_STATE_SAFE); } /* absorbing */
    CHECK(s_x.n_recoveries == FDIR_MAX_ATTEMPTS);
    CHECK(fdir_exec_exit_safe(&s_x) == 1 && fdir_exec_mode(&s_x) == MODE_NOMINAL);
    CHECK(fdir_exec_exit_safe(&s_x) == 0);
    CHECK(cycle_v(8.0f) == FDIR_GEN_STATE_NOMINAL);
    /* through the command path: TC[130,1] reaches the FDIR via the OBDH dispatcher */
    start();
    for (int i = 0; i < 6; ++i) { (void) cycle_v(5.5f); }
    CHECK(s_x.gen.state == FDIR_GEN_STATE_SAFE);
    uint8_t tc[64];
    const pus_tc_hdr h = { .ack_flags = PUS_ACK_ACCEPT | PUS_ACK_COMPLETE, .service = CMD_SERVICE_FDIR_CTRL,
                           .subtype = CMD_EXIT_SAFE_MODE, .source_id = 0 };
    const size_t n = tc_build(tc, 7u, &h, NULL, 0);
    CHECK(obdh_ingest(&s_obdh, tc, n) == DEST_DISPATCH);
    CHECK(s_x.gen.state == FDIR_GEN_STATE_NOMINAL && s_obdh.uplink.executed == 1u);
}

/* SW-FD-04: every transition and every recovery action is exactly one Service 5 event whose
 * subtype is its severity, carrying the state after the transition and the time it happened. */
static void test_event_per_transition(void) {
    start();
    (void) cycle_v(5.5f);                    /* filtered: no event */
    CHECK(s_nev == 0u);
    for (int i = 0; i < 5; ++i) { (void) cycle_v(5.5f); } /* FAULT, 3 actions, SAFE */
    CHECK(fdir_exec_exit_safe(&s_x) == 1);   /* SAFE_EXIT */
    (void) cycle_v(8.0f);                    /* healthy: no event */
    (void) cycle_v(6.5f);                    /* OK -> WARN edge: EVT_WARN, MONITORING */
    (void) cycle_v(6.5f);                    /* still WARN: no new event */
    (void) cycle_v(8.0f);                    /* back to OK: no event */
    (void) cycle_v(5.5f); (void) cycle_v(5.5f); /* FAULT again */
    (void) cycle_v(8.0f);                    /* RECOVERED */
    static const struct { uint16_t id; uint8_t sub, state; } want[] = {
        { EVT_FAULT, 3u, FDIR_GEN_STATE_RECOVERING },     { EVT_RECOVERY_ACTION, 1u, FDIR_GEN_STATE_RECOVERING },
        { EVT_RECOVERY_ACTION, 1u, FDIR_GEN_STATE_RECOVERING }, { EVT_RECOVERY_ACTION, 1u, FDIR_GEN_STATE_RECOVERING },
        { EVT_SAFE_ENTER, 4u, FDIR_GEN_STATE_SAFE },      { EVT_SAFE_EXIT, 1u, FDIR_GEN_STATE_NOMINAL },
        { EVT_WARN, 2u, FDIR_GEN_STATE_MONITORING },      { EVT_FAULT, 3u, FDIR_GEN_STATE_RECOVERING },
        { EVT_RECOVERED, 2u, FDIR_GEN_STATE_NOMINAL },
    };
    CHECK(s_nev == sizeof(want) / sizeof(want[0]));
    for (unsigned i = 0; i < s_nev && i < sizeof(want) / sizeof(want[0]); ++i) {
        CHECK(s_ev[i].id == want[i].id && s_ev[i].subtype == want[i].sub && s_ev[i].state == want[i].state);
        if (i > 0u) { CHECK(s_ev[i].obt >= s_ev[i - 1u].obt); }
    }
    CHECK(s_ev[1].action == RECOVERY_RETRY && s_ev[2].action == RECOVERY_RESET_DEVICE &&
          s_ev[3].action == RECOVERY_SWITCH_REDUNDANT && s_ev[0].action == 0u);
    CHECK(s_x.n_event_lost == 0u && s_x.n_effect_overflow == 0u && s_x.ev_seq == s_nev);
    /* out of contact the events go to the event store, not the downlink */
    start();
    obdh_set_contact(&s_obdh, 0);
    (void) cycle_v(5.5f); (void) cycle_v(5.5f);
    CHECK(s_nev == 0u && s_obdh.ev_store.count == 1u);
    obdh_set_contact(&s_obdh, 1);
    CHECK(s_nev == 1u && s_ev[0].id == EVT_FAULT && s_obdh.ev_store.count == 0u);
}

/* SW-FD-05: no action until FDIR_CONFIRM_CYCLES = 2 consecutive FAULT cycles; a fault that is
 * interrupted by a healthy cycle starts counting again, and every held-back reading is counted. */
static void test_persistence_filter(void) {
    start();
    for (int i = 0; i < 4; ++i) {          /* FAULT, OK, FAULT, OK: never two in a row */
        CHECK(cycle_v(i % 2 == 0 ? 5.5f : 8.0f) == FDIR_GEN_STATE_NOMINAL);
    }
    CHECK(s_nev == 0u && s_x.gen.n_filtered == 2u && s_x.n_recoveries == 0u);
    CHECK(cycle_v(5.5f) == FDIR_GEN_STATE_NOMINAL);
    CHECK(cycle_v(5.5f) == FDIR_GEN_STATE_RECOVERING);
    CHECK(s_nev == 1u && s_ev[0].id == EVT_FAULT && s_x.gen.n_filtered == 3u && s_x.gen.n_faults == 1u);
}

int main(void) {
    test_monitor_classification();
    test_watchdog_stall();
    test_escalate_safe();
    test_event_per_transition();
    test_persistence_filter();
    return harness_summary("FDIR unit tests");
}
