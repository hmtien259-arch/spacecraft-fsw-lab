#!/usr/bin/env bash
# tools/demo_gates.sh - proves each CI gate can actually go red.
#
# For every case it copies the repository to a scratch directory, injects one fault, runs the gate
# that is supposed to catch it, and reports RED (caught) or GREEN (missed). A gate that has never
# been seen failing is not evidence of anything. The last two cases show why the sanitizer job
# exists: the same memory error passes the plain build and is caught only under ASan. The capstone
# cases (Session 13) end with the brief's grep sketch, shown GREEN on purpose: it cannot fail. The
# acceptance coverage case is GREEN from Session 16, when the FDIR floor became armed.
#
#   bash tools/demo_gates.sh          # exit 0 only if every case except the marked "expected GREEN" is RED
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SCRATCH="$ROOT/build/demo"
rm -rf "$SCRATCH"; mkdir -p "$SCRATCH"
missed=0

# case <expect RED|GREEN> <label> <gate command> <file> <old text> <new text>
case_() {
    local expect="$1" label="$2" cmd="$3" file="$4" old="$5" new="$6"
    local w; w="$(mktemp -d -p "$SCRATCH")"
    (cd "$ROOT" && tar cf - --exclude=./build --exclude=./labs/02-rtos/FreeRTOS --exclude=./.git .) | tar xf - -C "$w"
    ( cd "$w" && python3 -I - "$file" "$old" "$new" <<'PY'
import sys
f, o, n = sys.argv[1:4]
s = open(f, encoding="utf-8").read()
assert o in s, "pattern missing: " + o
open(f, "w", encoding="utf-8").write(s.replace(o, n, 1))
PY
    ) || { echo "ERROR  $label: could not inject the fault"; missed=1; return; }
    local out rc
    out="$(cd "$w" && SKIP_RTOS=1 FREERTOS_KERNEL="$ROOT/labs/02-rtos/FreeRTOS/FreeRTOS-Kernel" OUT_DIR="$w/build/t" bash -c "$cmd" 2>&1)"; rc=$?
    local why; why="$(grep -m1 -E 'FAIL|Assertion|error:|ERROR|MISMATCH|FAILED|Sanitizer|runtime error' <<<"$out" | cut -c1-110)"
    if [ $rc -ne 0 ]; then
        printf 'RED    %-62s %s\n' "$label" "$why"
        [ "$expect" = RED ] || missed=1
    else
        printf 'GREEN  %-62s (not caught)\n' "$label"
        [ "$expect" = GREEN ] || missed=1
    fi
    rm -rf "$w"
}

