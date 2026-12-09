# Capstone requirement-to-test traceability (living table)

Every requirement ID in `requirements.md` has exactly one row here. The table is updated in the
same pull request as the code and tests it describes. **A requirement with no test is incomplete,
not merely untested.**

Columns, as read by `tools/check_traceability.sh` (it finds them by header name, so keep the
headers):

- **Implemented by**: the capstone function(s) or component(s). At the baseline this is the
  planned component and the lab code it comes from.
- **Verified by**: backticked names of tests in `capstone/tests/`. The check accepts a name only
  if it is defined in a capstone test source **and called** (the Session 12 rule). Write "-"
  while there is none.
- **Scenario**: SCN IDs from `scenarios.md`. The check fails on an ID that does not exist there.
- **Status**: `pending` (no test yet, allowed during the build sessions) or `verified` (at least
  one test listed in Verified by passes). The check fails on `verified` with no test. In
  `--strict` mode, the acceptance gate, it also fails on any `pending` row.
- **Planned tests**: notes for whoever writes the tests. The check ignores this column.

| Requirement | Implemented by | Verified by | Scenario | Status | Planned tests |
|---|---|---|---|---|---|
| SYS-01 | whole application: task set under one scheduler, no ground dependency; FDIR task decides SAFE on board (`app.c`, `fdir_exec.c`) | `test_scn01_hk_per_cycle`, `test_scn03_safe_entry` | SCN-01, SCN-03 | verified | SCN-01 runs with no TC uplinked; in SCN-03 detection, recovery and SAFE entry happen out of contact, with no ground action |
| SYS-02 | `tc_parse()`, `obdh_pack_tm()` / HK packet builder (labs 03, 04) | - | SCN-02, SCN-06 | pending | scenario evidence only |
| SYS-03 | telemetry task (`app.c`), one HK per cycle from the sampler's latest sample; `hk_tm_build()` | `test_scn01_hk_per_cycle` | SCN-01 | verified | |
| SYS-04 | OBDH store-and-forward: `obdh_ingest()` stores out of contact, `obdh_set_contact()` drains (`capstone/src/obdh.c`) | `test_scn01_stored_not_live`, `test_store_forward_order` | SCN-01, SCN-05 | pending | SCN-01 passes; SCN-05 (overflow) still to run |
| SYS-05 | FDIR task (`app.c`): monitors and watchdog (`fdir_monitor.c`), generated step (`fdir_step_gen.c`) executed by `fdir_exec_cycle()` | `test_scn03_recovery_ladder`, `test_scn04_fdir_response` | SCN-03, SCN-04 | verified | |
| SYS-06 | FDIR events (`fdir_exec.c`, Service 5) through `obdh_ingest()` into the OBDH event store | `test_scn03_no_event_loss`, `test_scn04_watchdog_fault` | SCN-03, SCN-04, SCN-05 | pending | SCN-03 and SCN-04 pass; SCN-05 (overflow) still to run |
| SW-RT-01 | task table / priorities in the application start-up (lab 02) | - | - | pending | test_rate_monotonic_priorities |
| SW-RT-02 | queues between sampler, telemetry, TC and FDIR tasks; state mutex (lab 02) | - | - | pending | test_shared_state_under_mutex, plus review |
| SW-TM-01 | `hk_tm_build()` (`capstone/src/hk_tm.c`, over `obdh_pack_tm()` and the lab 03 payload serializer) | `test_hk_packet_header`, `test_scn01_hk_per_cycle` | SCN-01 | verified | |
| SW-TM-02 | per-APID sequence counters: `hk_tm_build()` (APID_HK), `obdh_build_hk()` (APID_OBDH_HK), `uplink_ctx` (command APID), `fdir_exec` (APID_EVENT) | `test_seq_wrap_per_apid`, `test_scn01_seq_no_gap` | - | verified | |
| SW-TC-01 | `dispatch()` / `cmd_find()` in `capstone/src/uplink.c`, reached through `obdh_ingest()` from the command task | `test_scn02_round_trip`, `test_reject_unknown` | - | verified | |
| SW-TC-02 | Service 17 handler in `uplink_handle_tc()` (`capstone/src/uplink.c`), `build_conn_test_report()` (`verify.c`); command task, OBDH router, downlink task (`app.c`) | `test_scn02_round_trip` | SCN-02 | verified | |
| SW-TC-03 | `build_verification()` (`capstone/src/verify.c`), ack-flag handling in `uplink_handle_tc()` | `test_scn02_round_trip`, `test_scn02_report_identity` | SCN-02 | verified | |
| SW-TC-04 | `tc_parse()` (`capstone/src/tc.c`), `dispatch()` (`uplink.c`): rejection before execution | `test_reject_malformed`, `test_reject_unknown`, `test_reject_not_executed` | SCN-06 | verified | integrated test via `uplink_raw`; SCN-06 itself (with FI_BAD_TC) still to run |
| SW-FD-01 | `monitor_power()`, `monitor_thermal()`, `monitor_battery()`, `fdir_evaluate()` (`capstone/src/fdir_monitor.c`) | `test_monitor_classification` | - | verified | |
| SW-FD-02 | `watchdog_check()` (`capstone/src/fdir_monitor.c`), heartbeats kicked by the sampler, telemetry and reporter tasks (`app.c`) | `test_watchdog_stall`, `test_scn04_watchdog_fault` | SCN-04 | verified | |
| SW-FD-03 | `fdir_step_gen()`, generated from the lab 06 model into `capstone/src/fdir_step_gen.c`; effects executed by `fdir_exec_cycle()`; exit by TC[130,1] through `fdir_exec_exit_safe()` | `test_escalate_safe`, `test_scn03_recovery_ladder`, `test_scn03_ground_exit` | SCN-03 | verified | |
| SW-FD-04 | `fdir_exec` event packets (Service 5, subtype = severity) through `obdh_ingest()` | `test_event_per_transition`, `test_scn03_event_sequence` | SCN-03 | verified | |
| SW-FD-05 | persistence filter in `fdir_step_gen()` (lab 06 model, `FDIR_CONFIRM_CYCLES` = 2) | `test_persistence_filter`, `test_scn03_persistence` | - | verified | |
| SW-OB-01 | `obdh_route()` / `obdh_ingest()` (`capstone/src/obdh.c`) | `test_route_table` | - | verified | |
| SW-OB-02 | `obdh_ingest()` store, `obdh_set_contact()` FIFO drain before real-time TM (`capstone/src/obdh.c`), driven by `app_set_contact()` | `test_scn01_stored_not_live`, `test_store_forward_order` | SCN-01 | verified | |
| SW-OB-03 | `obt_now()` (`capstone/src/obtime.c`), read by the telemetry task at production and written into the HK payload by `hk_tm_build()` | `test_stamp_in_payload`, `test_scn01_stamp_at_production` | - | verified | time is in the payload, not the PUS header (report section 7) |
| SW-OB-04 | `store_put()` (lab 04) | - | SCN-05 | pending | test_store_overflow |
| SW-OB-05 | `obdh_set_contact()` event-first drain (`capstone/src/obdh.c`) | `test_event_before_hk` | SCN-03 | verified | |
| SW-OB-06 | **new**: store clear / fill-report TC handlers | - | - | pending | test_store_clear_tc, test_store_fill_report_tc |
| SW-OB-07 | **new**: time-set TC handler calling `obt_set()` (`capstone/src/obtime.c`, which exists and is unit tested by `test_obt_set`) | - | - | pending | test_time_set_tc |
| SW-FI-01 | `capstone/tests/fault_inject.h` (FSW_TEST guard) | `test_fault_inject_isolation` | - | verified | nominal TU calling fault_inject() must not compile (CI capstone gate) |
| SW-FI-02 | fault-injection hooks compile to constants when inactive | - | - | pending | test_no_injection_back_to_back |

