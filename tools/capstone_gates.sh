#!/usr/bin/env bash
# tools/capstone_gates.sh - the capstone CI gates (Session 13 section 9), runnable locally.
#
#   bash tools/capstone_gates.sh test        # -Werror builds, fault-injection isolation, application, all tests
#   bash tools/capstone_gates.sh coverage    # gcov: overall line >= 80 %, FDIR branch >= 90 %
#   bash tools/capstone_gates.sh cppcheck    # static analysis, any finding fails
#   bash tools/capstone_gates.sh report      # the report (outline at the baseline) is present and complete
#   bash tools/capstone_gates.sh all         # all four
#   CC=clang / SAN=1 select the compiler and sanitizers, as for tools/run_tests.sh, which runs `test`.
#
# Build conventions (frozen in Session 13, extended in Session 14 with the FreeRTOS link):
#   capstone/src/*.c           product code. src/main.c holds the application's main() and is the
#                              only file left out of test links. Every product file must compile
#                              with -Werror both WITHOUT and WITH -DFSW_TEST (nominal and test build).
#                              The product objects are archived (libcapstone.a), so a program links
#                              only the modules it uses.
#   capstone/tests/test_*.c    one test program each, built with -DFSW_TEST and linked with the
#                              support files (capstone/tests/*.c that are not test_*.c: the scenario
#                              harness, later the injector), the product archive and the FreeRTOS
#                              kernel. It must exit 0 and print a line containing "passed", so a
#                              program that silently ran nothing fails. Each run is bounded by
#                              `timeout` as well as by its own harness deadline.
#   capstone/tests/test_fault_inject.c   the SW-FI-01 isolation check, built its own way (below).
#   capstone/src/main.c        the nominal application: built, linked and run as a smoke check, after
#                              the tests (so a hang is reported by the harness's own timeout guard).
# The FreeRTOS kernel (POSIX port) is the copy fetched by tools/scripts/fetch_freertos.sh (pinned
# tag), or FREERTOS_KERNEL. It is third-party code: built without -Werror, its headers included as
# system headers. SKIP_RTOS=1 skips everything that needs it, loudly.
#
# Coverage: the floors apply to capstone/src (minus main.c), measured by every program that tests
# those modules: the capstone tests above, plus the lab 03-06 unit tests, which since Sessions 14
# and 16 exercise the modules that moved here. The FDIR branch floor applies to capstone/src/*fdir*.c
# (armed in Session 16: fdir_monitor.c, fdir_step_gen.c, fdir_exec.c). The acceptance run (Session 13 section 7)
# uses REQUIRE_ARMED=1, which turns any NOT ARMED into a failure.
set -euo pipefail
shopt -s nullglob
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

CC="${CC:-gcc}"
OUT="${OUT_DIR:-$ROOT/build/capstone}"
STRICT="-Wall -Wextra -Werror -Wpedantic -Wshadow -Wconversion -std=c11"
KERNEL="${FREERTOS_KERNEL:-labs/02-rtos/FreeRTOS/FreeRTOS-Kernel}"
PORT="$KERNEL/portable/ThirdParty/GCC/Posix"
INC="-Icapstone/src -Icapstone/tests -isystem $KERNEL/include -isystem $PORT"
EXTRA=""
KFLAGS=""
if [ "${SAN:-0}" = "1" ]; then
    EXTRA="$EXTRA -g -fsanitize=address,undefined -fno-sanitize-recover=all"
    KFLAGS="-g -fsanitize=address,undefined"
fi
LINK="-pthread"
RUN_TIMEOUT="${RUN_TIMEOUT:-60}"
MIN_LINES="${MIN_LINES_CAPSTONE:-80}"
MIN_BRANCHES_FDIR="${MIN_BRANCHES_FDIR_CAPSTONE:-90}"
# Lab unit tests of the modules that moved to capstone/src (same groups as tools/run_tests.sh).
# Since Session 16 the lab 05 and 06 tests also test capstone code (fdir_monitor.c, fdir_step_gen.c);
# labs/05-fdir/fdir.c, the hand-written reference they compare against, is linked as a test source.
LAB_UNIT_TESTS=("labs/03-tmtc/main.c labs/03-tmtc/uplink_test.c"
                "labs/03-tmtc/main.c labs/03-tmtc/uplink_test.c labs/04-obdh/obdh_test.c"
                "labs/03-tmtc/main.c labs/03-tmtc/uplink_test.c labs/04-obdh/obdh_test.c labs/05-fdir/fdir.c labs/05-fdir/fdir_test.c labs/06-mbd/mbd_test.c")

