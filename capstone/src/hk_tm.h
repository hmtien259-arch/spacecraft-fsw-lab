/* capstone/src/hk_tm.h - the housekeeping TM packet (Session 15; SW-TM-01, SW-TM-02, SW-OB-03).
 *
 * A CCSDS TM packet on APID_HK with a PUS Service 3, subtype 25 secondary header. Payload, big
 * endian:
 *
 *   obt u32 | bus_voltage f32 | battery_pct u8 | temp_obc f32 | temp_batt f32 | mode u8
 *   (4)       (the 14-byte lab 03 HK payload, pus_serialize_hk_payload)
 *
 * The production time (SW-OB-03) is the first field of the payload. A real PUS-C TM secondary
 * header carries the time itself, but the lab's 5-byte secondary header (pus.h) has no time
 * field, and widening it would change every TM packet and the lab 03 byte-level tests. Carrying
 * it in the payload meets the requirement ("carried in the packet, not only next to it in the
 * store"); moving it into the header is listed in the report's limitations.
 */
#ifndef HK_TM_H
#define HK_TM_H

#include "ccsds.h"
#include "hk_state.h"
#include "pus.h"

#include <stddef.h>
#include <stdint.h>

#define HK_TM_TIME_LEN    4u
#define HK_TM_PAYLOAD_LEN (HK_TM_TIME_LEN + PUS_HK_PAYLOAD_LEN)                    /* 18 */
#define HK_TM_LEN         (CCSDS_PRI_HDR_LEN + PUS_TM_SEC_HDR_LEN + HK_TM_PAYLOAD_LEN) /* 29 */

/* Builds one HK packet into out[0..cap) with sequence count *seq and production time `obt`, then
 * advances *seq by one, wrapping 16383 -> 0 (SW-TM-02; the caller owns one counter per APID).
 * Returns the packet length (HK_TM_LEN), or 0 if `cap` is too small (nothing written, *seq
 * unchanged). */
size_t hk_tm_build(uint8_t *out, size_t cap, uint16_t *seq, uint32_t obt, const spacecraft_state *s);

/* The production time carried in an HK packet's payload (`payload` points just after the PUS
 * secondary header). Returns 1 and sets *obt, or 0 if `len` is too short. */
int hk_tm_time(const uint8_t *payload, size_t len, uint32_t *obt);

#endif /* HK_TM_H */