## Scenario status

| Scenario | Status | Test program | Since |
|---|---|---|---|
| SCN-01 | **passing** | `capstone/tests/test_scn01.c`, script `tests/scenarios/SCN-01.scn` | Session 15 |
| SCN-02 | **passing** | `capstone/tests/test_scn02.c`, script `tests/scenarios/SCN-02.scn` | Session 14 |
| SCN-03 | **passing** | `capstone/tests/test_scn03.c`, script `tests/scenarios/SCN-03.scn` | Session 16 |
| SCN-04 | **passing** (stretch) | `capstone/tests/test_scn04.c`, script `tests/scenarios/SCN-04.scn` | Session 16 |
| SCN-05 | pending | - | |
| SCN-06 | pending (rejection path already tested by `test_tc_reject.c`) | - | |

## Summary

| | Verified | Pending |
|---|---|---|
| Session 13 baseline | 1 (SW-FI-01) | 27 |
| Session 14 (SCN-02) | 5 (SW-FI-01, SW-TC-01..04) | 23 |
| Session 15 (SCN-01) | 11 (+ SYS-03, SW-TM-01, SW-TM-02, SW-OB-01, SW-OB-02, SW-OB-03) | 17 |
| Session 16 (SCN-03, SCN-04) | 19 (+ SYS-01, SYS-05, SW-FD-01..05, SW-OB-05) | 9 |

Rule for the Status column: a software (SW) requirement is verified when the tests named in
"Verified by" pass. Its Scenario column is extra, system-level evidence, tracked in the table above:
SW-TC-04 is verified by the integrated rejection tests while SCN-06 is still to run. A system (SYS)
requirement is verified only by scenarios, when all of its scenarios pass. So SYS-02 stays pending
although SCN-02 passes, because SCN-06 has not run; likewise SYS-04 (needs SCN-05) stays pending
although SCN-01 passes, and SYS-06 (needs SCN-05) although SCN-03 and SCN-04 pass. SYS-03 (SCN-01),
SYS-01 (SCN-01, SCN-03) and SYS-05 (SCN-03, SCN-04) have all their scenarios passing and are verified.
