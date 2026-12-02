# Session 14 - Capstone Integration, First End-to-End Slice (SCN-02)

Code: `capstone/src/` (application), `capstone/tests/` (harness, scenario scripts, tests),
`tools/capstone_gates.sh` (build, run and coverage of the FreeRTOS application). One command runs
it all locally:

```
bash tools/scripts/fetch_freertos.sh   # once: the pinned FreeRTOS kernel (V11.3.0)
bash tools/run_tests.sh                # labs + capstone, gcc; CC=clang, SAN=1 as before
```

## Why a vertical slice first

Integration risk lives in the seams between components, not inside them: each lab module already
had unit tests, but none had been called from another task, through a queue, under a scheduler.
A thin slice through every layer (uplink, command path, OBDH router, downlink, ground) exposes every
seam at once while the system is still small enough to debug. Finishing one layer at a time would
have postponed all of them to the end, when the cause of a failure is hardest to find. This session
found six such seams (below) before any FDIR or housekeeping code was added.

## What was built

```
 sim ground station        |                    flight application (capstone/src)
 (sim_link.c, host only)   |
 vUplinkTask --app_uplink_receive()--> xCommandQueue --> vCommandTask --obdh_ingest()--+
   plays a timed plan      |                                (prio 3)                    |
                           |          uplink_handle_tc(): parse, dispatch, execute,     |
                           |          Service 1 / 17 reports --> back into the router <-+
                           |                                                            |
 capture log <--radio_tx-- vDownlinkTask <-- xDownlinkQueue <-- OBDH downlink callback --+
   (asserted by tests)     |   (prio 2)
```

| Brief's module | Files in `capstone/src/` | Origin |
|---|---|---|
| ccsds | `ccsds.{c,h}`, `pus.{c,h}` | moved from lab 03 |
| tc | `tc.{c,h}`, `verify.{c,h}`, `uplink.{c,h}` | moved from lab 03 |
| obdh | `obdh.{c,h}`, `store.{c,h}` | moved from lab 04 |
| app | `app.{c,h}` (tasks, queues, mutex), `main.c`, `FreeRTOSConfig.h`, `rtos_hooks.c` | new |
| simulated link | `sim_link.{c,h}` (ground station uplink plan, downlink capture) | new |

**Moved, not copied.** `git mv` keeps history, so each function exists once. The lab directories
keep their tests, which now build against `capstone/src`. So the lab 03/04 unit tests are
the unit tests of the capstone modules, and they count toward capstone coverage.

**Tests** (`capstone/tests/`, built with `-DFSW_TEST`):

- `harness.{c,h}` reads a scenario script in the frozen format of `capstone/scenarios.md`. It runs
  the real application with the simulated ground station, then checks the decoded downlink from a
  task while the application is still running. The run is bounded twice: the harness fails with
  TIMEOUT if the script's `end` cycle is not reached, and the gate kills any program after 60 s.
- `test_scn02.c` + `scenarios/SCN-02.scn`: the frozen SCN-02 pass conditions. TM[1,1], TM[17,2] and
  TM[1,7], in that order, after cycle 3; both Service 1 reports quote the TC's packet ID and sequence
  control (stretch goal); the command executed exactly once; nothing rejected or lost.
- `test_tc_reject.c` + `scenarios/tc_reject.scn` (stretch goal, early SCN-06): a bad-CRC TC and an
  unknown TC[99,99] each give one TM[1,2] with the right failure code and do not execute; a valid
  command afterwards still works.

```
== capstone: nominal application
   ok: capstone: ground received 3 packet(s)
== capstone: test programs
   ok: capstone/tests/test_scn02.c: SCN-02 PASS (25 checks passed)
   ok: capstone/tests/test_tc_reject.c: TC-REJECT PASS (23 checks passed)
capstone tests passed (2 test program(s) + the isolation check + the application, CC=gcc)
```

