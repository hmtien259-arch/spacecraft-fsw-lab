# Annotated packets - evidence for capstone/report/report.md sections 4.2 and 6

Both packets are taken byte for byte from `scn02.log` (SCN-02, commit 26b0ef8) and decoded by `tools/annotate_packets.py`, a decoder written independently of the onboard C code. All multi-octet fields are big endian.

## TM: housekeeping report TM[3,25], APID 100 (downlink packet [7], received in cycle 3)

29 octets: `08 64 C0 03 00 16 20 03 19 00 03 00 00 00 3C 40 FE 66 66 50 41 B0 00 00 41 8C 00 00 01`

| Octets | Bytes | Field | Value |
|---|---|---|---|
| 0-1 | `08 64` | packet ID: version (3 b) \| type (1 b) \| sec. header flag (1 b) \| APID (11 b) | `0000100001100100` = version 0, type 0 (TM), sec. header 1, APID 100 (0x064) |
| 2-3 | `C0 03` | packet sequence control: sequence flags (2 b) \| sequence count (14 b) | `1100000000000011` = flags 3 (standalone), count 3 |
| 4-5 | `00 16` | packet data length = octets after the primary header - 1 | 22, so 23 octets follow (total 29) |
| 6 | `20` | PUS TM version / ack nibble | 0x20 (PUS-C style, `PUS_TM_VERSION`) |
| 7 | `03` | service type | 3 (housekeeping) |
| 8 | `19` | message subtype | 25 (HK parameter report): TM[3,25] |
| 9-10 | `00 03` | message type counter | 3 (same as the CCSDS count, SW-TM-02) |
| 11-14 | `00 00 00 3C` | production time (u32, onboard ticks, 1 tick = 1 ms), SW-OB-03 | 60 ms after boot |
| 15-18 | `40 FE 66 66` | bus voltage (IEEE-754 f32) | 7.950 V |
| 19 | `50` | battery charge (u8) | 80 % |
| 20-23 | `41 B0 00 00` | OBC temperature (f32) | 22.00 degC |
| 24-27 | `41 8C 00 00` | battery temperature (f32) | 17.50 degC |
| 28 | `01` | mode (u8) | 1 (NOMINAL) |

Checks: length field agrees with the 29 octets received; version 0, TM, secondary header, standalone, APID 100: consistent. TM carries no packet error control in this stack (the lab TM format has none; the link layer is simulated).

The production time sits in the first payload field, not in a PUS-C TM secondary-header time field: the lab's 5-octet secondary header has none (report section 7).

## TC: perform connection test TC[17,1], APID 101 (uplinked in cycle 3)

13 octets: `18 65 C1 A5 00 06 29 11 01 00 00 18 CE`

| Octets | Bytes | Field | Value |
|---|---|---|---|
| 0-1 | `18 65` | packet ID: version (3 b) \| type (1 b) \| sec. header flag (1 b) \| APID (11 b) | `0001100001100101` = version 0, type 1 (TC), sec. header 1, APID 101 (0x065) |
| 2-3 | `C1 A5` | packet sequence control: sequence flags (2 b) \| sequence count (14 b) | `1100000110100101` = flags 3 (standalone), count 421 |
| 4-5 | `00 06` | packet data length = octets after the primary header - 1 | 6, so 7 octets follow (total 13) |
| 6 | `29` | PUS version (4 b) \| acknowledgement flags (4 b) | `00101001` = PUS version 2 (PUS-C), ack 0x9: acceptance + completion reports requested |
| 7 | `11` | service type | 17 |
| 8 | `01` | message subtype | 1: TC[17,1] (perform connection test) |
| 9-10 | `00 00` | source ID | 0 |
| - | - | application data | none (TC[17,1] takes no arguments) |
| 11-12 | `18 CE` | packet error control: CRC-16/CCITT-FALSE over octets 0-10 | 0x18CE; recomputed here 0x18CE: match |

Checks, in the order `tc_parse()` applies them: size within 13-256 octets; length field agrees with the 13 octets received; CRC; version 0, TC, secondary header, standalone; APID 101; PUS version 2: all pass.

The command reports quote octets 0-3 back (packet ID 0x1865, sequence control 0xC1A5), which is how the ground matches TM[1,1] and TM[1,7] to this command (scn02.log).

