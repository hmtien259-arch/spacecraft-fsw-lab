/* capstone/tests/fault_inject.c - the fault injector (TEST BUILD ONLY, see fault_inject.h).
 *
 * Lives in capstone/tests/, so it is linked only into test programs, and every function is inside
 * #if defined(FSW_TEST): compiled without the flag this file is empty. The nominal application
 * (capstone/src/main.c) never links it, and the capstone gate checks its binary has no fault_*
 * symbol (tools/capstone_gates.sh).
 *
 * Every fault has its own slot, so faults can overlap (the Session 16 sketch keeps one global
 * `g_active`, where injecting a second fault would silently clear the first). The slots are written
 * by the scenario's ground station task and read by the product hooks in other tasks, so every
 * access is inside a critical section.
 */
#include "fault_inject.h"

#if defined(FSW_TEST)

#include "FreeRTOS.h"
#include "task.h"

static struct {
    int active;
    int param;
} s_fault[FI_COUNT];

static int is_one_shot(fault_id_t id) { return id == FI_BAD_TC || id == FI_STORE_FULL; }

static int valid(fault_id_t id) { return id > FI_NONE && id < FI_COUNT; }

void fault_inject(fault_id_t id, int param) {
    if (!valid(id)) { return; }
    taskENTER_CRITICAL();
    s_fault[id].active = 1;
    s_fault[id].param = param;
    taskEXIT_CRITICAL();
}

void fault_clear(fault_id_t id) {
    if (!valid(id)) { return; }
    taskENTER_CRITICAL();
    s_fault[id].active = 0;
    taskEXIT_CRITICAL();
}

void fault_clear_all(void) {
    taskENTER_CRITICAL();
    for (int i = 0; i < (int) FI_COUNT; ++i) { s_fault[i].active = 0; }
    taskEXIT_CRITICAL();
}

int fault_active(fault_id_t id, int *param) {
    if (!valid(id)) { return 0; }
    int on;
    taskENTER_CRITICAL();
    on = s_fault[id].active;
    if (on) {
        if (param != NULL) { *param = s_fault[id].param; }
        if (is_one_shot(id)) { s_fault[id].active = 0; } /* acts once, then clears itself */
    }
    taskEXIT_CRITICAL();
    return on;
}

#else
/* Nominal build: nothing (ISO C does not allow an empty translation unit). */
typedef int fault_inject_nominal_build_is_empty;
#endif /* FSW_TEST */
