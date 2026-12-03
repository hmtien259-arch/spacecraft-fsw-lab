# Capstone - Mini Flight Software Stack

One FreeRTOS application (POSIX port) that integrates the lab components: it samples spacecraft
state, produces and stores telemetry, accepts and verifies telecommands, and manages faults
under one scheduler and one OBDH data flow.

**Status: Session 16, four scenarios running.** Scope frozen in Session 13. The application wires the
lab 03-06 modules (moved here) under FreeRTOS. SCN-02, the command round trip (Session 14), SCN-01,
the nominal orbit with store-and-forward (Session 15), and SCN-03, fault to safe mode and ground
recovery, with SCN-04, the watchdog (Session 16), pass end to end in CI; 19 of 28 requirements
verified. Next: SCN-05 and SCN-06. Notes: `docs/13-capstone-integration.md`,
`docs/14-capstone-scn01.md`, `docs/15-capstone-scn03.md`.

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
| `tests/scenarios/*.scn` | scenario scripts (`SCN-01.scn` to `SCN-04.scn`, `tc_reject.scn`) |
| `tests/test_scn01.c` to `tests/test_scn04.c`, `tests/test_tc_reject.c` | SCN-01 to SCN-04 and the integrated rejection test |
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
