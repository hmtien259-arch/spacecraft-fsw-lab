# Session 17 - Capstone Integration, Closing the Scenarios (SCN-05, SCN-06)

Code: `capstone/src/` (application), `capstone/tests/` (harness, scenarios, unit tests). Same
commands as Sessions 14 to 16:

```
bash tools/scripts/fetch_freertos.sh   # once: the pinned FreeRTOS kernel (V11.3.0)
bash tools/run_tests.sh                # labs + capstone, gcc; CC=clang, SAN=1 as before
bash tools/capstone_gates.sh all       # tests, nm isolation, back to back, coverage, cppcheck, report
bash tools/check_traceability.sh --strict   # acceptance: nothing pending
```

## Result: integration complete

All six frozen scenarios pass under the capstone gates, the nominal build contains no injection
code, and **all 28 frozen requirements are verified** (Session 16: 19). The acceptance form of the
traceability check (`--strict`, nothing pending) passes for the first time.

| Scenario | Proves | Test program | Checks |
|---|---|---|---|
| SCN-01 | nominal orbit, store and forward | `test_scn01.c` | 167 |
| SCN-02 | command round trip and verification | `test_scn02.c` | 37 |
| SCN-03 | fault detection to safe mode and ground recovery | `test_scn03.c` | 157 |
| SCN-04 | watchdog detects a stalled task | `test_scn04.c` | 47 |
| **SCN-05** | bounded store, overwrite oldest, visible dropped count | `test_scn05.c` | 90 |
| **SCN-06** | malformed and unknown commands rejected, not executed | `test_scn06.c` | 39 |

Also run by the gate: `test_app.c` (SW-RT-01/02), `test_obdh_cmds.c` (SW-OB-06/07),
`test_tc_reject.c` (all five `FI_BAD_TC` variants), `test_fdir.c`, `test_hk_tm.c`, the SW-FI-01
isolation check and the SW-FI-02 back-to-back comparison. Every scenario run also asserts that no
shared state was touched without its mutex (SW-RT-02, below).

## SCN-05 - store overflow

**Overflow policy: overwrite oldest** (frozen in SW-OB-04). The store keeps the newest 16 packets
and counts every packet it overwrites. The count is cumulative: it is not reset by a drain or by
a ground clear. It reaches the ground in OBDH housekeeping (`hk_dropped`, APID_OBDH_HK). Why
newest wins: after a long outage the ground needs the current state of the spacecraft more than
the oldest history. The loss is not silent, because the count says exactly how much history is
missing.

Script: out of contact from cycle 0; at cycle 2 `inject FI_STORE_FULL 0`; contact at 13; end at 15.

**How FI_STORE_FULL works.** A product-side hook in the telemetry task (`fi_store_full()` in
`app.c`, `FI_ACTIVE()` pattern, so it is the constant 0 in a nominal build) tops the HK store up
to `STORE_CAP` before the cycle's HK is stored. That is the state a long outage would leave. The
filler is the **CCSDS idle packet** (APID 0x7FF, no secondary header). That is the standard fill
packet a ground station discards, so it cannot be taken for telemetry.

The numbers, all derived in `test_scn05.c` from the script. After the fill, the store receives
the HK of cycles 2..12 (11 packets) and the OBDH HK of cycles 5 and 10 (2 packets). Each of these
13 packets overwrites the oldest one, so 13 are lost: HK seq 0 and 1 and OBDH HK seq 0 (stored
before the fill), and 10 of the 13 idle packets.

```
[ 0..2] cycle 13  3 idle packets (07 FF C0 00 00 00 55)    <- oldest survivors
[ 3]    cycle 13  HK seq 2 (stamp cycle 2) ... HK seq 5
[ 7]    cycle 13  OBDH HK seq 1: hk_fill 16, hk_dropped 4   <- cycle 5, store saturated
[ 8]    cycle 13  HK seq 6 ... HK seq 10
[13]    cycle 13  OBDH HK seq 2: hk_fill 16, hk_dropped 10  <- cycle 10
[14,15] cycle 13  HK seq 11, 12                              <- the newest: never refused
[16]    cycle 13  HK seq 13, real time, after the drain
[19]    cycle 15  OBDH HK seq 3: hk_fill 0, hk_dropped 13   <- cumulative across the drain
```

