/* capstone/src/fdir_monitor.c (split out of labs/05-fdir/fdir.c in Session 16) - health monitors,
 * watchdog, event names and severities. See fdir_monitor.h. */
#include "fdir_monitor.h"

/* ---- Monitors ------------------------------------------------------------- */

health_t health_worst(health_t a, health_t b) {
    return (a > b) ? a : b; /* OK < WARN < FAULT */
}

health_t monitor_power(const spacecraft_state *s) {
    if (s->bus_voltage < V_FAULT) { return HEALTH_FAULT; } /* generalizes the S3 check */
    if (s->bus_voltage < V_WARN)  { return HEALTH_WARN; }
    return HEALTH_OK;
}

health_t monitor_thermal(const spacecraft_state *s) {
    health_t h = HEALTH_OK;
    if (s->temp_obc  > OBC_TEMP_FAULT_C)       { h = health_worst(h, HEALTH_FAULT); }
    else if (s->temp_obc > OBC_TEMP_WARN_C)    { h = health_worst(h, HEALTH_WARN); }
    if (s->temp_batt > BATT_TEMP_HIGH_FAULT_C || s->temp_batt < BATT_TEMP_LOW_FAULT_C) {
        h = health_worst(h, HEALTH_FAULT);
    } else if (s->temp_batt > BATT_TEMP_HIGH_WARN_C || s->temp_batt < BATT_TEMP_LOW_WARN_C) {
        h = health_worst(h, HEALTH_WARN);
    }
    return h;
}

health_t monitor_battery(const spacecraft_state *s) {
    if (s->battery_pct < BATT_SOC_FAULT_PCT) { return HEALTH_FAULT; }
    if (s->battery_pct < BATT_SOC_WARN_PCT)  { return HEALTH_WARN; }
    return HEALTH_OK;
}

health_t fdir_evaluate(const spacecraft_state *s, health_t watchdog_result, uint8_t *sources) {
    health_t per[4] = {
        monitor_power(s), monitor_thermal(s), monitor_battery(s), watchdog_result
    };
    static const uint8_t bit[4] = {
        FDIR_SRC_POWER, FDIR_SRC_THERMAL, FDIR_SRC_BATTERY, FDIR_SRC_WATCHDOG
    };
    health_t worst = HEALTH_OK;
    for (int i = 0; i < 4; ++i) { worst = health_worst(worst, per[i]); }

    uint8_t mask = 0;
    if (worst != HEALTH_OK) {
        for (int i = 0; i < 4; ++i) {
            if (per[i] == worst) { mask |= bit[i]; }
        }
    }
    if (sources != NULL) { *sources = mask; }
    return worst;
}

/* ---- Watchdog ------------------------------------------------------------- */

void wd_init(watchdog_t *w) {
    for (int i = 0; i < N_TASKS; ++i) { w->last[i] = w->heartbeat[i]; }
}

void wd_kick(watchdog_t *w, int id) {
    if (id >= 0 && id < N_TASKS) { w->heartbeat[id]++; }
}

health_t watchdog_check(watchdog_t *w, uint8_t *stalled_mask) {
    health_t worst = HEALTH_OK;
    uint8_t mask = 0;
    for (int i = 0; i < N_TASKS; ++i) {
        uint32_t now = w->heartbeat[i];
        if (now == w->last[i]) {          /* did not move since last check: stuck */
            worst = HEALTH_FAULT;
            mask |= (uint8_t) (1u << i);
        }
        w->last[i] = now;
    }
    if (stalled_mask != NULL) { *stalled_mask = mask; }
    return worst;
}

/* ---- Events --------------------------------------------------------------- */

uint8_t fdir_event_subtype(fdir_sev_t sev) {
    switch (sev) {
    case SEV_INFO:   return 1u;
    case SEV_LOW:    return 2u;
    case SEV_MEDIUM: return 3u;
    case SEV_HIGH:   return 4u;
    }
    return 1u;
}

const char *fdir_event_name(uint16_t evt_id) {
    switch (evt_id) {
    case EVT_WARN:            return "WARN";
    case EVT_FAULT:           return "FAULT";
    case EVT_RECOVERY_ACTION: return "RECOVERY_ACTION";
    case EVT_RECOVERED:       return "RECOVERED";
    case EVT_SAFE_ENTER:      return "SAFE_ENTER";
    case EVT_SAFE_EXIT:       return "SAFE_EXIT";
    default:                  break;
    }
    return "?";
}
