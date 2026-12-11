# Capstone coverage - evidence for capstone/report/report.md section 5

Produced by `tools/capstone_gates.sh coverage` (gcc --coverage, gcov -b -c) at commit 26b0ef8:
every capstone test program plus the lab 03-06 unit tests, over capstone/src minus main.c.
Gate floors: overall lines >= 80 %, FDIR branches (capstone/src/*fdir*.c) >= 90 %.

| File | Lines | Branches taken |
|---|---|---|
| `capstone/src/app.c` | 180/186 (97%) | 45/70 |
| `capstone/src/ccsds.c` | 25/25 (100%) | 0/0 |
| `capstone/src/fdir_exec.c` | 62/62 (100%) | 13/17 |
| `capstone/src/fdir_monitor.c` | 64/64 (100%) | 54/54 |
| `capstone/src/fdir_step_gen.c` | 176/177 (99%) | 50/54 |
| `capstone/src/hk_tm.c` | 16/16 (100%) | 14/14 |
| `capstone/src/obdh.c` | 106/106 (100%) | 42/47 |
| `capstone/src/obtime.c` | 15/15 (100%) | 0/0 |
| `capstone/src/pus.c` | 37/37 (100%) | 0/0 |
| `capstone/src/rtos_hooks.c` | 0/6 (0%) | 0/0 |
| `capstone/src/sensors.c` | 14/14 (100%) | 2/2 |
| `capstone/src/sim_link.c` | 59/62 (95%) | 21/30 |
| `capstone/src/store.c` | 39/39 (100%) | 22/22 |
| `capstone/src/tc.c` | 54/54 (100%) | 48/48 |
| `capstone/src/uplink.c` | 95/95 (100%) | 62/68 |
| `capstone/src/verify.c` | 31/31 (100%) | 28/28 |

Overall lines 98.4% (floor 80%); FDIR branches 93.6% (floor 90%)

## Branches no test takes

One row per source line with at least one branch never taken (gcov 'taken 0' or 'never
executed'). Each is justified in the report, section 5.3.

| File | Line | Untaken / branches on the line | Source |
|---|---|---|---|
| `app.c` | 40 | 1/2 | `if (!held) { s_lock_violations++; }` |
| `app.c` | 49 | 1/2 | `if (len > sizeof(pb.data)) {` |
| `app.c` | 55 | 1/2 | `if (xQueueSend(xDownlinkQueue, &pb, pdMS_TO_TICKS(APP_DOWNLINK_SEND_WAIT_MS)) == pdPASS) {` |
| `app.c` | 68 | 1/2 | `if (xQueueReceive(xCommandQueue, &in, portMAX_DELAY) != pdPASS) { continue; }` |
| `app.c` | 97 | 1/2 | `packet_store *ps = (which == 1) ? &s_obdh.ev_store : &s_obdh.hk_store;` |
| `app.c` | 141 | 1/2 | `if (xQueueReceive(xFdirQueue, &st, portMAX_DELAY) != pdPASS) { continue; }` |
| `app.c` | 174 | 1/2 | `if (have) {` |
| `app.c` | 204 | 1/2 | `if (n != 0u) {` |
| `app.c` | 228 | 1/2 | `if (xQueueReceive(xDownlinkQueue, &out, portMAX_DELAY) != pdPASS) { continue; }` |
| `app.c` | 229 | 1/2 | `if (s_cfg.radio_tx != NULL) { s_cfg.radio_tx(s_cfg.radio_user, out.data, out.len); }` |
| `app.c` | 258 | 1/2 | `if (cfg == NULL) { return pdFAIL; }` |
| `app.c` | 260 | 2/4 | `if (cycle == 0u \|\| cycle % APP_SAMPLES_PER_CYCLE != 0u) { return pdFAIL; }` |
| `app.c` | 276 | 4/8 | `if (xObdhMutex == NULL \|\| xCommandQueue == NULL \|\| xDownlinkQueue == NULL \|\| xSta...` |
| `app.c` | 277 | 1/2 | `xFdirQueue == NULL) {` |
| `app.c` | 284 | 1/2 | `if (xTaskCreate(k_tasks[i].fn, k_tasks[i].name, APP_STACK_WORDS, NULL, k_tasks[i].prior...` |
| `app.c` | 294 | 1/4 | `for (; n < APP_N_TASKS && n < max; ++n) {` |
| `app.c` | 296 | 1/2 | `out[n].priority = s_task_handle[n] != NULL ? uxTaskPriorityGet(s_task_handle[n]) : 0u;` |
| `app.c` | 306 | 3/6 | `if (frame != NULL && len > 0u && len <= sizeof(pb.data)) {` |
| `app.c` | 313 | 1/2 | `if (ok != pdPASS) { s_stats.uplink_rejected++; }` |
| `fdir_exec.c` | 16 | 1/2 | `put_be32(pl, x->now != NULL ? x->now() : 0u);` |
| `fdir_exec.c` | 28 | 1/2 | `if (n == 0u) { x->n_event_lost++; return; }` |
| `fdir_exec.c` | 31 | 1/2 | `if (obdh_ingest(x->obdh, pkt, n) == DEST_DROP) { x->n_event_lost++; }` |
| `fdir_exec.c` | 37 | 1/2 | `if (out->overflow) { x->n_effect_overflow++; }` |
| `fdir_step_gen.c` | 20 | 1/2 | `if (out->n_effects < FDIR_GEN_MAX_EFFECTS) {` |
| `fdir_step_gen.c` | 33 | 1/2 | `if (e != NULL) {` |
| `fdir_step_gen.c` | 49 | 1/2 | `if (e != NULL) {` |
| `fdir_step_gen.c` | 59 | 1/2 | `if (e != NULL) {` |
| `obdh.c` | 55 | 1/2 | `if (c->downlink != NULL) { c->downlink(c->downlink_user, pkt, len); }` |
| `obdh.c` | 130 | 2/8 | `if (out == NULL \|\| (payload_len > 0 && payload == NULL) \|\| total > cap \|\|` |
| `obdh.c` | 131 | 1/2 | `total - CCSDS_PRI_HDR_LEN - 1u > 0xFFFFu) {` |
| `obdh.c` | 173 | 1/2 | `if (n != 0) { c->hk_seq = (uint16_t) ((c->hk_seq + 1u) % 16384u); }` |
| `sim_link.c` | 23 | 1/2 | `return xCaptureMutex != NULL ? pdPASS : pdFAIL;` |
| `sim_link.c` | 29 | 2/4 | `if (s_count < SIM_CAPTURE_MAX && len <= sizeof(s_log[0].pkt.data)) {` |
| `sim_link.c` | 48 | 1/2 | `if (p->on_cycle != NULL) { p->on_cycle(cyc); }` |
| `sim_link.c` | 54 | 1/2 | `if (e->call != NULL) { e->call(e->arg_a, e->arg_b); }` |
| `sim_link.c` | 67 | 2/4 | `if (plan == NULL \|\| plan->cycle_ms == 0u) { return pdFAIL; }` |
| `sim_link.c` | 69 | 1/2 | `if (plan->events[i].cycle < plan->events[i - 1].cycle) { return pdFAIL; } /* must be so...` |
| `sim_link.c` | 95 | 1/2 | `if (i < s_count) {` |
| `uplink.c` | 26 | 2/4 | `if (out->count >= UPLINK_MAX_TM_PER_TC \|\| len == 0) { return 0; }` |
| `uplink.c` | 39 | 1/2 | `return tm_out_add(out, n) ? VFAIL_NONE : VFAIL_EXEC_ERROR;` |
| `uplink.c` | 58 | 1/6 | `return app_len == 1u && (app[0] == CMD_STORE_ID_HK \|\| app[0] == CMD_STORE_ID_EVENT);` |
| `uplink.c` | 74 | 1/4 | `if (ctx->store_status_hook == NULL \|\| out->count >= UPLINK_MAX_TM_PER_TC) { return VF...` |
| `uplink.c` | 79 | 1/2 | `return tm_out_add(out, n) ? VFAIL_NONE : VFAIL_EXEC_ERROR;` |
