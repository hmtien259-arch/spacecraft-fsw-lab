# Session 16 - Capstone Integration, Fault to Safe Mode (SCN-03)

Code: `capstone/src/` (application, FDIR), `capstone/tests/` (injector, scenarios, unit tests).
Same commands as Sessions 14 and 15:

```
bash tools/scripts/fetch_freertos.sh   # once: the pinned FreeRTOS kernel (V11.3.0)
bash tools/run_tests.sh                # labs + capstone, gcc; CC=clang, SAN=1 as before
bash tools/capstone_gates.sh all       # capstone: tests + nm isolation check, coverage, cppcheck, report
```

## What this slice adds

Session 15 produced and stored housekeeping. This session adds fault management on the same
backbone: a fault comes in only through the test-only injector, the FDIR task detects and
recovers, SAFE is entered on board with no ground involved, every transition is reported as a
Service 5 event, and only the ground leaves SAFE.

```
 harness: inject FI_LOW_VOLTAGE 5500 (FSW_TEST build only)
        |
 vSamplerTask (+5) sensors_read() -- FI hook: bus voltage forced -- 5 samples per cycle
        | first sample of each cycle: xFdirQueue (1-slot mailbox)
        v
 vFdirTask (+4) watchdog_check() + monitors (power, thermal, battery) -> fdir_evaluate()
        |        -> fdir_step_gen()  (generated from labs/06-mbd/fdir_model.txt)
        |        -> fdir_exec: effects in order: EVENT -> Service 5 packet, RECOVER -> rung 1/2/3,
        |                      ENTER_SAFE -> mode SAFE (the mode IS the FDIR state)
        v
 obdh_ingest(APID_EVENT) -> in contact: downlink | out of contact: event store (drained FIRST)
 vTelemetryTask (+2) HK mode byte = fdir_exec_mode(), read under xObdhMutex
 ground: TC[130,1] -> command task -> obdh_ingest() -> uplink.exit_safe_hook -> fdir_exec_exit_safe()
```

