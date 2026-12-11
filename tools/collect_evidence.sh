#!/usr/bin/env bash
# tools/collect_evidence.sh - regenerate the capstone evidence set (Session 18) under
# capstone/report/evidence/, from a fresh run of the gates:
#
#   scn01.log .. scn06.log   each scenario run with HARNESS_VERBOSE=1: the decoded downlink, every
#                            downlinked packet in full, the scripted uplink frames, one line per pass
#                            condition with its check count, every passing assertion, and PASS
#   coverage.md              the gcov summary of the coverage gate, the FDIR branch figure, and every
#                            branch no test takes (file, line, source), for the report's justification
#   packets.md               one TM packet (HK, SCN-02) and one TC packet (TC[17,1], SCN-02), decoded
#                            field by field from the bytes in scn02.log (tools/annotate_packets.py)
#   ci.md                    the latest green CI run on this branch and on main (needs `gh`; kept as
#                            it is, with a warning, when gh is not available)
#
#   bash tools/collect_evidence.sh            # runs `capstone_gates.sh test` and `coverage` first
#   SKIP_GATES=1 bash tools/collect_evidence.sh   # reuse build/capstone from a run just made
#
# The logs record the commit they were produced from. Run it on a clean tree and commit the result
# on its own, so the header names the commit whose code produced the evidence.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
OUT="${OUT_DIR:-$ROOT/build/capstone}"
EV=capstone/report/evidence
RUN_TIMEOUT="${RUN_TIMEOUT:-60}"
mkdir -p "$EV"

fail() { echo "FAIL: evidence: $*" >&2; exit 1; }

if [ "${SKIP_GATES:-0}" != "1" ]; then
    bash tools/capstone_gates.sh test
    bash tools/capstone_gates.sh coverage >/dev/null
fi

rev="$(git rev-parse --short HEAD)"
if [ -n "$(git status --porcelain -- capstone/src capstone/tests tools)" ]; then rev="$rev + uncommitted changes"; fi
cc="$(${CC:-gcc} --version | head -1)"

# --- scenario logs ---------------------------------------------------------------------------------
for n in 01 02 03 04 05 06; do
    bin="$OUT/test/test_scn$n"
    [ -x "$bin" ] || fail "$bin missing: run tools/capstone_gates.sh test"
    log="$EV/scn$n.log"
    {
        echo "# SCN-$n run log - evidence for capstone/report/report.md section 6"
        echo "# script:    capstone/tests/scenarios/SCN-$n.scn   checks: capstone/tests/test_scn$n.c"
        echo "# produced:  HARNESS_VERBOSE=1 $(realpath --relative-to="$ROOT" "$bin")   (tools/collect_evidence.sh)"
        echo "# code:      commit $rev, $cc, FreeRTOS POSIX port"
        echo "# reading:   'downlink log' = what the simulated ground received, in arrival order; 'raw:' = the"
        echo "#            whole packet; '  ok  <function> (n checks)' = one frozen pass condition"
        echo "#            (capstone/scenarios.md) and how many assertions it made, each listed under it."
        echo
    } >"$log"
    rc=0
    HARNESS_VERBOSE=1 timeout "$RUN_TIMEOUT" "$bin" >>"$log" 2>&1 || rc=$?
    [ $rc -eq 0 ] || fail "SCN-$n returned $rc (see $log)"
    grep -q "^SCN-$n PASS" "$log" || fail "SCN-$n printed no PASS line (see $log)"
    echo "   ok: $log: $(grep "^SCN-$n PASS" "$log")"
done

# --- coverage --------------------------------------------------------------------------------------
cov="$OUT/coverage"
[ -f "$cov/summary.md" ] || fail "$cov/summary.md missing: run tools/capstone_gates.sh coverage"
{
    echo "# Capstone coverage - evidence for capstone/report/report.md section 5"
    echo
    echo "Produced by \`tools/capstone_gates.sh coverage\` (gcc --coverage, gcov -b -c) at commit $rev:"
    echo "every capstone test program plus the lab 03-06 unit tests, over capstone/src minus main.c."
    echo "Gate floors: overall lines >= 80 %, FDIR branches (capstone/src/*fdir*.c) >= 90 %."
    echo
    sed -n '3,$p' "$cov/summary.md"
    echo
    echo "## Branches no test takes"
    echo
    echo "One row per source line with at least one branch never taken (gcov 'taken 0' or 'never"
    echo "executed'). Each is justified in the report, section 5.3."
    echo
    echo '| File | Line | Untaken / branches on the line | Source |'
    echo '|---|---|---|---|'
    for g in "$cov"/*.c.gcov; do
        f="$(basename "${g%.gcov}")"
        [ "$f" = main.c ] && continue
        awk -v F="$f" '
            /^ *[-#=0-9]+\*?: *[0-9]+:/ {
                if (n > 0 && u > 0) rows[++k] = sprintf("| `%s` | %d | %d/%d | `%s` |", F, ln, u, n, src)
                split($0, a, ":"); ln = a[2] + 0; src = $0; sub(/^[^:]*:[^:]*:/, "", src)
                gsub(/^ +| +$/, "", src); gsub(/\|/, "\\|", src); if (length(src) > 90) src = substr(src, 1, 87) "..."
                n = 0; u = 0; next }
            /^branch/ { n++; if ($0 ~ /never executed/ || $0 ~ / taken 0/) u++ }
            END { if (n > 0 && u > 0) rows[++k] = sprintf("| `%s` | %d | %d/%d | `%s` |", F, ln, u, n, src)
                  for (i = 1; i <= k; i++) print rows[i] }' "$g"
    done
} >"$EV/coverage.md"
echo "   ok: $EV/coverage.md: $(tail -n +1 "$cov/summary.md" | grep -m1 '^Overall')"

# --- packets ---------------------------------------------------------------------------------------
python3 -I tools/annotate_packets.py "$EV/scn02.log" "$rev" >"$EV/packets.md" || fail "annotate_packets.py"
echo "   ok: $EV/packets.md"

# --- CI --------------------------------------------------------------------------------------------
if command -v gh >/dev/null && gh auth status >/dev/null 2>&1; then
    branch="$(git rev-parse --abbrev-ref HEAD)"
    q='.[] | "| \(.headBranch) | `\(.headSha[0:7])` | \(.event) | \(.conclusion) | \(.createdAt) | \(.url) |"'
    {
        echo "# CI evidence - the green pipeline"
        echo
        echo "Workflow \`.github/workflows/ci.yml\`: labs with gcc, clang and sanitizers, clang-tidy, coverage"
        echo "floors, traceability (strict), the capstone gates (\`tools/capstone_gates.sh all\`) and the"
        echo "gate demonstration (\`tools/demo_gates.sh\`). Latest successful runs, queried with \`gh run list\`:"
        echo
        echo '| Branch | Commit | Trigger | Result | Started (UTC) | Run |'
        echo '|---|---|---|---|---|---|'
        for b in "$branch" main; do
            gh run list --branch "$b" --status success -L 1 --json headBranch,headSha,event,conclusion,createdAt,url -q "$q" 2>/dev/null || true
        done | awk '!seen[$0]++'
    } >"$EV/ci.md"
    echo "   ok: $EV/ci.md"
else
    echo "   WARNING: gh not available or not logged in: $EV/ci.md left as it is" >&2
fi
echo "evidence collected in $EV (commit $rev)"
