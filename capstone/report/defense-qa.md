# Capstone defense - rehearsal answers

Short answers to the questions the Session 18 brief lists, and a few more that a reviewer is likely
to ask. Each answer fits in about 30-60 seconds. It starts with the direct answer, then points at
the code or the evidence. Read aloud, they should sound like an explanation, not a recital.

---

## 1. Why a mutex and not a semaphore? And why rate-monotonic priorities?

**Mutex.** `xObdhMutex` protects state that several tasks read and write: the OBDH context, the
FDIR state and the statistics. In FreeRTOS a mutex differs from a binary semaphore in two ways:
- it has an **owner**;
- it has **priority inheritance**.

Inheritance matters here because the lock is shared across a wide priority range. FDIR (+4) and
the reporter (+1) both take it. Without inheritance:
1. the reporter takes the lock;
2. the command task (+3) preempts the reporter;
3. FDIR then waits on the command task, a task it outranks.

That is unbounded priority inversion, the failure that hit Mars Pathfinder. With inheritance, the
reporter runs at +4 while it holds the lock, so FDIR waits at most for the reporter's short
critical section.

Ownership also let me *test* SW-RT-02 instead of only reviewing it. `must_hold_obdh()` asks
`xSemaphoreGetMutexHolder()` whether the calling task holds the lock, at every shared access.
Every scenario asserts that the check ran and found no violation.

A semaphore is the right tool for *signalling* (an event happened, or N resources are free), not
for mutual exclusion. My signalling uses queues instead, because they carry the data as well: the
sample mailboxes, the command and downlink queues.

**Rate monotonic.** For fixed-priority preemptive scheduling of periodic tasks, rate-monotonic
assignment (the shorter the period, the higher the priority) is optimal. If any fixed-priority
assignment meets all deadlines, RM does too (Liu and Layland). The periodic tasks are:

| Task | Period | Priority |
|---|---|---|
| sampler | 200 ms | +5 |
| telemetry | 1 s | +2 |
| reporter | 1 s | +1 |

FDIR runs once per cycle, but it is *released by the sampler*. It sits just below the sampler for
a data-dependency reason: it must judge the sample that was just produced. Command and downlink
are aperiodic, so RM does not rank them. Each is placed by urgency, with the reason in the task
table:
- **command at +3:** below FDIR, so a TC flood cannot delay fault handling;
- **downlink:** it must not starve, because producers block on its queue.

`test_rate_monotonic_priorities` checks the order against the priorities the running application
reports.

**Honest limit.** RM tells me the *order*. Whether every deadline is *met* needs the worst-case
execution time (WCET) of each task on the target, and a response-time analysis. On the POSIX port
the ticks are logical, so I have shown ordering, not timing (report section 7).

---

## 2. Store-and-forward: what order, and what happens on overflow?

**Order.** While out of contact, each packet goes to one of two stores, 16 slots each: events in
one, HK and OBDH HK in the other. When contact starts, the event store drains **first**, then the
HK store, each in FIFO (production) order. Only then does real-time telemetry resume (SW-OB-02,
SW-OB-05). The two reasons:
- **Events drain first** because they are what the operator needs first after an outage: "the
  vehicle went to SAFE at cycle 10".
- **FIFO** because the ground reconstructs a timeline.

Every HK packet carries its production time in the packet (SW-OB-03), so even a stored packet is
placed correctly. SCN-03 shows the five stored events arriving before any stored HK.
`test_store_forward_order` (SCN-01) shows stored HK arriving in order, before real-time HK.

**Overflow.** The policy is **overwrite oldest**, with a **cumulative dropped count** sent to the
ground in OBDH housekeeping (APID 103).
- I keep the newest because, after a long outage, the current state of the spacecraft is worth
  more than the oldest history. "Refuse newest" would deliver a full store of stale data and lose
  the present.
- The loss is not silent: the count says exactly how much history is missing.
- A drain does not reset the count, and neither does a ground clear (TC[131,1]): a deliberate
  clear is not a loss.