Same result with clang and under ASan + UBSan. The POSIX port runs under the sanitizers, so the CI
sanitizer job no longer skips the RTOS programs.

## Seams found while wiring, and how they were resolved

| # | Mismatch | Resolution |
|---|---|---|
| 1 | The brief's command task parses, dispatches and emits the reports itself (`tc_parse`, `dispatch`, `emit_verification`, `obdh_emit`). The labs already do exactly this in `uplink_handle_tc()` behind `obdh_ingest()`, and route the reports back through the router. Following the sketch would have created a second command path that bypasses the router. | The command task only calls `obdh_ingest()` under the OBDH mutex. `obdh_emit()` does not exist; the OBDH downlink callback feeds the downlink queue. |
| 2 | The brief sizes `packet_buf` with `MAX_PKT` (64 bytes, the store slot). A legal telecommand can be up to `TC_MAX_PACKET_LEN` (256), so a 100-byte TC would arrive truncated and be rejected for a length error it did not have. | `APP_PKT_MAX = TC_MAX_PACKET_LEN`. A frame longer than that is refused at `app_uplink_receive()` and counted. |
| 3 | Lab 04's downlink callback assumed an unbounded, synchronous sink. Now it feeds a 16-slot queue drained by a lower-priority task, and a contact start drains up to 2 x 16 stored packets in one call. | The callback waits up to 100 ms on a full queue: the producer blocks, so the lower-priority downlink task can drain the queue. A packet still not queued after the wait is counted in `downlink_lost`, never dropped silently. SCN-01 and SCN-05 will exercise this path. |
| 4 | `obdh_ctx` was single-threaded in the labs. In the application it is shared by the command task, the ground station's contact changes, and later telemetry and FDIR. | One mutex (`xObdhMutex`) around every OBDH call and the counters (SW-RT-02). |
| 5 | `tools/scripts/fetch_freertos.sh` cloned the default branch, and CI's `FREERTOS_REF: V11.3.0` was read by nothing. Harmless until now, because no CI job built FreeRTOS code. | The script clones `--branch $FREERTOS_REF` and warns if an existing copy is not the pinned tag. The CI jobs that need the kernel fetch it. |
| 6 | Session 13's task table said the timer daemon takes priority 6. Lab 02's config has `configUSE_TIMERS 0`, so there is no timer task. | Corrected in `docs/12-capstone-baseline.md`: priority 6 is reserved for host-only simulation and test tasks (`APP_PRIO_SIM`). The downlink task (+2) is added to the table. |

For the PR's "one interface mismatch": #1. The integration brief and the existing modules disagreed
on where the command path lives. The fix was to delete code from the plan, not to add an adapter.

## Deviations from the brief

