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
| SYS-02 | `tc_parse()` (`capstone/src/tc.c`), `obdh_pack_tm()` / `hk_tm_build()` / `build_verification()`: CCSDS + PUS-C on both links | `test_scn02_round_trip`, `test_scn06_failure_reports` | SCN-02, SCN-06 | verified | SCN-02: valid PUS-C TC accepted, PUS-C TM out; SCN-06: anything else refused |
| SYS-03 | telemetry task (`app.c`), one HK per cycle from the sampler's latest sample; `hk_tm_build()` | `test_scn01_hk_per_cycle` | SCN-01 | verified | |
| SYS-04 | OBDH store-and-forward: `obdh_ingest()` stores out of contact, `obdh_set_contact()` drains (`capstone/src/obdh.c`) | `test_scn01_stored_not_live`, `test_store_forward_order`, `test_scn05_newest_fifo` | SCN-01, SCN-05 | verified | SCN-05: beyond capacity, the newest 16 are preserved and delivered |
| SYS-05 | FDIR task (`app.c`): monitors and watchdog (`fdir_monitor.c`), generated step (`fdir_step_gen.c`) executed by `fdir_exec_cycle()` | `test_scn03_recovery_ladder`, `test_scn04_fdir_response` | SCN-03, SCN-04 | verified | |
| SYS-06 | FDIR events (`fdir_exec.c`, Service 5) through `obdh_ingest()` into the OBDH event store; telemetry loss as the cumulative `hk_dropped` in OBDH HK | `test_scn03_no_event_loss`, `test_scn04_watchdog_fault`, `test_scn05_dropped_count` | SCN-03, SCN-04, SCN-05 | verified | telemetry loss is reported in housekeeping, not as a Service 5 event (docs/16-capstone-scn0506.md) |
| SW-RT-01 | task table `k_tasks` in `app.c` (the tasks are created from it), `app_task_table()` with live priorities | `test_rate_monotonic_priorities` | - | verified | |
| SW-RT-02 | queues `xStateQueue`, `xFdirQueue`, `xCommandQueue`, `xDownlinkQueue`; `xObdhMutex` over `s_obdh`, `s_fdir`, `s_stats`, checked at run time by `must_hold_obdh()` (`app.c`) | `test_shared_state_under_mutex` | - | verified | review: shared-object inventory in docs/16-capstone-scn0506.md; every scenario also asserts no violation (harness.c) |
| SW-TM-01 | `hk_tm_build()` (`capstone/src/hk_tm.c`, over `obdh_pack_tm()` and the lab 03 payload serializer) | `test_hk_packet_header`, `test_scn01_hk_per_cycle` | SCN-01 | verified | |
| SW-TM-02 | per-APID sequence counters: `hk_tm_build()` (APID_HK), `obdh_build_hk()` (APID_OBDH_HK), `uplink_ctx` (command APID), `fdir_exec` (APID_EVENT) | `test_seq_wrap_per_apid`, `test_report_seq_wrap`, `test_scn01_seq_no_gap` | - | verified | |
| SW-TC-01 | `dispatch()` / `cmd_find()` in `capstone/src/uplink.c`, reached through `obdh_ingest()` from the command task | `test_scn02_round_trip`, `test_reject_unknown`, `test_dispatch_guards`, `test_unwired_hooks` | - | verified | |
| SW-TC-02 | Service 17 handler in `uplink_handle_tc()` (`capstone/src/uplink.c`), `build_conn_test_report()` (`verify.c`); command task, OBDH router, downlink task (`app.c`) | `test_scn02_round_trip` | SCN-02 | verified | |
| SW-TC-03 | `build_verification()` (`capstone/src/verify.c`), ack-flag handling in `uplink_handle_tc()` | `test_scn02_round_trip`, `test_scn02_report_identity`, `test_tc_seq_boundaries`, `test_report_builder_guards` | SCN-02 | verified | |
| SW-TC-04 | `tc_parse()` (`capstone/src/tc.c`), `dispatch()` (`uplink.c`): rejection before execution | `test_reject_malformed`, `test_reject_unknown`, `test_reject_not_executed`, `test_reject_bad_tc_variants`, `test_malformed_primary_header`, `test_malformed_pus_version`, `test_length_bounds`, `test_null_and_unidentifiable`, `test_scn06_not_executed` | SCN-06 | verified | |
| SW-FD-01 | `monitor_power()`, `monitor_thermal()`, `monitor_battery()`, `fdir_evaluate()` (`capstone/src/fdir_monitor.c`) | `test_monitor_classification` | - | verified | |
| SW-FD-02 | `watchdog_check()` (`capstone/src/fdir_monitor.c`), heartbeats kicked by the sampler, telemetry and reporter tasks (`app.c`) | `test_watchdog_stall`, `test_scn04_watchdog_fault` | SCN-04 | verified | |
| SW-FD-03 | `fdir_step_gen()`, generated from the lab 06 model into `capstone/src/fdir_step_gen.c`; effects executed by `fdir_exec_cycle()`; exit by TC[130,1] through `fdir_exec_exit_safe()` | `test_escalate_safe`, `test_scn03_recovery_ladder`, `test_scn03_ground_exit` | SCN-03 | verified | |
| SW-FD-04 | `fdir_exec` event packets (Service 5, subtype = severity) through `obdh_ingest()` | `test_event_per_transition`, `test_scn03_event_sequence` | SCN-03 | verified | |
| SW-FD-05 | persistence filter in `fdir_step_gen()` (lab 06 model, `FDIR_CONFIRM_CYCLES` = 2) | `test_persistence_filter`, `test_scn03_persistence` | - | verified | |
| SW-OB-01 | `obdh_route()` / `obdh_ingest()` (`capstone/src/obdh.c`) | `test_route_table` | - | verified | |
| SW-OB-02 | `obdh_ingest()` store, `obdh_set_contact()` FIFO drain before real-time TM (`capstone/src/obdh.c`), driven by `app_set_contact()` | `test_scn01_stored_not_live`, `test_store_forward_order` | SCN-01 | verified | |
| SW-OB-03 | `obt_now()` (`capstone/src/obtime.c`), read by the telemetry task at production and written into the HK payload by `hk_tm_build()` | `test_stamp_in_payload`, `test_scn01_stamp_at_production` | - | verified | time is in the payload, not the PUS header (report section 7) |
| SW-OB-04 | `store_put_at()` overwrite-oldest, `dropped` reported by `obdh_build_hk()` (`capstone/src/store.c`, `obdh.c`) | `test_scn05_bounded`, `test_scn05_dropped_count`, `test_scn05_newest_fifo` | SCN-05 | verified | |
| SW-OB-05 | `obdh_set_contact()` event-first drain (`capstone/src/obdh.c`) | `test_event_before_hk` | SCN-03 | verified | |
| SW-OB-06 | TC[131,1] `handle_store_clear()`, TC[131,2] `handle_store_report()` -> TM[131,3] (`uplink.c`), served by `store_clear_cmd()` / `store_status_cmd()` (`obdh.c`), `store_clear()` (`store.c`) | `test_store_clear_tc`, `test_store_fill_report_tc`, `test_obdh_cmds_store_integrated` | - | verified | |
| SW-OB-07 | TC[132,1] `handle_time_set()` (`uplink.c`) -> `obt_set()` (`capstone/src/obtime.c`), wired in `app_create()` | `test_time_set_tc`, `test_obdh_cmds_time_integrated` | - | verified | |
| SW-FI-01 | `capstone/tests/fault_inject.h` (FSW_TEST guard) | `test_fault_inject_isolation` | - | verified | nominal TU calling fault_inject() must not compile (CI capstone gate) |
| SW-FI-02 | hooks are `FI_ACTIVE()` (constant 0 in nominal builds); `capstone_gates.sh test` runs SCN-01 and SCN-02 from both builds | `test_no_injection_back_to_back` | - | verified | |

