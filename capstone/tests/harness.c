/* capstone/tests/harness.c - scenario script reader and bounded scenario runner (see harness.h). */
#define _POSIX_C_SOURCE 200809L /* strtok_r */
#include "harness.h"

#include "ccsds.h"
#include "fault_inject.h"
#include "pus.h"
#include "tc.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Script reader ------------------------------------------------------------------------------ */


static int fail_at(char *err, size_t n, const char *path, int line, const char *msg) {
    (void) snprintf(err, n, "%s:%d: %s", path, line, msg);
    return -1;
}

static int parse_u32(const char *t, uint32_t *v) {
    if (t == NULL || *t == '\0') { return 0; }
    char *end = NULL;
    unsigned long x = strtoul(t, &end, 0);
    if (*end != '\0' || x > 0xFFFFFFFFul) { return 0; }
    *v = (uint32_t) x;
    return 1;
}

static int parse_hex(const char *t, packet_buf *pb) {
    size_t n = strlen(t);
    if (n == 0u || n % 2u != 0u || n / 2u > sizeof(pb->data)) { return 0; }
    for (size_t i = 0; i < n; i += 2u) {
        const char byte[3] = { t[i], t[i + 1u], '\0' };
        if (!isxdigit((unsigned char) byte[0]) || !isxdigit((unsigned char) byte[1])) { return 0; }
        pb->data[i / 2u] = (uint8_t) strtoul(byte, NULL, 16);
    }
    pb->len = n / 2u;
    return 1;
}

#if defined(FSW_TEST)
static const struct { const char *name; fault_id_t id; } k_faults[] = {
    { "FI_LOW_VOLTAGE", FI_LOW_VOLTAGE }, { "FI_OVERTEMP", FI_OVERTEMP },
    { "FI_TASK_STALL", FI_TASK_STALL },   { "FI_BAD_TC", FI_BAD_TC },
    { "FI_STORE_FULL", FI_STORE_FULL },
};

static int fault_by_name(const char *t, fault_id_t *id) {
    for (size_t i = 0; i < sizeof(k_faults) / sizeof(k_faults[0]); ++i) {
        if (strcmp(t, k_faults[i].name) == 0) { *id = k_faults[i].id; return 1; }
    }
    return 0;
}

/* FI_BAD_TC (SCN-06): the malformed telecommand handed to the uplink once. The uplink is where a bad
 * command enters a spacecraft, so this fault has no product-side hook: the ground station is the
 * injection point, and the bytes are crafted here, in the test build only. Each variant starts from
 * a valid TC[17,1] (ack accept + complete, the script's next sequence count) and breaks one thing.
 * Variants 4 and 5 recompute the CRC, so the check that fires is the one the variant is about and
 * not the CRC check, which tc_parse() runs first. Returns the frame length, or 0 for an unknown
 * variant (a load error). */
static size_t make_bad_tc(int variant, uint16_t seq, packet_buf *pb) {
    const pus_tc_hdr h = { .ack_flags = PUS_ACK_ACCEPT | PUS_ACK_COMPLETE, .service = PUS_SERVICE_TEST,
                           .subtype = PUS_TEST_CONNECTION_TEST, .source_id = 0 };
    size_t n = tc_build(pb->data, seq, &h, NULL, 0);
    if (n < TC_MIN_PACKET_LEN) { return 0; }
    int recrc = 0;
    switch (variant) {
    case 1: pb->data[n - 1u] ^= 0xFFu; break;                        /* bad CRC                   */
    case 2: n -= 1u; break;                                          /* truncated by one byte     */
    case 3: pb->data[5] = (uint8_t) (pb->data[5] + 1u); break;       /* data_length one too large */
    case 4: pb->data[1] = (uint8_t) (pb->data[1] + 1u); recrc = 1; break; /* wrong APID (0x066)  */
    case 5: pb->data[CCSDS_PRI_HDR_LEN] = (uint8_t) ((pb->data[CCSDS_PRI_HDR_LEN] & 0x0Fu) | 0x10u);
            recrc = 1; break;                                        /* PUS version 1, not PUS-C  */
    default: return 0;
    }
    if (recrc) {
        const uint16_t crc = tc_crc16(pb->data, n - TC_PEC_LEN);
        pb->data[n - 2u] = (uint8_t) (crc >> 8);
        pb->data[n - 1u] = (uint8_t) crc;
    }
    pb->len = n;
    return n;
}