- **Test assertions are not in the flight `main`.** `capstone/src/main.c` is the nominal
  application: it plays one TC[17,1], prints what the ground received, and stops. Its binary is
  `build/capstone/test/capstone_app`. The assertions and `SCN-02 PASS` come from
  `capstone/tests/test_scn02.c`, built with `-DFSW_TEST`, so no test code reaches a nominal build
  (SW-FI-01's rule applied to tests).
- **The uplink task is the simulated ground station, not a flight task.** On a spacecraft the
  uplink is a radio receiver. Here `vUplinkTask` (`sim_link.c`, priority 6) plays a timed plan and
  hands frames to the application through `app_uplink_receive()`, the receiver's interface.
- **Scenarios are scripts.** SCN-02 runs from `capstone/tests/scenarios/SCN-02.scn`, in the format
  frozen in Session 13, so later scenarios are new scripts and checks, not new harness code.
  `inject` and `clear` are refused until the injector exists, so a fault scenario cannot run
  without its fault.
- **Priorities follow the Session 13 table** (command +3, downlink +2, simulation +6), not the
  brief's sketch (uplink 2, command 3, downlink 1, test control 4).

## Coverage (capstone/src, `bash tools/capstone_gates.sh coverage`)

| File | Lines | Branches taken |
|---|---|---|
| `app.c` | 58/62 (94%) | 15/30 |
| `ccsds.c` | 25/25 (100%) | 0/0 |
| `obdh.c` | 92/93 (99%) | 38/45 |
| `pus.c` | 37/37 (100%) | 0/0 |
| `rtos_hooks.c` | 0/6 (0%) | 0/0 |
| `sim_link.c` | 56/59 (95%) | 17/24 |
| `store.c` | 32/32 (100%) | 17/20 |
| `tc.c` | 54/54 (100%) | 37/48 |
| `uplink.c` | 71/75 (95%) | 37/46 |
| `verify.c` | 25/25 (100%) | 11/16 |

Overall lines 96.2% (floor 80%). The FDIR branch floor is not armed yet: there is no FDIR code
in `capstone/src` until SCN-03. `rtos_hooks.c` at 0% is expected: the hooks run only on a stack
overflow or heap exhaustion, which would abort the run. The uncovered lines are:
- in `app.c`, the two downlink-loss branches (oversized packet, queue still full after the wait;
  seam 3, which SCN-01 and SCN-05 will load) and the task-creation failure return;
- in `uplink.c`, the TC[130,1] exit-safe-mode handler and the completion-failure report. They are
  FDIR paths, tested by lab 05 but not linked into a capstone test until SCN-03.

## Evidence that the new checks can fail

`bash tools/demo_gates.sh` (new cases):

```
RED    SCN-02: command task bypasses the OBDH router                  CHECK FAILED capstone/tests/test_scn02.c:25: s_n == 3u
RED    SCN-02: completion report not sent (ack flag ignored)          CHECK FAILED capstone/tests/test_scn02.c:25: s_n == 3u
RED    SCN-02: Service 1 report quotes the wrong command              CHECK FAILED capstone/tests/test_scn02.c:46: s_dl[i].data_len >= 4u && s_dl[i].data[2] == ...
RED    SCN-02 checks silently not run                                 FAIL: capstone: .../test_scn02 printed no 'passed' line (did its checks run?)
RED    harness: ground station hangs (timeout guard)                  CHECK FAILED capstone/tests/harness.c:183: TIMEOUT: the script did not reach its end cycle
RED    harness: scenario script has no end line                       SCN-02 FAIL: capstone/tests/scenarios/SCN-02.scn:7: no `end` line: the run would have no bound
```

The first demonstration run found two weaknesses, both fixed before commit:
- **"Wrong command" went red only because of the rejection test, not SCN-02.** The fault zeroes the
  low byte of the quoted sequence control. SCN-02's TC had sequence count 0, so that byte was
  already 0x00 and the faulty report still matched. Scripted TCs now start at count 0x1A5, so
  every identity byte is non-zero and distinct.
- **"Ground station hangs" went red because the outer 60 s `timeout` killed the nominal
  application**, which ran first, not because of the harness's own guard. The gate now runs the
  test programs before the application, so the hang is reported by the harness TIMEOUT check.

Both are the Session 12 lesson again: a check that passes is not evidence until it has been seen
failing for the right reason.

## Next slice: SCN-01, nominal orbit (Session 15)

Components SCN-01 adds on top of this skeleton:
- **sampler task** (+5, 200 ms): `sample_state()` from lab 01, moved into `capstone/src`, plus the
  sample queue;
- **telemetry task** (+2, 1 s cycle): builds HK TM (the `build_hk_tm_packet()` logic still in lab 03's
  `main.c` moves to a module) and drives `obdh_tick()`;
- **OBDH packet store**: already integrated (`obdh_ingest` stores out of contact, `obdh_set_contact`
  drains). SCN-01 is its first integrated use, together with the downlink-queue wait of seam 3;
- **onboard time**: the cycle clock, plus the production time stamp that SW-OB-03 requires (new
  code: lab 04 stamps at storage only);
- **harness**: `contact off/on` already works; checks for HK sequence counts and FIFO drain order.
