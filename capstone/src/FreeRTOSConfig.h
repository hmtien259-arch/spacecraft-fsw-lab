/* capstone/src/FreeRTOSConfig.h - kernel configuration for the capstone application.
 *
 * Starts from labs/02-rtos/FreeRTOSConfig.h (POSIX simulator port). Differences, each deliberate:
 *   - configUSE_TIMERS stays 0, so no timer service task exists and priority 6 is free. It is
 *     reserved for host-only simulation and test tasks (APP_PRIO_SIM in app.h), which never exist
 *     in a flight build. Application tasks use 1..5 (docs/12-capstone-baseline.md task table).
 *   - configASSERT also names the failed expression.
 */
#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

#include <stdint.h>

/* --- Scheduling: fixed-priority preemptive (SW-RT-01) --- */
#define configUSE_PREEMPTION                    1
#define configUSE_TIME_SLICING                  1
#define configUSE_PORT_OPTIMISED_TASK_SELECTION 0
#define configUSE_TICKLESS_IDLE                 0
#define configCPU_CLOCK_HZ                      ( 100000000UL )
#define configTICK_RATE_HZ                      ( 1000 )
#define configMAX_PRIORITIES                    ( 7 )
#define configMINIMAL_STACK_SIZE                ( ( unsigned short ) 1000 )
#define configMAX_TASK_NAME_LEN                 ( 16 )
#define configTICK_TYPE_WIDTH_IN_BITS           TICK_TYPE_WIDTH_32_BITS
#define configIDLE_SHOULD_YIELD                 1

/* --- Synchronisation: queues between tasks, mutex on shared state (SW-RT-02) --- */
#define configUSE_MUTEXES                       1
#define configUSE_RECURSIVE_MUTEXES             0
#define configUSE_COUNTING_SEMAPHORES           1
#define configUSE_QUEUE_SETS                    0
#define configQUEUE_REGISTRY_SIZE               10
#define configUSE_TASK_NOTIFICATIONS            1
#define configTASK_NOTIFICATION_ARRAY_ENTRIES   1

/* --- Software timers: off (see above) --- */
#define configUSE_TIMERS                        0
#define configUSE_EVENT_GROUPS                  0
#define configUSE_STREAM_BUFFERS                0
#define configUSE_CO_ROUTINES                   0

/* --- Memory: heap_3 (C library malloc) under the POSIX simulator; all queues and tasks are
 * created once at start-up, before the scheduler runs, and never freed. --- */
#define configSUPPORT_STATIC_ALLOCATION         0
#define configSUPPORT_DYNAMIC_ALLOCATION        1
#define configTOTAL_HEAP_SIZE                   ( ( size_t ) ( 64 * 1024 ) )
#define configAPPLICATION_ALLOCATED_HEAP        0

/* --- Hooks (capstone/src/rtos_hooks.c) --- */
#define configUSE_IDLE_HOOK                     0
#define configUSE_TICK_HOOK                     0
#define configUSE_MALLOC_FAILED_HOOK            1
#define configCHECK_FOR_STACK_OVERFLOW          2

#define configGENERATE_RUN_TIME_STATS           0
#define configUSE_TRACE_FACILITY                0
#define configUSE_STATS_FORMATTING_FUNCTIONS    0

/* --- API inclusion --- */
#define INCLUDE_vTaskPrioritySet                0
#define INCLUDE_uxTaskPriorityGet               1
#define INCLUDE_vTaskDelete                     1
#define INCLUDE_vTaskSuspend                    1
#define INCLUDE_xTaskDelayUntil                 1
#define INCLUDE_vTaskDelay                      1
#define INCLUDE_xTaskGetSchedulerState          1
#define INCLUDE_xTaskGetCurrentTaskHandle       1
#define INCLUDE_uxTaskGetStackHighWaterMark     1
#define INCLUDE_xTaskGetIdleTaskHandle          0
#define INCLUDE_eTaskGetState                   1
#define INCLUDE_xTimerPendFunctionCall          0
#define INCLUDE_xTaskAbortDelay                 0
#define INCLUDE_xTaskGetHandle                  0
#define INCLUDE_xSemaphoreGetMutexHolder        1 /* SW-RT-02 lock-holder check (app.c), Session 17 */
#define INCLUDE_xTaskResumeFromISR              0

/* A violated kernel invariant stops the run loudly (flight software philosophy, Sessions 4-5). */
#include <stdio.h>
#include <stdlib.h>
#define configASSERT( x )                                                                \
    if( ( x ) == 0 )                                                                     \
    {                                                                                    \
        fprintf( stderr, "configASSERT failed: %s (%s:%d)\n", #x, __FILE__, __LINE__ ); \
        fflush( stderr );                                                                \
        abort();                                                                         \
    }

#endif /* FREERTOS_CONFIG_H */