/* SIM_EV_CALL actions, run by the ground station task at their cycle. */
static void do_inject(int id, int param) { fault_inject((fault_id_t) id, param); }
static void do_clear(int id, int unused) { (void) unused; fault_clear((fault_id_t) id); }

/* Parses `inject <FI_NAME> <param>` / `clear <FI_NAME>` into a SIM_EV_CALL event. 0, or -1. */
static int parse_fault(char *const *tok, int nt, sim_event *e) {
    const int inject = strcmp(tok[1], "inject") == 0;
    fault_id_t fid = FI_NONE;
    uint32_t fparam = 0;
    if (nt != (inject ? 4 : 3) || !fault_by_name(tok[2], &fid) ||
        (inject && (!parse_u32(tok[3], &fparam) || fparam > 0x7FFFFFFFu))) {
        return -1;
    }
    e->kind = SIM_EV_CALL;
    e->call = inject ? do_inject : do_clear;
    e->arg_a = (int) fid;
    e->arg_b = (int) fparam;
    return 0;
}
#endif /* FSW_TEST */

int scenario_load(const char *path, uint32_t cycle_ms, scenario *s, char *err, size_t err_len) {
    memset(s, 0, sizeof(*s));
    (void) snprintf(s->path, sizeof(s->path), "%s", path);
    FILE *f = fopen(path, "r");
    if (f == NULL) { return fail_at(err, err_len, path, 0, "cannot open"); }

    char line[512];
    int ln = 0, have_end = 0, rc = 0;
    uint32_t last_cycle = 0;
    /* Scripted TCs start at sequence count 0x1A5 (sequence control 0xC1A5): every identity byte
     * is non-zero and distinct, so a report that zeroes or swaps a byte of the command's identity
     * cannot match it by accident. (With count 0 the low byte was 0x00, and gate_demo showed a
     * zeroed byte passing SCN-02.) */
    uint16_t tc_seq = 0x1A5u;
    size_t n = 0;
    while (rc == 0 && fgets(line, sizeof(line), f) != NULL) {
        ++ln;
        char *hash = strchr(line, '#');
        if (hash != NULL) { *hash = '\0'; }
        char *save = NULL;
        char *tok[8] = { 0 };
        int nt = 0;
        for (char *t = strtok_r(line, " \t\r\n", &save); t != NULL && nt < 8; t = strtok_r(NULL, " \t\r\n", &save)) {
            tok[nt++] = t;
        }
        if (nt == 0) { continue; }

        uint32_t cyc;
        if (!parse_u32(tok[0], &cyc)) { rc = fail_at(err, err_len, path, ln, "cycle must be a number"); break; }
        if (have_end) { rc = fail_at(err, err_len, path, ln, "command after `end`"); break; }
        if (cyc < last_cycle) { rc = fail_at(err, err_len, path, ln, "cycles must not decrease"); break; }
        last_cycle = cyc;
        if (nt < 2) { rc = fail_at(err, err_len, path, ln, "missing command"); break; }
        const char *cmd = tok[1];

        if (strcmp(cmd, "end") == 0) {
            s->plan.end_cycle = cyc;
            have_end = 1;
            continue;
        }
        if (n >= HARNESS_MAX_EVENTS) { rc = fail_at(err, err_len, path, ln, "too many events"); break; }
        sim_event *e = &s->events[n];
        e->cycle = cyc;

        if (strcmp(cmd, "inject") == 0 || strcmp(cmd, "clear") == 0) {
#if defined(FSW_TEST)
            if (parse_fault(tok, nt, e) != 0) {
                rc = fail_at(err, err_len, path, ln, "usage: inject <FI_NAME> <param> | clear <FI_NAME>");
                break;
            }
            if (e->arg_a == (int) FI_BAD_TC) {
                if (e->call != do_inject) { rc = fail_at(err, err_len, path, ln, "FI_BAD_TC is one shot: nothing to clear"); break; }
                const int variant = e->arg_b;
                *e = (sim_event) { .cycle = cyc, .kind = SIM_EV_UPLINK };
                if (make_bad_tc(variant, tc_seq, &e->frame) == 0u) {
                    rc = fail_at(err, err_len, path, ln, "FI_BAD_TC variant must be 1..5 (fault_inject.h)");
                    break;
                }
                tc_seq = (uint16_t) ((tc_seq + 1u) & 0x3FFFu);
            }
#else
            rc = fail_at(err, err_len, path, ln, "fault injection needs a -DFSW_TEST build (SW-FI-01)");
            break;
#endif
        } else if (strcmp(cmd, "contact") == 0 && nt == 3 && (strcmp(tok[2], "on") == 0 || strcmp(tok[2], "off") == 0)) {
            e->kind = SIM_EV_CONTACT;
            e->contact = strcmp(tok[2], "on") == 0;
        } else if (strcmp(cmd, "uplink") == 0 && nt >= 5 && nt <= 7 && strcmp(tok[2], "TC") == 0) {
            uint32_t svc, sub, ack = PUS_ACK_ACCEPT | PUS_ACK_COMPLETE;
            packet_buf app = { .len = 0 }; /* optional application data, data=<hex> (Session 17) */
            int ok = parse_u32(tok[3], &svc) && parse_u32(tok[4], &sub) && svc <= 255u && sub <= 255u;
            for (int i = 5; ok && i < nt; ++i) {
                if (strncmp(tok[i], "ack=", 4) == 0) {
                    ok = parse_u32(tok[i] + 4, &ack) && ack <= 0xFu;
                } else if (strncmp(tok[i], "data=", 5) == 0) {
                    ok = parse_hex(tok[i] + 5, &app) && app.len <= TC_MAX_PACKET_LEN - TC_MIN_PACKET_LEN;
                } else {
                    ok = 0;
                }
            }
            if (!ok) {
                rc = fail_at(err, err_len, path, ln, "usage: uplink TC <service> <subtype> [ack=0xN] [data=<hex>]");
                break;
            }
            const pus_tc_hdr h = { .ack_flags = (uint8_t) ack, .service = (uint8_t) svc,
                                   .subtype = (uint8_t) sub, .source_id = 0 };
            e->kind = SIM_EV_UPLINK;
            e->frame.len = tc_build(e->frame.data, tc_seq, &h, app.len > 0u ? app.data : NULL, app.len);
            tc_seq = (uint16_t) ((tc_seq + 1u) & 0x3FFFu);
            if (e->frame.len == 0u) { rc = fail_at(err, err_len, path, ln, "tc_build failed"); break; }
        } else if (strcmp(cmd, "uplink_raw") == 0 && nt == 3) {
            e->kind = SIM_EV_UPLINK;
            if (!parse_hex(tok[2], &e->frame)) { rc = fail_at(err, err_len, path, ln, "bad hex frame"); break; }
        } else {
            rc = fail_at(err, err_len, path, ln, "unknown command or wrong arguments");
            break;
        }
        ++n;
    }
    (void) fclose(f);
    if (rc == 0 && !have_end) { rc = fail_at(err, err_len, path, ln, "no `end` line: the run would have no bound"); }
    s->plan.events = s->events;
    s->plan.n_events = n;
    s->plan.cycle_ms = cycle_ms;
    return rc;
}

