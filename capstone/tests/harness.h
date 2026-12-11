/* capstone/tests/harness.h - scenario harness for the capstone (test build, -DFSW_TEST).
 *
 * Reads a scenario script (format: capstone/scenarios.md), runs the real application with the
 * simulated link under the FreeRTOS scheduler, and runs the scenario's checks on what the ground
 * received. The run is bounded: it ends when the script's `end` cycle is reached, or fails loudly
 * on a timeout, so a hang can never pass as success.
 *
 * The application runs with cycle_ms = HARNESS_CYCLE_MS, so the ground station's cycles and the
 * application's housekeeping cycles share tick 0 and one period: the HK packet produced in cycle k
 * carries a production time in [k, k+1) cycles.
 *
 * Script commands: `contact on|off`, `uplink TC <service> <subtype> [ack=0xN] [data=<hex>]`, `uplink_raw <hex>`,
 * `inject <FI_NAME> <param>`, `clear <FI_NAME>` (Session 16: fault_inject() / fault_clear() from the
 * ground station task at that cycle, test builds only), `end`. `inject FI_BAD_TC <variant>` (Session
 * 17) is an uplink instead: the ground station sends the malformed TC[17,1] of that variant once. An unknown fault name is a load
 * error, so a fault scenario cannot run without its fault.
 */
#ifndef HARNESS_H
#define HARNESS_H

#include "app.h"
#include "sim_link.h"

#include <stddef.h>
#include <stdint.h>

#define HARNESS_MAX_EVENTS 32u
#define HARNESS_CYCLE_MS   20u /* one cycle in test runs: short, so CI stays fast */
#define HARNESS_MAX_CYCLES 64u /* longest script (end cycle + settling) the per-cycle record covers */

typedef struct {
    char      path[128];
    sim_event events[HARNESS_MAX_EVENTS];
    sim_plan  plan;
} scenario;

/* Parses `path` into `s` (one cycle = cycle_ms). Returns 0, or -1 with a message in err. */
int scenario_load(const char *path, uint32_t cycle_ms, scenario *s, char *err, size_t err_len);

/* The first uplink event of the script at `cycle`, or NULL. */
const sim_event *scenario_uplink_at(const scenario *s, uint32_t cycle);

/* One downlinked packet, decoded (CCSDS primary header + PUS-C TM secondary header). */
typedef struct {
    uint32_t       cycle;    /* the cycle the ground received it in */
    uint16_t       apid;
    uint8_t        type;     /* 0 = TM */
    uint16_t       seq;      /* CCSDS sequence count */
    uint8_t        service;
    uint8_t        subtype;
    const uint8_t *data;     /* application data after the secondary header */
    size_t         data_len;
    const uint8_t *raw;
    size_t         len;
} tm_view;

/* Decodes the capture log; returns the number of packets (at most max). The views stay valid until
 * the next call. */
size_t harness_downlink(tm_view *out, size_t max);

/* Copies the TM views of one APID from in[0..n) to out (at most max), keeping downlink order;
 * returns how many. Since Session 15 housekeeping flows in every scenario, so a check about one
 * data flow (the command reports, the HK stream) selects that flow's APID first. */
size_t tm_select_apid(const tm_view *in, size_t n, uint16_t apid, tm_view *out, size_t max);

/* The application's counters as they stood at the start of `cycle`, i.e. after everything of the
 * cycles before it (recorded by the ground station before that cycle's events). 1, or 0 if that
 * cycle was not reached. Lets a check say what one cycle changed, e.g. SCN-06: a rejected command
 * must leave `executed` unchanged across its own cycle. */
int harness_stats_at(uint32_t cycle, app_stats *out);

/* Records one check result; prints the expression and location when it fails. Checks are grouped by
 * the calling function (CHECK passes __func__) and each group is reported as one line with its
 * check count; HARNESS_VERBOSE=1 also prints every passing check. harness_check() is the
 * ungrouped form, reported under "harness". */
void harness_check_in(int ok, const char *expr, const char *file, int line, const char *func);
void harness_check(int ok, const char *expr, const char *file, int line);
#define CHECK(cond) harness_check_in((cond) != 0, #cond, __FILE__, __LINE__, __func__)

/* Prints "<label> PASS (n checks passed)" or "<label> FAIL (...)" for the checks recorded so far;
 * returns 0 on pass, 1 if any failed or none ran. Used directly by unit-level test programs that
 * run no scenario. */
int harness_summary(const char *label);

/* Loads the script, starts the application and the simulated ground station, runs the scheduler
 * until the script has ended (plus two settling cycles), then calls checks(s) from a task, while
 * the application is still running, and stops the scheduler. Prints "<label> PASS (n checks
 * passed)" or "<label> FAIL". Returns 0 on pass, 1 on any failure (including load errors and
 * timeouts). Call once per process: the scheduler cannot be restarted. */
typedef void (*harness_checks_fn)(const scenario *s);
int harness_run(const char *label, const char *path, harness_checks_fn checks);

#endif /* HARNESS_H */
