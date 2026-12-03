/* capstone/src/fdir_exec.c - carries out the generated FDIR step's effects (see fdir_exec.h). */
#include "fdir_exec.h"

#include <string.h>

static void put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t) (v >> 24);
    p[1] = (uint8_t) (v >> 16);
    p[2] = (uint8_t) (v >> 8);
    p[3] = (uint8_t) v;
}

static void emit_event(fdir_exec *x, const fdir_gen_effect *e) {
    uint8_t pl[FDIR_EXEC_EVT_PAYLOAD_LEN];
    uint8_t pkt[MAX_PKT];
    put_be32(pl, x->now != NULL ? x->now() : 0u);
    pl[4]  = (uint8_t) (e->event_id >> 8);
    pl[5]  = (uint8_t) e->event_id;
    pl[6]  = e->state;
    pl[7]  = e->attempts;
    pl[8]  = e->worst;
    pl[9]  = e->source_mask;
    pl[10] = e->task_mask;
    pl[11] = e->event_id == EVT_RECOVERY_ACTION ? x->last_action : 0u;

    const size_t n = obdh_pack_tm(pkt, sizeof(pkt), APID_EVENT, x->ev_seq, PUS_SERVICE_EVENT,
                                  fdir_event_subtype((fdir_sev_t) e->severity), pl, sizeof(pl));
    if (n == 0u) { x->n_event_lost++; return; }
    x->ev_seq = (uint16_t) ((x->ev_seq + 1u) & 0x3FFFu);
    x->n_events++;
    if (obdh_ingest(x->obdh, pkt, n) == DEST_DROP) { x->n_event_lost++; }
}

/* Effects in the order the step requested them. The model puts REQ_RECOVER before the
 * EVT_RECOVERY_ACTION it reports, so the event can name the rung that was just run. */
static void run_effects(fdir_exec *x, const fdir_gen_out *out) {
    if (out->overflow) { x->n_effect_overflow++; }
    for (unsigned i = 0; i < out->n_effects; ++i) {
        const fdir_gen_effect *e = &out->effect[i];
        switch (e->kind) {
        case FDIR_GEN_FX_EVENT:
            emit_event(x, e);
            break;
        case FDIR_GEN_FX_RECOVER:
            x->last_action = e->action; /* simulated: no device to act on */
            x->n_recoveries++;
            break;
        case FDIR_GEN_FX_ENTER_SAFE: /* the mode follows the state: fdir_exec_mode() */
        default:
            break;
        }
    }
}

static int exit_safe_hook(void *user) { return fdir_exec_exit_safe((fdir_exec *) user); }

void fdir_exec_init(fdir_exec *x, obdh_ctx *obdh, fdir_time_fn now) {
    memset(x, 0, sizeof(*x));
    fdir_init_gen(&x->gen, (uint8_t) FDIR_CONFIRM_CYCLES);
    x->obdh = obdh;
    x->now = now;
    obdh->uplink.exit_safe_hook = exit_safe_hook;
    obdh->uplink.hook_user = x;
}

fdir_gen_state_t fdir_exec_cycle(fdir_exec *x, const spacecraft_state *s, health_t wd, uint8_t stalled) {
    uint8_t sources = 0;
    const health_t worst = fdir_evaluate(s, wd, &sources);
    const fdir_gen_in in = { .worst = (uint8_t) worst, .sources = sources, .stalled = stalled };
    fdir_gen_out out;
    memset(&out, 0, sizeof(out));
    x->last_worst = (uint8_t) worst;
    const fdir_gen_state_t st = fdir_step_gen(&x->gen, &in, &out);
    run_effects(x, &out);
    return st;
}

int fdir_exec_exit_safe(fdir_exec *x) {
    fdir_gen_out out;
    memset(&out, 0, sizeof(out));
    const int fired = fdir_exit_safe_gen(&x->gen, &out);
    run_effects(x, &out);
    return fired;
}

sc_mode_t fdir_exec_mode(const fdir_exec *x) {
    return x->gen.state == FDIR_GEN_STATE_SAFE ? MODE_SAFE : MODE_NOMINAL;
}
