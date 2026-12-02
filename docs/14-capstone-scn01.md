# Session 15 - Capstone Integration, Nominal Orbit (SCN-01)

Code: `capstone/src/` (application), `capstone/tests/` (scenario, unit tests). Same commands as
Session 14:

```
bash tools/scripts/fetch_freertos.sh   # once: the pinned FreeRTOS kernel (V11.3.0)
bash tools/run_tests.sh                # labs + capstone, gcc; CC=clang, SAN=1 as before
bash tools/capstone_gates.sh test      # capstone only: build/capstone/test/test_scn01, test_scn02, ...
```

## What this slice adds

Session 14 carried a command end to end. This session adds the producing half and the
store-and-forward path, on the same backbone:

```
 vSamplerTask (+5) --xStateQueue, 1-slot mailbox--> vTelemetryTask (+2) --obdh_ingest()--+
   sensors_read(), 5 per HK cycle    latest sample    hk_tm_build(..., obt_now(), ...)   |
                                                      one Service 3/25 HK per cycle      |
 vReporterTask (+1) -- obdh_build_hk() every 5 cycles --> obdh_ingest() ----------------+
                                                                                        |
            obdh_route(): in contact -> downlink queue -> vDownlinkTask -> ground       |
                          out of contact -> HK store (16 slots)  <---------------------+
            app_set_contact(1) -> obdh_set_contact(): events, then HK, FIFO, to the downlink
                                  queue BEFORE any further packet is routed
```

| Brief's component | Where it is | Origin |
|---|---|---|
| onboard time `obt_now()` / `obt_set()` | `capstone/src/obtime.{c,h}` | new |
| `build_hk_tm()` | `capstone/src/hk_tm.{c,h}` (`hk_tm_build`, `hk_tm_time`) | new, over lab 04's `obdh_pack_tm()` and lab 03's payload serializer |
| `sample_state()` | `capstone/src/sensors.{c,h}` (`sensors_read`) | new nominal profile (see seam 2) |
| `spacecraft_state` | `capstone/src/hk_state.h` | moved from `labs/01-foundation/` |
| sampler and telemetry tasks, `xStateQueue` | `capstone/src/app.c` | new |
| `obdh_emit()` / `set_contact()` | already there: `obdh_ingest()` / `obdh_set_contact()` in `obdh.c` | lab 04, unchanged |
| OBDH housekeeping (store fill, drops) | reporter task in `app.c`, `obdh_build_hk()` | lab 04 |

## SCN-01 result

`capstone/tests/test_scn01.c` + `scenarios/SCN-01.scn` (contact on 0-4, off at 5, on at 15, end at
20) asserts the four frozen pass conditions of `capstone/scenarios.md`, which are stricter than the
brief's sketch (`count >= stored`, `seq increasing`):

| Check | Pass condition | Requirement |
|---|---|---|
| `test_scn01_hk_per_cycle` | exactly one HK packet stamped in each cycle 0..20 (21), Service 3/25 on APID_HK, no TC involved | SYS-03, SW-TM-01 |
| `test_scn01_seq_no_gap` | HK sequence counts on the downlink are 0..20, in order: each arrived exactly once | SW-TM-02 |
| `test_scn01_stored_not_live` | the 10 HK of cycles 5-14 arrive no earlier than cycle 15; all other HK arrive in the cycle they were produced, including after the drain | SW-OB-02 |
| `test_store_forward_order` | the stored 10 drain in production order, all of them **before** the cycle 15 real-time HK | SW-OB-02 |
| `test_scn01_stamp_at_production` | stamps strictly increase in downlink order; stored packets carry their production time, not the drain time | SW-OB-03 |
| `test_scn01_no_loss` | no event downlinked; every OBDH HK shows `hk_dropped` = 0; nothing lost or dropped anywhere | condition 4 |

`capstone/tests/test_hk_tm.c` adds the unit-level cases a 21-cycle run never reaches: exact header
bits (`test_hk_packet_header`), the 16383 -> 0 wrap and per-APID independence
(`test_seq_wrap_per_apid`), the stamp's byte position (`test_stamp_in_payload`), every routing row
and the counted drop of an unmapped APID (`test_route_table`), a too-small buffer, the sensor
profile staying inside its limits, and `obt_set()`.

```
== capstone: test programs
   ok: capstone/tests/test_hk_tm.c: HK-TM unit tests PASS (91 checks passed)
   ok: capstone/tests/test_scn01.c: SCN-01 PASS (166 checks passed)
   ok: capstone/tests/test_scn02.c: SCN-02 PASS (36 checks passed)
   ok: capstone/tests/test_tc_reject.c: TC-REJECT PASS (23 checks passed)
== capstone: nominal application
   ok: capstone: ground received 12 packet(s)
```

