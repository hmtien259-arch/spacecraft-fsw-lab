/* capstone/tests/test_scn03.c - SCN-03, fault to safe mode and ground recovery, end to end.
 *
 * Runs the whole application (sampler, FDIR, telemetry, reporter, command and downlink tasks) with
 * the simulated ground station playing capstone/tests/scenarios/SCN-03.scn: a persistent low bus
 * voltage injected through the test-only interface at cycle 5, contact at 15, TC[130,1] at 16, the
 * fault cleared at 20. Asserts the six frozen pass conditions of capstone/scenarios.md on the
 * downlink. Verifies SW-FD-03, SW-FD-04, SW-FD-05, SW-OB-05 in the integrated stack, and SYS-01,
 * SYS-05, SYS-06 (scenario evidence).
 *
 * Every event carries the onboard time it was raised at (fdir_exec.h), so the ground can place
 * each transition in its cycle even for events that were stored and drained later; that is what
 * makes "confirmed on the 2nd faulty cycle" and "one action per cycle" checkable from the downlink.
 */
#include "harness.h"

#include "ccsds.h"
#include "fdir_exec.h"
#include "hk_tm.h"
#include "obdh.h"
#include "verify.h"

#include <stdio.h>

#define SCN03_INJECT 5u
#define SCN03_AOS    15u
#define SCN03_EXIT   16u
#define SCN03_CLEAR  20u

typedef struct {
    tm_view  v;
    size_t   order;      /* position in the whole downlink */
    uint32_t cycle;      /* production cycle, from the time stamp */
    uint16_t id;
    uint8_t  state, attempts, worst, src, task, action;
} event_seen;

typedef struct {
    size_t   order;
    uint32_t cycle;      /* production cycle */
    uint32_t ground;     /* cycle it reached the ground */
    uint8_t  mode;
} hk_seen;

static tm_view    s_dl[SIM_CAPTURE_MAX];
static size_t     s_n;
static event_seen s_ev[SIM_CAPTURE_MAX];
static size_t     s_nev;
static size_t     s_ev_malformed;
static hk_seen    s_hk[SIM_CAPTURE_MAX];
static size_t     s_nhk;

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t) p[0] << 24) | ((uint32_t) p[1] << 16) | ((uint32_t) p[2] << 8) | (uint32_t) p[3];
}

static void collect(const scenario *s) {
    const uint32_t cyc = (uint32_t) pdMS_TO_TICKS(s->plan.cycle_ms);
    s_nev = s_nhk = s_ev_malformed = 0;
    for (size_t i = 0; i < s_n; ++i) {
        const tm_view *v = &s_dl[i];
        if (v->type != 0u) { continue; }
        if (v->apid == APID_EVENT) {
            if (v->service != PUS_SERVICE_EVENT || v->data_len != FDIR_EXEC_EVT_PAYLOAD_LEN) { s_ev_malformed++; continue; }
            const uint8_t *d = v->data;
            s_ev[s_nev++] = (event_seen) { .v = *v, .order = i, .cycle = be32(d) / cyc,
                                           .id = (uint16_t) ((d[4] << 8) | d[5]), .state = d[6],
                                           .attempts = d[7], .worst = d[8], .src = d[9], .task = d[10],
                                           .action = d[11] };
        } else if (v->apid == APID_HK && v->data_len == HK_TM_PAYLOAD_LEN) {
            uint32_t t = 0;
            (void) hk_tm_time(v->data, v->data_len, &t);
            s_hk[s_nhk++] = (hk_seen) { .order = i, .cycle = t / cyc, .ground = v->cycle,
                                        .mode = v->data[HK_TM_PAYLOAD_LEN - 1u] };
        }
    }
}

/* The complete event history the frozen conditions imply, in the order raised. */
typedef struct { uint32_t cycle; uint16_t id; uint8_t subtype, state, attempts, action; } want_event;
static const want_event k_want[] = {
    {  6u, EVT_FAULT,           3u, FDIR_GEN_STATE_RECOVERING, 0u, 0u },
    {  7u, EVT_RECOVERY_ACTION, 1u, FDIR_GEN_STATE_RECOVERING, 1u, RECOVERY_RETRY },
    {  8u, EVT_RECOVERY_ACTION, 1u, FDIR_GEN_STATE_RECOVERING, 2u, RECOVERY_RESET_DEVICE },
    {  9u, EVT_RECOVERY_ACTION, 1u, FDIR_GEN_STATE_RECOVERING, 3u, RECOVERY_SWITCH_REDUNDANT },
    { 10u, EVT_SAFE_ENTER,      4u, FDIR_GEN_STATE_SAFE,       3u, 0u },
    { 16u, EVT_SAFE_EXIT,       1u, FDIR_GEN_STATE_NOMINAL,    0u, 0u },
    { 18u, EVT_FAULT,           3u, FDIR_GEN_STATE_RECOVERING, 0u, 0u },
    { 19u, EVT_RECOVERY_ACTION, 1u, FDIR_GEN_STATE_RECOVERING, 1u, RECOVERY_RETRY },
    { 20u, EVT_RECOVERED,       2u, FDIR_GEN_STATE_NOMINAL,    1u, 0u },
};
#define N_WANT (sizeof(k_want) / sizeof(k_want[0]))