T="bash tools/run_tests.sh"
case_ RED   "invert the SAFE mode condition (HK-REQ-003)"            "$T" labs/01-foundation/hk_telemetry.c "s->bus_voltage < BUS" "s->bus_voltage > BUS"
case_ RED   "FDIR escalation off by one (FDIR-REQ-005)"              "$T" labs/05-fdir/fdir.c "c->attempts >= FDIR_MAX_ATTEMPTS" "c->attempts > FDIR_MAX_ATTEMPTS"
case_ RED   "compiler warning (unused variable) under -Werror"       "$T" capstone/src/store.c "#include" $'static int unused_demo;\n#include'
case_ RED   "generated C edited by hand"                             "$T" capstone/src/fdir_step_gen.c "FDIR_MAX_ATTEMPTS" "(FDIR_MAX_ATTEMPTS + 1)"
case_ RED   "model edited, generated files not regenerated"          "$T" labs/06-mbd/fdir_model.txt "T12, MONITORING, OK,              NOMINAL" "T12, MONITORING, OK,              SAFE   "
case_ RED   "requirement added with no test"                         "$T" labs/03-tmtc/requirements.md "| TMTC-REQ-008 | No truncated" $'| TMTC-REQ-009 | untested one | |\n| TMTC-REQ-008 | No truncated'
case_ RED   "test renamed, requirement still names the old one"      "$T" labs/03-tmtc/uplink_test.c "static void check_malformed(void)" "static void check_malformed_x(void)"
case_ RED   "test defined but no longer called"                      "$T" labs/03-tmtc/uplink_test.c $'    check_unknown_command();\n' ""
case_ RED   "FDIR checks silently not linked into the binary"        "$T" labs/04-obdh/obdh_test.c "        fdir_selfcheck();" "        (void) 0;"
case_ RED   "FDIR coverage drops (a test no longer called)"          "bash tools/coverage.sh" labs/05-fdir/fdir_test.c $'    check_defensive_paths();\n' $'    (void) check_defensive_paths;\n'
case_ RED   "static analysis finding (null dereference)"             "bash tools/static_analysis.sh" capstone/src/verify.c "#include" $'void null_demo(int *out) { int *p = 0; if (out) { *p = 1; } }\n#include'
MEM='void ccsds_parse_primary(const uint8_t *buf, ccsds_pri_hdr *h) {'
MEMX=$'void ccsds_parse_primary(const uint8_t *buf, ccsds_pri_hdr *h) {\n    volatile uint8_t sink_demo = ((volatile uint8_t *) h)[sizeof(*h)]; (void) sink_demo;'
case_ GREEN "memory error that changes no result: plain build"       "$T" capstone/src/ccsds.c "$MEM" "$MEMX"
case_ RED   "the same memory error: sanitizer build"                 "SAN=1 bash tools/run_tests.sh" capstone/src/ccsds.c "$MEM" "$MEMX"

