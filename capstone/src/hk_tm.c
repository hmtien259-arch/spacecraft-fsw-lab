/* capstone/src/hk_tm.c - housekeeping TM packet builder (see hk_tm.h). Reuses the lab 03 payload
 * serializer and the lab 04 TM packer, so the headers are built by the same code as every other
 * TM packet. */
#include "hk_tm.h"

#include "obdh.h"

size_t hk_tm_build(uint8_t *out, size_t cap, uint16_t *seq, uint32_t obt, const spacecraft_state *s) {
    if (out == NULL || seq == NULL || s == NULL) { return 0; }
    uint8_t pl[HK_TM_PAYLOAD_LEN];
    pl[0] = (uint8_t) (obt >> 24);
    pl[1] = (uint8_t) (obt >> 16);
    pl[2] = (uint8_t) (obt >> 8);
    pl[3] = (uint8_t) obt;
    (void) pus_serialize_hk_payload(pl + HK_TM_TIME_LEN, s->bus_voltage, s->battery_pct,
                                    s->temp_obc, s->temp_batt, (uint8_t) s->mode);
    const size_t n = obdh_pack_tm(out, cap, APID_HK, *seq, PUS_SERVICE_HOUSEKEEPING, PUS_HK_SUBTYPE,
                                  pl, sizeof(pl));
    if (n != 0u) { *seq = (uint16_t) ((*seq + 1u) & 0x3FFFu); }
    return n;
}

int hk_tm_time(const uint8_t *payload, size_t len, uint32_t *obt) {
    if (payload == NULL || obt == NULL || len < HK_TM_TIME_LEN) { return 0; }
    *obt = ((uint32_t) payload[0] << 24) | ((uint32_t) payload[1] << 16) |
           ((uint32_t) payload[2] << 8) | (uint32_t) payload[3];
    return 1;
}
