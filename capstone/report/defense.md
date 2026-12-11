---
marp: true
title: Mini Flight Software Stack - capstone defense
paginate: true
---

<!-- Capstone defense, 10-12 minutes. Each slide has a time budget and speaker notes (in HTML
comments, so a Marp or plain Markdown viewer hides them). Render with Marp
(`marp capstone/report/defense.md`), or present the Markdown as it is. Every number below is
from capstone/report/report.md and capstone/report/evidence/. -->

# Mini Flight Software Stack

**An integrated, fault-injection-verified FreeRTOS flight software stack**

Ho Manh Tien - Refonte Spacecraft Software Engineer program, capstone (Sessions 13-18)

28 / 28 requirements verified - 6 / 6 scenarios pass - lines 98.4 % - FDIR branches 93.6 % - CI green

<!-- 0:00-0:30. One sentence: "I integrated seven labs into one flight software stack and proved
with evidence, judged only on the downlink, that it meets 28 frozen requirements." -->

---

## 1. Mission: hours alone between ground passes

- Small LEO satellite: ~10 min of contact, a few passes a day
- Between passes the software must, by itself:
  - **keep observing**: sample, produce housekeeping, store it
  - **stay safe**: detect a fault, try to recover, else go to SAFE
  - **report on contact**: what happened, in order, with onboard time
  - **obey only valid commands**: reject the rest, without acting on them
- Capstone question: do the lab pieces, integrated under **one scheduler and one data flow**,
  meet a **frozen** requirement set, **with evidence**?

<!-- 0:30-1:30. Emphasise "evidence = what the ground receives", not internal variables. The
requirements were frozen in Session 13 and none changed afterwards. -->

---

## 2. Architecture: four layers, six tasks, one mutex

```
 Application  FDIR: monitors + watchdog -> GENERATED state machine (model) -> fdir_exec
 Services     CCSDS/PUS TM/TC, Service 1/5/17 + mission services 130-132 | OBDH router, 2 stores, 1 clock
 Tasks        sampler +5 | FDIR +4 | command +3 | telemetry +2 | downlink +2 | reporter +1   (FreeRTOS)
 Foundation   spacecraft state model, simulated sensors
 Test only    fault injector (-DFSW_TEST), scenario harness, simulated ground station (+6)
```

- **Rate monotonic**: shorter period, higher priority; tested on the live priorities
- **Sampler above FDIR**: FDIR is *released by* the sample, so it always judges fresh data
- **Mailboxes** (1 slot) for samples; **one mutex** for OBDH + FDIR + stats, checked at run time

<!-- 1:30-3:00. The labs each became a layer. Name one thing changed per layer: the generated FDIR
step is now the flight code; one onboard clock; tasks anchored at tick 0 for determinism. -->

---

## 3. Data flow: sample to downlinked packet

```
 sampler --mailbox--> telemetry --TM[3,25] HK, stamped at production--+
    \--mailbox--> FDIR --TM[5,x] events---------------------------------+--> obdh_ingest (mutex)
 ground --TC--> command task --TM[1,x] reports-------------------------+       |
                                                                               v
              in contact: downlink queue -> downlink task -> radio
              out of contact: event store | HK store (16 each, overwrite oldest, loss counted)
              on contact: drain EVENTS first, then HK, FIFO, then real time
```

<!-- 3:00-3:45. The point: every producer goes through one router under one lock, and the ground
gets events before housekeeping after an outage. -->

---

## 4. SCN-03: a fault, out of contact, nobody watching

Script: out of contact; **bus voltage forced to 5.5 V** (fault < 6.0 V) from cycle 5;
contact 15; **TC[130,1]** at 16; fault cleared at 20.

| Cycle | On board | Ground |
|---|---|---|
| 5 | first bad reading: **held** by the 2-cycle persistence filter | - |
| 6 | FAULT confirmed, TM[5,3] | stored |
| 7 / 8 / 9 | one rung per cycle: retry, reset, switch to redundant | stored |
| 10 | **SAFE**, TM[5,4], with no ground involvement | stored |
| 15 | contact: **5 events drain before the stored HK** | 15 |
| 16 | TC[130,1]: SAFE_EXIT event, TM[1,1], TM[1,7]; mode NOMINAL | 16 |
| 18-20 | fault still there: re-detected, then recovers at 20 | 18-20 |

<!-- 3:45-6:00, the centre of the talk. If there is a screen capture, play it here
(HARNESS_VERBOSE=1 build/capstone/test/test_scn03). Point at the "ok test_scn03_..." lines: each
is one frozen pass condition. Times come from the event stamps, so stored events still sit in
their cycle. -->

