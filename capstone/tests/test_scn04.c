/* capstone/tests/test_scn04.c - SCN-04, the watchdog detects a stalled task (Session 16 stretch).
 *
 * The sampler's heartbeat is suppressed from cycle 5 to 12 through the test-only FI_TASK_STALL
 * hook (app.c kick()), while the task itself keeps running: exactly what a watchdog has to catch, a
 * task that no longer proves it is alive. Asserts the frozen SCN-04 pass conditions of
 * capstone/scenarios.md on the downlink. Verifies SW-FD-02 in the integrated stack; with SCN-03 it
 * completes the scenario evidence of SYS-05.
 *
 * When the stall becomes visible: the FDIR checks the heartbeats once per cycle, at the start of
 * the cycle, just after the sampler's first sample. The check at cycle 5 still sees the sampler's
 * kicks of samples 4.2 to 4.8, so the first check covering a whole stalled interval is cycle 6.
 * That reading is held back by the persistence filter (SW-FD-05); cycle 7 confirms it.
 */
#include "harness.h"

#include "ccsds.h"
#include "fdir_exec.h"
#include "hk_tm.h"
#include "obdh.h"

#include <stdio.h>

#define SCN04_STALL   5u
#define SCN04_RESUME 12u

typedef struct { uint32_t cycle, ground; uint16_t id; uint8_t state, src, task, action; } ev4;

static tm_view  s_dl[SIM_CAPTURE_MAX];
static size_t   s_n;
static ev4      s_ev[SIM_CAPTURE_MAX];
static size_t   s_nev;

static void collect(const scenario *s) {
    const uint32_t cyc = (uint32_t) pdMS_TO_TICKS(s->plan.cycle_ms);
    s_nev = 0;
    for (size_t i = 0; i < s_n; ++i) {
        const tm_view *v = &s_dl[i];
        if (v->type != 0u || v->apid != APID_EVENT || v->data_len != FDIR_EXEC_EVT_PAYLOAD_LEN) { continue; }
        const uint8_t *d = v->data;
        const uint32_t t = ((uint32_t) d[0] << 24) | ((uint32_t) d[1] << 16) | ((uint32_t) d[2] << 8) | d[3];
        s_ev[s_nev++] = (ev4) { .cycle = t / cyc, .ground = v->cycle, .id = (uint16_t) ((d[4] << 8) | d[5]),
                                .state = d[6], .src = d[9], .task = d[10], .action = d[11] };
    }
}

/* SW-FD-02: the watchdog's FAULT is confirmed and reported with the watchdog source bit and a task
 * mask naming the sampler, and nothing else; it is the first event of the run. */
static void test_scn04_watchdog_fault(const scenario *s) {
    (void) s;
    CHECK(s_nev >= 1u);
    if (s_nev < 1u) { return; }
    CHECK(s_ev[0].id == EVT_FAULT && s_ev[0].cycle == SCN04_STALL + 2u);
    CHECK(s_ev[0].src == FDIR_SRC_WATCHDOG && s_ev[0].task == (1u << TASK_SAMPLER));
    CHECK(s_ev[0].ground == s_ev[0].cycle); /* in contact: reported in real time */
    app_stats st;
    app_get_stats(&st);
    CHECK(st.fdir_filtered == 1u); /* the cycle 6 reading, held back by the persistence filter */
}

/* FDIR responds as in SCN-03: retry, reset, switch, one per cycle; the stall outlasts them, so SAFE
 * is entered before the heartbeat resumes, and the vehicle stays in SAFE (no RECOVERED, no exit)
 * until the ground commands otherwise. */
static void test_scn04_fdir_response(const scenario *s) {
    static const uint16_t want[5] = { EVT_FAULT, EVT_RECOVERY_ACTION, EVT_RECOVERY_ACTION,
                                      EVT_RECOVERY_ACTION, EVT_SAFE_ENTER };
    CHECK(s_nev == 5u);
    for (size_t i = 0; i < s_nev && i < 5u; ++i) {
        CHECK(s_ev[i].id == want[i] && s_ev[i].cycle == SCN04_STALL + 2u + i);
        CHECK(s_ev[i].src == FDIR_SRC_WATCHDOG && s_ev[i].task == (1u << TASK_SAMPLER));
        if (want[i] == EVT_RECOVERY_ACTION) { CHECK(s_ev[i].action == i); }
    }
    CHECK(s_nev == 5u && s_ev[4].cycle < SCN04_RESUME);
    app_stats st;
    app_get_stats(&st);
    CHECK(st.fdir_state == FDIR_GEN_STATE_SAFE && st.fdir_safe_entries == 1u && st.fdir_faults == 1u);
    /* HK shows the mode: NOMINAL before SAFE entry, SAFE from then on to the end */
    const uint32_t cyc = (uint32_t) pdMS_TO_TICKS(s->plan.cycle_ms);
    unsigned safe_hk = 0;
    for (size_t i = 0; i < s_n; ++i) {
        if (s_dl[i].apid != APID_HK || s_dl[i].data_len != HK_TM_PAYLOAD_LEN) { continue; }
        uint32_t t = 0;
        (void) hk_tm_time(s_dl[i].data, s_dl[i].data_len, &t);
        const uint8_t mode = s_dl[i].data[HK_TM_PAYLOAD_LEN - 1u];
        if (t / cyc >= SCN04_STALL + 6u) { CHECK(mode == MODE_SAFE); safe_hk++; } else { CHECK(mode == MODE_NOMINAL); }
    }
    CHECK(safe_hk >= s->plan.end_cycle - (SCN04_STALL + 6u));
}

static void scn04_checks(const scenario *s) {
    s_n = harness_downlink(s_dl, SIM_CAPTURE_MAX);
    collect(s);
    test_scn04_watchdog_fault(s);
    test_scn04_fdir_response(s);
}

int main(int argc, char **argv) {
    const char *script = argc > 1 ? argv[1] : "capstone/tests/scenarios/SCN-04.scn";
    return harness_run("SCN-04", script, scn04_checks);
}