const sim_event *scenario_uplink_at(const scenario *s, uint32_t cycle) {
    for (size_t i = 0; i < s->plan.n_events; ++i) {
        if (s->events[i].cycle == cycle && s->events[i].kind == SIM_EV_UPLINK) { return &s->events[i]; }
    }
    return NULL;
}

/* ---- Downlink decoding --------------------------------------------------------------------------- */

static sim_capture_entry s_copy[SIM_CAPTURE_MAX];

size_t harness_downlink(tm_view *out, size_t max) {
    size_t n = sim_capture_count(), k = 0;
    for (size_t i = 0; i < n && k < max && i < SIM_CAPTURE_MAX; ++i) {
        if (!sim_capture_get(i, &s_copy[i])) { break; }
        const packet_buf *p = &s_copy[i].pkt;
        tm_view *v = &out[k++];
        memset(v, 0, sizeof(*v));
        v->cycle = s_copy[i].cycle;
        v->raw = p->data;
        v->len = p->len;
        if (p->len < CCSDS_PRI_HDR_LEN + PUS_TM_SEC_HDR_LEN) { continue; } /* left zeroed: fails any check on it */
        ccsds_pri_hdr h;
        ccsds_parse_primary(p->data, &h);
        v->apid = h.apid;
        v->type = h.type;
        v->seq = h.seq_count;
        v->service = p->data[CCSDS_PRI_HDR_LEN + 1u];
        v->subtype = p->data[CCSDS_PRI_HDR_LEN + 2u];
        v->data = p->data + CCSDS_PRI_HDR_LEN + PUS_TM_SEC_HDR_LEN;
        v->data_len = p->len - CCSDS_PRI_HDR_LEN - PUS_TM_SEC_HDR_LEN;
    }
    return k;
}

