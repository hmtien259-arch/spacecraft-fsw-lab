/* capstone/src/sensors.c - deterministic nominal sensor profile (see sensors.h). */
#include "sensors.h"

#include "fault_inject.h"

#define SENSORS_PROFILE_LEN 10u

void sensors_profile(uint32_t n, spacecraft_state *s) {
    /* A gentle orbit-like variation, all inside the nominal limits. */
    static const float bus_v[SENSORS_PROFILE_LEN] = {
        8.10f, 8.08f, 8.05f, 8.02f, 7.98f, 7.95f, 7.97f, 8.00f, 8.04f, 8.07f
    };
    const uint32_t i = n % SENSORS_PROFILE_LEN;
    s->bus_voltage = bus_v[i];
    s->battery_pct = (uint8_t) (80u + i % 5u);
    s->temp_obc    = 21.0f + 0.2f * (float) i;
    s->temp_batt   = 17.0f + 0.1f * (float) i;
}

void sensors_read(spacecraft_state *s) {
    static uint32_t n; /* single caller: the sampler task */
    sensors_profile(n, s);
    n++;
    /* Fault entry point (SW-FI-01 pattern): a forced bus voltage flows through the normal sample
     * path, so the monitors see an injected fault exactly as they would see a real one. In a
     * nominal build FI_ACTIVE is the constant 0 and this block is removed by the compiler. */
    // cppcheck-suppress variableScope ; nominal build: FI_ACTIVE() is the constant 0, the frozen hook pattern (fault_inject.h)
    int fi_mv = 0;
    if (FI_ACTIVE(FI_LOW_VOLTAGE, &fi_mv)) {
        s->bus_voltage = (float) fi_mv / 1000.0f;
    }
}
