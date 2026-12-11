#!/usr/bin/env python3
"""tools/annotate_packets.py - field-by-field decode of one TM and one TC packet (Session 18 evidence).

Usage: python3 -I tools/annotate_packets.py capstone/report/evidence/scn02.log [commit] > packets.md

Reads the bytes from a scenario run log written with HARNESS_VERBOSE=1 (the `raw:` lines: every
downlinked packet in full, and the scripted uplink frames as sent) and prints a Markdown table per
packet: octet offset, bytes, field, decoded value. It takes the first housekeeping packet (APID 100,
TM[3,25]) and the first uplinked telecommand.

The decoder is written independently of the C code (no shared tables): the bit layout comes from
CCSDS 133.0-B (primary header), the stack's PUS-C-style secondary headers (capstone/src/pus.h,
tc.h) and the HK payload layout (hk_tm.h). The TC's packet error control is recomputed here with
an independent CRC-16/CCITT-FALSE, so a decode that agrees with the onboard parser is a cross-check,
not a copy. Stdlib only.
"""
import re
import struct
import sys

MODES = {0: "BOOT", 1: "NOMINAL", 2: "SAFE"}


def crc16_ccitt_false(data):
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) if crc & 0x8000 else (crc << 1)
            crc &= 0xFFFF
    return crc


def hexs(b):
    return " ".join("%02X" % x for x in b)


def primary(p, rows):
    w0, w1, dl = struct.unpack(">HHH", bytes(p[0:6]))
    ver, typ, shf, apid = w0 >> 13, (w0 >> 12) & 1, (w0 >> 11) & 1, w0 & 0x7FF
    flags, count = w1 >> 14, w1 & 0x3FFF
    rows += [
        ("0-1", p[0:2], "packet ID: version (3 b) | type (1 b) | sec. header flag (1 b) | APID (11 b)",
         "`%s` = version %d, type %d (%s), sec. header %d, APID %d (0x%03X)"
         % (format(w0, "016b"), ver, typ, "TC" if typ else "TM", shf, apid, apid)),
        ("2-3", p[2:4], "packet sequence control: sequence flags (2 b) | sequence count (14 b)",
         "`%s` = flags %d (%s), count %d" % (format(w1, "016b"), flags,
                                            "standalone" if flags == 3 else "segment", count)),
        ("4-5", p[4:6], "packet data length = octets after the primary header - 1",
         "%d, so %d octets follow (total %d)" % (dl, dl + 1, dl + 7)),
    ]
    return ver, typ, shf, apid, flags, count, dl


def table(title, pkt, rows, notes):
    out = ["## %s" % title, "", "%d octets: `%s`" % (len(pkt), hexs(pkt)), "",
           "| Octets | Bytes | Field | Value |", "|---|---|---|---|"]
    for off, b, field, val in rows:
        cell = "`%s`" % hexs(b) if b else "-"
        out.append("| %s | %s | %s | %s |" % (off, cell, field.replace("|", "\\|"), val.replace("|", "\\|")))
    out += [""] + notes + [""]
    return "\n".join(out)


def tm_hk(p):
    rows = []
    ver, typ, shf, apid, flags, count, dl = primary(p, rows)
    pus_ver, svc, sub, ctr = p[6], p[7], p[8], struct.unpack(">H", bytes(p[9:11]))[0]
    rows += [
        ("6", p[6:7], "PUS TM version / ack nibble", "0x%02X (PUS-C style, `PUS_TM_VERSION`)" % pus_ver),
        ("7", p[7:8], "service type", "%d (housekeeping)" % svc),
        ("8", p[8:9], "message subtype", "%d (HK parameter report): TM[%d,%d]" % (sub, svc, sub)),
        ("9-10", p[9:11], "message type counter", "%d (same as the CCSDS count, SW-TM-02)" % ctr),
    ]
    obt = struct.unpack(">I", bytes(p[11:15]))[0]
    bus, = struct.unpack(">f", bytes(p[15:19]))
    batt = p[19]
    tobc, = struct.unpack(">f", bytes(p[20:24]))
    tbat, = struct.unpack(">f", bytes(p[24:28]))
    mode = p[28]
    rows += [
        ("11-14", p[11:15], "production time (u32, onboard ticks, 1 tick = 1 ms), SW-OB-03",
         "%d ms after boot" % obt),
        ("15-18", p[15:19], "bus voltage (IEEE-754 f32)", "%.3f V" % bus),
        ("19", p[19:20], "battery charge (u8)", "%d %%" % batt),
        ("20-23", p[20:24], "OBC temperature (f32)", "%.2f degC" % tobc),
        ("24-27", p[24:28], "battery temperature (f32)", "%.2f degC" % tbat),
        ("28", p[28:29], "mode (u8)", "%d (%s)" % (mode, MODES.get(mode, "?"))),
    ]
    ok = len(p) == dl + 7 and len(p) == 29 and ver == 0 and typ == 0 and shf == 1 and flags == 3 and apid == 100
    notes = ["Checks: length field agrees with the %d octets received; version 0, TM, secondary header, "
             "standalone, APID 100: %s. TM carries no packet error control in this stack (the lab TM "
             "format has none; the link layer is simulated)." % (len(p), "consistent" if ok else "**INCONSISTENT**"),
             "", "The production time sits in the first payload field, not in a PUS-C TM secondary-header time "
             "field: the lab's 5-octet secondary header has none (report section 7)."]
    return rows, notes, ok