# Capstone gates (Session 13).
C="bash tools/check_traceability.sh"
G="bash tools/capstone_gates.sh"
case_ RED   "capstone requirement added, no traceability row"        "$C" capstone/requirements.md "| SW-FI-02 | With no" $'| SW-FI-03 | untested new one | test | new |\n| SW-FI-02 | With no'
case_ RED   "capstone row marked verified with no test"              "$C" capstone/traceability.md "| \`test_store_clear_tc\`, \`test_store_fill_report_tc\`, \`test_obdh_cmds_store_integrated\` | - | verified |" "| - | - | verified |"
case_ RED   "capstone test named in traceability, never called"      "$C" capstone/tests/test_fault_inject.c $'    test_fault_inject_isolation();\n' ""
case_ RED   "scenario coverage disagrees with traceability"          "$C" capstone/scenarios.md "| SYS-02, SW-TC-02, SW-TC-03 |" "| SYS-02, SW-TC-02 |"
case_ RED   "fault injector visible in the nominal build (SW-FI-01)" "$G test" capstone/tests/fault_inject.h "#if defined(FSW_TEST)" "#if 1"
case_ RED   "report outline loses a required section"                "$G report" capstone/report/outline.md "## 7. Limitations" "## 7. Hardware"
# Every requirement verified since Session 17, so the acceptance form passes as is (GREEN); the RED
# case reopens one row to show --strict still bites.
case_ GREEN "acceptance: nothing pending (--strict, RED until S17)"  "$C --strict" capstone/README.md "Capstone" "Capstone"
case_ RED   "acceptance: a requirement still pending (--strict)"     "$C --strict" capstone/traceability.md "| \`test_time_set_tc\`, \`test_obdh_cmds_time_integrated\` | - | verified |" "| \`test_time_set_tc\`, \`test_obdh_cmds_time_integrated\` | - | pending |"
# Armed since Session 16 (FDIR product code exists), so the acceptance form now passes as is; the
# case after it shows the armed FDIR branch floor biting: a guard with 8 conditions no test makes
# true. (Not calling a capstone FDIR unit test is not enough: lab 05 and lab 06's back-to-back
# tests, part of the same coverage run, exercise the same files.)
case_ GREEN "acceptance: coverage gate armed (RED until Session 16)" "REQUIRE_ARMED=1 $G coverage" capstone/README.md "Capstone" "Capstone"
UNTESTED=$'fdir_gen_state_t fdir_exec_cycle(fdir_exec *x, const spacecraft_state *s, health_t wd, uint8_t stalled) {\n    if (x->n_events == 0xFFFFFFFFu || x->n_event_lost == 0xFFFFFFFFu || x->n_recoveries == 0xFFFFFFFFu ||\n        x->n_effect_overflow == 0xFFFFFFFFu || x->ev_seq > 16383u || x->last_action > 3u || x->last_worst > 2u ||\n        stalled == 0xFFu) { return x->gen.state; }'
case_ RED   "capstone FDIR code added with no test (branch floor)"   "$G coverage" capstone/src/fdir_exec.c "fdir_gen_state_t fdir_exec_cycle(fdir_exec *x, const spacecraft_state *s, health_t wd, uint8_t stalled) {" "$UNTESTED"
# Capstone application and SCN-02 (Session 14). SKIP_RTOS=0: these need the FreeRTOS kernel.
A="SKIP_RTOS=0 $G test"
case_ RED   "SCN-02: command task bypasses the OBDH router"          "$A" capstone/src/app.c "(void) obdh_ingest(&s_obdh, in.data, in.len);" "(void) in;"
case_ RED   "SCN-02: completion report not sent (ack flag ignored)"  "$A" capstone/src/uplink.c "} else if (tc.ack_flags & PUS_ACK_COMPLETE) {" "} else if (0) {"
case_ RED   "SCN-02: Service 1 report quotes the wrong command"      "$A" capstone/src/verify.c "out[n++] = (uint8_t) (cmd_seq_ctrl & 0xFFu);" "out[n++] = 0;"
case_ RED   "SCN-02 checks silently not run"                         "$A" capstone/tests/test_scn02.c 'return harness_run("SCN-02", script, scn02_checks);' "(void) script; (void) scn02_checks; return 0;"
case_ RED   "harness: ground station hangs (timeout guard)"          "$A" capstone/src/sim_link.c $'    s_done = 1;\n    vTaskDelete(NULL);' "    for (;;) { vTaskDelay(pdMS_TO_TICKS(1000)); }"
case_ RED   "harness: scenario script has no end line"               "$A" capstone/tests/scenarios/SCN-02.scn "5   end" ""
# SCN-01, nominal orbit (Session 15): faults the unit tests (test_hk_tm.c) do not see, because
# they live in the integration: the drain on contact, the store's FIFO order inside a real pass,
# and where the application takes the time stamp from.
LIFO=$'{ const unsigned h = (s->head + STORE_CAP - 1u) % STORE_CAP; memcpy(out, s->slot[h], s->len[h]); *n = s->len[h]; if (stamp != NULL) { *stamp = s->stamp[h]; } s->head = h; s->count--; return 1; }\n    memcpy(out, s->slot[s->tail], s->len[s->tail]);'
case_ RED   "SCN-01: HK store not drained on contact"                "$A" capstone/src/obdh.c "        drain(c, &c->hk_store); /* ... then routine housekeeping */" ""
case_ RED   "SCN-01: store drains newest first (LIFO, not FIFO)"     "$A" capstone/src/store.c "    memcpy(out, s->slot[s->tail], s->len[s->tail]);" "$LIFO"
case_ RED   "SCN-01: HK not stamped at production (time 0)"          "$A" capstone/src/app.c "hk_tm_build(tm, sizeof(tm), &s_hk_seq, obt_at_tick((uint32_t) last), &st)" "hk_tm_build(tm, sizeof(tm), &s_hk_seq, 0u, &st)"
case_ RED   "SCN-01: telemetry task produces HK every other cycle"   "$A" capstone/src/app.c "vTaskDelayUntil(&last, s_cycle_ticks);" "vTaskDelayUntil(&last, 2u * s_cycle_ticks);"
case_ RED   "SCN-01 checks silently not run"                         "$A" capstone/tests/test_scn01.c 'return harness_run("SCN-01", script, scn01_checks);' "(void) script; (void) scn01_checks; return 0;"
# SCN-03 and SCN-04, fault to safe mode and the watchdog (Session 16): the FDIR seen through the
# integrated stack. The event-drain order and the watchdog wiring are caught only by a scenario's
# downlink; the persistence, TC[130,1] wiring and mode faults are caught first by test_fdir.c (the
# gate stops at the first failing program), and SCN-03 asserts the same conditions again end to end.
EVSWAP=$'        drain(c, &c->hk_store); /* ... then routine housekeeping */\n        drain(c, &c->ev_store); /* critical data first ... */'
case_ RED   "SCN-03: stored events drained after the stored HK"      "$A" capstone/src/obdh.c $'        drain(c, &c->ev_store); /* critical data first ... */\n        drain(c, &c->hk_store); /* ... then routine housekeeping */' "$EVSWAP"
case_ RED   "SCN-03: persistence filter off by one (acts on 1 cycle)" "$A" capstone/src/fdir_exec.c "fdir_init_gen(&x->gen, (uint8_t) FDIR_CONFIRM_CYCLES);" "fdir_init_gen(&x->gen, (uint8_t) (FDIR_CONFIRM_CYCLES - 1u));"
case_ RED   "SCN-03: TC[130,1] not wired to the FDIR (no ground exit)" "$A" capstone/src/fdir_exec.c "    obdh->uplink.exit_safe_hook = exit_safe_hook;" "    (void) exit_safe_hook;"
case_ RED   "SCN-03: HK mode not driven by the FDIR state"           "$A" capstone/src/fdir_exec.c "x->gen.state == FDIR_GEN_STATE_SAFE ? MODE_SAFE" "x->gen.state == FDIR_GEN_STATE_RECOVERING ? MODE_SAFE"
case_ RED   "SCN-04: watchdog result not passed to the FDIR"         "$A" capstone/src/app.c "wd = watchdog_check(&s_wd, &stalled);" "(void) watchdog_check(&s_wd, &stalled);"
case_ RED   "SCN-03 checks silently not run"                         "$A" capstone/tests/test_scn03.c 'return harness_run("SCN-03", script, scn03_checks);' "(void) script; (void) scn03_checks; return 0;"
case_ RED   "SCN-04 checks silently not run"                         "$A" capstone/tests/test_scn04.c 'return harness_run("SCN-04", script, scn04_checks);' "(void) script; (void) scn04_checks; return 0;"
# SCN-05 and SCN-06, the edges (Session 17): store overflow and rejected commands. The partial
# execution case changes no report at all: only SCN-06's negative assertion (`executed` unchanged
# across a bad command's cycle) can see it.
STOPFULL=$'        s->dropped++;\n        return STORE_REJECTED; /* demo: stop on full */\n        s->tail = (s->tail + 1u) % STORE_CAP;'
case_ RED   "SCN-05: full store refuses the newest (stop on full)"    "$A" capstone/src/store.c "        s->tail = (s->tail + 1u) % STORE_CAP;" "$STOPFULL"
case_ RED   "SCN-05: overwrite of the oldest not counted"            "$A" capstone/src/store.c $'        s->count--;\n        s->dropped++;' "        s->count--;"
case_ RED   "SCN-05: dropped count reset by the drain"               "$A" capstone/src/obdh.c "    while (store_get(s, buf, &n)) {" $'    s->dropped = 0;\n    while (store_get(s, buf, &n)) {'
case_ RED   "SCN-05: FI_STORE_FULL hook not wired (injection inert)" "$A" capstone/src/app.c "        fi_store_full();" "        (void) fi_store_full;"
case_ RED   "SCN-06: rejected command partly acted on (executed++)"  "$A" capstone/src/uplink.c $'        ctx->rejected++;\n        emit_verification(ctx, out, PUS_VER_ACCEPT_FAIL, pkt_id' $'        ctx->rejected++;\n        ctx->executed++;\n        emit_verification(ctx, out, PUS_VER_ACCEPT_FAIL, pkt_id'
case_ RED   "SCN-06: CRC not checked (corrupt TC accepted)"          "$A" capstone/src/tc.c "    if (tc_crc16(buf, len - TC_PEC_LEN) != rx_crc) {" "    if (0 && tc_crc16(buf, len - TC_PEC_LEN) != rx_crc) {"
case_ RED   "SCN-05 checks silently not run"                         "$A" capstone/tests/test_scn05.c 'return harness_run("SCN-05", script, scn05_checks);' "(void) script; (void) scn05_checks; return 0;"
case_ RED   "SCN-06 checks silently not run"                         "$A" capstone/tests/test_scn06.c 'return harness_run("SCN-06", script, scn06_checks);' "(void) script; (void) scn06_checks; return 0;"
# The requirements closed in Session 17 besides SCN-05/06: the real-time structure (SW-RT-01/02),
# the OBDH commands (SW-OB-06/07) and the injector being inert when inactive (SW-FI-02).
case_ RED   "SW-RT-01: sampler below telemetry (not rate monotonic)" "$A" capstone/src/app.h "#define APP_PRIO_SAMPLER   ( tskIDLE_PRIORITY + 5 )" "#define APP_PRIO_SAMPLER   ( tskIDLE_PRIORITY + 1 )"
case_ RED   "SW-RT-02: reporter reaches the OBDH without the mutex"   "$A" capstone/src/app.c $'            (void) xSemaphoreTake(xObdhMutex, portMAX_DELAY);\n            const size_t n = obdh_build_hk' "            const size_t n = obdh_build_hk"
case_ RED   "SW-OB-06: store clear also wipes the loss count"        "$A" capstone/src/store.c $'    s->count = 0u;\n    return n;' $'    s->count = 0u;\n    s->dropped = 0u;\n    return n;'
case_ RED   "SW-OB-07: time-set TC not wired to the onboard clock"   "$A" capstone/src/app.c "    s_obdh.uplink.time_set_hook = obt_set;" "    (void) 0;"
case_ RED   "SW-FI-02: test build differs with nothing injected"     "$A" capstone/src/sensors.c $'        s->bus_voltage = (float) fi_mv / 1000.0f;\n    }\n}' $'        s->bus_voltage = (float) fi_mv / 1000.0f;\n    }\n#if defined(FSW_TEST)\n    s->bus_voltage += 0.001f;\n#endif\n}'
# Session 18, verification closure: the TM/TC unit tests (test_tmtc.c) see a header term dropped
# from tc_parse that no scenario produces, and the report gate sees evidence that does not back the
# report (a scenario log without its PASS line, a report pointing at a file that is not there).
case_ RED   "TM/TC: TC type bit no longer checked (TM accepted)"      "$A" capstone/src/tc.c "h.version != 0 || h.type != 1 ||" "h.version != 0 ||"
case_ RED   "TM/TC: sequence flags no longer checked (segment ok)"    "$A" capstone/src/tc.c " || h.seq_flags != 3) {" ") {"
case_ RED   "report: a scenario log without its PASS line"           "$G report" capstone/report/evidence/scn03.log "SCN-03 PASS" "SCN-03 FAIL"
case_ RED   "report: points to an evidence file that does not exist"  "$G report" capstone/report/report.md "evidence/coverage.md" "evidence/coverage-missing.md"
# The Session 13 brief's sketch, run as written (GNU grep): it passes on today's tree, where 17
# requirements have no test, because traceability.md lists every ID. Expected GREEN = it cannot fail.
SKETCH='for id in $(/usr/bin/grep -oE "(SYS|SW-[A-Z]+|)-[0-9]+" capstone/requirements.md | sort -u); do /usr/bin/grep -rqs "$id" capstone/tests capstone/traceability.md || { echo "UNTESTED: $id"; exit 1; }; done'
case_ GREEN "brief's grep sketch, 17 requirements untested"         "$SKETCH" capstone/README.md "Capstone" "Capstone"

if [ $missed -ne 0 ]; then echo "demo_gates: a gate did not behave as expected" >&2; exit 1; fi
echo "demo_gates: every gate went red on its fault (the four expected GREENs: the plain build missing the memory error, the coverage and traceability acceptance forms passing since Sessions 16 and 17, the brief's grep sketch)"
