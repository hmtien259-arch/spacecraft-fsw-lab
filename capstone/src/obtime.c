/* capstone/src/obtime.c - the onboard clock, derived from the scheduler tick (see obtime.h). */
#include "obtime.h"

#include "FreeRTOS.h"
#include "task.h"

/* Difference between onboard time and the tick count. Written by obt_set() and read by obt_now()
 * from any task, so both access it inside a critical section: the read of the offset and of the
 * tick count then happen together, and a reader never sees half an update. */
static uint32_t s_offset;

uint32_t obt_now(void) {
    taskENTER_CRITICAL();
    const uint32_t t = s_offset + (uint32_t) xTaskGetTickCount();
    taskEXIT_CRITICAL();
    return t;
}

uint32_t obt_at_tick(uint32_t tick) {
    taskENTER_CRITICAL();
    const uint32_t t = s_offset + tick;
    taskEXIT_CRITICAL();
    return t;
}

void obt_set(uint32_t t) {
    taskENTER_CRITICAL();
    s_offset = t - (uint32_t) xTaskGetTickCount();
    taskEXIT_CRITICAL();
}