Same with clang and under ASan + UBSan; cppcheck clean; SCN-01 passed 30 of 30 back-to-back runs
(timing determinism, see "Phase alignment" below). The nominal application now also loses contact
for cycles 2-3: its log shows HK seq 2 and 3 drained at cycle 4, before seq 4.

Stretch goals: non-decreasing time stamps (done, strictly increasing), real-time HK after the
drain (done, in `test_scn01_stored_not_live`). The overflow stretch goal is left to SCN-05, which
needs the `FI_STORE_FULL` injector anyway; the store's overwrite policy is already unit tested in lab 04.

**SCN-02 still green, behaviour unchanged.** Its checks used to assert "exactly 3 packets on the
downlink". With housekeeping now flowing every cycle that would fail for a reason that has nothing to
do with commands, so SCN-02 and the rejection test now select the command APID before checking
(`tm_select_apid()` in the harness). The command reports, their order, identity and counts are
asserted exactly as before. SCN-02 also gained `test_scn02_hk_unaffected`: during the round trip
the HK stream continues one per cycle with no gap, and nothing appears on an unexpected APID.

## Seams found while wiring, and how they were resolved

| # | Mismatch | Resolution |
|---|---|---|
| 1 | The brief's telemetry task blocks on `xStateQueue` and builds one HK packet **per sample**, i.e. 5 Hz HK. SYS-03 and the frozen SCN-01 require one HK packet **per HK cycle** (21 in 21 cycles). | `xStateQueue` is a 1-slot mailbox (`xQueueOverwrite`); the telemetry task is periodic, one packet per cycle, from the latest sample. The sampler never blocks on a slow consumer. |
| 2 | Lab 01's `sample_state()` drops to 5.8 V and 5.7 V at its 5th and 6th samples, and `apply_limits()` latches SAFE on one reading. In a "nominal" orbit the HK would read SAFE from 200 ms after boot, and in Session 16 the FDIR would detect a fault nobody injected. | A new deterministic nominal profile (`sensors.c`), inside the limits (checked by `test_sensors_nominal`). Faults come only from the injector. The mode is not decided by the sampler (`apply_limits()` is replaced by the FDIR, lab 05's own conclusion). |
| 3 | Two clocks: lab 04's `obdh_ctx.onboard_time` (advanced by `obdh_tick()`, stamped at storage) and the brief's `obt_now()`. | `obt_now()` is the one clock. Before each produced packet enters the OBDH, the application sets the OBDH's store stamp from it. `obdh_tick()` stays for the lab 04 unit tests, which have no scheduler. |
| 4 | The brief's `obdh_emit()` / `set_contact()` re-implement routing and the drain. The drain in the sketch skips the event store (SW-OB-05 order) and runs without the OBDH mutex. | Not written. `obdh_ingest()` and `obdh_set_contact()` already do both, are unit tested, and `app_set_contact()` calls the latter under the mutex. The same decision as Session 14's seam 1. |
| 5 | OBDH HK and HK share the 16-slot HK store (lab 04 routing). At the task table's 1 s reporter period a 10-cycle outage stores 20 packets: SCN-01 would overwrite data and fail its own "no loss" condition. | Reporter period 5 cycles (`APP_OBDH_HK_EVERY_CYCLES`). Still rate monotonic: longest period, lowest priority. Task table updated in `docs/12-capstone-baseline.md`. |
| 6 | The application keeps producing during the harness's two settling cycles, so the ground also receives HK of cycles 21-22. | SCN-01 selects the HK packets **by their production stamp** (cycles 0..end), not by arrival. That is what a ground operator does too, and it only works because SW-OB-03 puts the time in the packet. |

## Deviations from the brief

- **Sampler priority: +5, above the command task (+3)**, as frozen in the Session 13 task table,
  not "below the command task". The sampler's job is a few microseconds and never blocks (a
  mailbox overwrite, no mutex), so it delays a command by at most one sample's execution. Below
  the command task, a burst of uplinked commands could delay sampling, and from Session 16 the
  FDIR is released by each sample: fault detection latency would then depend on uplink traffic.
- **Time stamp in the payload, not the secondary header.** The lab's 5-byte PUS TM secondary
  header has no time field. Widening it changes every TM packet and lab 03's byte-level tests.
  The HK payload starts with a 4-byte onboard time (`hk_tm.h`). Listed in the report's limitations.
