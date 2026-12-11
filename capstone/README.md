# Capstone - Mini Flight Software Stack

One FreeRTOS application (POSIX port) that integrates the lab components: it samples spacecraft
state, produces and stores telemetry, accepts and verifies telecommands, and manages faults
under one scheduler and one OBDH data flow.

**Status: Session 17, integration complete.** Scope frozen in Session 13. The application wires the
lab 03-06 modules (moved here) under FreeRTOS. All six frozen scenarios pass end to end in CI:
SCN-02 command round trip (Session 14), SCN-01 nominal orbit (Session 15), SCN-03 fault to safe
mode and SCN-04 watchdog (Session 16), SCN-05 store overflow and SCN-06 rejected command
(Session 17). **28 of 28 requirements verified**; `check_traceability.sh --strict` passes. Next:
coverage gaps, report and defense (Session 18). Notes: `docs/13-capstone-integration.md`,
`docs/14-capstone-scn01.md`, `docs/15-capstone-scn03.md`, `docs/16-capstone-scn0506.md`.

| File | What it is |
|---|---|
| `requirements.md` | the frozen SYS / SW / OBDH / fault-injection requirements (28, stable IDs) and the change-control rule |
| `scenarios.md` | the six end-to-end scenarios with detailed pass conditions, and the scenario script format |
| `traceability.md` | living requirement-to-implementation-to-test table (every ID, status `pending` / `verified`) |
| `tests/fault_inject.h` | the test-build-only fault injection interface (`-DFSW_TEST`) and product-side hook |
| `tests/fault_inject.c` | the injector (per-fault slots, compiled only into the `FSW_TEST` test archive) |
| `tests/test_fault_inject.c` | SW-FI-01 isolation check |
| `report/outline.md` | report structure with a sketch of each section |
| `report/proposal.md` | the Session 12 proposal this capstone started from |
| `src/` | the application: `app.c` (tasks, queues, mutex), `main.c`, the moved modules (`ccsds`, `pus`, `tc`, `verify`, `uplink`, `obdh`, `store`, `hk_state.h`), `obtime.c` (onboard clock), `sensors.c` (simulated sensors), `hk_tm.c` (HK packet), `fdir_monitor.c` (monitors, watchdog), `fdir_step_gen.c` (FDIR step, generated from `labs/06-mbd/fdir_model.txt`: do not edit), `fdir_exec.c` (runs the step's effects: events, recovery, mode), `sim_link.c` (simulated RF link and ground station) |
| `tests/harness.c` | scenario script reader and bounded runner |
| `tests/scenarios/*.scn` | scenario scripts (`SCN-01.scn` to `SCN-06.scn`, `tc_reject.scn`, `obdh_cmds.scn`) |
| `tests/test_scn01.c` to `tests/test_scn06.c`, `tests/test_tc_reject.c` | the six frozen scenarios and the integrated rejection test (all `FI_BAD_TC` variants) |
| `tests/test_app.c`, `tests/test_obdh_cmds.c` | task set and mutex discipline (SW-RT-01/02); store and time telecommands (SW-OB-06/07) |
| `tests/test_fi_back_to_back.c` | SW-FI-02: nominal and test builds downlink identical bytes (run by the gate) |
| `tests/test_fdir.c` | unit-level tests of the monitors, watchdog, recovery ladder, events and persistence filter |
| `tests/test_hk_tm.c` | unit-level tests of the HK packet, sequence wrap, routing table, sensors, onboard clock |

## Gates

```
bash tools/scripts/fetch_freertos.sh        # once: the pinned FreeRTOS kernel
bash tools/run_tests.sh                     # labs + capstone build and tests (-Werror, gcc; CC=clang, SAN=1)
bash tools/check_traceability.sh            # lab and capstone traceability
bash tools/check_traceability.sh --strict   # acceptance: nothing pending
bash tools/capstone_gates.sh all            # capstone tests, coverage, cppcheck, report
bash tools/demo_gates.sh                    # proves each gate goes red on an injected fault
```

Build conventions, which gates block a merge, and what is simulated, tested, reviewed or left to
hardware: `docs/12-capstone-baseline.md`.
