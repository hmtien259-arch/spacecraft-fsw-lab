/* capstone/src/obtime.h - the onboard clock (Session 15).
 *
 * One clock for the whole application: every producer reads onboard time through obt_now(), and
 * the OBDH's storage stamp is synchronised from it (app.c), so there is a single source of time
 * (SW-OB-03). On the host it is derived from the FreeRTOS tick (configTICK_RATE_HZ = 1000, so one
 * unit is 1 ms); a flight build would read the OBC's hardware time counter behind the same
 * interface.
 *
 * obt_set() exists for the time-set telecommand of SW-OB-07 (not wired yet): it moves the clock
 * so that obt_now() reads `t` at the moment of the call, and it continues from there.
 */
#ifndef OBTIME_H
#define OBTIME_H

#include <stdint.h>

/* Current onboard time, in ticks since boot plus any offset set by obt_set(). Callable from any
 * task. Wraps after 2^32 ticks (about 49.7 days at 1 kHz). */
uint32_t obt_now(void);

/* Sets onboard time to `t` now (time correlation). Callable from any task. */
void obt_set(uint32_t t);

#endif /* OBTIME_H */
