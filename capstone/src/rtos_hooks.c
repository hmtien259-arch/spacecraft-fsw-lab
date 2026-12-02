/* capstone/src/rtos_hooks.c - FreeRTOS hooks required by FreeRTOSConfig.h
 * (configCHECK_FOR_STACK_OVERFLOW = 2, configUSE_MALLOC_FAILED_HOOK = 1).
 *
 * Same behaviour as labs/02-rtos/freertos_hooks.c: both are fatal, loud, and stop the run. On the
 * host that means abort(); a flight build would record the cause and let the hardware watchdog
 * reset the OBC (the hardware boundary, report section 7).
 */
#include "FreeRTOS.h"
#include "task.h"

#include <stdio.h>
#include <stdlib.h>

void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName);
void vApplicationMallocFailedHook(void);

/* The signature is fixed by the kernel (task.h), so pcTaskName cannot be made const. */
// cppcheck-suppress constParameterPointer
void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName) {
    (void) xTask;
    fprintf(stderr, "FATAL: stack overflow in task \"%s\"\n", pcTaskName);
    fflush(stderr);
    abort();
}

void vApplicationMallocFailedHook(void) {
    fprintf(stderr, "FATAL: FreeRTOS heap allocation failed\n");
    fflush(stderr);
    abort();
}