| Check | Pass condition | Requirement |
|---|---|---|
| `test_scn05_bounded` | the store holds exactly 16 at the start of every cycle 3..13 (onboard counters) and OBDH HK reports fill 16; 16 packets drain; the last one drained is the HK of cycle 12 | SW-OB-04 (1) |
| `test_scn05_dropped_count` | every OBDH HK reports `hk_dropped` equal to the overwrites so far (4, 10, 13), still 13 after the drain; no event or unknown-APID loss | SW-OB-04 (2), SYS-06 |
| `test_scn05_newest_fifo` | the drain is 3 idle packets, then HK 2..12 and OBDH HK 1, 2 in production order; HK 0, 1 and OBDH HK 0 never arrive (the oldest are the ones lost: stretch goal) | SW-OB-04 (3), SYS-04 |

## SCN-06 - rejected command

Script: in contact; at cycle 3 `inject FI_BAD_TC 1`; at 4 `uplink TC 99 99 ack=0x9`; at 5
`uplink TC 17 1 ack=0x9`; end at 8.

**How FI_BAD_TC works.** The uplink is where a bad command enters a spacecraft, so this fault has
no product-side hook. The ground station is the injection point, and `make_bad_tc()`
(`harness.c`, test build only) crafts the frame: a valid TC[17,1] with the script's next
sequence count, with one thing broken. Variant 1 corrupts the CRC. Variants 2-5 (truncated,
length field, wrong APID, wrong PUS version) recompute the CRC, so the check that fires is the one
the variant is about and not the CRC check, which `tc_parse()` runs first.

```
[4]  cycle 3  TM[1,2]  18 65 C1 A5 02   bad CRC, quoting the bad command's identity
[6]  cycle 4  TM[1,2]  18 65 C1 A6 05   unknown (service, subtype)
[8]  cycle 5  TM[1,1]  18 65 C1 A7      the valid command: accepted,
[9]  cycle 5  TM[17,2]                  executed,
[10] cycle 5  TM[1,7]  18 65 C1 A7      completed
```

**The negative assertion.** A failure report alone does not prove the command was not acted on.
The harness now records the application's counters at the start of every cycle
(`harness_stats_at()`, through a new per-cycle observer of the simulated ground station). That
lets `test_scn06_not_executed` check each bad command's own cycle: `executed`, `accepted` and the
connection-test count are unchanged, `rejected` rose by exactly one, and the frame did arrive.
`demo_gates.sh` shows why this matters. A fault that counts a rejected command as executed changes
no report at all. Only a check on the counters catches it, and in SCN-06 that check is this one.

| Check | Pass condition | Requirement |
|---|---|---|
| `test_scn06_injected_frame` | the injected frame is the TC[17,1] of the scenario, identical to the valid one except for its CRC | (the fault is the one named) |
| `test_scn06_failure_reports` | exactly one TM[1,2] per bad command, quoting its identity, with code 2 (bad CRC) and 5 (unknown); nothing else on the command APID in those cycles | SW-TC-04, SYS-02 |
| `test_scn06_not_executed` | per cycle: `executed` unchanged, `rejected` +1, for both bad commands | SW-TC-04 (negative) |
| `test_scn06_valid_after` | the valid TC at 5 gets TM[1,1], TM[17,2], TM[1,7]; totals executed 1, rejected 2 | condition 3 |

Stretch goals: the well-formed unknown command is part of the frozen script (cycle 4). The other
four `FI_BAD_TC` variants run in `test_tc_reject.c`, each rejected with its own code (1, 1, 4, 3)
and none executed. Each scenario test names its requirement IDs in its header comment.

## Closing the remaining requirements

Deliverable 6 asks that every frozen requirement links to a passing test. After SCN-05 and SCN-06,
five software requirements still had none, two of them for features that did not exist yet.
They are closed here rather than deleted by change control, because each one is small and
belongs to the frozen scope.

| Requirement | What was added | Verified by |
|---|---|---|
| SW-OB-06 store clear / fill report by TC | TC[131,1] clear store (0 HK, 1 event), TC[131,2] -> TM[131,3] fill levels and cumulative drops. A clear does not change the drop count: a deliberate clear is not a loss. A bad store id is rejected at acceptance (new per-command argument check in `dispatch()`), so it is never half executed. | `test_store_clear_tc`, `test_store_fill_report_tc`, `test_obdh_cmds_store_integrated` |
| SW-OB-07 time set by TC | TC[132,1] <u32> calls `obt_set()` (which existed since Session 15) | `test_time_set_tc`, `test_obdh_cmds_time_integrated` |
| SW-RT-01 rate monotonic | the tasks are created from one table (`k_tasks`, `app.c`); `app_task_table()` reports the LIVE priorities; for every pair of periodic tasks the shorter period ranks strictly higher; aperiodic tasks carry their reason | `test_rate_monotonic_priorities` |
| SW-RT-02 queues and mutex | run-time check `must_hold_obdh()` wherever shared state is touched; inventory below (review) | `test_shared_state_under_mutex`, plus every scenario |
| SW-FI-02 inert when inactive | the gate runs SCN-01 and SCN-02 from the nominal build and from the FSW_TEST build and compares the captured downlinks byte for byte | `test_no_injection_back_to_back` |