SCN-05 fills the store by injection, then shows:
- the store is bounded at exactly 16;
- `hk_dropped` reads 4, then 10, then 13, and is still 13 after the drain;
- the 16 that drain are the newest, in FIFO order.

Events have their own store, so a flood of HK can never push out an event.

---

## 3. How does FDIR avoid reacting to a single noisy reading?

With a **persistence filter**. A FAULT must be seen on `FDIR_CONFIRM_CYCLES` = 2 consecutive
cycles before any action. A shorter one is counted as *filtered*, and nothing else happens
(SW-FD-05). Each cycle, the monitors classify the sample as OK, WARN or FAULT. The generated state
machine counts the streak, and only the second consecutive FAULT confirms.

Two places show it working:
- **SCN-03, cycle 5.** The first bad reading does nothing. The fault is confirmed at cycle 6.
  After the ground exits SAFE at 16, the fault is still present: cycle 17 is filtered again, and
  the fault is re-detected at 18.
- **Counters and unit tests.** `fdir_filtered` = 2 at the end of SCN-03. `test_persistence_filter`
  checks an isolated FAULT against consecutive ones.

**Trade-off.** Filtering costs one cycle of detection latency, 1 s in flight. From the first bad
reading to SAFE takes 5 cycles: confirm, then three rungs at one per cycle, then SAFE. For a power
fault that is acceptable. For a faster hazard you would add a separate, faster monitor rather
than drop the filter. (Whether 2 cycles is the *right* number is a validation question, answered
by review, not by test.)

---

## 4. How does the vehicle leave SAFE mode, and why only by ground command?

Only by **TC[130,1]**, the "exit safe mode" telecommand in the mission-specific service range
(SW-FD-03). The command path:
1. `uplink_handle_tc()` validates the command.
2. It reports acceptance (TM[1,1]).
3. It calls the FDIR through a hook (`fdir_exec_exit_safe()`), under the OBDH mutex.

If the vehicle is not in SAFE, the FDIR refuses, and the refusal is reported as a completion
failure (TM[1,8]), never ignored.

**Why only the ground.** SAFE means the onboard software has already tried its three recovery
actions and failed. Software that cannot fix the fault should not decide by itself that the fault
has gone away. A human with the full telemetry decides. Auto-exit risks oscillating: leave SAFE,
re-detect, re-enter. SCN-04 shows the rule holding: the watchdog fault disappears when the task's
heartbeat resumes, and the vehicle *stays* in SAFE.

**What happens after the exit.** SCN-03 shows it. After the ground exits at 16, the fault is still
present, so FDIR re-detects it at 18 and starts the ladder again from rung 1. The ground is never
locked out, and the protection is never switched off.

---

## 5. What is simulated, and how would this run on a real OBC?

**Simulated:**
- the onboard computer and RTOS: FreeRTOS's POSIX port, one Linux thread per task;
- the sensors: a deterministic profile;
- the RF link and ground station: in-process buffers;
- onboard time: the scheduler tick;
- every fault: entered through the test-only injector.

**Real, and the same code that would fly:**
- the CCSDS/PUS encoding and parsing;
- the router and the stores;
- the FDIR logic (generated from the model);
- the task structure, priorities, queues and mutex;
- the command validation.

**What the host cannot show:**
- **Timing.** POSIX ticks are logical, so I have shown that tasks run in the right *order*, not
  that they meet deadlines. That needs WCET on the target processor and a response-time analysis
  (PIL/HIL).
- **Hardware behaviour:** a hardware watchdog that resets the OBC; radiation effects (bit flips in
  RAM, which EDAC handles); real recovery actions (my retry, reset and switch rungs are requested,
  reported and recorded, but there is no device to act on).
- **A real link:** bit errors, framing, latency, bandwidth.

**To port it.** Replace the POSIX port with the kernel port for the board, `sensors.c` with
drivers, `sim_link.c` with the transceiver interface, and the tick-based `obtime.c` with the
hardware time counter behind the same interface. Keep `-DFSW_TEST` out of the flight build: the
`nm` check already proves the nominal binary contains no injector. On a larger mission the RTOS
might be RTEMS or VxWorks. The application code uses only queues, mutexes and delays, so it would
map across.