def tc(p):
    rows = []
    ver, typ, shf, apid, flags, count, dl = primary(p, rows)
    sh = p[6]
    acks = [n for bit, n in ((8, "acceptance"), (4, "start"), (2, "progress"), (1, "completion")) if sh & bit]
    src = struct.unpack(">H", bytes(p[9:11]))[0]
    rows += [
        ("6", p[6:7], "PUS version (4 b) | acknowledgement flags (4 b)",
         "`%s` = PUS version %d (PUS-C), ack 0x%X: %s reports requested"
         % (format(sh, "08b"), sh >> 4, sh & 0xF, " + ".join(acks) if acks else "no")),
        ("7", p[7:8], "service type", "%d" % p[7]),
        ("8", p[8:9], "message subtype", "%d: TC[%d,%d]%s" % (p[8], p[7], p[8],
                                                         " (perform connection test)" if (p[7], p[8]) == (17, 1) else "")),
        ("9-10", p[9:11], "source ID", "%d" % src),
    ]
    app = p[11:-2]
    if app:
        rows.append(("11-%d" % (10 + len(app)), app, "application data", "%d octets" % len(app)))
    else:
        rows.append(("-", b"", "application data", "none (TC[17,1] takes no arguments)"))
    rx = struct.unpack(">H", bytes(p[-2:]))[0]
    calc = crc16_ccitt_false(p[:-2])
    n = len(p)
    rows.append(("%d-%d" % (n - 2, n - 1), p[-2:], "packet error control: CRC-16/CCITT-FALSE over octets 0-%d" % (n - 3),
                 "0x%04X; recomputed here 0x%04X: %s" % (rx, calc, "match" if rx == calc else "**MISMATCH**")))
    ok = rx == calc and len(p) == dl + 7 and ver == 0 and typ == 1 and shf == 1 and flags == 3 and apid == 101 and sh >> 4 == 2
    notes = ["Checks, in the order `tc_parse()` applies them: size within 13-256 octets; length field agrees "
             "with the %d octets received; CRC; version 0, TC, secondary header, standalone; APID 101; PUS "
             "version 2: %s." % (n, "all pass" if ok else "**FAIL**"),
             "", "The command reports quote octets 0-3 back (packet ID 0x%04X, sequence control 0x%04X), which "
             "is how the ground matches TM[1,1] and TM[1,7] to this command (scn02.log)."
             % struct.unpack(">HH", bytes(p[0:4]))]
    return rows, notes, ok


def main():
    if len(sys.argv) < 2:
        print(__doc__, file=sys.stderr)
        return 2
    path = sys.argv[1]
    rev = sys.argv[2] if len(sys.argv) > 2 else "?"
    lines = open(path, encoding="utf-8").read().splitlines()
    hks = []  # (index, cycle, bytes) of every HK packet
    tcpkt, tc_cycle = None, None
    for i, ln in enumerate(lines):
        m = re.match(r"\s+\[\s*(\d+)\] cycle\s+(\d+)\s+APID\s+100\s+.*TM\[3,25\]", ln)
        if m and i + 1 < len(lines) and "raw:" in lines[i + 1]:
            hks.append((m.group(1), int(m.group(2)), bytes(int(x, 16) for x in lines[i + 1].split("raw:")[1].split())))
        m = re.match(r"\s+cycle\s+(\d+)\s+\d+ bytes\s+raw:(.*)", ln)
        if m and tcpkt is None:
            tcpkt = bytes(int(x, 16) for x in m.group(2).split())
            tc_cycle = int(m.group(1))
    tc_where = "uplinked in cycle %s" % tc_cycle
    # the HK packet of the cycle the TC was uplinked in (non-zero count and time), else the first
    pick = [h for h in hks if h[1] == tc_cycle] or hks
    hk = pick[0][2] if pick else None
    hk_where = "downlink packet [%s], received in cycle %d" % (pick[0][0], pick[0][1]) if pick else ""
    if hk is None or tcpkt is None:
        print("annotate_packets: no HK raw line or no uplink frame in %s (run with HARNESS_VERBOSE=1)" % path,
              file=sys.stderr)
        return 1
    hk_rows, hk_notes, hk_ok = tm_hk(hk)
    tc_rows, tc_notes, tc_ok = tc(tcpkt)
    print("# Annotated packets - evidence for capstone/report/report.md sections 4.2 and 6\n")
    print("Both packets are taken byte for byte from `%s` (SCN-02, commit %s) and decoded by "
          "`tools/annotate_packets.py`, a decoder written independently of the onboard C code. "
          "All multi-octet fields are big endian.\n" % (path.split("/")[-1], rev))
    print(table("TM: housekeeping report TM[3,25], APID 100 (%s)" % hk_where, hk, hk_rows, hk_notes))
    print(table("TC: perform connection test TC[17,1], APID 101 (%s)" % tc_where, tcpkt, tc_rows, tc_notes))
    return 0 if hk_ok and tc_ok else 1


if __name__ == "__main__":
    sys.exit(main())