---

## 4b. SCN-03, as the ground received it

```
  [ 0] cycle 15  APID 102  seq 0  TM[5,3]   FAULT        stamp 0x78  = cycle 6
  [ 1..3]        APID 102         TM[5,1]   RECOVERY x3  stamps cycle 7, 8, 9
  [ 4] cycle 15  APID 102  seq 4  TM[5,4]   SAFE_ENTER   stamp 0xC8  = cycle 10
  [ 5] cycle 15  APID 100  ...    TM[3,25]  stored HK, mode byte 01, then 02 from cycle 10
  ...
  [23] cycle 16  APID 102  seq 5  TM[5,1]   SAFE_EXIT    stamp cycle 16
  [24] cycle 16  APID 101         TM[1,1]   accepted     18 65 C1 A5
  [25] cycle 16  APID 101         TM[1,7]   completed    18 65 C1 A5
  ok   test_scn03_event_sequence (47 checks) ... ok test_scn03_no_event_loss (3 checks)
  SCN-03 PASS (157 checks passed)
```

Full log: `capstone/report/evidence/scn03.log`

<!-- Optional slide if time allows; otherwise skip to verification. -->

---

## 5. Verification: four levels, every gate shown to go red

| Level | What it shows | Numbers |
|---|---|---|
| Unit | every branch, including inputs no scenario makes | TM/TC 181, HK 91, FDIR 77 checks |
| Integration | command path, all 5 malformed TC variants, store/time TCs, priorities, lock | 199 checks |
| Back to back | generated FDIR = hand-written; test build = nominal build, **byte for byte** | 2 comparisons |
| Scenario | the 6 frozen pass conditions, judged on the downlink only | 537 checks |

- Coverage: **lines 98.4 %** (floor 80), **FDIR branches 93.6 %** (floor 90), TM/TC branches 96.2 %
- cppcheck + clang-tidy clean; gcc, clang, ASan + UBSan; `--strict` traceability: **0 pending**
- `demo_gates.sh`: each gate goes red on an injected fault

<!-- 6:00-8:00. The best story: the byte-for-byte check (SW-FI-02) found HK stamps one tick late in
1 run in 10, which 167 SCN-01 checks missed because they compare in cycles. Fixed by stamping the
scheduled release. Mention the SCN-03 deadlock found on the first run. -->

---

## 6. Weakest coverage, and why it is acceptable

| Untaken | Why |
|---|---|
| `app.c` failure paths (task/queue creation, receive timeout, queue full) | host cannot fail them; each is counted, never silent |
| FDIR effect buffer overflow | buffer sized by the generator to the model's max; unreachable |
| `rtos_hooks.c` stack overflow / malloc failed | fatal by design: abort |
| `uplink.c` report buffer full | at most 2 of 4 slots used before a handler runs |

Every one is listed by file and line in `evidence/coverage.md` and justified in report 5.3.
**Future work**: fault injection *inside* the RTOS to close the `app.c` gaps.

<!-- 8:00-9:00. Say it before they ask: app.c branches are the weakest (45/70). -->

---

## 7. Limitations: the hardware boundary

| | |
|---|---|
| **Simulated** | OBC + RTOS (FreeRTOS POSIX port), sensors, RF link + ground station, clock, faults |
| **Tested** | encoding, routing, store-and-forward, FDIR logic, command rejection, priorities, lock discipline |
| **Reviewed only** | thresholds vs. a real power budget, safe configuration, MISRA |
| **Needs hardware** | WCET on target (PIL/HIL), hardware watchdog, radiation/SEU, real recovery actions |

Software simplifications: time stamp in the payload (no PUS-C time field), no TM CRC, recovery
actions recorded but not executed, no FDIR HK packet.

<!-- 9:00-10:30. POSIX ticks are logical: they prove ORDER, not TIMING. What would close each
gap: port to a board, WCET + response-time analysis, HIL. -->

---

## 8. Conclusion

- **28 / 28** verified, **6 / 6** scenarios, coverage above both floors, CI green
- Determinism by design (tick-0 alignment, scheduled-release stamps), so the evidence is reproducible
- The most useful evidence: **defects the tests found** (deadlock, phase drift, stamp jitter)
- Next: target board + timing, RTOS-level fault injection, a two-fault scenario

**Questions?**

<!-- 10:30-11:30. Close with "what I would do differently": evidence logging from the first
session, and the byte-for-byte comparison from the start. -->
