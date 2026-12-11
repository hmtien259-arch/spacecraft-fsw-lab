/* capstone/tests/test_app.c - the real-time structure of the application (Session 17).
 *
 * Requirements: SW-RT-01 (fixed-priority preemptive scheduling, rate-monotonic priorities for the
 * periodic tasks, aperiodic tasks placed by urgency with a reason) and SW-RT-02 (inter-task data via
 * queues; shared state only under its mutex). SW-RT-02 is also "review": the inventory of every
 * shared object and how it is protected is in docs/16-capstone-scn0506.md.
 *
 * Runs the SCN-03 script, the busiest one (every task, FDIR events, a contact drain and a
 * telecommand), and checks the task set as it runs and the lock record it leaves behind.
 */
#include "harness.h"

#include <stdio.h>
#include <string.h>

/* SW-RT-01: for every pair of periodic tasks, the shorter period has the strictly higher LIVE
 * priority (ties in period may be ordered either way); every aperiodic task gives its reason; all
 * priorities are above idle and below the host-only simulation tasks; the scheduler is preemptive. */
static void test_rate_monotonic_priorities(const scenario *s) {
    (void) s;
    app_task_info t[APP_N_TASKS + 1u];
    const size_t n = app_task_table(t, APP_N_TASKS + 1u);
    CHECK(n == APP_N_TASKS);
    CHECK(configUSE_PREEMPTION == 1);
    unsigned periodic = 0;
    for (size_t i = 0; i < n; ++i) {
        CHECK(t[i].priority > tskIDLE_PRIORITY && t[i].priority < APP_PRIO_SIM);
        if (t[i].period == 0u) {
            CHECK(t[i].reason != NULL && strlen(t[i].reason) > 20u);
            continue;
        }
        periodic++;
        for (size_t j = 0; j < n; ++j) {
            if (t[j].period != 0u && t[i].period < t[j].period) {
                CHECK(t[i].priority > t[j].priority);
                if (t[i].priority <= t[j].priority) { printf("  RM violation: %s vs %s\n", t[i].name, t[j].name); }
            }
        }
    }
    CHECK(periodic == 4u); /* sampler, FDIR, telemetry, reporter */
    for (size_t i = 0; i < n; ++i) {
        printf("  task %-9s priority %u  %s\n", t[i].name, (unsigned) t[i].priority,
               t[i].period == 0u ? t[i].reason : "periodic");
    }
}

/* SW-RT-02: every access to the shared OBDH / FDIR state during the run was made by a task holding
 * xObdhMutex (app.c must_hold_obdh()), and the check really ran on every path this scenario takes:
 * at least one per packet that reached the downlink, plus the producers and the FDIR steps. */
static void test_shared_state_under_mutex(const scenario *s) {
    (void) s;
    app_stats st;
    app_get_stats(&st);
    CHECK(st.lock_violations == 0u);
    CHECK(st.lock_checks >= st.downlink_queued + st.hk_produced + st.fdir_cycles);
    CHECK(st.fdir_cycles > 0u && st.tc_accepted > 0u && st.downlink_queued > 0u);
    printf("  %u shared-state accesses checked, %u without the mutex\n",
           (unsigned) st.lock_checks, (unsigned) st.lock_violations);
}

static void app_checks(const scenario *s) {
    test_rate_monotonic_priorities(s);
    test_shared_state_under_mutex(s);
}

int main(int argc, char **argv) {
    const char *script = argc > 1 ? argv[1] : "capstone/tests/scenarios/SCN-03.scn";
    return harness_run("APP-RT", script, app_checks);
}