---

## 6. What is your weakest coverage, and why do you accept it?

Branch coverage in `app.c`: **45 of 70**. Overall lines are 98.4 %, FDIR branches 93.6 % and
TM/TC branches 96.2 %, so this is clearly the weakest spot.

The untaken branches are the task bodies' failure paths:
- a task, queue or mutex fails to create;
- `xQueueReceive(portMAX_DELAY)` returns without data;
- the downlink queue is still full after 100 ms;
- an oversized uplink frame;
- no sample in the mailbox.

A host run cannot make these happen. Creation fails only when the heap is exhausted, and the
malloc-failed hook stops the run first. An infinite wait does not return empty. Phase alignment
rules out the rate-related cases in every scenario. None is silent: each is counted
(`downlink_lost`, `uplink_rejected`, `hk_no_sample`), and the counters are in the stats the tests
read.

The other untaken branches are defensive guards that the public interfaces cannot reach. For
example:
- the generated FDIR's effect buffer is sized by the generator to the model's maximum;
- at most two report slots of four are in use before a command handler runs.

Every one is listed by file and line in `evidence/coverage.md`, and justified in report
section 5.3.

**How I would close it.** Fault injection *inside* the RTOS layer: a failing allocator, or a queue
wrapper that times out on demand. Alternatively, a target with a constrained heap. It is the first
item of future work.

In Session 18 I closed the TM/TC gap, from 77.8 % to 96.2 %, with unit tests:
- each malformed-header term on its own, with a valid CRC so that the header check is the one
  that fires;
- sequence counts 0, 16383 and 16384;
- every builder guard.

---

## Likely follow-ups

**Why generate the FDIR state machine instead of writing it by hand?**
- The model (`labs/06-mbd/fdir_model.txt`) is one reviewable table, with requirement IDs on its
  transitions.
- CI regenerates the code and fails if the committed C differs (`generate.py --check`), so a hand
  edit cannot slip in.
- The lab 06 back-to-back test compares the generated step with the hand-written reference.
- The step returns its effects instead of acting on them, so it is testable without a scheduler.

**How do you know the fault injector is not in the flight build?**
Three checks run in the gate:
1. The API is not declared without `-DFSW_TEST`.
2. Code that calls it does not compile without the flag, and does with it.
3. `nm` finds no `fault_*` symbol in the nominal binary, while the test archive does reference
   `fault_active`, so the check can tell the two builds apart.

Then SW-FI-02: with nothing injected, the test build downlinks **byte-identical** telemetry to the
nominal build.

**Your best bug?**
The SW-FI-02 byte comparison found HK time stamps one tick late, in about 1 run in 10. The
telemetry task stamped the time when it got the CPU, and a busy host delays that. 167 SCN-01
checks never saw it, because they compare time in cycles. The fix: stamp the *scheduled* release
time. After it, 30 of 30 runs were identical under load.

The other strong one: SCN-03's first run hung. A producer was holding the mutex while blocked on
the full downlink queue, and the downlink task needed the same mutex. Now the downlink task never
takes the mutex.

**What if a telecommand arrives while FDIR is running?**
The command task (+3) is below FDIR (+4) and needs the same mutex. It waits until FDIR finishes
its step, so the two never interleave in the shared state. Its frame waits in the 8-slot command
queue. A command is never lost silently: a full queue is counted (`uplink_rejected`).

**Why services 130-132 rather than PUS ST[15] (storage) and ST[09] (time)?**
The stack implements a small part of what those services define (clear, status and set time).
Using the standard numbers would claim conformance I have not tested. The mission range (128-255)
is the honest choice. The same applies to TC[130,1].

**Is the 80 % line floor meaningful when you are at 98 %?**
The floor is a regression guard: it catches a test being removed, not a target. Gaps are judged
by a person reading the untaken-branch list, which is why report 5.3 justifies each one.
`demo_gates.sh` shows the coverage gate does go red when an untested guard is added.
