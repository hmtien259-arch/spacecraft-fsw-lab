# Session 18 - Capstone Verification Closure and Final Technical Report

Session 17 finished integration: all six scenarios passed, and all 28 requirements were verified.
This session closes verification and packages the capstone for submission:
- the remaining TM/TC coverage gaps get unit tests;
- every untaken branch is justified;
- the evidence set is generated from a fresh run;
- the technical report is written in full;
- the defense deck and rehearsal answers are prepared.

## Result: submission ready

| Acceptance item | Result | Where |
|---|---|---|
| Requirements verified, `--strict` | 28 / 28, 0 pending | `capstone/traceability.md` |
| Scenarios | 6 / 6 PASS (gcc, clang, ASan + UBSan, CI) | `capstone/report/evidence/scn01.log`..`scn06.log` |
| Coverage | lines 98.4 % (floor 80), FDIR branches 93.6 % (floor 90), TM/TC branches 96.2 % (77.8 % before) | `capstone/report/evidence/coverage.md` |
| Untaken branches | every one listed by file and line and justified | report section 5.3 |
| Annotated packets | one TM (HK TM[3,25]) and one TC (TC[17,1]), field by field, CRC recomputed independently | `capstone/report/evidence/packets.md` |
| CI | green | `capstone/report/evidence/ci.md` |
| Report | 8 sections and appendices, checked by `capstone_gates.sh report` | `capstone/report/report.md` |
| Defense | slides (10-12 min) and rehearsal answers | `capstone/report/defense.md`, `defense-qa.md` |

## Coverage closure

The brief asks for unit cases covering malformed headers and boundary sequence counts in TM/TC.
`capstone/tests/test_tmtc.c` (181 checks, no scheduler) covers:

- **Malformed headers, one term at a time.** `tc_parse()` rejects a packet when *any* of version,
  type, secondary-header flag or sequence flags is wrong. Scenarios only ever broke one of those
  four. Each case flips exactly one field, then **reseals the CRC**. Without the reseal, the CRC
  check (which runs first) would fire, and the header term would stay untested. Each case must give
  `TC_ERR_TYPE` and a TM[1,2] with code 3 that quotes the packet's own ID, and must execute nothing.
  The PUS version nibble is tested the same way (0, 1, 3, 15).
- **Size bounds.** 12 octets is too short and 13 is legal. 256 octets is legal, and a 257-octet
  packet is too long. `tc_build` refuses 244 octets of application data. The length field is
  tested one too large and one too small.
- **Unidentifiable frames.** A NULL buffer, or 3 octets, is dropped with no report and counted. At
  4 octets the frame can be identified, so it is reported.
- **Boundary sequence counts.** TC sequence counts 0, 1 and 16383 survive the round trip, and are
  quoted back as sequence control `0xC000 | count`. 16384 and 0xFFFF are masked to 14 bits. The
  command-report counter (APID 101) wraps 16383 to 0 within one command's three reports, in the
  CCSDS count and in the PUS counter alike.
- **Builder guards and exact capacity.** Covers every NULL guard of `build_verification`,
  `build_service_report`, `build_conn_test_report`, `hk_tm_build`, `hk_tm_time` and the store, and
  subtype 0 and 9. A buffer of exactly the packet length is accepted, and one octet less is refused.
  A refused call must leave the counter untouched.
- **Unwired hooks.** TC[131,1], TC[131,2], TC[132,1] and TC[130,1] arriving before their hook is
  wired: each is accepted and executed, and fails with TM[1,8], never silently.

| File | Branches before | After |
|---|---|---|
| `tc.c` | 37/48 | **48/48** |
| `verify.c` | 18/28 | **28/28** |
| `uplink.c` | 58/68 | 62/68 |
| `hk_tm.c` | 10/14 | **14/14** |
| `store.c` | 18/22 | **22/22** |
| TM/TC total | 123/158 = 77.8 % | **152/158 = 96.2 %** |

The six `uplink.c` branches left are unreachable through the public interface:
- the report buffer full, or a zero-length report (at most 2 of 4 slots are used before a handler);
- `store_id_ok`'s length term (`dispatch()` checks the length first).

Report section 5.3 justifies the rest of the untaken branches:
- FDIR's effect-buffer overflow (the generator sizes it to the model);
- `app.c`'s RTOS failure paths;
- the fatal `rtos_hooks.c`;
- simulation code.