The new commands use the mission-specific service range (131, 132), as TC[130,1] does. PUS-C has
standard services for storage (ST[15]) and time (ST[09]), but this stack implements only a small
part of their behaviour, so it does not claim to conform to them.

**SW-RT-02 review: every inter-task object and how it is protected.**

| Object | Shared by | Protection |
|---|---|---|
| `xStateQueue` (1-slot mailbox) | sampler -> telemetry | queue |
| `xFdirQueue` (1 slot) | sampler -> FDIR | queue |
| `xCommandQueue` | radio receiver -> command task | queue |
| `xDownlinkQueue` | any OBDH producer -> downlink task | queue |
| `s_obdh` (router, stores, command counters), `s_fdir`, `s_stats` | sampler/FDIR/telemetry/reporter/command, ground contact | `xObdhMutex`, checked at run time |
| `s_wd` (heartbeats), `s_downlink_sent`, the onboard time offset, the lock counters | three tasks kick, FDIR reads / downlink task / any task | critical section (a few words; the downlink task must never take the mutex, Session 16 seam 2) |
| fault slots (`fault_inject.c`, test build) | ground station -> hooks | critical section |
| `s_hk_seq`, the static packet buffers | one task each (or used only under the mutex) | not shared |

Critical sections are not mutexes, but for a single-word counter they are the stronger form of
mutual exclusion. Where they are used, the mutex is either unsafe (the downlink task) or out of
proportion to the job. This is named here for the reviewer rather than left implicit.

## Seams found while wiring, and how they were resolved

| # | Mismatch | Resolution |
|---|---|---|
| 1 | The brief overfills the store by producing `STORE_CAP + 5` HK. The frozen SCN-05 fills it by injection (`FI_STORE_FULL`) at cycle 2. | As frozen. The hook tops up with CCSDS idle packets, and the test derives every expected number from the script instead of assuming "+5". |
| 2 | The brief delivers `make_bad_tc()` next to a `fault_inject(FI_BAD_TC)` call that nothing reads. | The harness turns `inject FI_BAD_TC <v>` into one uplink of the crafted frame. No product hook, because the uplink is the entry point. Documented as a harness extension in `scenarios.md`. |
| 3 | The brief's sketch checks the executed count only at the end. A bad command and a later good one could then cancel out. | Counters recorded at the start of every cycle, so each bad command's own cycle is checked. |
| 4 | **Found by the new SW-FI-02 check:** SCN-01's downlink differed between two runs (about 1 in 10), in an HK time stamp one tick late. HK was stamped with `obt_now()` when the telemetry task got the CPU, and on the POSIX port a busy host delays that by a tick. The SCN-01 checks never saw it, because they compare stamps in cycles. | HK is stamped with the onboard time of its cycle's scheduled release (`obt_at_tick(last)`), the instant the sample it reports was scheduled. It still follows `obt_set()`. After the fix, 30 of 30 runs of both builds, in parallel under load, gave identical bytes. |
| 5 | The status report TM[131,3] (21 bytes) did not fit the 16-byte report slot sized for Service 1. | `UPLINK_MAX_TM_LEN` is 32; `build_service_report()` checks the capacity. |
| 6 | The traceability demo cases patched a "pending" row, and the `--strict` acceptance case expected RED. Neither is possible now that nothing is pending. | The cases now reopen a verified row instead, and `--strict` on the real tree is an expected GREEN (as coverage became in Session 16). |

## Evidence that the new checks can fail

`bash tools/demo_gates.sh`, new and changed cases (all as expected, exit 0):