## Scenario status

| Scenario | Status | Test program | Since |
|---|---|---|---|
| SCN-01 | **passing** | `capstone/tests/test_scn01.c`, script `tests/scenarios/SCN-01.scn` | Session 15 |
| SCN-02 | **passing** | `capstone/tests/test_scn02.c`, script `tests/scenarios/SCN-02.scn` | Session 14 |
| SCN-03 | **passing** | `capstone/tests/test_scn03.c`, script `tests/scenarios/SCN-03.scn` | Session 16 |
| SCN-04 | **passing** (stretch) | `capstone/tests/test_scn04.c`, script `tests/scenarios/SCN-04.scn` | Session 16 |
| SCN-05 | **passing** | `capstone/tests/test_scn05.c`, script `tests/scenarios/SCN-05.scn` | Session 17 |
| SCN-06 | **passing** | `capstone/tests/test_scn06.c`, script `tests/scenarios/SCN-06.scn` | Session 17 |

## Summary

| | Verified | Pending |
|---|---|---|
| Session 13 baseline | 1 (SW-FI-01) | 27 |
| Session 14 (SCN-02) | 5 (SW-FI-01, SW-TC-01..04) | 23 |
| Session 15 (SCN-01) | 11 (+ SYS-03, SW-TM-01, SW-TM-02, SW-OB-01, SW-OB-02, SW-OB-03) | 17 |
| Session 16 (SCN-03, SCN-04) | 19 (+ SYS-01, SYS-05, SW-FD-01..05, SW-OB-05) | 9 |
| Session 17 (SCN-05, SCN-06) | **28** (+ SYS-02, SYS-04, SYS-06, SW-RT-01, SW-RT-02, SW-OB-04, SW-OB-06, SW-OB-07, SW-FI-02) | **0** |
| Session 18 (verification closure) | 28 (no new ID; SW-TM-02, SW-TC-01, SW-TC-03, SW-TC-04 gain the `test_tmtc.c` unit cases) | 0 |

Rule for the Status column: a software (SW) requirement is verified when the tests named in
"Verified by" pass. Its Scenario column is extra, system-level evidence, tracked in the table above
(SW-TC-04 was verified by the integrated rejection tests in Session 14, before SCN-06 ran). A system
(SYS) requirement is verified only by scenarios, when all of its scenarios pass, which is why SYS-02,
SYS-04 and SYS-06 stayed pending until SCN-05 and SCN-06 passed in Session 17.

Since Session 17 every requirement is verified, so `check_traceability.sh --strict` (the acceptance
form) passes. Integration is complete: all six frozen scenarios pass under the capstone gates.
