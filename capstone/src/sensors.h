/* capstone/src/sensors.h - the simulated spacecraft sensors read by the sampler task (Session 15).
 *
 * Simulated, not verified (Session 13 scope boundaries): there is no hardware, so a deterministic
 * profile stands in for the ADCs. Deterministic on purpose, as in lab 01: the same run gives the
 * same telemetry, so scenarios can be compared back to back (SW-FI-02).
 *
 * Why not lab 01's sample_state()/apply_limits(): lab 01's profile drops below 6.0 V at its 5th
 * and 6th samples to exercise SAFE mode, and apply_limits() latches SAFE on that single reading.
 * In the capstone a fault comes only from the injector (FI_LOW_VOLTAGE, SCN-03: the hook in
 * sensors_read(), present only in -DFSW_TEST builds), and the decision
 * to enter SAFE belongs to the FDIR with its persistence filter (SW-FD-03, SW-FD-05). So the
 * nominal profile here stays inside every limit, and the mode is not decided by the sampler.
 */
#ifndef SENSORS_H
#define SENSORS_H

#include "hk_state.h"

#include <stdint.h>

/* Nominal limits the profile stays within (checked by test_sensors_nominal). */
#define SENSORS_BUS_V_MIN   7.80f
#define SENSORS_BUS_V_MAX   8.20f

/* Reads all sensors into `s`. The n-th call returns profile sample n (cyclic). `s->mode` is not
 * touched: it is the vehicle mode, owned by the application (by the FDIR from Session 16). */
void sensors_read(spacecraft_state *s);

/* Profile sample n, without advancing the read counter: lets a test know what the n-th read gives. */
void sensors_profile(uint32_t n, spacecraft_state *s);

#endif /* SENSORS_H */