```
RED    capstone row marked verified with no test                      check_capstone_traceability.py: FAILED
GREEN  acceptance: nothing pending (--strict, RED until S17)          (not caught)
RED    acceptance: a requirement still pending (--strict)             check_capstone_traceability.py: FAILED (strict)
RED    SCN-05: full store refuses the newest (stop on full)           CHECK FAILED capstone/tests/test_scn03.c:158: safe_hk == SCN03_EXIT - (SCN03_INJECT + 5u)
RED    SCN-05: overwrite of the oldest not counted                    OBDH-CMDS FAIL (4 of 120 checks failed)
RED    SCN-05: dropped count reset by the drain                       CHECK FAILED capstone/tests/test_scn05.c:108: be32(d + 2) == overwritten_before_obdh_hk(prod)
RED    SCN-05: FI_STORE_FULL hook not wired (injection inert)         CHECK FAILED capstone/tests/test_scn05.c:76: st.hk_store_count == STORE_CAP
RED    SCN-06: rejected command partly acted on (executed++)          CHECK FAILED capstone/tests/test_obdh_cmds.c:173: st.hk_store_dropped == 0u && st.tc_executed == 4u && st.tc_r
RED    SCN-06: CRC not checked (corrupt TC accepted)                  CHECK FAILED capstone/tests/test_scn06.c:41: n == 1u
RED    SCN-05 checks silently not run                                 FAIL: capstone: build/.../test_scn05 printed no
RED    SCN-06 checks silently not run                                 FAIL: capstone: build/.../test_scn06 printed no
RED    SW-RT-01: sampler below telemetry (not rate monotonic)         CHECK FAILED capstone/tests/test_app.c:35: t[i].priority > t[j].priority
RED    SW-RT-02: reporter reaches the OBDH without the mutex          CHECK FAILED capstone/tests/test_app.c:54: st.lock_violations == 0u
RED    SW-OB-06: store clear also wipes the loss count                OBDH-CMDS FAIL (1 of 120 checks failed)
RED    SW-OB-07: time-set TC not wired to the onboard clock           CHECK FAILED capstone/tests/test_obdh_cmds.c:180: report_at(8u, PUS_SERVICE_VERIFICATION, PUS_VER_COMPLETE_OK)
RED    SW-FI-02: test build differs with nothing injected             CHECK FAILED capstone/tests/test_hk_tm.c:143: a.bus_voltage == b.bus_voltage && a.battery_pct == b.battery_pct
```

The label names the requirement a case is about. The test that catches it first is often a different
one, because the gate stops at the first failing program, in alphabetical order. The
partial-execution fault is caught by `test_obdh_cmds.c` (its rejected bad-store-id command also
counts as executed) before `test_scn06.c` runs. The stop-on-full store is caught by SCN-03, whose
HK store also overflows. The FSW_TEST-only voltage change is caught by `test_hk_tm.c`'s profile
check before the back-to-back step. Before `test_obdh_cmds.c` existed, the same partial-execution fault
was caught by `test_scn06.c:80`, the per-cycle `executed` check. The two acceptance cases that are now GREEN show that both acceptance forms pass on the
real tree.

## Coverage against the Session 13 targets (for Session 18)

| Area | Lines | Branches | Session 13 target |
|---|---|---|---|
| all of `capstone/src` | 98.4 % | - | lines >= 80 %: **met** |
| FDIR (`fdir_monitor.c`, `fdir_step_gen.c`, `fdir_exec.c`) | 302/303 | 117/125 = **93.6 %** | branches >= 90 %: **met** |
| TM/TC (`ccsds`, `pus`, `tc`, `verify`, `uplink`, `hk_tm`) | 258/258 = 100 % | 123/158 = **77.8 %** | no branch target (lines only): met |
| OBDH (`obdh.c`, `store.c`) | 145/145 = 100 % | 60/69 = 87.0 % | lines: met |
| application (`app.c`, `sim_link.c`) | 239/248 | 66/100 | lines: met |

The untaken FDIR branches are the effect-buffer overflow paths (Session 16). The untaken TM/TC
branches are almost all defensive argument guards (`NULL` pointers, an oversized packet, an
out-of-range report subtype) and the individual terms of the primary-header check in
`tc_parse()` (version, type, secondary header flag, sequence flags: only some reached). Session 18
can close the header terms with four crafted frames (the `FI_BAD_TC` mechanism already builds
them). The guards need either unit calls with bad arguments or a recorded decision that they are
unreachable from the stack. `rtos_hooks.c` (0/6) holds the FreeRTOS failure hooks (stack overflow,
malloc failure), which no passing run reaches.

## Between-session tasks

- **PR:** confirms the six-scenario suite is green, with the CI run link.
- **Coverage pass:** the table above.
- **Report:** the scenario-results paragraph is in `capstone/report/outline.md`, section 6.