size_t tm_select_apid(const tm_view *in, size_t n, uint16_t apid, tm_view *out, size_t max) {
    size_t k = 0;
    for (size_t i = 0; i < n && k < max; ++i) {
        if (in[i].apid == apid && in[i].type == 0u) { out[k++] = in[i]; }
    }
    return k;
}

/* ---- Checks and the bounded run ------------------------------------------------------------------ */

static unsigned s_checks, s_failures;

/* Evidence (Session 18): checks are grouped by the function that made them, which in a scenario
 * test is one frozen pass condition (test_scn03_recovery_ladder, ...). Each group is reported as one
 * "ok"/"FAIL" line with its check count, so a run log shows which pass conditions held, not only a
 * total. HARNESS_VERBOSE=1 also prints every passing assertion under its group. */
static const char *s_group;      /* function of the current group, NULL = none open */
static unsigned    s_group_checks, s_group_failures;

static int verbose(void) {
    static int v = -1; /* -1: not read from the environment yet */
    if (v < 0) {
        const char *e = getenv("HARNESS_VERBOSE");
        v = (e != NULL && strcmp(e, "1") == 0) ? 1 : 0;
    }
    return v;
}

static void group_flush(void) {
    if (s_group != NULL) {
        printf("  %-4s %s (%u check%s)\n", s_group_failures == 0u ? "ok" : "FAIL", s_group, s_group_checks,
               s_group_checks == 1u ? "" : "s");
    }
    s_group = NULL;
    s_group_checks = s_group_failures = 0u;
}

void harness_check_in(int ok, const char *expr, const char *file, int line, const char *func) {
    const char *g = func != NULL ? func : "harness";
    if (s_group == NULL || strcmp(s_group, g) != 0) {
        group_flush();
        s_group = g;
    }
    s_checks++;
    s_group_checks++;
    if (!ok) {
        s_failures++;
        s_group_failures++;
        printf("CHECK FAILED %s:%d: %s\n", file, line, expr);
    } else if (verbose()) {
        printf("         %s:%d: %s\n", file, line, expr);
    }
}