The weakest spot is `app.c` branches, 45/70. That is said in the report and in the defense rather
than left for a reviewer to find.

## Evidence set

`tools/collect_evidence.sh` regenerates `capstone/report/evidence/` from a fresh run of the gates:

- **`scn01.log`..`scn06.log`.** Each scenario is run with `HARNESS_VERBOSE=1`, which prints:
  - the decoded downlink, then every packet in full (`raw:`);
  - the scripted uplink frames as sent;
  - one `ok <function> (n checks)` line per frozen pass condition, with its assertions under it;
  - the PASS line.

  The header records the script, the check source, the command and the commit.
- **`coverage.md`.** The gcov summary, plus a generated table of every source line with an
  untaken branch.
- **`packets.md`.** `tools/annotate_packets.py` decodes the HK packet and the TC[17,1] of SCN-02's
  cycle 3 from the bytes in `scn02.log`. The decoder is written independently of the C code: it
  recomputes the TC's CRC (0x18CE) and checks it matches.
- **`ci.md`.** The latest green runs on the branch and on `main`, queried with `gh`.

**The harness change behind the logs.** Before, a scenario log showed only `SCN-03 PASS
(157 checks passed)`. That proves the checks ran, but not *which* pass conditions held. `CHECK`
now passes `__func__`, and the harness groups consecutive checks by function. In a scenario test,
each function is one frozen pass condition. The default output gains only one line per pass
condition, so the CI logs stay short. Full detail is opt-in (`HARNESS_VERBOSE=1`).

**The report gate grows with the report.** `capstone_gates.sh report` now also checks that:
- `report.md` has the eight sections and the appendices;
- every `evidence/...` file the report names exists;
- each scenario log has its PASS line;
- the coverage, packet and CI files are present.

Four new `demo_gates.sh` cases show it, and `test_tmtc.c`, going red:
- the TC type bit is no longer checked;
- the sequence flags are no longer checked;
- a scenario log has no PASS line;
- the report points to a missing evidence file.

## Report and defense

`capstone/report/report.md` follows the frozen outline, and is written against the code and the
evidence. Points a reviewer may look for:
- **Requirements did not change after the freeze.** `git log -- capstone/requirements.md` shows
  only the freeze commit. Every brief-versus-baseline mismatch was resolved in favour of the
  frozen set. The one post-freeze edit to `scenarios.md` is an additive harness note.
- **Verification versus validation.** The review items (thresholds, safe configuration, event
  design, coding standard) are listed with who reviewed them. The report states that the
  instructor's weekly feedback was the only independent review.
- **Failures found while bringing the scenarios up** are reported with their fixes, because they
  are the evidence that the tests can find defects:
  - the SCN-03 deadlock;
  - the tick-anchoring drift;
  - the stamp jitter found by SW-FI-02;
  - the mode variable found by review.

`capstone/report/defense.md` is a Marp deck: mission, architecture, data flow, the SCN-03 run,
verification, weakest coverage, limitations and conclusion, with speaker notes and a time budget.
`defense-qa.md` answers the brief's six rehearsal questions, and a few likely follow-ups:
- mutex vs semaphore, and rate monotonic;
- store-and-forward order and overflow;
- FDIR vs a single noisy reading;
- the ground-commanded safe exit;
- simulated vs real OBC;
- weakest coverage.

## Between-session tasks

**SCN-03 screen capture.** Record a terminal running the scenario, with the verbose log scrolling.
For example, with asciinema:

```
bash tools/capstone_gates.sh test >/dev/null        # build (or reuse build/capstone)
asciinema rec scn03.cast -c 'HARNESS_VERBOSE=1 build/capstone/test/test_scn03 | less -R'
```

Or use any screen recorder over the same command. The cast or video stays outside the repository.

**Project summary (LinkedIn / GitHub / resume).** Built a small-satellite flight software stack in
C on FreeRTOS:
- CCSDS/PUS telemetry and telecommand;
- store-and-forward through an OBDH router;
- model-generated FDIR that escalates to a ground-exited safe mode.

Verified 28 frozen requirements with six end-to-end fault-injection scenarios, judged only on the
downlink. Coverage is 98 % of lines and 94 % of FDIR branches, in a CI pipeline (gcc, clang,
sanitizers, static analysis) where every gate has been shown to go red on an injected fault.

**README.** The repository README now opens with the capstone: what it is, the results, where to
start reading, and three commands to see SCN-03 run.