| Brief's component | Where it is | Origin |
|---|---|---|
| fault injector, low voltage first | `capstone/tests/fault_inject.{c,h}`, hook in `sensors_read()`, harness `inject` / `clear` | new (header frozen in Session 13) |
| power, thermal and battery monitors | `capstone/src/fdir_monitor.{c,h}` | split out of lab 05's `fdir.c` |
| watchdog | `watchdog_check()` in `fdir_monitor.c`; heartbeats from sampler, telemetry and reporter (`app.c`) | lab 05 |
| persistence filter | in the generated step, `FDIR_CONFIRM_CYCLES` = 2 | lab 06 model |
| FDIR state machine | `capstone/src/fdir_step_gen.{c,h}`, generated; `labs/06-mbd/generate.py` now writes here | lab 06 |
| recovery ladder, SAFE entry, events | `capstone/src/fdir_exec.{c,h}` (executes the step's effects) | new |
| FDIR/monitor task | `vFdirTask` in `app.c`, priority +4 | new |
| Service 5 events, event store, event-first drain | `obdh_ingest()`, `obdh_set_contact()` | lab 04, unchanged |
| exit from SAFE | TC[130,1] in `uplink.c`, wired to the FDIR by `fdir_exec_init()` | lab 05 handler, new wiring |

## SCN-03 result

`capstone/tests/test_scn03.c` + `scenarios/SCN-03.scn`: out of contact from cycle 0; at cycle 5 the
bus voltage is forced to 5.5 V (below V_FAULT = 6.0 V); contact at 15; TC[130,1] at 16; the fault is
cleared at 20; end at 26. The run gives this event timeline, on board (stamp) and on the ground:

| Cycle (stamp) | Event | Severity, TM[5,x] | Downlinked at |
|---|---|---|---|
| 5 | (first faulty reading, held back by the persistence filter) | - | - |
| 6 | EVT_FAULT, source POWER | MEDIUM, TM[5,3] | 15 (stored) |
| 7, 8, 9 | EVT_RECOVERY_ACTION, rung 1 retry, 2 device reset, 3 switch to redundant | INFO, TM[5,1] | 15 (stored) |
| 10 | EVT_SAFE_ENTER, HK mode SAFE from this cycle | HIGH, TM[5,4] | 15 (stored) |
| 15 | contact: the 5 stored events drain **before** the stored HK | | |
| 16 | TC[130,1]: TM[1,1], EVT_SAFE_EXIT, TM[1,7]; HK mode NOMINAL | INFO, TM[5,1] | 16 |
| 17 | fault still present: one filtered reading | - | - |
| 18, 19 | EVT_FAULT, then EVT_RECOVERY_ACTION rung 1 | | 18, 19 |
| 20 | fault cleared: EVT_RECOVERED, back to NOMINAL | LOW, TM[5,2] | 20 |

| Check | Pass condition | Requirement |
|---|---|---|
| `test_scn03_event_sequence` | exactly these 9 events, in this order, at these stamps, with these subtypes | SW-FD-04 |
| `test_scn03_persistence` | no action on cycle 5 or 17; `fdir_filtered` = 2, `fdir_faults` = 2 | SW-FD-05 |
| `test_scn03_recovery_ladder` | one action per cycle, rungs 1, 2, 3 in order, SAFE after the 3rd | SW-FD-03, SYS-05 |
| `test_scn03_safe_entry` | HK mode is SAFE in every cycle 10-15 and NOMINAL before; reached with no telecommand | SYS-01 |
| `test_event_before_hk` | on the pass every stored event is downlinked before any stored HK | SW-OB-05 |
| `test_scn03_ground_exit` | TC[130,1] gives TM[1,1] and TM[1,7] at cycle 16, EVT_SAFE_EXIT, HK mode NOMINAL from 16 | SW-FD-03 |
| `test_scn03_redetect_and_recover` | the fault, still there, is detected again at 18 and recovers at 20 | condition 6 |
| `test_scn03_no_event_loss` | 9 events emitted and none lost (`fdir_event_lost`, event store drops and downlink losses all 0); 4 recovery actions executed | SYS-06 |

`capstone/tests/test_fdir.c` adds the unit-level cases the scenario does not reach: every monitor
threshold (`test_monitor_classification`), a stalled and a resumed heartbeat (`test_watchdog_stall`),
the full ladder to SAFE and TC[130,1] through `obdh_ingest()` (`test_escalate_safe`), one event per
transition including WARN -> MONITORING and storage out of contact (`test_event_per_transition`),
and isolated versus consecutive faults (`test_persistence_filter`).

**SCN-04 (stretch) also passes.** `FI_TASK_STALL` suppresses the sampler's heartbeat from cycle 5
to 12 while the task keeps running. The FAULT is confirmed at 7 with source WATCHDOG and task
mask 0x01 (sampler), the ladder runs at 8, 9 and 10, and SAFE is entered at 11, before the heartbeat
resumes. The vehicle then stays in SAFE: the watchdog fault is gone, but SAFE is left only by TC.

```
== capstone: test programs
   ok: capstone/tests/test_fdir.c: FDIR unit tests PASS (77 checks passed)
   ok: capstone/tests/test_hk_tm.c: HK-TM unit tests PASS (91 checks passed)
   ok: capstone/tests/test_scn01.c: SCN-01 PASS (166 checks passed)
   ok: capstone/tests/test_scn02.c: SCN-02 PASS (36 checks passed)
   ok: capstone/tests/test_scn03.c: SCN-03 PASS (156 checks passed)
   ok: capstone/tests/test_scn04.c: SCN-04 PASS (46 checks passed)
   ok: capstone/tests/test_tc_reject.c: TC-REJECT PASS (23 checks passed)
== capstone: nominal application
   ok: capstone: ground received 12 packet(s)
   ok: nominal binary and archive have no fault_* symbol; the FSW_TEST archive references fault_active
```

Same with clang and under ASan + UBSan; cppcheck clean in both configurations. SCN-01 and SCN-02
are unchanged and still green. SCN-03 passed 100 of 100 runs while other builds loaded the host.

## Seams found while wiring, and how they were resolved

| # | Mismatch | Resolution |
|---|---|---|
| 1 | The Session 13 task table releases FDIR by **each sample** (5 per cycle). The frozen SCN-03 pass conditions count in **cycles**: confirmed at 6, one action per cycle at 7, 8, 9, SAFE at 10, back to NOMINAL at 20. At 5 Hz the whole ladder fits inside one cycle, and after the ground exit at 16 the still-present fault would put the vehicle back in SAFE at about cycle 17, so condition 6 could never hold. | FDIR runs once per HK cycle, released by the cycle's **first** sample (`xFdirQueue`, a 1-slot mailbox). The data-dependency argument for sampler-above-FDIR still holds. Task table updated in `docs/12-capstone-baseline.md`. |
| 2 | The first SCN-03 run downlinked 1 packet and hung. On contact the drain puts 21 packets (5 events + 16 HK) into a 16-slot downlink queue. The producer, holding `xObdhMutex`, blocked on the full queue, while the downlink task waited for the same mutex to update its counter: a deadlock. | The downlink task never takes `xObdhMutex`. It only moves packets from the queue to the radio, and its own counter is protected by a critical section. A producer blocked on the full queue now always makes progress. |
| 3 | SCN-03 was flaky: sometimes the re-detection came at 17 instead of 18, all stamps one tick late. Each task anchored `vTaskDelayUntil()` to the tick at which it first ran, and on the POSIX port start-up can take more than one tick. The sampler and FDIR then ran one tick behind the ground station, so TC[130,1] could execute before that cycle's FDIR step. | All periodic tasks and the simulated ground station anchor to `APP_EPOCH` (tick 0). Verified with 100 back-to-back runs under load. |
| 4 | Teacher's Session 15 point: the sampler wrote the vehicle mode in `s_mode`, and from now on the FDIR changes it. Two writers and an unprotected shared variable. | `s_mode` is removed. The mode **is** the FDIR state: `fdir_exec_mode()` returns SAFE exactly when the generated step is in SAFE. The state changes only inside `fdir_exec_cycle()` (FDIR task) and `fdir_exec_exit_safe()` (TC[130,1], command task inside `obdh_ingest()`), both called with `xObdhMutex` held. The telemetry task reads it under the same mutex. One owner, one lock, no copy to go stale. |
| 5 | The watchdog checks once per cycle, so every monitored task must kick at least once per cycle. The reporter ran every 5 cycles (Session 15, seam 5). | The reporter task runs every cycle and kicks. It still builds OBDH HK only every 5 cycles (`APP_OBDH_HK_EVERY_CYCLES`), so the store budget of Session 15 is unchanged. The first FDIR release only initialises the heartbeats, so tasks that have not yet run their first cycle are not reported as stalled. |
| 6 | The brief exits SAFE with TC[8,1]. The frozen requirement SW-FD-03 and scenario SCN-03 say TC[130,1], the lab 05 private-service command that `uplink.c` already dispatches. | TC[130,1], as frozen. Changing it would mean a requirement change after the baseline. |
| 7 | Lab 06 generated its step into `labs/06-mbd/`, and the monitors lived inside lab 05's hand-written `fdir.c`, together with a second, hand-written state machine. | The monitors, the watchdog and the shared constants move to `capstone/src/fdir_monitor.{c,h}`. `generate.py` writes `fdir_step_gen.{c,h}` into `capstone/src/`. The **generated** step is the flight code. Lab 05 keeps its hand-written step as the reference that lab 06's back-to-back test compares against. `generate.py --check` still guards against hand edits. |
| 8 | Out of contact for 15 cycles, SCN-03 stores 15 HK + 3 OBDH HK = 18 packets in the 16-slot HK store. 15 cycles is more than the 13-cycle budget worked out in Session 15. | Allowed by the frozen scenario: the oldest two (HK seq 0, OBDH HK seq 0) are overwritten and counted in OBDH HK. The **event** store is separate and loses nothing (5 events), which is the point of SW-OB-05. SCN-05 tests overflow on purpose. |
| 9 | cppcheck flagged the generated `fdir_gen_ctx_same()` (`bitwiseOnBoolean`): it ANDs comparisons with `&`, which lab 06 chose so that coverage shows no branch per field. | The generator now XORs every field and compares the OR of the results with 0 once. Still branch free, nothing to suppress. Fixed in `generate.py`, then regenerated, never hand edited. |
| 10 | After the split, lab 05's `fdir.c` dropped under its 95 % branch floor (92.5 %). The monitors' 54 fully covered branches went to `fdir_monitor.c`, and the remaining denominator exposed one untested path: `fault_streak` saturating at 255. | New check in `labs/05-fdir/fdir_test.c`. A streak at 255 plus one more FAULT is confirmed (a wrap to 0 would hold it back). The floor was not lowered. |

## Deviations from the brief

- **FDIR rate**: once per HK cycle, not per sample (seam 1). Detection latency is up to one cycle
  plus the persistence cycle, so SAFE comes 5 cycles after the first faulty reading.
- **Exit command**: TC[130,1], not TC[8,1] (seam 6).
- **Recovery actions are simulated.** The step requests rung 1, 2 or 3. `fdir_exec` records it
  (`last_action`, `n_recoveries`) and reports it in the event's `action` byte. There is no
  device to reset or redundant unit to switch to. This is listed in the report's limitations.
- **Event payload, 12 bytes**: obt u32 | event id u16 | state | attempts | worst | source mask |
  task mask | action. The onboard time comes first, as in HK (Session 15: the PUS header has no
  time field). Lab 05's 7-byte payload stays in the lab.
- **No FDIR housekeeping packet (APID_FDIR_HK) yet.** The ground sees the FDIR state through the
  HK mode byte and the events. The counters (`fdir_faults`, `fdir_filtered`, `fdir_safe_entries`)
  are in `app_get_stats()` for the tests only.

## Fault injection stays out of the flight build (SW-FI-01)

`fault_inject.c` is compiled only into the test archive. In the nominal build, `FI_ACTIVE(id, &p)`
is the constant 0 (`fault_inject.h`), so the hook in `sensors_read()` and the stall hook in
`kick()` fold away, and the harness refuses `inject` / `clear` at load time. `capstone_gates.sh
test` checks this with `nm`. The nominal application binary and the nominal `libcapstone.a` contain
no `fault_*` symbol. The `FSW_TEST` archive must reference `fault_active` (so the check itself is
not vacuous). `demo_gates.sh` shows it going red when the guard is forced open.

## Evidence that the new checks can fail

`bash tools/demo_gates.sh`: the new cases. Two faults live only in the integration and are
caught only by a scenario's downlink: the event drain order (SCN-03) and the watchdog result
dropped by the FDIR task (SCN-04). Three are caught first by `test_fdir.c`, which runs before the
scenarios: the persistence filter, the TC[130,1] wiring and the mode mapping. SCN-03 asserts the
same conditions again, end to end.

```
GREEN  acceptance: coverage gate armed (RED until Session 16)         (not caught)
RED    capstone FDIR code added with no test (branch floor)           CAPSTONE COVERAGE GATE FAILED: FDIR branch coverage 88.7% < 90%
RED    SCN-03: stored events drained after the stored HK              CHECK FAILED capstone/tests/test_scn03.c:181: last_ev < first_hk
RED    SCN-03: persistence filter off by one (acts on 1 cycle)        CHECK FAILED capstone/tests/test_fdir.c:125: cycle_v(5.5f) == FDIR_GEN_STATE_NOMINAL
RED    SCN-03: TC[130,1] not wired to the FDIR (no ground exit)       CHECK FAILED capstone/tests/test_fdir.c:146: s_x.gen.state == FDIR_GEN_STATE_NOMINAL && s_obdh.uplink.executed
RED    SCN-03: HK mode not driven by the FDIR state                   CHECK FAILED capstone/tests/test_fdir.c:131: cycle_v(5.5f) == FDIR_GEN_STATE_SAFE && fdir_exec_mode(&s_x) == M
RED    SCN-04: watchdog result not passed to the FDIR                 CHECK FAILED capstone/tests/test_scn04.c:72: s_nev == 5u && s_ev[4].cycle < SCN04_RESUME
RED    SCN-03 checks silently not run                                 FAIL: capstone: build/.../test_scn03 printed no
RED    SCN-04 checks silently not run                                 FAIL: capstone: build/.../test_scn04 printed no
```

The coverage gate's acceptance form (`REQUIRE_ARMED=1`) was RED until this session, because the
FDIR floor had nothing to measure. It is now armed and passes, so that case is expected GREEN. The
new RED case shows the armed floor biting: an FDIR guard with 8 untested conditions brings FDIR
branch coverage to 88.7 %. Switching off capstone FDIR unit tests is not enough to trip it,
because lab 05 and lab 06's back-to-back tests, part of the same coverage run, exercise the same
files. (Unchanged from earlier sessions: the clang-tidy case goes red locally only because clang-tidy is
not installed. CI runs it.)

## Coverage (capstone/src)

| File | Lines | Branches taken |
|---|---|---|
| `app.c` | 149/155 (96%) | 36/62 |
| `fdir_exec.c` | 62/62 (100%) | 13/17 |
| `fdir_monitor.c` | 64/64 (100%) | 54/54 |
| `fdir_step_gen.c` | 176/177 (99%) | 50/54 |
| `obdh.c` | 93/93 (100%) | 40/45 |
| `sensors.c` | 14/14 (100%) | 2/2 |
| others | unchanged from Session 15 | |

Overall lines 98.2 % (floor 80 %). The **FDIR branch floor is now armed**: 93.6 % over
`fdir_monitor.c`, `fdir_step_gen.c` and `fdir_exec.c` (floor 90 %). The untaken FDIR branches are
the effect-buffer overflow paths. The step never requests more than its buffer holds, and that
is the reason the buffer has that size.

## Traceability

19 of 28 requirements verified (Session 15: 11). New: SYS-01 (SCN-01 and SCN-03 pass), SYS-05
(SCN-03 and SCN-04 pass), SW-FD-01..05, SW-OB-05. SYS-06 has SCN-03 and SCN-04 evidence but stays
pending until SCN-05 passes. Still pending: SYS-02, SYS-04, SYS-06, SW-RT-01, SW-RT-02, SW-OB-04,
SW-OB-06, SW-OB-07, SW-FI-02.

## Between-session tasks

**Escalation threshold and persistence count (for the PR).** A fault must be seen on
**2 consecutive** FDIR cycles (`FDIR_CONFIRM_CYCLES` = 2) before it is confirmed. A single bad
reading is counted as filtered and nothing else happens. After confirmation the FDIR makes
**3 recovery attempts**, one per cycle (`FDIR_MAX_ATTEMPTS` = 3: retry, device reset, switch to
redundant). If the fault is still there on the next cycle, it enters SAFE. From the first faulty
reading to SAFE is therefore 5 cycles: 5 s in flight, 100 ms in the tests. The nominal build
contains no injection code, checked by `nm` in the capstone gate.

**Why safe-mode exit is operator controlled.** SAFE is entered because the on-board FDIR has
already tried everything it can and failed. Software that could not fix the fault should not
also decide that it is fixed. A reading that looks nominal may be the same failing sensor, or a
fault that comes and goes. If the vehicle left SAFE on its own, it could cycle in and out of SAFE
with no one watching. The ground has what the spacecraft lacks: the downlinked event history,
other data sources and time to diagnose. So TC[130,1] is a deliberate decision, made in contact,
and SCN-03 shows the FDIR detecting the fault again at once if the decision was premature.

**Remaining scenarios and what already covers them.**

| Scenario | Status | Already covered |
|---|---|---|
| SCN-04 watchdog | **passing** (this session, stretch) | - |
| SCN-05 store overflow | not run | Partly: the store's oldest-overwrite policy and drop counter are unit tested in lab 04, and SCN-03 already overflows the HK store by 2 and shows the drop count in OBDH HK (seam 8). Missing: the `FI_STORE_FULL` injector driven from a scenario, and the dropped count asserted on the downlink (SW-OB-04, SYS-04, SYS-06). |
| SCN-06 rejected command | not run | Partly: `test_tc_reject.c` sends malformed and unknown telecommands through the integrated command path and asserts TM[1,2] and no execution (SW-TC-04 is verified). Missing: the scenario script with the `FI_BAD_TC` injector (SYS-02). |