void harness_check(int ok, const char *expr, const char *file, int line) {
    harness_check_in(ok, expr, file, line, NULL);
}

int harness_summary(const char *label) {
    group_flush();
    const int ok = s_failures == 0u && s_checks > 0u;
    if (ok) {
        printf("%s PASS (%u checks passed)\n", label, s_checks);
    } else {
        printf("%s FAIL (%u of %u checks failed)\n", label, s_failures, s_checks);
    }
    fflush(stdout);
    return ok ? 0 : 1;
}

/* The application's counters at the start of each cycle (recorded by the ground station through
 * sim_plan.on_cycle, before that cycle's events): what had happened by the end of the cycle before. */
static app_stats s_at[HARNESS_MAX_CYCLES];
static uint32_t  s_at_n; /* cycles recorded: 0 .. s_at_n - 1 */

static void record_cycle(uint32_t cycle) {
    if (cycle < HARNESS_MAX_CYCLES) {
        app_get_stats(&s_at[cycle]);
        s_at_n = cycle + 1u;
    }
}

int harness_stats_at(uint32_t cycle, app_stats *out) {
    if (cycle >= s_at_n || out == NULL) { return 0; }
    *out = s_at[cycle];
    return 1;
}

static scenario          s_scn;
static harness_checks_fn s_fn;
static const char       *s_label;

/* The decoded downlink log: the scenario's evidence (scenarios.md, report section 6). One line per
 * packet the ground received, in arrival order; the gate keeps it in build/.../<test>.log. */
static void dump_downlink(void) {
    static tm_view v[SIM_CAPTURE_MAX];
    const size_t n = harness_downlink(v, SIM_CAPTURE_MAX);
    printf("downlink log: %zu packet(s)\n", n);
    for (size_t i = 0; i < n; ++i) {
        if (v[i].data == NULL) { /* too short to carry a PUS header, e.g. a CCSDS idle packet (APID 2047) */
            printf("  [%2zu] cycle %2u  no PUS header, %zu bytes  raw:", i, (unsigned) v[i].cycle, v[i].len);
            for (size_t k = 0; k < v[i].len && k < 18u; ++k) { printf(" %02X", v[i].raw[k]); }
            printf("\n");
            continue;
        }
        printf("  [%2zu] cycle %2u  APID %3u  seq %3u  TM[%u,%u]  %zu bytes  data:", i, (unsigned) v[i].cycle,
               (unsigned) v[i].apid, (unsigned) v[i].seq, (unsigned) v[i].service, (unsigned) v[i].subtype, v[i].len);
        for (size_t k = 0; k < v[i].data_len && k < 18u; ++k) { printf(" %02X", v[i].data[k]); }
        printf("\n");
        if (verbose()) { /* evidence: the whole packet, so it can be decoded field by field */
            printf("       raw:");
            for (size_t k = 0; k < v[i].len; ++k) { printf(" %02X", v[i].raw[k]); }
            printf("\n");
        }
    }
    if (!verbose()) { return; }
    printf("uplink log: the scripted frames, as sent\n");
    for (size_t i = 0; i < s_scn.plan.n_events; ++i) {
        const sim_event *e = &s_scn.plan.events[i];
        if (e->kind != SIM_EV_UPLINK) { continue; }
        printf("  cycle %2u  %zu bytes  raw:", (unsigned) e->cycle, e->frame.len);
        for (size_t k = 0; k < e->frame.len; ++k) { printf(" %02X", e->frame.data[k]); }
        printf("\n");
    }
}

/* SW-FI-02 evidence (Session 17): with HARNESS_CAPTURE_OUT set, the whole capture log is written to
 * that file, each packet as cycle u32 | length u16 | bytes (big endian), so two builds of the same
 * scenario can be compared byte for byte (test_fi_back_to_back.c). */