fail() { echo "FAIL: capstone: $*" >&2; exit 1; }

product_srcs() { local f; for f in capstone/src/*.c; do [ "$(basename "$f")" = main.c ] || echo "$f"; done; }
support_srcs() { local f; for f in capstone/tests/*.c; do case "$(basename "$f")" in test_*) ;; *) echo "$f";; esac; done; }
# test_fault_inject.c and test_fi_back_to_back.c have their own steps in gate_test (they need two builds)
test_progs()   { local f; for f in capstone/tests/test_*.c; do case "$(basename "$f")" in test_fault_inject.c|test_fi_back_to_back.c) ;; *) echo "$f";; esac; done; }

have_kernel() { [ -f "$KERNEL/tasks.c" ] && [ -f "$PORT/port.c" ]; }
need_kernel() {
    have_kernel && return 0
    [ "${SKIP_RTOS:-0}" = "1" ] && return 1
    fail "FreeRTOS kernel not found at $KERNEL: run tools/scripts/fetch_freertos.sh (or set SKIP_RTOS=1 to skip the RTOS programs)"
}

# build_kernel <dir> <flags>: the POSIX-port kernel into <dir>/libfreertos.a
build_kernel() {
    local dir="$1" flags="$2" f; mkdir -p "$dir/k"
    for f in "$KERNEL"/list.c "$KERNEL"/queue.c "$KERNEL"/tasks.c "$KERNEL"/timers.c \
             "$KERNEL/portable/MemMang/heap_3.c" "$PORT/port.c" "$PORT/utils/wait_for_event.c"; do
        # shellcheck disable=SC2086
        $CC -w -std=gnu11 $flags -Icapstone/src -I"$KERNEL/include" -I"$PORT" -c "$f" -o "$dir/k/$(basename "${f%.c}").o" \
            || fail "build FreeRTOS kernel $f"
    done
    rm -f "$dir/libfreertos.a"
    ar rcs "$dir/libfreertos.a" "$dir"/k/*.o
}

# compile_objs <dir> <flags>: product files into <dir>/libcapstone.a, support files to <dir>/support/*.o
compile_objs() {
    local dir="$1" flags="$2" f; mkdir -p "$dir/p" "$dir/support"
    for f in $(product_srcs); do
        # shellcheck disable=SC2086
        $CC $STRICT $EXTRA $flags $INC -c "$f" -o "$dir/p/$(basename "${f%.c}").o" || fail "build $f (${flags:-nominal})"
    done
    for f in $(support_srcs); do
        # shellcheck disable=SC2086
        $CC $STRICT $EXTRA $flags $INC -c "$f" -o "$dir/support/$(basename "${f%.c}").o" || fail "build $f"
    done
    rm -f "$dir/libcapstone.a"
    if [ -n "$(product_srcs)" ]; then ar rcs "$dir/libcapstone.a" "$dir"/p/*.o; fi
}

# link_prog <out> <obj dir> <kernel dir> <flags> <sources...> [support objects are added unless NO_SUPPORT=1]
link_prog() {
    local out="$1" od="$2" kd="$3" flags="$4"; shift 4
    local sup=()
    [ "${NO_SUPPORT:-0}" = "1" ] || sup=("$od"/support/*.o)
    # shellcheck disable=SC2086
    $CC $STRICT $EXTRA $flags $INC "$@" "${sup[@]}" \
        -Wl,--start-group "$od/libcapstone.a" "$kd/libfreertos.a" -Wl,--end-group $LINK -o "$out"
}

# run_prog <bin> <marker>: bounded run; must exit 0 and print <marker>
run_prog() {
    local bin="$1" marker="$2" rc=0
    timeout "$RUN_TIMEOUT" "$bin" >"$bin.log" 2>&1 || rc=$?
    if [ $rc -eq 124 ]; then tail -n 15 "$bin.log" >&2; fail "$bin hung: killed after ${RUN_TIMEOUT}s"; fi
    if [ $rc -ne 0 ]; then tail -n 15 "$bin.log" >&2; fail "$bin returned $rc"; fi
    grep -q -- "$marker" "$bin.log" || { tail -n 15 "$bin.log" >&2; fail "$bin printed no '$marker' line (did its checks run?)"; }
}

gate_test() {
    rm -rf "$OUT/test"; mkdir -p "$OUT/test"
    echo "== capstone: fault injection isolation (SW-FI-01)"
    local t=capstone/tests/test_fault_inject.c
    # shellcheck disable=SC2086
    $CC $STRICT $EXTRA $INC "$t" -o "$OUT/test/fi_nominal" || fail "isolation check, nominal build"
    "$OUT/test/fi_nominal" | grep -q "passed (nominal build)" || fail "isolation check, nominal run"
    echo "   ok: nominal build: API absent, hook is the constant 0"
    # shellcheck disable=SC2086
    $CC $STRICT $EXTRA $INC -DFSW_TEST -c "$t" -o "$OUT/test/fi_test.o" || fail "isolation check, FSW_TEST build"
    echo "   ok: FSW_TEST build: API declared with the agreed signatures"
    printf '#include "fault_inject.h"\nvoid misuse(void);\nvoid misuse(void) { fault_inject(FI_LOW_VOLTAGE, 5500); }\n' > "$OUT/test/misuse.c"
    # shellcheck disable=SC2086
    if $CC $STRICT $INC -c "$OUT/test/misuse.c" -o "$OUT/test/misuse.o" 2>"$OUT/test/misuse.log"; then
        fail "a nominal unit calling fault_inject() compiled: the injector leaks into nominal builds"
    fi
    # shellcheck disable=SC2086
    $CC $STRICT $INC -DFSW_TEST -c "$OUT/test/misuse.c" -o "$OUT/test/misuse.o" \
        || fail "the same unit with -DFSW_TEST did not compile (the negative check proves nothing)"
    echo "   ok: calling fault_inject() fails to compile without -DFSW_TEST, compiles with it"

    if ! need_kernel; then
        echo "   SKIPPED (SKIP_RTOS=1): the capstone application and scenario tests need the FreeRTOS kernel"
        echo "capstone tests passed (isolation check only, RTOS programs SKIPPED, CC=$CC${SAN:+, sanitizers})"
        return 0
    fi

    echo "== capstone: product code, nominal and test builds (-Werror)"
    local n; n="$(product_srcs | wc -l)"
    build_kernel "$OUT/test/rtos" "$KFLAGS"
    compile_objs "$OUT/test/nominal" ""
    compile_objs "$OUT/test/fswtest" "-DFSW_TEST"
    echo "   ok: $n product file(s) build with and without FSW_TEST"

    echo "== capstone: test programs"
    local p bin ran=0
    for p in $(test_progs); do
        bin="$OUT/test/$(basename "${p%.c}")"
        link_prog "$bin" "$OUT/test/fswtest" "$OUT/test/rtos" "-DFSW_TEST" "$p" || fail "build $p"
        run_prog "$bin" "passed"
        echo "   ok: $p: $(grep -m1 "passed" "$bin.log")"; ran=$((ran + 1))
    done
    echo "== capstone: nominal application"
    NO_SUPPORT=1 link_prog "$OUT/test/capstone_app" "$OUT/test/nominal" "$OUT/test/rtos" "" capstone/src/main.c \
        || fail "link the application"
    run_prog "$OUT/test/capstone_app" "capstone: ground received"
    echo "   ok: $(grep -m1 "ground received" "$OUT/test/capstone_app.log")"
    # SW-FI-01 on the binary (Session 16): the nominal application and the nominal product archive
    # contain no injector symbol at all, while the test archive does reference it (so the check
    # can tell the two apart and is not passing because nm saw nothing).
    command -v nm >/dev/null || fail "nm not found (binutils)"
    # (nm's output is captured first: `nm | grep -q` under pipefail fails when grep exits early.)
    local fi_re='\b(fault_inject|fault_clear|fault_clear_all|fault_active)\b' nom tst
    nom="$(nm "$OUT/test/capstone_app" "$OUT/test/nominal/libcapstone.a" 2>/dev/null)" || fail "nm on the nominal build"
    tst="$(nm "$OUT/test/fswtest/libcapstone.a" 2>/dev/null)" || fail "nm on the FSW_TEST archive"
    if grep -qE "$fi_re" <<<"$nom"; then
        fail "the nominal build contains fault injection symbols: $(grep -E "$fi_re" <<<"$nom" | head -3 | tr '\n' ' ')"
    fi
    grep -qE "U fault_active" <<<"$tst" \
        || fail "the FSW_TEST archive does not reference fault_active: the hooks are missing, so the nominal check proves nothing"
    echo "   ok: nominal binary and archive have no fault_* symbol; the FSW_TEST archive references fault_active"

    # SW-FI-02 (Session 17): the scenarios with no injection, run from a nominal build and from the
    # FSW_TEST build, must downlink byte-identical captures (same packets, bytes and arrival cycles).
    echo "== capstone: injection inert when inactive (SW-FI-02, back to back)"
    local s pairs=()
    for s in SCN-01 SCN-02; do
        local lc; lc="$(tr 'A-Z-' 'a-z_' <<<"$s" | tr -d '_')" # SCN-01 -> scn01
        link_prog "$OUT/test/b2b_nominal_$lc" "$OUT/test/nominal" "$OUT/test/rtos" "" "capstone/tests/test_$lc.c" \
            || fail "build the nominal $s program"
        HARNESS_CAPTURE_OUT="$OUT/test/b2b_nominal_$lc.bin" run_prog "$OUT/test/b2b_nominal_$lc" "passed"
        HARNESS_CAPTURE_OUT="$OUT/test/b2b_fswtest_$lc.bin" run_prog "$OUT/test/test_$lc" "passed"
        pairs+=("$OUT/test/b2b_nominal_$lc.bin" "$OUT/test/b2b_fswtest_$lc.bin")
    done
    link_prog "$OUT/test/test_fi_back_to_back" "$OUT/test/fswtest" "$OUT/test/rtos" "-DFSW_TEST" \
        capstone/tests/test_fi_back_to_back.c || fail "build the back-to-back comparison"
    timeout "$RUN_TIMEOUT" "$OUT/test/test_fi_back_to_back" "${pairs[@]}" >"$OUT/test/test_fi_back_to_back.log" 2>&1 \
        || { cat "$OUT/test/test_fi_back_to_back.log" >&2; fail "SW-FI-02: nominal and FSW_TEST builds downlinked different telemetry"; }
    grep -q "passed" "$OUT/test/test_fi_back_to_back.log" || fail "back-to-back comparison printed no 'passed' line"
    echo "   ok: SCN-01 and SCN-02 downlink byte-identical telemetry from the nominal and the FSW_TEST build"

    echo "capstone tests passed ($ran test program(s) + the isolation check + back to back + the application, CC=$CC${SAN:+, sanitizers})"
}

gate_coverage() {
    local cov="$OUT/coverage"; rm -rf "$cov"; mkdir -p "$cov"
    if [ -z "$(product_srcs)" ]; then
        echo "capstone coverage: NOT ARMED - capstone/src has no product code yet (floors: lines >= ${MIN_LINES} %, FDIR branches >= ${MIN_BRANCHES_FDIR} %)"
        [ "${REQUIRE_ARMED:-0}" = "1" ] && fail "coverage gate not armed, but REQUIRE_ARMED=1 (acceptance run)"
        return 0
    fi
    [ "$CC" = gcc ] || fail "coverage needs gcc (gcov); CC=$CC"
    need_kernel || fail "coverage needs the FreeRTOS kernel (SKIP_RTOS=1 is not allowed here)"
    build_kernel "$cov/rtos" ""
    EXTRA="$EXTRA -O0 --coverage"
    compile_objs "$cov/obj" "-DFSW_TEST"
    local p bin i=0
    for p in $(test_progs); do
        bin="$cov/$(basename "${p%.c}")"
        link_prog "$bin" "$cov/obj" "$cov/rtos" "-DFSW_TEST" "$p" || fail "coverage build $p"
        run_prog "$bin" "passed"
    done
    for p in "${LAB_UNIT_TESTS[@]}"; do
        bin="$cov/lab_unit_$i"; i=$((i + 1))
        # shellcheck disable=SC2086
        NO_SUPPORT=1 link_prog "$bin" "$cov/obj" "$cov/rtos" "" $p || fail "coverage build of lab unit tests: $p"
        timeout "$RUN_TIMEOUT" "$bin" >"$bin.log" 2>&1 || { tail -n 15 "$bin.log" >&2; fail "lab unit tests failed under coverage: $p"; }
    done
    local f
    for f in $(product_srcs); do
        # run from the root so gcov can open the source (relative path in the .gcno); a file no
        # test linked has no .gcda and counts as fully missed below
        if gcov -b -c -o "$cov/obj/p" "$f" >/dev/null 2>&1 && [ -f "$(basename "$f").gcov" ]; then
            mv "$(basename "$f").gcov" "$cov/"
        fi
    done
    # gcov also writes reports for the headers those files include (task.h, portable.h): keep them
    # with the rest, out of the repository root
    local extra=(./*.gcov)
    if [ ${#extra[@]} -gt 0 ]; then mv "${extra[@]}" "$cov/"; fi
    # shellcheck disable=SC2046
    python3 -I - "$cov" "$MIN_LINES" "$MIN_BRANCHES_FDIR" "${REQUIRE_ARMED:-0}" $(product_srcs) <<'PY'
import os, re, sys
cov, min_l, min_b = sys.argv[1], float(sys.argv[2]), float(sys.argv[3])
require_armed, srcs = sys.argv[4] == "1", sys.argv[5:]
tot = hit = 0; fb = ft = 0; rows = []
fdir_srcs = [s for s in srcs if "fdir" in os.path.basename(s)]
for s in srcs:
    g = os.path.join(cov, os.path.basename(s) + ".gcov")
    l_t = l_h = b_t = b_h = 0
    if os.path.exists(g):
        for line in open(g, encoding="utf-8", errors="replace"):
            m = re.match(r"\s*([^:]+):\s*(\d+):", line)
            if m and m.group(1).strip() != "-" and m.group(2) != "0":
                l_t += 1; l_h += 0 if m.group(1).strip().startswith(("#", "=")) else 1
            b = re.match(r"branch\s+\d+ (taken (\d+)|never executed)", line)
            if b:
                b_t += 1; b_h += 1 if b.group(2) and int(b.group(2)) > 0 else 0
    else:  # never linked into any test: every line counts as missed
        l_t = sum(1 for _ in open(s, encoding="utf-8")); l_h = 0
    tot += l_t; hit += l_h
    if s in fdir_srcs: fb += b_t; ft += b_h
    rows.append("| `%s` | %d/%d (%.0f%%) | %d/%d |" % (s, l_h, l_t, 100.0 * l_h / l_t if l_t else 0.0, b_h, b_t))
lp = 100.0 * hit / tot if tot else 0.0
bp = 100.0 * ft / fb if fb else 0.0
fdir_note = ("FDIR branches %.1f%% (floor %.0f%%)" % (bp, min_b)) if fdir_srcs else \
            ("FDIR branch floor NOT ARMED: no capstone/src/*fdir*.c yet (floor %.0f%%)" % min_b)
with open(os.path.join(cov, "summary.md"), "w", encoding="utf-8") as f:
    f.write("# Capstone coverage\n\n| File | Lines | Branches taken |\n|---|---|---|\n" + "\n".join(rows) + "\n")
    f.write("\nOverall lines %.1f%% (floor %.0f%%); %s\n" % (lp, min_l, fdir_note))
print("\n".join(rows))
print("overall lines %.1f%% (floor %.0f%%); %s" % (lp, min_l, fdir_note))
bad = []
if lp < min_l: bad.append("overall line coverage %.1f%% < %.0f%%" % (lp, min_l))
if fdir_srcs and fb == 0: bad.append("no FDIR branches measured (FDIR source not linked into any test)")
elif fdir_srcs and bp < min_b: bad.append("FDIR branch coverage %.1f%% < %.0f%%" % (bp, min_b))
if not fdir_srcs and require_armed: bad.append("FDIR branch floor not armed, but REQUIRE_ARMED=1 (acceptance run)")
if bad:
    print("CAPSTONE COVERAGE GATE FAILED: " + "; ".join(bad), file=sys.stderr); sys.exit(1)
PY
}

gate_cppcheck() {
    command -v cppcheck >/dev/null || fail "cppcheck not found"
    echo "== capstone: cppcheck $(cppcheck --version | grep -o '[0-9.]*$'), nominal and FSW_TEST configurations"
    # The tree is clean, so any finding is new: --error-exitcode makes every finding fail. A
    # justified exception is an inline `// cppcheck-suppress <id>` with the reason on the same line.
    # The kernel headers, when present, let cppcheck expand the FreeRTOS macros the application uses.
    local cfg kinc=""
    if have_kernel; then kinc="-I$KERNEL/include -I$PORT"; fi
    for cfg in "" "-DFSW_TEST"; do
        # shellcheck disable=SC2086
        cppcheck --enable=warning,style,performance,portability --std=c11 --inline-suppr \
            --error-exitcode=1 --quiet $cfg -Icapstone/src -Icapstone/tests $kinc \
            --suppress=missingIncludeSystem capstone/src capstone/tests \
            || fail "cppcheck findings (${cfg:-nominal})"
    done
    echo "cppcheck clean"
}

gate_report() {
    echo "== capstone: report"
    local o=capstone/report/outline.md s
    [ -f "$o" ] || fail "$o missing"
    for s in "Introduction" "System overview" "Requirements" "Design" "Verification and validation" \
             "Scenario results" "Limitations" "Conclusion" "Appendices"; do
        grep -qiE "^#+ .*$s" "$o" || fail "$o: no section heading containing '$s'"
    done
    echo "   ok: report outline present with all sections"
    # Session 18: the report itself. Same eight sections and the appendices; every evidence file it
    # points to exists; the evidence set is complete and every scenario log shows its PASS line.
    s=capstone/report/report.md
    [ -e "$s" ] || { echo "   (no $s yet)"; return 0; }
    [ -s "$s" ] || fail "$s is empty"
    local sec
    for sec in "1. Introduction" "2. System overview" "3. Requirements" "4. Design" "5. Verification and validation" \
               "6. Scenario results" "7. Limitations" "8. Conclusion" "Appendices"; do
        grep -qE "^## $(sed 's/\./\\./g' <<<"$sec")" "$s" || fail "$s: no '## $sec' section"
    done
    local ev=capstone/report/evidence f n
    for f in $(grep -oE 'evidence/[A-Za-z0-9_.-]+\.(log|md)' "$s" | sed 's#^evidence/##' | sort -u); do
        [ -f "$ev/$f" ] || fail "$s points to $ev/$f, which does not exist"
    done
    for n in 01 02 03 04 05 06; do
        [ -f "$ev/scn$n.log" ] || fail "$ev/scn$n.log missing (bash tools/collect_evidence.sh)"
        grep -q "^SCN-$n PASS" "$ev/scn$n.log" || fail "$ev/scn$n.log has no 'SCN-$n PASS' line"
    done
    for f in coverage.md packets.md ci.md; do [ -s "$ev/$f" ] || fail "$ev/$f missing or empty"; done
    echo "   ok: report has all sections; evidence complete (6 scenario logs PASS, coverage, packets, CI)"
}

case "${1:-all}" in
    test)     gate_test ;;
    coverage) gate_coverage ;;
    cppcheck) gate_cppcheck ;;
    report)   gate_report ;;
    all)      gate_test; gate_coverage; gate_cppcheck; gate_report ;;
    *) echo "usage: $0 test|coverage|cppcheck|report|all" >&2; exit 2 ;;
esac
