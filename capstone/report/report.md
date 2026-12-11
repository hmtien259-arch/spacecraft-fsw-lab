# Mini Flight Software Stack: an integrated, fault-injection-verified FreeRTOS flight software stack

**Capstone technical report** - Refonte Spacecraft Software Engineer program, Sessions 13-18.
Author: Ho Manh Tien. Repository: `hmtien259-arch/spacecraft-fsw-lab`, directory `capstone/`.

The report is written against the code and the evidence in this repository. Every number in it
comes from a file that `tools/collect_evidence.sh` regenerates (`capstone/report/evidence/`), or
from a gate that CI runs on every change. Section 6 gives a log pointer for each scenario.
Appendix A points to the full traceability matrix.

| | Result |
|---|---|
| Requirements | **28 of 28 verified** (6 system, 22 software); `check_traceability.sh --strict` passes |
| Scenarios | **6 of 6 pass** end to end (SCN-01 to SCN-06), in CI, with gcc, with clang, and under ASan + UBSan |
| Tests | 12 capstone test programs (**1085 checks**), plus the fault-injection isolation check, the back-to-back comparison, the nominal application run, and the lab 03-06 unit tests |
| Coverage | overall lines **98.4 %** (floor 80 %); FDIR branches **93.6 %** (floor 90 %); TM/TC branches **96.2 %** |
| Static analysis | cppcheck clean in the nominal and the `FSW_TEST` configurations; clang-tidy clean on the labs |
| CI | green: `capstone/report/evidence/ci.md` |

---

## 1. Introduction and mission context

**The need.** A small satellite in low Earth orbit sees its ground station for about ten minutes
at a time, a few times a day. Between passes, often for hours, nobody is watching. In that time
the onboard software must keep the spacecraft observable and safe by itself:

- it samples the spacecraft's state and records housekeeping telemetry, which is kept until the
  next pass;
- it notices when something goes wrong, tries to fix it, and if that fails puts the vehicle in a
  safe configuration;
- when contact returns, it tells the ground what happened, in order and with the time it happened;
- it obeys valid commands, and rejects invalid ones without acting on them.

**The question.** Sessions 3 to 12 built the pieces as separate labs:
- a housekeeping state model (lab 01);
- FreeRTOS tasks and inter-process communication (IPC) (lab 02);
- CCSDS/PUS telemetry and telecommand (TM/TC) (lab 03);
- an on-board data handling (OBDH) router with store-and-forward (lab 04);
- fault detection, isolation and recovery (FDIR) (lab 05);
- an FDIR state machine generated from a model (lab 06);
- a CI pipeline (Session 12).

The capstone asks whether these pieces, integrated under one scheduler and one data flow, meet a
frozen set of requirements, and whether there is evidence to show it. "Evidence" means what the
ground would receive (the downlink), not internal variables. Faults are injected through a test-only
interface that is provably absent from the flight build.

**The answer, in short.** All 28 frozen requirements are verified, and all six end-to-end
scenarios pass. Coverage is above both floors, and each untaken branch is justified. Everything
runs on a host: a POSIX simulation of the onboard computer, with simulated sensors, link and
clock. Section 7 states exactly what that does not show.

**How the report is organised.**
- Section 2: the architecture.
- Section 3: the requirements.
- Section 4: the design decisions and the alternatives rejected.
- Section 5: how the stack was verified.
- Section 6: the scenario results, each with its log.
- Section 7: the limitations, sorted into simulated, tested, reviewed and hardware.
- Section 8: the acceptance criteria, item by item.

## 2. System overview and architecture

### 2.1 Layers and their origin

One FreeRTOS application (POSIX port, `configTICK_RATE_HZ` 1000) in four layers. Every block
comes from a lab, and this table records what changed when it was integrated.

