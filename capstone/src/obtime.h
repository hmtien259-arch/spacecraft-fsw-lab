/* capstone/src/obtime.h - the onboard clock (Session 15).
 *
 * One clock for the whole application: every producer reads onboard time through obt_now(), and
 * the OBDH's storage stamp is synchronised from it (app.c), so there is a single source of time
 * (SW-OB-03). On the host it is derived from the FreeRTOS tick (configTICK_RATE_HZ = 1000, so one
 * unit is 1 ms); a flight build would read the OBC's hardware time counter behind the same
 * interface.
 *
 * obt_set() is the time-set telecommand's action (TC[132,1], SW-OB-07, wired in app.c since
 * Session 17): it moves the clock so that obt_now() reads `t` at the moment of the call, and it
 * continues from there.
 */
#ifndef OBTIME_H
#define OBTIME_H

#include <stdint.h>

/* Current onboard time, in ticks since boot plus any offset set by obt_set(). Callable from any
 * task. Wraps after 2^32 ticks (about 49.7 days at 1 kHz). */
uint32_t obt_now(void);

/* Sets onboard time to `t` now (time correlation). Callable from any task. */
void obt_set(uint32_t t);

/* Onboard time of scheduler tick `tick` (with the current obt_set() offset). Session 17: HK is
 * stamped with the onboard time of its cycle's scheduled release, the instant the sample it reports
 * was scheduled, not the instant the telemetry task happened to run. On the POSIX port that run
 * time drifts by a tick when the host is busy, which made two runs of the same scenario downlink
 * different bytes (found by the SW-FI-02 back-to-back check, docs/16-capstone-scn0506.md). */
uint32_t obt_at_tick(uint32_t tick);

#endif /* OBTIME_H */