static void write_capture(void) {
    const char *path = getenv("HARNESS_CAPTURE_OUT");
    if (path == NULL || *path == '\0') { return; }
    FILE *f = fopen(path, "wb");
    if (f == NULL) { harness_check(0, "HARNESS_CAPTURE_OUT cannot be opened", __FILE__, __LINE__); return; }
    const size_t n = sim_capture_count();
    for (size_t i = 0; i < n; ++i) {
        sim_capture_entry e;
        if (!sim_capture_get(i, &e)) { break; }
        const uint8_t hdr[6] = { (uint8_t) (e.cycle >> 24), (uint8_t) (e.cycle >> 16), (uint8_t) (e.cycle >> 8),
                                 (uint8_t) e.cycle, (uint8_t) (e.pkt.len >> 8), (uint8_t) e.pkt.len };
        harness_check(fwrite(hdr, 1, sizeof(hdr), f) == sizeof(hdr) && fwrite(e.pkt.data, 1, e.pkt.len, f) == e.pkt.len,
                      "capture written", __FILE__, __LINE__);
    }
    harness_check(fclose(f) == 0, "capture file closed", __FILE__, __LINE__);
}

static void vTestControl(void *pv) {
    (void) pv;
    const uint32_t cyc = s_scn.plan.cycle_ms;
    /* Guard: the script needs (end_cycle + 1) cycles; allow ten more before calling it a hang. */
    const TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS((s_scn.plan.end_cycle + 11u) * cyc);
    while (!sim_done() && (int32_t) (deadline - xTaskGetTickCount()) > 0) {
        vTaskDelay(pdMS_TO_TICKS(cyc));
    }
    if (!sim_done()) {
        harness_check(0, "TIMEOUT: the script did not reach its end cycle", __FILE__, __LINE__);
    } else {
        vTaskDelay(pdMS_TO_TICKS(2u * cyc)); /* settle: let in-flight packets reach the ground */
        dump_downlink();
        write_capture();
        s_fn(&s_scn);
        harness_check(sim_capture_lost() == 0u, "sim_capture_lost() == 0", __FILE__, __LINE__);
        /* SW-RT-02 in every scenario: shared state was only touched with xObdhMutex held (app.c). */
        app_stats st;
        app_get_stats(&st);
        harness_check(st.lock_checks > 0u && st.lock_violations == 0u,
                      "SW-RT-02: lock_checks > 0 && lock_violations == 0", __FILE__, __LINE__);
    }
    (void) harness_summary(s_label);
    vTaskEndScheduler();
    vTaskDelete(NULL);
}

int harness_run(const char *label, const char *path, harness_checks_fn checks) {
    char err[256];
    s_label = label;
    s_fn = checks;
#if defined(FSW_TEST)
    fault_clear_all(); /* every scenario starts with no fault active */
#endif
    if (scenario_load(path, HARNESS_CYCLE_MS, &s_scn, err, sizeof(err)) != 0) {
        printf("%s FAIL: %s\n", label, err);
        return 1;
    }
    if (s_scn.plan.end_cycle + 3u > HARNESS_MAX_CYCLES) {
        printf("%s FAIL: script longer than HARNESS_MAX_CYCLES\n", label);
        return 1;
    }
    s_scn.plan.on_cycle = record_cycle;
    const app_config cfg = { .radio_tx = sim_radio_tx, .radio_user = NULL, .in_contact = 0,
                             .cycle_ms = HARNESS_CYCLE_MS };
    if (sim_link_init() != pdPASS || app_create(&cfg) != pdPASS || sim_start(&s_scn.plan) != pdPASS ||
        xTaskCreate(vTestControl, "testctl", APP_STACK_WORDS, NULL, APP_PRIO_SIM, NULL) != pdPASS) {
        printf("%s FAIL: start-up\n", label);
        return 1;
    }
    vTaskStartScheduler();
    return (s_failures == 0u && s_checks > 0u) ? 0 : 1;
}