/* SW-FD-04: every FDIR transition and every recovery action is one Service 5 event, its subtype
 * the severity, in the order raised, with consecutive sequence counts, naming the power monitor. */
static void test_scn03_event_sequence(const scenario *s) {
    (void) s;
    CHECK(s_ev_malformed == 0u);
    CHECK(s_nev == N_WANT);
    for (size_t i = 0; i < s_nev && i < N_WANT; ++i) {
        const event_seen *e = &s_ev[i];
        const want_event *w = &k_want[i];
        CHECK(e->cycle == w->cycle && e->id == w->id);
        CHECK(e->v.subtype == w->subtype && e->state == w->state);
        CHECK(e->attempts == w->attempts && e->action == w->action);
        CHECK(e->src == FDIR_SRC_POWER && e->task == 0u);
        CHECK(e->v.seq == i);
    }
}

/* Condition 1 (SW-FD-05): the fault is confirmed only on the 2nd consecutive faulty cycle. Nothing
 * is raised in the injection cycle; the single faulty reading there is held back and counted. */
static void test_scn03_persistence(const scenario *s) {
    (void) s;
    for (size_t i = 0; i < s_nev; ++i) { CHECK(s_ev[i].cycle != SCN03_INJECT); }
    CHECK(s_nev > 0u && s_ev[0].id == EVT_FAULT && s_ev[0].cycle == SCN03_INJECT + 1u);
    app_stats st;
    app_get_stats(&st);
    CHECK(st.fdir_filtered == 2u); /* cycle 5, and cycle 17 after the ground exit */
    CHECK(st.fdir_faults == 2u);
}

/* Condition 2 (SW-FD-03): exactly three recovery actions between the first FAULT and SAFE, one per
 * cycle, in the order retry, device reset, switch to redundant unit. */
static void test_scn03_recovery_ladder(const scenario *s) {
    (void) s;
    static const uint8_t rung[3] = { RECOVERY_RETRY, RECOVERY_RESET_DEVICE, RECOVERY_SWITCH_REDUNDANT };
    unsigned k = 0;
    for (size_t i = 0; i < s_nev && s_ev[i].id != EVT_SAFE_ENTER; ++i) {
        if (s_ev[i].id != EVT_RECOVERY_ACTION) { continue; }
        CHECK(k < 3u);
        if (k < 3u) { CHECK(s_ev[i].action == rung[k] && s_ev[i].cycle == SCN03_INJECT + 2u + k); }
        k++;
    }
    CHECK(k == 3u);
}

/* Condition 3: SAFE entered after the third unsuccessful attempt, with a high-severity
 * EVT_SAFE_ENTER, and housekeeping reports the mode: SAFE in cycles 10-15, NOMINAL before. */
static void test_scn03_safe_entry(const scenario *s) {
    (void) s;
    size_t safe = SIZE_MAX;
    for (size_t i = 0; i < s_nev; ++i) {
        if (s_ev[i].id == EVT_SAFE_ENTER) { safe = i; break; }
    }
    CHECK(safe != SIZE_MAX);
    if (safe == SIZE_MAX) { return; }
    CHECK(s_ev[safe].cycle == SCN03_INJECT + 5u && s_ev[safe].v.subtype == 4u && s_ev[safe].attempts == 3u);
    unsigned safe_hk = 0;
    for (size_t i = 0; i < s_nhk; ++i) {
        const uint32_t c = s_hk[i].cycle;
        if (c >= s_ev[safe].cycle && c < SCN03_EXIT) {
            CHECK(s_hk[i].mode == MODE_SAFE);
            safe_hk++;
        } else {
            CHECK(s_hk[i].mode == MODE_NOMINAL);
        }
    }
    CHECK(safe_hk == SCN03_EXIT - (SCN03_INJECT + 5u)); /* cycles 10..15 */
}

/* Condition 4 (SW-OB-05): on contact every stored event reaches the ground before any stored HK,
 * in the order raised. (Stored = produced before the pass, cycles < 15.) */
static void test_event_before_hk(const scenario *s) {
    (void) s;
    size_t last_ev = 0, first_hk = SIZE_MAX;
    unsigned stored_ev = 0, stored_hk = 0;
    for (size_t i = 0; i < s_nev; ++i) {
        if (s_ev[i].cycle >= SCN03_AOS) { continue; }
        CHECK(s_ev[i].v.cycle >= SCN03_AOS); /* not downlinked out of contact */
        if (i > 0u) { CHECK(s_ev[i].order > s_ev[i - 1u].order); }
        last_ev = s_ev[i].order;
        stored_ev++;
    }
    for (size_t i = 0; i < s_nhk; ++i) {
        if (s_hk[i].cycle >= SCN03_AOS) { continue; }
        CHECK(s_hk[i].ground >= SCN03_AOS);
        if (s_hk[i].order < first_hk) { first_hk = s_hk[i].order; }
        stored_hk++;
    }
    CHECK(stored_ev == 5u && stored_hk > 0u);
    CHECK(last_ev < first_hk);
}

