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
#else
            rc = fail_at(err, err_len, path, ln, "fault injection needs a -DFSW_TEST build (SW-FI-01)");
            break;
#endif
        } else if (strcmp(cmd, "contact") == 0 && nt == 3 && (strcmp(tok[2], "on") == 0 || strcmp(tok[2], "off") == 0)) {
            e->kind = SIM_EV_CONTACT;
            e->contact = strcmp(tok[2], "on") == 0;
        } else if (strcmp(cmd, "uplink") == 0 && nt >= 5 && nt <= 6 && strcmp(tok[2], "TC") == 0) {
            uint32_t svc, sub, ack = PUS_ACK_ACCEPT | PUS_ACK_COMPLETE;
            if (!parse_u32(tok[3], &svc) || !parse_u32(tok[4], &sub) || svc > 255u || sub > 255u ||
                (nt == 6 && (strncmp(tok[5], "ack=", 4) != 0 || !parse_u32(tok[5] + 4, &ack) || ack > 0xFu))) {
                rc = fail_at(err, err_len, path, ln, "usage: uplink TC <service> <subtype> [ack=0xN]");
                break;
            }
            const pus_tc_hdr h = { .ack_flags = (uint8_t) ack, .service = (uint8_t) svc,
                                   .subtype = (uint8_t) sub, .source_id = 0 };
            e->kind = SIM_EV_UPLINK;
            e->frame.len = tc_build(e->frame.data, tc_seq, &h, NULL, 0);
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

void harness_check(int ok, const char *expr, const char *file, int line) {
    s_checks++;
    if (!ok) {
        s_failures++;
        printf("CHECK FAILED %s:%d: %s\n", file, line, expr);
    }
}

int harness_summary(const char *label) {
    const int ok = s_failures == 0u && s_checks > 0u;
    if (ok) {
        printf("%s PASS (%u checks passed)\n", label, s_checks);
    } else {
        printf("%s FAIL (%u of %u checks failed)\n", label, s_failures, s_checks);
    }
    fflush(stdout);
    return ok ? 0 : 1;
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
        printf("  [%2zu] cycle %2u  APID %3u  seq %3u  TM[%u,%u]  %zu bytes  data:", i, (unsigned) v[i].cycle,
               (unsigned) v[i].apid, (unsigned) v[i].seq, (unsigned) v[i].service, (unsigned) v[i].subtype, v[i].len);
        for (size_t k = 0; k < v[i].data_len && k < 18u; ++k) { printf(" %02X", v[i].data[k]); }
        printf("\n");
    }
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
        s_fn(&s_scn);
        harness_check(sim_capture_lost() == 0u, "sim_capture_lost() == 0", __FILE__, __LINE__);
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