| Layer | Modules (`capstone/src/`) | From | Changed at integration |
|---|---|---|---|
| Application: mode and FDIR | `fdir_monitor.c` (monitors, watchdog), `fdir_step_gen.c` (**generated** state machine), `fdir_exec.c` (new: carries out the step's effects) | labs 05, 06 | The generated step became the flight code. Lab 05's hand-written step stays as the reference for the lab 06 back-to-back test. FDIR runs once per housekeeping (HK) cycle. The vehicle mode *is* the FDIR state, so there is no separate copy. |
| Services: TM/TC and OBDH | `ccsds.c`, `pus.c`, `tc.c`, `verify.c`, `uplink.c`, `hk_tm.c`; `obdh.c`, `store.c`, `obtime.c` | labs 03, 04 | One onboard clock. HK is time-stamped at production (in the payload). New: store clear and status telecommands, a time-set telecommand, a generic service report, and a capacity-checked report slot. |
| Tasks | `app.c` (6 tasks, 4 queues, 1 mutex), `rtos_hooks.c`, `FreeRTOSConfig.h` | lab 02 | Created from one task table. All tasks are phase-aligned at tick 0. The sample queues are 1-slot mailboxes. A run-time check that the lock holder is the caller. |
| Foundation | `hk_state.h`, `sensors.c` | lab 01 | A deterministic nominal sensor profile. Lab 01's limit latch is replaced by FDIR. |
| Test-only (not in a nominal build) | `tests/fault_inject.c`, `tests/harness.c`, `src/sim_link.c` (simulated RF link and ground station) | new | - |

### 2.2 Data flow: from sensor sample to downlinked packet

```
                 SIMULATED GROUND STATION (sim_link.c, priority 6, host only)
                   | uplink frames (scripted)                      ^ downlinked packets
                   v                                               |  (radio_tx: capture log)
   app_uplink_receive() --> xCommandQueue [8]            vDownlinkTask (+2) <-- xDownlinkQueue [16]
                                  |                                              ^
                          vCommandTask (+3)                                      | OBDH downlink callback
                                  | obdh_ingest()                                | (waits up to 100 ms,
                                  v                                              |  never drops silently)
  +-------------------------- OBDH  (obdh.c), every call under xObdhMutex ------------------------+
  |  route by APID and packet type:                                                              |
  |    TC, APID 101 --> uplink_handle_tc(): tc_parse -> dispatch -> handler -> TM[1,x] reports ---+--+
  |    TM, in contact ----------------------------------------------------------> downlink       |  |
  |    TM, out of contact --> event store (APID 102)  |  HK store (APID 100, 103)  [16 each]     |  |
  |    contact on --> drain: event store FIRST, then HK store, FIFO; then real time              |  |
  |    unmapped APID --> drop + count (reported in OBDH HK)                                      |  |
  +----------------------------------------------------------------------------------------------+  |
       ^ TM[3,25] HK, APID 100        ^ TM[5,x] events, APID 102     ^ TM[3,25] OBDH HK, APID 103  |
       | stamped obt_at_tick(release) | stamped at the transition    | store fill + cumulative loss|
  vTelemetryTask (+2), 1/cycle    vFdirTask (+4), 1/cycle        vReporterTask (+1), 1/cycle,   |
       ^                              ^ monitors -> watchdog ->      OBDH HK every 5th cycle       |
       | xStateQueue [1] mailbox      | fdir_step_gen -> fdir_exec   (reports re-enter obdh_ingest)-+
       |                              | xFdirQueue [1] mailbox (first sample of the cycle)
       +-------------- vSamplerTask (+5), 5 samples/cycle: sensors.c  [+ FI hooks, test build only]
```

One sample, step by step:
1. `vSamplerTask` reads `sensors.c` (with the injection hooks in a test build) five times per
   cycle. It overwrites the 1-slot `xStateQueue` mailbox each time, and posts the cycle's first
   sample to `xFdirQueue`.
2. `vFdirTask` runs the monitors and the watchdog on that sample. The generated step decides, and
   `fdir_exec` emits a Service 5 event for every transition, time-stamped.
3. Once per cycle, `vTelemetryTask` takes the latest sample, reads the mode from FDIR under the
   mutex, and builds TM[3,25] stamped with the cycle's scheduled release time.
4. The packet enters `obdh_ingest()`. In contact it goes to the downlink queue. Out of contact it
   goes to the HK store, and on the next contact it is drained after the event store.
5. `vDownlinkTask` moves it to the radio (here, the ground station's capture log).

### 2.3 Task table (SW-RT-01)

The cycle is 1 s in flight, 20 ms in tests and 100 ms in the demo application. A larger FreeRTOS
priority number is a higher priority. Priority 6 is reserved for host-only simulation tasks.

| Task | Priority | Release | Consumes | Produces |
|---|---|---|---|---|
| sampler | +5 | periodic, cycle/5 (200 ms) | sensors | `xStateQueue`, `xFdirQueue`; watchdog kick |
| FDIR | +4 | once per cycle, released by the cycle's first sample | `xFdirQueue` | events (TM[5,x]); mode; recovery requests |
| command | +3 | aperiodic: blocks on `xCommandQueue` | uplinked TC frames | TM[1,x], TM[17,2], TM[131,3]; executed commands |
| telemetry | +2 | periodic, 1 cycle | `xStateQueue` (latest sample), FDIR mode | TM[3,25] HK |
| downlink | +2 | aperiodic: blocks on `xDownlinkQueue` | packets routed to the downlink | radio frames |
| reporter | +1 | periodic, 1 cycle (OBDH HK every 5th) | OBDH counters | TM[3,25] OBDH HK (APID 103) |

The periodic tasks are rate monotonic: the shorter the period, the higher the priority. FDIR and
the sampler share a rate, and are ordered by data dependency: FDIR must judge the sample just
produced. Command and downlink are aperiodic, and each is placed by urgency with a reason
(section 4.1). `test_rate_monotonic_priorities` checks this order against the priorities the
running application reports.

## 3. Requirements (system, software, OBDH), with traceability reference

The set was frozen in Session 13 (`capstone/requirements.md`). It has 28 requirements with stable
IDs, and every one is verified by test. Properties that only a person can judge are not written as
requirements: for example, whether a threshold is right or whether the safe configuration is
appropriate. They are review items (section 5.4).

| Group | IDs | What they require | Verified by |
|---|---|---|---|
| System | SYS-01..06 | autonomy between contacts, CCSDS/PUS-C on both links, periodic HK, telemetry preserved across outages, detect, recover and safe, significant events reported | scenarios only |
| Real time | SW-RT-01..02 | rate-monotonic fixed priorities; queues between tasks, shared state only under its mutex | `test_app` plus the lock check in every scenario |
| Telemetry | SW-TM-01..02 | HK as TM[3,25] on its APID; a sequence count per APID, wrapping 16383 to 0 | unit tests and SCN-01 |
| Telecommand | SW-TC-01..04 | dispatch by (service, subtype); TC[17,1] end to end; Service 1 reports; malformed or unknown commands rejected and **not executed** | unit tests, SCN-02, SCN-06 |
| FDIR | SW-FD-01..05 | OK/WARN/FAULT monitors; a watchdog that names the task; a 3-rung ladder to SAFE, exit only by TC[130,1]; one event per transition; 2-cycle persistence | unit tests, SCN-03, SCN-04 |
| OBDH (new in Session 13) | SW-OB-01..07 | routing by APID; FIFO store-and-forward before real time; time stamp at production; bounded store with overwrite-oldest and a cumulative loss count; events drain first; store and time telecommands | unit tests, SCN-01, SCN-03, SCN-05 |
| Fault injection (new) | SW-FI-01..02 | the injector exists only with `-DFSW_TEST`; with no injection, the test build downlinks byte-identical telemetry | isolation check, `nm`, back to back |

**Changes at the freeze**, each with a reason, are in the table at the end of
`capstone/requirements.md`:
- SW-FI-01/02 were added, because isolation was a rule that nothing tested;
- SYS-06 lists its events;
- SW-RT-01 defines "rate monotonic";
- the FDIR and OBDH requirements carry their numbers (3 attempts, 2 cycles, 16 slots, overwrite
  oldest), so a test can assert them.

**Changes after the freeze: none to any requirement.** `git log -- capstone/requirements.md`
shows only the freeze commit. Integration did find mismatches between the session briefs and the
frozen set, and each was resolved in favour of the frozen set:
- the exit command stays TC[130,1], not the brief's TC[8,1];
- FDIR runs once per cycle, because the frozen SCN-03 counts in cycles;
- one HK packet per cycle, not one per sample.

The only post-freeze edit to a frozen document is an additive note in `capstone/scenarios.md`.
It documents two harness extensions (`data=<hex>`, and `FI_BAD_TC` played by the ground station),
and changes no scenario.

**Appendix A** (`capstone/traceability.md`) holds the full matrix: requirement, implementation,
tests, scenario and status. It is not repeated here. Spot check, SW-FD-03:
- implemented by `fdir_step_gen()`, generated from `labs/06-mbd/fdir_model.txt`;
- effects carried out by `fdir_exec_cycle()`;
- exit through `fdir_exec_exit_safe()`;
- verified by `test_escalate_safe` (unit), and by `test_scn03_recovery_ladder` and
  `test_scn03_ground_exit` (SCN-03).

## 4. Design (tasks, TM/TC, OBDH, FDIR, fault injection)

### 4.1 Tasks and inter-task communication

- **Rate-monotonic priorities from one table.** `k_tasks[]` in `app.c` creates every task, and
  `app_task_table()` reports the live priorities. This way the SW-RT-01 test checks what the
  scheduler actually runs, not a copy of the design.
- **The sampler sits above FDIR, and FDIR is released by the sampler.** The alternative was to
  give FDIR its own timer. That was rejected: FDIR would sometimes run on the previous cycle's
  sample and detect one cycle late, and a phase offset would need tuning. Blocking on a mailbox
  gives exactly one fresh sample per release.
- **FDIR runs once per cycle, not per sample.** Changed in Session 16. At 5 Hz the whole ladder
  would fit inside one cycle, and the frozen SCN-03 counts persistence and rungs in cycles.
- **The command task is above HK and below FDIR.** A flood of telecommands cannot delay fault
  handling, and a command is verified without waiting behind an HK build.
- **Mailboxes, not FIFOs, for samples.** `xStateQueue` and `xFdirQueue` are 1-slot and written
  with overwrite. The sampler never blocks on a slow consumer, and consumers always see the latest
  sample. A FIFO was rejected: a late consumer would act on stale data.
- **One mutex, `xObdhMutex`,** guards the OBDH context, the FDIR state and the statistics. Every
  shared access calls `must_hold_obdh()`, which compares `xSemaphoreGetMutexHolder()` with the
  current task and counts violations. Every scenario asserts that it ran at least once with no
  violation. This is SW-RT-02 tested rather than only reviewed.
  - A FreeRTOS mutex was chosen over a binary semaphore because of priority inheritance. The
    FDIR task (+4) and the reporter (+1) share this lock. Without inheritance, the reporter
    holding the lock could be preempted by the command task (+3), and FDIR would wait on a
    medium-priority task (unbounded priority inversion).
- **The downlink task never takes the mutex.** In Session 16 the first SCN-03 run deadlocked. A
  producer held the mutex while it was blocked on the full downlink queue, and the downlink task
  was waiting for that same mutex. The downlink task's counter is now protected by a critical
  section instead.
- **Phase alignment.** All periodic tasks and the ground station anchor `vTaskDelayUntil()` at
  `APP_EPOCH` (tick 0). Their periods divide the cycle, so at a cycle boundary they run in
  priority order whatever the host load: ground station, then sampler, then FDIR, then telemetry.
  The scenarios are deterministic at the byte level (section 5.1, SW-FI-02).

### 4.2 TM/TC

- **Packets.** CCSDS Space Packet primary header (6 octets) followed by a PUS-C-style secondary
  header (5 octets). All fields are packed with explicit shifts, not C bit fields, so the wire
  format does not depend on the compiler. `capstone/report/evidence/packets.md` decodes one TM and
  one TC packet field by field, from the bytes actually exchanged in SCN-02.
- **APIDs.**

  | APID | Traffic |
  |---|---|
  | 100 | HK |
  | 101 | command and its reports |
  | 102 | events |
  | 103 | OBDH HK |
  | 0x7FF | CCSDS idle (filler only) |

- **Per-APID sequence counters.** Each producer owns its count, and every count wraps 16383 to 0
  (SW-TM-02). The wrap is tested for HK and for command reports: `test_seq_wrap_per_apid` and
  `test_report_seq_wrap`.
- **TC validation order.**
  1. Size: 13 to 256 octets.
  2. The length field.
  3. The CRC-16/CCITT-FALSE packet error control.
  4. Primary-header fields.
  5. APID.
  6. PUS version.

  No field is believed before the CRC is checked. Each failure maps to a Service 1 failure code,
  and the TM[1,2] quotes the bad packet's own packet ID and sequence control. That is how the
  ground matches the report to the command it sent. A frame shorter than 4 octets cannot be
  identified: it is counted as dropped and gets no report.
- **Dispatch** is a pure table lookup on (service, subtype) plus an exact argument-length check
  and an optional argument validator. It executes nothing, which is what makes "rejected and not
  executed" provable (SW-TC-04).
- **Service numbers.** TC[130,1] exits SAFE. TC[131,1] clears a store and TC[131,2] asks for
  store status (answered by TM[131,3]). TC[132,1] sets the time. These use the mission-specific
  range (128-255), not ST[15] or ST[09]. The stack implements a small part of those standard
  services and does not claim conformance.

### 4.3 OBDH

- **The router table** sends each packet, by APID and type, to the downlink, a store, the command
  dispatcher or drop. An unmapped APID is dropped and counted, and the count travels in OBDH HK
  (SW-OB-01).
- **Two stores of 16 slots,** one for events and one for HK and OBDH HK. They are separate so
  that HK volume can never push out an event. On contact the event store drains first, then the
  HK store, both FIFO, then real-time traffic resumes (SW-OB-02, SW-OB-05).
- **The overflow policy is overwrite oldest,** with a cumulative `dropped` count. A drain does not
  reset it, and neither does a ground clear: a deliberate clear is not a loss. The reasoning:
  after a long outage the ground needs the current state more than the oldest history, and the
  count says exactly how much history is missing. "Refuse newest" was rejected because it would
  keep stale data and lose the current state.
- **One clock** (`obtime.c`): onboard time is the tick plus an offset that TC[132,1] sets. HK is
  stamped with `obt_at_tick(release tick)`, the scheduled instant of its sample, not the instant
  the telemetry task happened to run. The SW-FI-02 back-to-back check found this: about 1 run in
  10 drifted by one tick (section 6.7). The stamp is the first field of the HK payload, because
  the lab's TM secondary header has no time field (section 7).
- **The downlink callback waits up to 100 ms** on a full downlink queue, so that the
  lower-priority downlink task can drain it. A packet still not queued after that is counted
  (`downlink_lost`), never dropped silently.

### 4.4 FDIR

- **Monitors** classify power, thermal and battery readings as OK, WARN or FAULT, against the
  lab's thresholds (for example, bus voltage FAULT below 6.0 V). **The watchdog** checks each
  periodic task's heartbeat once per cycle and reports a stalled task by name, as a task mask.
- **The state machine is a model.** It lives in `labs/06-mbd/fdir_model.txt`, with the states
  NOMINAL, RECOVERING, SAFE and MONITORING and transition rows tagged with requirement IDs.
  `generate.py` turns the model into `fdir_step_gen.c`. CI runs `generate.py --check`, so a hand
  edit to the generated C fails the build. The step returns its *effects* (events, recovery
  requests, enter SAFE) instead of doing them, and `fdir_exec.c` carries them out under the mutex.
  Keeping the decision pure makes it testable without a scheduler, and lets the lab 06
  back-to-back test compare it with the hand-written reference.
- **Persistence.** A FAULT must last `FDIR_CONFIRM_CYCLES` = 2 consecutive cycles before anything
  happens. A shorter one is counted as filtered (SW-FD-05). A single noisy reading therefore never
  triggers recovery.
- **The ladder.** There is one action per cycle: retry, then device reset, then switch to the
  redundant unit. After `FDIR_MAX_ATTEMPTS` = 3 without recovery comes SAFE. From the first bad
  reading: confirm at +1 cycle, rungs at +2, +3 and +4, SAFE at +5. SAFE is left only by
  TC[130,1]. The command reaches FDIR through a hook, so the command layer does not depend on
  FDIR. A refusal (not in SAFE) is reported as TM[1,8], not ignored.
- **Events.** Every transition emits a Service 5 event, with the subtype giving the severity:
  TM[5,1] info, [5,2] low, [5,3] medium, [5,4] high. The 12-octet payload is: onboard time, event
  ID, state, attempts, worst health, source mask, task mask, action. An event raised out of
  contact is stored, and its time stamp still places it in its cycle.

### 4.5 Fault injection interface

- **API.** `tests/fault_inject.h` declares `fault_inject(id, param)`, `fault_clear()`,
  `fault_active()`. They exist only with `-DFSW_TEST`. In a nominal build the product-side hook
  `FI_ACTIVE(id)` is the constant 0, so the hook code is removed at compile time. Faults:
  - `FI_LOW_VOLTAGE` (sensor value);
  - `FI_TASK_STALL` (suppresses a heartbeat);
  - `FI_STORE_FULL` (tops the HK store up with CCSDS idle packets);
  - `FI_BAD_TC`, five variants, crafted by the ground station. The uplink is where a bad command
    enters a spacecraft, so this fault has no product hook.
- **Isolation (SW-FI-01) is checked three ways,** in `capstone_gates.sh test`:
  1. The nominal build has no API.
  2. A nominal unit that calls `fault_inject()` fails to compile, and compiles with the flag.
  3. `nm` finds no `fault_*` symbol in the nominal binary or archive, while the test archive does
     reference `fault_active`. The last part shows the check can tell the two builds apart.
- **Inertness (SW-FI-02).** SCN-01 and SCN-02 run from a nominal build and from the test build.
  Their downlinks (bytes and arrival cycles) are compared and must be identical.

### 4.6 New beyond the labs

- **Time stamping at production** (SW-OB-03; lab 04 stamped only at storage).
- **Store and time telecommands** (SW-OB-06/07).
- **The run-time lock-holder check.**
- **The scenario script language and harness.** One text file per scenario
  (`tests/scenarios/*.scn`); `scenarios.md` documents its format.

## 5. Verification and validation approach

### 5.1 Test levels and what each is trusted to show

| Level | Programs | Trusted to show | Not trusted to show |
|---|---|---|---|
| Unit | `test_tmtc` (181 checks), `test_hk_tm` (91), `test_fdir` (77); the lab 03-06 unit tests | every branch of the encoders, parser, builders, monitors and the generated step, including inputs a scenario cannot produce (each malformed-header term, sequence counts 0, 16383 and 16384, NULL arguments, exact capacity limits) | timing, or anything about task interaction |
| Integration | `test_tc_reject` (60), `test_obdh_cmds` (120), `test_app` (19) | the command path through router, dispatcher and reports in the running application; all five malformed-TC variants; the store and time telecommands; priorities and the lock discipline | a whole mission sequence |
| Back to back | lab 06: generated vs hand-written FDIR; SW-FI-02: nominal vs test build | the generated step makes the same decisions as the reference; the injection hooks change nothing when idle | that either version is *right* (only that they agree) |
| Scenario (system) | `test_scn01`..`test_scn06` (537 checks) | the frozen pass conditions, judged on the downlink alone, as a ground operator would | real timing, real hardware (section 7) |

Each test program must exit 0 **and** print a line containing "passed". A program that silently
ran nothing therefore fails. Since Session 18 the harness also reports each pass condition (each
check function) as its own line, with its check count. That is what the evidence logs show.

### 5.2 CI gates and why each blocks a merge

`.github/workflows/ci.yml` runs on every push and pull request.

| Gate | Command | Blocks | Why |
|---|---|---|---|
| Model and traceability | `generate.py --check`; `check_traceability.py`; `check_capstone_traceability.py` | yes | If the generated C is not the model's output, or a requirement has no executed test, every other result describes something else. |
| Build and test, gcc and clang | `tools/run_tests.sh` (`-Wall -Wextra -Werror -Wpedantic -Wshadow -Wconversion`), including `capstone_gates.sh test` | yes | A warning or a failing check is a defect. Two compilers, because clang has caught what gcc accepted. |
| Sanitizers | `SAN=1 tools/run_tests.sh` | yes | A memory error can pass every assertion. |
| Static analysis | clang-tidy (labs), cppcheck (capstone, both configurations) | yes | The tree is clean, so any finding is new. |
| Coverage | `capstone_gates.sh coverage`: lines >= 80 %, FDIR branches >= 90 % | yes | The floors catch a test being removed. Gaps are judged by a person (5.3). |
| Report | `capstone_gates.sh report` | yes | The outline and the report have every section, and every evidence file the report points to exists. |
| Acceptance | `check_traceability.sh --strict`, `REQUIRE_ARMED=1` coverage | informational until acceptance, now green | It cannot go green while anything is pending or not armed. |

`tools/demo_gates.sh` shows that each gate *can* go red: it injects a fault for each one (a
memory error, an untested guard, a reopened traceability row, a hand edit to generated code, and
so on) and checks the gate fails. A gate that can never fail is not evidence.

### 5.3 Coverage, and how the gaps were judged

Measured by `capstone_gates.sh coverage` (gcc `--coverage`, `gcov -b -c`). It covers every
capstone test program plus the lab 03-06 unit tests, over `capstone/src` without `main.c`. Full
table and the list of every untaken branch: `capstone/report/evidence/coverage.md`.

| Area | Lines | Branches |
|---|---|---|
| FDIR (`fdir_monitor.c`, `fdir_step_gen.c`, `fdir_exec.c`) | 302/303 | **117/125 = 93.6 %** (floor 90 %) |
| TM/TC (`ccsds`, `pus`, `tc`, `verify`, `uplink`, `hk_tm`) | 258/258 | **152/158 = 96.2 %** (77.8 % before Session 18) |
| OBDH (`obdh`, `store`, `obtime`) | 160/160 | 64/69 |
| Whole product | **98.4 %** (floor 80 %) | 401/454 = 88.3 % |

Session 18 closed the TM/TC gap with `capstone/tests/test_tmtc.c`. It tests each term of the
primary-header check on its own, with a resealed CRC so that the header check is the one that
fires; the PUS version; every NULL argument; the size bounds on both sides of 13 and 256 octets;
sequence counts 0, 1, 16383, 16384 (masked to 0) and 0xFFFF; the report counter wrapping; every
builder guard, including exact-capacity buffers; and each OBDH command arriving before its hook
is wired. Every rejection is also checked for side effects: nothing executed, no counter moved.

**Every remaining untaken branch is defensive, and none can be reached through the public
interface or the running application.**

| Where | Untaken | Why it is not tested, and why that is acceptable |
|---|---|---|
| `fdir_step_gen.c` 20, 33, 49, 59 | effect buffer full | `generate.py` sizes `FDIR_GEN_MAX_EFFECTS` to the largest number of effects any model row requests (2). Overflow cannot happen unless the model changes, and then the generator resizes the buffer. The guard is kept so that a hand edit cannot write out of bounds. |
| `fdir_exec.c` 37 | `out->overflow` set | Same cause: unreachable while the buffer is sized by the generator. It would be counted, not ignored. |
| `fdir_exec.c` 16 | no clock wired (`now == NULL`) | The application always wires `obt_now`. The fallback stamps 0 rather than crashing. |
| `fdir_exec.c` 28, 31 | event packet build fails; router drops an event | The packet size is a compile-time constant that fits a store slot, and APID 102 is always routed. Both paths count `n_event_lost`, which every FDIR scenario asserts is 0. |
| `uplink.c` 26, 39, 74, 79 | report buffer full; zero-length report | At most two reports (accept, start) are queued before a handler runs, out of 4 slots, and every builder is called with valid arguments. |
| `uplink.c` 58 | `store_id_ok` with the wrong length | `dispatch()` checks the exact length first. |
| `obdh.c` 55, 130, 131, 173 | no downlink callback; `obdh_pack_tm` argument guards; OBDH HK build fails | The callback is wired at init. The OBDH HK size is constant. The guards protect lab 04 callers. |
| `app.c` (15 of its 19 lines) | queue/mutex/task creation fails; `xQueueReceive(portMAX_DELAY)` fails; downlink queue full after 100 ms; oversized frame; no sample in the mailbox; OBDH HK build fails | Creation failures can be produced only by exhausting the heap, which `vApplicationMallocFailedHook` turns into a stop. An infinite receive does not return without data. The others are rate guards that phase alignment rules out in every scenario, and each is counted (`downlink_lost`, `uplink_rejected`, `hk_no_sample`), never silent. |
| `app.c` 40 | a lock violation | The violation branch is the *failure* of SW-RT-02. Every scenario asserts it never ran (`lock_violations == 0`). |
| `app.c` 97, 294, 296 | `FI_STORE_FULL` on the event store; `app_task_table()` with a short buffer or before task creation | 97 is a test-only injection variant that no frozen scenario uses. The task-table query is always called after creation, with room for all 6 tasks. |
| `rtos_hooks.c` (0/6 lines) | stack overflow and malloc-failed hooks | Fatal by design: they print and abort. Triggering them stops the run, so no scenario can. The behaviour was shown in lab 02. A flight build would log the cause and let the hardware watchdog reset the computer (section 7). |
| `sim_link.c` (9 branches) | plan validation, capture log full | Simulation code (the ground station), not flight software. A full capture log is asserted to be 0 in every scenario (`sim_capture_lost() == 0`). |

The weakest spot is `app.c` branches (45/70). The task bodies' failure paths are exactly the
paths a host simulation cannot reach: allocation failure, a blocking call that times out, a queue
that stays full. Closing them properly needs fault injection inside FreeRTOS, or a target with a
constrained heap. That is listed as future work, not claimed.

### 5.4 Verification versus validation

**Verification** asks whether the software does what the requirements say. It is done by test,
for all 28 requirements. **Validation** asks whether the requirements are right for the mission.
It cannot be done by test, and these items were judged by review:

| Review item | Judgement | Reviewed by |
|---|---|---|
| Requirement completeness and consistency | 28 requirements; the freeze table records every change and its reason; a reviewer question list in `docs/12-capstone-baseline.md` (for example: no scenario injects two faults at once) | author at the freeze; instructor feedback on the weekly pull requests |
| FDIR thresholds and timing (6.0 V fault, 2-cycle persistence, 3 rungs) | Taken from the labs, not from a mission power budget. Plausible for a small satellite, not validated against one. | author |
| Safe-mode configuration | SAFE is a mode flag in HK plus events. No load shedding or attitude change is modelled (section 7). | author |
| Event and report design | Every transition is one event, time-stamped; every failure always gets a report | author; instructor feedback on the weekly pull requests |
| Coding standard | `-Werror` with strict warnings, cppcheck and clang-tidy clean. No MISRA checker was run. | tools plus author |
| Shared-state discipline (SW-RT-02) | Turned into a run-time check (`must_hold_obdh`) in Session 17, after the Session 15 feedback found an unprotected mode variable (`docs/15-capstone-scn03.md`, seam 4) | instructor (Session 15), then test |

The requirements, scenarios and code were all written by one author, with an AI assistant. The
independent review was the instructor's feedback on each session's pull request. The Session 15
feedback on the mode variable is the clearest case of a defect found by review rather than by test.

## 6. Scenario results and evidence (test and run logs)

Every scenario runs the whole application: the six tasks plus the simulated ground station
playing the script. It is judged only on what the ground received and on the HK counters.

Each log in `capstone/report/evidence/` contains:
- the decoded downlink, and every packet in full;
- the scripted uplink frames;
- one line per frozen pass condition, with its check count;
- every passing assertion;
- the PASS line.

Regenerate them with `bash tools/collect_evidence.sh`. The CI run that produced the same results
is in `capstone/report/evidence/ci.md`.

| Scenario | Script | Log | Result | Requirements |
|---|---|---|---|---|
| SCN-01 nominal orbit | `tests/scenarios/SCN-01.scn` | `evidence/scn01.log` | PASS, 167 checks | SYS-01, SYS-03, SYS-04, SW-TM-01, SW-OB-02 |
| SCN-02 command round trip | `SCN-02.scn` | `evidence/scn02.log` | PASS, 37 checks | SYS-02, SW-TC-02, SW-TC-03 |
| SCN-03 fault to safe and ground recovery | `SCN-03.scn` | `evidence/scn03.log` | PASS, 157 checks | SYS-01, SYS-05, SYS-06, SW-FD-03, SW-FD-04, SW-OB-05 |
| SCN-04 watchdog (stretch) | `SCN-04.scn` | `evidence/scn04.log` | PASS, 47 checks | SYS-05, SYS-06, SW-FD-02 |
| SCN-05 store overflow | `SCN-05.scn` | `evidence/scn05.log` | PASS, 90 checks | SYS-04, SYS-06, SW-OB-04 |
| SCN-06 rejected command | `SCN-06.scn` | `evidence/scn06.log` | PASS, 39 checks | SYS-02, SW-TC-04 |

### 6.1 SCN-01 - nominal orbit (`evidence/scn01.log`)

- **Script.** In contact for cycles 0-4. Contact off from 5 to 15, which stores 10 cycles of HK.
  Contact back on at 15.
- **Shown.** One HK per cycle with no gap in the sequence count. The packets of cycles 5-14 are
  not sent live. On contact they arrive in production order, before any real-time HK, each
  carrying its production time. Nothing is lost.
- **Pass conditions:** `test_scn01_hk_per_cycle`, `_seq_no_gap`, `_stored_not_live`,
  `test_store_forward_order`, `_stamp_at_production`, `_no_loss`.

### 6.2 SCN-02 - command round trip (`evidence/scn02.log`)

- **Script.** TC[17,1] with ack 0x9 at cycle 3.
- **Shown.** The ground receives TM[1,1], TM[17,2] and TM[1,7], in that order, in cycle 3. Both
  Service 1 reports quote packet ID 0x1865 and sequence control 0xC1A5. The command ran exactly
  once, and HK continued undisturbed.
- **Bytes.** The command's exact octets and the HK packet of the same cycle are decoded in
  `evidence/packets.md`. An independent decoder recomputes the CRC (0x18CE) and it matches.

### 6.3 SCN-03 - fault to safe mode and ground recovery (`evidence/scn03.log`)

- **Script.** Out of contact. The bus voltage is forced to 5.5 V (below 6.0 V) from cycle 5. Contact
  at 15, TC[130,1] at 16, and the fault is cleared at 20.
- **Timeline.** Taken from the event time stamps, so it holds even for events that were stored:

| Cycle | On board | Ground sees |
|---|---|---|
| 5 | first faulty reading, held by the persistence filter | - |
| 6 | fault confirmed: TM[5,3] EVT_FAULT, source POWER | at 15 (stored) |
| 7, 8, 9 | one rung per cycle: retry, reset, switch (TM[5,1]) | at 15 (stored) |
| 10 | TM[5,4] EVT_SAFE_ENTER; HK mode SAFE, with no ground involvement | at 15 (stored) |
| 15 | contact: the 5 stored events drain **before** the stored HK (16 packets; the 2 oldest were overwritten during the 15-cycle outage) | 15 |
| 16 | TC[130,1]: TM[5,1] SAFE_EXIT (raised while the command executes), then its TM[1,1] and TM[1,7]; mode NOMINAL | 16 |
| 17 | fault still present: one filtered reading | - |
| 18, 19 | re-detected, rung 1 | 18, 19 |
| 20 | fault cleared: TM[5,2] EVT_RECOVERED | 20 |

- **Pass conditions** (each an `ok` line in the log): `test_scn03_event_sequence` (exactly these
  9 events), `_persistence`, `_recovery_ladder`, `_safe_entry`, `test_event_before_hk`,
  `_ground_exit`, `_redetect_and_recover`, `_no_event_loss`.
- **Stability.** SCN-03 passed 100 of 100 runs while other builds loaded the host.

### 6.4 SCN-04 - watchdog detects a stalled task (`evidence/scn04.log`)

- **Script.** The sampler's heartbeat is suppressed from cycle 5 to cycle 12, while the task keeps
  running.
- **Shown.**
  - Cycle 7: the fault is confirmed, source WATCHDOG, task mask 0x01 (sampler).
  - Cycles 8, 9, 10: the ladder runs.
  - Cycle 11: SAFE.
  - The vehicle stays in SAFE after the heartbeat resumes, because only a ground command leaves
    SAFE.

### 6.5 SCN-05 - store overflow out of contact (`evidence/scn05.log`)

- **Script.** Out of contact. The HK store is filled by injection (idle packets) at cycle 2. HK
  continues to cycle 12, and contact comes at 13.
- **Shown.**
  - The store holds exactly 16 at every cycle from 3 to 13.
  - OBDH HK reports `hk_dropped` as 4, then 10, then 13. It is still 13 after the drain, because
    the count is cumulative.
  - The drain is the newest 16 in FIFO order. HK 0 and 1 and OBDH HK 0 never arrive: the oldest
    are the ones lost.
  - No event is lost.

### 6.6 SCN-06 - rejected command (`evidence/scn06.log`)

- **Script.** Cycle 3: a TC[17,1] with a corrupted CRC. Cycle 4: TC[99,99], which is unknown.
  Cycle 5: a valid TC[17,1].
- **Shown.**
  - TM[1,2] with code 2 (CRC), quoting `18 65 C1 A5`.
  - TM[1,2] with code 5 (unknown command), quoting `18 65 C1 A6`.
  - Then TM[1,1], TM[17,2] and TM[1,7] for the valid command.
- **Negative assertion.** A failure report alone does not prove the command was not acted on.
  The harness therefore records the application's counters at the start of every cycle, and
  `test_scn06_not_executed` checks that `executed` did not move during either bad command's own
  cycle. `test_tc_reject` runs the other four malformed variants (truncated, length field, APID,
  PUS version) through the same path.

### 6.7 Failures found while bringing the scenarios up

These are the most useful evidence the campaign produced, because each is a defect the tests found.

| Found by | Defect | Fix |
|---|---|---|
| SCN-03 first run (hung after 1 packet) | Deadlock: a producer held `xObdhMutex` while blocked on the full downlink queue, and the downlink task waited for the same mutex | The downlink task never takes the mutex; its counter uses a critical section |
| SCN-03 flakiness (re-detection at 17, not 18) | Tasks anchored `vTaskDelayUntil` to their own first run. On the POSIX port start-up takes more than a tick, so TC[130,1] could run before that cycle's FDIR step | Every periodic task anchors at `APP_EPOCH` = tick 0; 100 of 100 runs under load |
| SW-FI-02 back-to-back check | HK stamps drifted by one tick in about 1 run in 10. The HK was stamped when the telemetry task got the CPU. The SCN-01 checks compare in cycles, so they never saw it | Stamp with the scheduled release, `obt_at_tick(last)`; 30 of 30 identical runs of both builds, in parallel under load |
| SCN-01 design | One HK per *sample* (5 Hz) in the brief; SYS-03 wants one per cycle | Mailbox plus a periodic telemetry task |
| SCN-01 design | Lab 01's profile dipped to 5.7 V: a "nominal" orbit would enter SAFE | A deterministic nominal profile; faults come only from the injector |
| Session 15 instructor feedback | Mode kept in an unprotected variable with two writers | The mode *is* the FDIR state, read under the mutex; later a run-time lock check |
| TM[131,3] bring-up | The 21-octet status report did not fit the 16-octet report slot | `UPLINK_MAX_TM_LEN` 32; `build_service_report()` checks capacity |

## 7. Limitations and future work (the hardware boundary)

The deliverable claims what it demonstrates and no more.

| Category | What it covers | What it therefore does not show | Evidence that would close it |
|---|---|---|---|
| **Simulated** | onboard computer and RTOS (FreeRTOS POSIX port on Linux); sensor values (a generated profile); the RF link and ground station (in-process buffers); onboard time (the scheduler tick); faults (injection) | behaviour on a flight processor and flight RTOS; real sensor noise; link errors, latency and bandwidth; a real time source | port to a target board; hardware-in-the-loop (HIL) with a real transceiver; a ground station such as YAMCS or COSMOS on the real link |
| **Verified by test** | TM/TC encoding and parsing; routing, store-and-forward and the overflow policy; the FDIR logic and its events; command verification and rejection; sequence wrap; task priorities and lock discipline; injection isolation and inertness | worst-case execution time and schedulability on target: the POSIX port's ticks are logical, so it proves ordering, not timing | WCET measurement and response-time analysis on target (processor-in-the-loop, PIL); a stress test with a TC flood during a fault |
| **Validated by review only** | requirement completeness; thresholds; safe-mode appropriateness; event design; coding standard | that the thresholds match a real power and thermal budget; MISRA C compliance | a mission power budget; a MISRA checker run; an independent review of the requirement set |
| **Needs target hardware (out of scope)** | - | hardware watchdog and OBC reset; radiation effects (single-event upsets in RAM, EDAC); real attitude and power control; recovery actions that actually reset or switch a device | HIL with fault insertion at the electrical level |

**Known simplifications in the software itself:**
- **The HK production time is in the first payload field,** not in a PUS-C TM secondary-header
  time field. The lab header has none, and widening it would change every TM packet.
- **Onboard time is the tick.** It wraps after 49.7 days and has no hardware counter behind it.
- **FDIR recovery actions** (retry, reset, switch) are requested, recorded and reported, but there
  is no device to act on.
- **No FDIR housekeeping packet.** The ground sees the FDIR state through the HK mode byte and
  the events.
- **TM has no packet error control,** and there is no frame layer below the packets.
- **The services in the mission range** (130-132) implement a small subset of PUS ST[15] and
  ST[09].
- **Coverage.** Every untaken branch is listed and justified in 5.3, but they are not tested.
  The `app.c` failure paths are the largest group.

**Future work, in the order I would do it:**
1. Fault injection inside the RTOS (failed allocation, queue timeouts) to close the `app.c` gaps.
2. A two-fault scenario, for example low voltage during a stalled task. No current scenario
   injects two faults at once.
3. Move the time stamp into a proper PUS-C time field.
4. Port to a target board, and measure WCET and response times.

## 8. Conclusion

Acceptance criteria, Session 13 section 7, item by item:

| Criterion | Result | Evidence |
|---|---|---|
| Every requirement verified, `--strict` passes | **28 / 28**, 0 pending | `tools/check_traceability.sh --strict`; Appendix A |
| All frozen scenarios pass in CI | **6 / 6** (SCN-04, the stretch scenario, included) | `evidence/scn01.log`..`scn06.log`, `evidence/ci.md` |
| Coverage: overall lines >= 80 %, FDIR branches >= 90 % | **98.4 %** and **93.6 %**, gate armed (`REQUIRE_ARMED=1` passes) | `evidence/coverage.md` |
| Uncovered defensive branches justified | every one, by file and line | section 5.3 |
| Static analysis clean | cppcheck (2 configurations), clang-tidy: 0 findings | CI |
| Fault injection absent from the flight build, inert when idle | compile, `nm` and back-to-back checks pass | section 4.5 |
| CI green | yes | `evidence/ci.md` |
| Report complete | 8 sections plus appendices, every claim pointing at a file | this document; `capstone_gates.sh report` |

**What I would do differently:**
- **Write the harness's evidence output first.** Per-check logging and full packet dumps came in
  the last session. Having them from Session 14 would have made each seam faster to diagnose.
- **Build the byte-for-byte comparison earlier.** The SW-FI-02 check found a timing defect that
  167 SCN-01 checks missed, because they judged in cycles.
- **Plan the store budget with the scenarios.** OBDH HK sharing the HK store forced two task
  table changes. A worked budget per scenario at the freeze would have shown that up front.

**What the stack is ready for.** It is a working, deterministic baseline:
- each requirement is linked to a test;
- every scenario is reproducible from a text script;
- every gate has been shown to go red when it should.

It is ready to be ported to a target board for timing measurement, and to connect to a real
ground segment through its existing CCSDS packet interface.

---

## Appendices

### A. Full traceability matrix

`capstone/traceability.md` at the final commit: 28 rows, every one `verified`. Each row names the
implementing functions, the tests (unit and scenario) and the scenario. The strict check's output:

```
$ bash tools/check_traceability.sh --strict
check_traceability.py: ok: 23 requirements, each with at least one executed test
check_capstone_traceability.py: ok (strict): 28 requirements, 6 scenarios, 28 verified, 0 pending
```

(The first line covers the 23 lab requirements of Sessions 3-12. The second covers the capstone's
28.)

### B. Build and run instructions

```
bash tools/scripts/fetch_freertos.sh          # once: the pinned FreeRTOS kernel (POSIX port)
bash tools/run_tests.sh                       # labs + capstone, gcc, -Werror; CC=clang, SAN=1 variants
bash tools/capstone_gates.sh all              # capstone tests, isolation, nm, back to back, coverage, cppcheck, report
bash tools/check_traceability.sh --strict     # acceptance: nothing pending
bash tools/demo_gates.sh                      # each gate goes red on an injected fault
bash tools/collect_evidence.sh                # regenerate capstone/report/evidence/
HARNESS_VERBOSE=1 build/capstone/test/test_scn03   # one scenario, every packet and assertion
build/capstone/test/capstone_app              # the nominal application (no test code)
```

### C. Oral defense

The slides are in `capstone/report/defense.md`: mission, architecture, the SCN-03 run, the
verification numbers, and the hardware boundary, for 10-12 minutes. Rehearsal answers to the
expected questions are in `capstone/report/defense-qa.md`.
