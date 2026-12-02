/* capstone/src/app.h - the flight application: tasks, queues and the one OBDH data flow.
 *
 * Session 14 walking skeleton (SCN-02, the command round trip):
 *
 *   radio receiver --app_uplink_receive()--> xCommandQueue --> vCommandTask
 *        (simulated: sim_link.c)                                  |
 *                                         obdh_ingest(): TC -> uplink_handle_tc() (parse, dispatch,
 *                                         execute, Service 1 reports) -> reports re-enter the router
 *                                                                 |
 *   radio transmitter <-- cfg.radio_tx -- vDownlinkTask <-- xDownlinkQueue <-- OBDH downlink callback
 *
 * The command task does not parse or dispatch anything itself: obdh_ingest() and
 * uplink_handle_tc() (moved from labs 03 and 04) already do, and have unit tests. Re-implementing
 * them here, as the session sketch does, would create a second copy of the command path.
 *
 * Shared state: the OBDH context (router, stores, command counters) is used by every task that
 * produces or consumes packets, so it is accessed only while holding xObdhMutex (SW-RT-02).
 */
#ifndef APP_H
#define APP_H

#include "FreeRTOS.h"
#include "task.h"

#include "obdh.h"
#include "tc.h"

#include <stddef.h>
#include <stdint.h>

/* A packet moves between tasks by value in one fixed buffer, no dynamic allocation. Sized for the
 * largest legal telecommand (TC_MAX_PACKET_LEN = 256), not the store slot (MAX_PKT = 64): a legal
 * TC longer than 64 bytes must reach tc_parse() whole, or it would be rejected for the wrong
 * reason. Seam found while wiring: see docs/13-capstone-integration.md. */
#define APP_PKT_MAX TC_MAX_PACKET_LEN
typedef struct {
    uint8_t data[APP_PKT_MAX];
    size_t  len;
} packet_buf;

#define APP_COMMAND_QUEUE_LEN      8u
#define APP_DOWNLINK_QUEUE_LEN     16u
/* The OBDH downlink callback runs inside the producing task (command task today; telemetry and
 * FDIR later). If the downlink queue is full it waits this long for the lower-priority downlink
 * task to drain it, then counts the packet as lost. A contact start drains up to 2 x STORE_CAP
 * stored packets in one call, more than the queue holds, so waiting is the normal case there. */
#define APP_DOWNLINK_SEND_WAIT_MS  100u

/* Priorities: the actual FreeRTOS values, larger = higher (docs/12-capstone-baseline.md). */
#define APP_PRIO_COMMAND   ( tskIDLE_PRIORITY + 3 )
#define APP_PRIO_DOWNLINK  ( tskIDLE_PRIORITY + 2 )
#define APP_PRIO_SIM       ( tskIDLE_PRIORITY + 6 ) /* host-only simulation / test tasks */
#define APP_STACK_WORDS    ( configMINIMAL_STACK_SIZE * 2 )

/* Where downlinked packets go: the radio transmitter (simulated on the host). Called from the
 * downlink task only, one packet at a time, in downlink order. */
typedef void (*app_radio_tx_fn)(void *user, const uint8_t *pkt, size_t len);

typedef struct {
    app_radio_tx_fn radio_tx;
    void           *radio_user;
    int             in_contact; /* ground contact at start-up */
} app_config;

typedef struct {
    uint32_t uplink_frames;     /* frames handed to app_uplink_receive()           */
    uint32_t uplink_rejected;   /* longer than APP_PKT_MAX, or command queue full  */
    uint32_t tc_accepted;       /* uplink_ctx counters, see uplink.h               */
    uint32_t tc_rejected;
    uint32_t tc_dropped;
    uint32_t tc_executed;
    uint32_t conn_tests;
    uint32_t downlink_queued;   /* packets the OBDH handed to the downlink queue   */
    uint32_t downlink_lost;     /* downlink queue still full after the wait        */
    uint32_t downlink_sent;     /* packets given to the radio                      */
    uint32_t obdh_dispatched;
    uint32_t obdh_drop_unknown;
    uint32_t obdh_drop_malformed;
} app_stats;

/* Creates the mutex, queues, OBDH context and the application tasks. Call once, before
 * vTaskStartScheduler(). Returns pdPASS, or pdFAIL if any kernel object could not be created
 * (nothing is started in that case). */
BaseType_t app_create(const app_config *cfg);

/* The radio receiver's hand-off of one uplinked frame. Copies it onto the command queue without
 * blocking. Returns pdPASS if queued; pdFAIL (counted in uplink_rejected) if the frame is longer
 * than APP_PKT_MAX or the queue is full. Never parses the frame: that is the command task's job. */
BaseType_t app_uplink_receive(const uint8_t *frame, size_t len);

/* Sets the ground contact state. Entering contact drains the stores to the downlink. */
void app_set_contact(int in_contact);

/* Consistent snapshot of the counters, taken under the OBDH mutex. */
void app_get_stats(app_stats *out);

#endif /* APP_H */
