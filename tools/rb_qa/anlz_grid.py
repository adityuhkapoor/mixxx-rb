#!/usr/bin/env python3
"""Decode rekordbox ANLZ*.DAT beatgrids (PQTZ) and file paths (PPTH).

Format per Deep Symmetry crate-digger anlz.adoc: big-endian; file header
'PMAI'; tagged sections each with fourcc, len_header (u32), len_tag (u32).
PQTZ body: u32 unknown, u32 0x80000, u32 num_beats, then entries of
u16 beat_number(1-4), u16 tempo (BPM*100), u32 time_ms.
"""
import glob, json, os, struct, sys

def parse(path):
    d = open(path, "rb").read()
    if d[:4] != b"PMAI":
        return None
    hdr_len = struct.unpack(">I", d[4:8])[0]
    pos = hdr_len; out = {"anlz": path}
    while pos + 12 <= len(d):
        tag = d[pos:pos+4]; lh, lt = struct.unpack(">II", d[pos+4:pos+12])
        if lt == 0: break
        body = d[pos+lh:pos+lt]
        if tag == b"PPTH":
            n = struct.unpack(">I", d[pos+12:pos+16])[0]
            out["path"] = d[pos+16:pos+16+n].decode("utf-16-be").rstrip("\x00")
        elif tag == b"PQTZ":
            n = struct.unpack(">I", d[pos+20:pos+24])[0]
            beats = [struct.unpack(">HHI", d[pos+lh+i*8:pos+lh+i*8+8]) for i in range(n)]
            out["beats"] = beats
        pos += lt
    return out

res = []
for f in glob.glob(os.path.expanduser(sys.argv[1]) + "/**/ANLZ0000.DAT", recursive=True):
    r = parse(f)
    if r and r.get("beats"):
        b = r["beats"]
        tempos = sorted({t for _, t, _ in b})
        first_downbeat = next((ms for n, _, ms in b if n == 1), None)
        res.append({"path": r.get("path"), "bpm": b[0][1] / 100, "tempos": [t/100 for t in tempos][:5],
                    "first_beat_ms": b[0][2], "first_downbeat_ms": first_downbeat, "beats": len(b)})
json.dump(res, sys.stdout, indent=1)