/* Condition 5: TC[130,1] at cycle 16 is accepted and executed (TM[1,1], TM[1,7] quoting it),
 * EVT_SAFE_EXIT is downlinked in that cycle, and the mode is NOMINAL again. */
static void test_scn03_ground_exit(const scenario *s) {
    static tm_view cmd[SIM_CAPTURE_MAX];
    const size_t ncmd = tm_select_apid(s_dl, s_n, CCSDS_APID_CMD, cmd, SIM_CAPTURE_MAX);
    const sim_event *tc = scenario_uplink_at(s, SCN03_EXIT);
    CHECK(tc != NULL && ncmd == 2u);
    if (tc == NULL || ncmd != 2u) { return; }
    CHECK(cmd[0].service == PUS_SERVICE_VERIFICATION && cmd[0].subtype == PUS_VER_ACCEPT_OK);
    CHECK(cmd[1].service == PUS_SERVICE_VERIFICATION && cmd[1].subtype == PUS_VER_COMPLETE_OK);
    for (size_t i = 0; i < 2u; ++i) {
        CHECK(cmd[i].cycle == SCN03_EXIT && cmd[i].data_len == 4u);
        CHECK(cmd[i].data_len == 4u && cmd[i].data[2] == tc->frame.data[2] && cmd[i].data[3] == tc->frame.data[3]);
    }
    int exit_seen = 0;
    for (size_t i = 0; i < s_nev; ++i) {
        if (s_ev[i].id == EVT_SAFE_EXIT) {
            exit_seen++;
            CHECK(s_ev[i].cycle == SCN03_EXIT && s_ev[i].v.cycle == SCN03_EXIT);
        }
    }
    CHECK(exit_seen == 1);
    app_stats st;
    app_get_stats(&st);
    CHECK(st.tc_accepted == 1u && st.tc_executed == 1u && st.tc_rejected == 0u);
}

/* Condition 6: the ground command does not mask a real fault. Still present after the exit, it is
 * confirmed again (after the persistence filter); once the injection is cleared at cycle 20 the
 * stack returns to NOMINAL with EVT_RECOVERED, and stays there. */
static void test_scn03_redetect_and_recover(const scenario *s) {
    (void) s;
    int refault = 0, recovered = 0;
    for (size_t i = 0; i < s_nev; ++i) {
        if (s_ev[i].cycle <= SCN03_EXIT) { continue; }
        if (s_ev[i].id == EVT_FAULT) { refault++; CHECK(s_ev[i].cycle == SCN03_EXIT + 2u); }
        if (s_ev[i].id == EVT_RECOVERED) {
            recovered++;
            CHECK(s_ev[i].cycle == SCN03_CLEAR && s_ev[i].state == FDIR_GEN_STATE_NOMINAL && s_ev[i].worst == HEALTH_OK);
        }
        CHECK(s_ev[i].id != EVT_SAFE_ENTER);
    }
    CHECK(refault == 1 && recovered == 1);
    app_stats st;
    app_get_stats(&st);
    CHECK(st.fdir_state == FDIR_GEN_STATE_NOMINAL && st.fdir_safe_entries == 1u);
    for (size_t i = 0; i < s_nhk; ++i) {
        if (s_hk[i].cycle >= SCN03_EXIT) { CHECK(s_hk[i].mode == MODE_NOMINAL); }
    }
}

/* No event lost anywhere: built, routed, stored and downlinked. */
static void test_scn03_no_event_loss(const scenario *s) {
    (void) s;
    app_stats st;
    app_get_stats(&st);
    CHECK(st.fdir_events == N_WANT && st.fdir_event_lost == 0u);
    CHECK(st.ev_store_dropped == 0u && st.downlink_lost == 0u);
    CHECK(st.fdir_recoveries == 4u);
}

static void scn03_checks(const scenario *s) {
    s_n = harness_downlink(s_dl, SIM_CAPTURE_MAX);
    collect(s);
    test_scn03_event_sequence(s);
    test_scn03_persistence(s);
    test_scn03_recovery_ladder(s);
    test_scn03_safe_entry(s);
    test_event_before_hk(s);
    test_scn03_ground_exit(s);
    test_scn03_redetect_and_recover(s);
    test_scn03_no_event_loss(s);
}

int main(int argc, char **argv) {
    const char *script = argc > 1 ? argv[1] : "capstone/tests/scenarios/SCN-03.scn";
    return harness_run("SCN-03", script, scn03_checks);
}
