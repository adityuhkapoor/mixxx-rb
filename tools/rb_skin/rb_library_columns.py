#!/usr/bin/env python3
"""Rewrite Mixxx library column layout (header_state_pb) to rekordbox's order.

Usage: rb_library_columns.py [--dump] [mixxxdb.sqlite]   (Mixxx must be closed)
"""
import base64, sqlite3, sys, shutil
from pathlib import Path

DB = Path.home() / "Library/Containers/org.mixxx.mixxx/Data/Library/Application Support/Mixxx/mixxxdb.sqlite"

# rekordbox: # | Preview | Cover Art | Track Title | Artist | Album | Genre | BPM | Key | Rating | Duration | Grouping
# Calibrated widths avoid clipped headers ("Cover Art", "Duration") and fit cleanly
# inside both 1440px (1206px viewport) and 1512px (1278px viewport) MacBook screens
# (total 12-column width = 1198px, 11-column library width = 1164px).
RB_ORDER = [
    ("position", 34), ("preview", 106), ("coverart", 72), ("title", 224), ("artist", 170),
    ("album", 134), ("genre", 94), ("bpm", 72), ("key", 52), ("rating", 84),
    ("duration", 68), ("grouping", 88),
]
WIDTHS = dict(RB_ORDER)


def varint(buf, i):
    shift = val = 0
    while True:
        b = buf[i]; i += 1
        val |= (b & 0x7F) << shift; shift += 7
        if not b & 0x80:
            return val, i


def enc_varint(v):
    if v < 0:
        v += 1 << 64
    out = bytearray()
    while True:
        b = v & 0x7F; v >>= 7
        out.append(b | (0x80 if v else 0))
        if not v:
            return bytes(out)


def parse(buf):
    fields, i = [], 0
    while i < len(buf):
        key, i = varint(buf, i)
        fn, wt = key >> 3, key & 7
        if wt == 0:
            v, i = varint(buf, i)
        elif wt == 2:
            n, i = varint(buf, i); v = buf[i:i + n]; i += n
        else:
            raise ValueError(f"wire type {wt}")
        fields.append((fn, wt, v))
    return fields


def emit(fields):
    out = bytearray()
    for fn, wt, v in fields:
        out += enc_varint(fn << 3 | wt)
        if wt == 0:
            out += enc_varint(v)
        else:
            out += enc_varint(len(v)) + v
    return bytes(out)


def headers(raw):
    top = parse(raw)
    hs = []
    for fn, wt, v in top:
        if fn == 1:
            d = {f: val for f, _, val in parse(v)}
            hs.append(d)
    rest = [f for f in top if f[0] != 1]
    return hs, rest


def name(h):
    return h.get(5, b"").decode()


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    db = Path(args[0]) if args else DB
    con = sqlite3.connect(db)
    rows = con.execute("select name, value from settings where name like '%.header_state_pb'").fetchall()
    if "--dump" not in sys.argv and not db.with_suffix(".sqlite.bak").exists():
        backup = sqlite3.connect(db.with_suffix(".sqlite.bak"))
        con.backup(backup)
        backup.close()
    for key, val in rows:
        raw = base64.b64decode(val)
        hs, rest = headers(raw)
        if "--dump" in sys.argv:
            vis = sorted((h.get(4, 0), name(h)) for h in hs if not h.get(1, 0))
            print(key, [n for _, n in vis])
            continue
        order = [n for n, _ in RB_ORDER]
        by_name = {name(h): h for h in hs}
        visual = 0
        for n in order:
            if n in by_name:
                h = by_name[n]; h[1] = 0; h[2] = WIDTHS[n]; h[4] = visual; visual += 1
        for h in hs:
            if name(h) not in order:
                h[1] = 1; h[4] = visual; visual += 1
        # Mixxx restores header_state entries in list order as the visual
        # order (visual_index is ignored), so the list itself must be sorted.
        hs.sort(key=lambda h: h.get(4, 0))
        new_top = []
        for h in hs:
            new_top.append((1, 2, emit([(f, 2 if f == 5 else 0, h[f]) for f in sorted(h)])))
        con.execute("update settings set value=? where name=?",
                    (base64.b64encode(emit(new_top + rest)).decode(), key))
        print("rewrote", key)
    con.commit()


if __name__ == "__main__":
    main()