- **Binaries**: `build/capstone/test/test_scn01` and `test_scn02` (the gate's build layout), not
  `build/capstone_scn01`. They print `SCN-01 PASS` / `SCN-02 PASS`.

## Phase alignment (why the scenario is deterministic)

All periodic tasks and the simulated ground station are created before the scheduler starts, so
they all release at tick 0, and their periods divide the HK cycle (sampler cycle/5, telemetry
cycle, reporter 5 cycles, ground station cycle). At every cycle boundary they are therefore ready
on the same tick and run in priority order: ground station (+6, applies the contact change), then
sampler (+5, fresh sample), then telemetry (+2, HK of this cycle from this cycle's sample). So
"HK of cycle 5 is stored" does not depend on host timing. FreeRTOS ticks are logical, so a slow
host (sanitizers) delays the run but cannot reorder it.

## Evidence that the new checks can fail

`bash tools/demo_gates.sh` (new cases, each caught by SCN-01 itself; the unit tests run first and
stay green, because these faults live in the integration):

```
RED    SCN-01: HK store not drained on contact                        CHECK FAILED capstone/tests/test_scn01.c:59: in_k == 1u
RED    SCN-01: store drains newest first (LIFO, not FIFO)             CHECK FAILED capstone/tests/test_scn01.c:107: pc == prev_pc + 1u
RED    SCN-01: HK not stamped at production (time 0)                  CHECK FAILED capstone/tests/test_scn01.c:123: s_hk[i].stamp > s_hk[i - 1u].stamp
RED    SCN-01: telemetry task produces HK every other cycle           CHECK FAILED capstone/tests/test_scn01.c:59: in_k == 1u
RED    SCN-01 checks silently not run                                 FAIL: capstone: .../test_scn01 printed no 'passed' line (did its checks run?)
```

## Coverage (capstone/src)

| File | Lines | Branches taken |
|---|---|---|
| `app.c` | 102/108 (94%) | 23/46 |
| `hk_tm.c` | 16/16 (100%) | 10/14 |
| `obdh.c` | 93/93 (100%) | 39/45 |
| `obtime.c` | 10/10 (100%) | 0/0 |
| `sensors.c` | 11/11 (100%) | 0/0 |
| others | unchanged from Session 14 | |

Overall lines 96.6% (floor 80%). The FDIR branch floor arms in Session 16. `obdh.c` reached 100%:
the HK store drain is now exercised by an integrated run.

## Traceability

11 of 28 requirements verified (Session 14: 5). New: SYS-03, SW-TM-01, SW-TM-02, SW-OB-01, SW-OB-02,
SW-OB-03. SYS-01 and SYS-04 have SCN-01 evidence but stay pending, as the rule says, until SCN-03 and
SCN-05 pass. SW-OB-07 stays pending: `obt_set()` exists and is tested, but no telecommand calls it yet.

## Between-session tasks

**Store capacity, HK rate, outage covered (for the PR).** The HK store holds `STORE_CAP` = 16
packets (64-byte slots, 1 KiB). It receives HK at 1 packet per cycle and OBDH HK at 1 per 5 cycles.
In any N consecutive out-of-contact cycles it stores at most N + ceil(N/5) packets, so an outage of
**13 cycles** never loses data (13 + 3 = 16), whatever the phase. That is 13 s at the flight cycle of
1 s, 260 ms in the test runs. SCN-01's 10-cycle outage (12 packets) fits. SCN-05 deliberately
exceeds it. A real LEO gap between passes is around 90 minutes: at 1 HK per second that is 5,400
packets, about 160 kB of 29-byte HK. So the 16-slot store is a lab value. A mission sizes the store
from the longest planned gap, and usually lowers the HK rate out of contact as well.

**Why drain in production order.** A ground operator rebuilds what happened on board from the
telemetry timeline. If stored housekeeping arrived out of order, a voltage drop and the recovery
after it could appear swapped, and cause and effect would be read backwards. Draining in FIFO
production order, with sequence counts and time stamps in every packet, gives the ground a timeline
it can trust without re-sorting, and any gap in the counts shows at once that data was lost.

**Components SCN-03 (fault to safe mode) will add.**
- The fault injector itself, `capstone/tests/fault_inject.c`, and the harness's `inject` / `clear`
  commands (refused today). The first product hook is `FI_LOW_VOLTAGE` in the sensor read.
- The FDIR task (+4, released by each sample): lab 05 monitors, the persistence filter and the
  generated lab 06 `fdir_step()`. This arms the 90 % FDIR branch coverage floor.
- Event reporting: Service 5 events on APID_EVENT through `obdh_ingest()`, into the event store
  out of contact, drained before HK (SW-OB-05).
- Vehicle mode owned by FDIR (SAFE in HK), FDIR housekeeping on APID_FDIR_HK.
- TC[130,1] exit-safe-mode reaching the FDIR through the command path (the handler exists in
  `uplink.c` but is not linked into a capstone test yet).
- The watchdog check (SW-FD-02) follows with SCN-04.
