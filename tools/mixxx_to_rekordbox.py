#!/usr/bin/env python3
"""Export the Mixxx library (read-only) to a rekordbox XML file.

Usage: mixxx_to_rekordbox.py [--db PATH] [--out PATH]
Opens mixxxdb.sqlite with mode=ro; never writes to it. Stdlib only.

Units (from Mixxx source):
  * beats blob frame_position is in frames  -> seconds = frames / samplerate
  * cues.position / length are engine (stereo) samples -> seconds = pos / (2*samplerate)
"""
import argparse, os, sqlite3, struct, sys, urllib.parse
from xml.sax.saxutils import quoteattr

DEFAULT_DB = os.path.expanduser(
    "~/Library/Containers/org.mixxx.mixxx/Data/Library/Application Support/Mixxx/mixxxdb.sqlite")
DEFAULT_OUT = os.path.expanduser("~/Music/rekordbox-import/rekordbox.xml")

KINDS = {"mp3": "MP3 File", "m4a": "M4A File", "mp4": "M4A File", "aac": "M4A File",
         "wav": "WAV File", "aiff": "AIFF File", "aif": "AIFF File", "flac": "FLAC File"}


# ---------- minimal protobuf reader ----------
def _varint(b, i):
    r = s = 0
    while True:
        c = b[i]; i += 1
        r |= (c & 0x7F) << s; s += 7
        if not c & 0x80:
            return r, i

def pb_fields(b):
    """Yield (field_no, wire_type, value) for a protobuf message."""
    i, n = 0, len(b)
    while i < n:
        key, i = _varint(b, i)
        f, wt = key >> 3, key & 7
        if wt == 0:
            v, i = _varint(b, i)
        elif wt == 1:
            v = b[i:i + 8]; i += 8
        elif wt == 2:
            ln, i = _varint(b, i); v = b[i:i + ln]; i += ln
        elif wt == 5:
            v = b[i:i + 4]; i += 4
        else:
            raise ValueError("bad wire type %d" % wt)
        if i > n:
            raise ValueError("truncated")
        yield f, wt, v

def int32(v):
    v &= 0xFFFFFFFFFFFFFFFF
    if v >= 1 << 63:
        v -= 1 << 64
    return v

def decode_beat(b):
    pos = 0
    for f, wt, v in pb_fields(b):
        if f == 1 and wt == 0:
            pos = int32(v)
    return pos

def decode_beats(version, blob, sr):
    """Return (first_beat_seconds, bpm) or None."""
    if not blob or not sr or sr <= 0:
        return None
    blob = bytes(blob)
    try:
        if version and version.startswith("BeatGrid"):
            bpm, first = None, 0
            try:
                for f, wt, v in pb_fields(blob):
                    if f == 1 and wt == 2:
                        for f2, wt2, v2 in pb_fields(v):
                            if f2 == 1 and wt2 == 1:
                                bpm = struct.unpack("<d", v2)[0]
                    elif f == 2 and wt == 2:
                        first = decode_beat(v)
            except (ValueError, IndexError, struct.error):
                bpm = None
            if bpm is None and len(blob) == 16:  # legacy BeatGrid-1.0: double bpm, double firstBeat
                bpm, first = struct.unpack("<dd", blob)
            if not bpm or bpm <= 0 or bpm > 500:
                return None
            return first / sr, bpm
        if version and version.startswith("BeatMap"):
            beats = []
            for f, wt, v in pb_fields(blob):
                if f == 1 and wt == 2:
                    enabled = True; pos = 0
                    for f2, wt2, v2 in pb_fields(v):
                        if f2 == 1 and wt2 == 0: pos = int32(v2)
                        elif f2 == 2 and wt2 == 0: enabled = bool(v2)
                    if enabled:
                        beats.append(pos)
            if len(beats) < 2:
                return None
            beats.sort()
            span = beats[-1] - beats[0]
            if span <= 0:
                return None
            bpm = 60.0 * sr * (len(beats) - 1) / span
            return beats[0] / sr, bpm
    except (ValueError, IndexError, struct.error):
        return None
    return None


def location_url(path):
    return "file://localhost" + urllib.parse.quote(path, safe="/")

def a(name, val):
    return " %s=%s" % (name, quoteattr("" if val is None else str(val)))

def clean(s):
    # drop XML-illegal control chars
    if s is None:
        return ""
    return "".join(ch for ch in str(s) if ch in "\t\n\r" or ord(ch) >= 0x20)

RATING = {0: 0, 1: 51, 2: 102, 3: 153, 4: 204, 5: 255}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--db", default=DEFAULT_DB)
    ap.add_argument("--out", default=DEFAULT_OUT)
    args = ap.parse_args()

    con = sqlite3.connect("file:%s?mode=ro" % urllib.parse.quote(args.db), uri=True)
    con.row_factory = sqlite3.Row
    rows = con.execute("""
        SELECT l.*, t.location AS path, t.fs_deleted AS fs_deleted
        FROM library l LEFT JOIN track_locations t ON l.location = t.id
        ORDER BY l.id""").fetchall()

    cues = {}
    for c in con.execute("SELECT track_id, type, position, length, hotcue, label, color "
                         "FROM cues WHERE position >= 0 ORDER BY track_id, type, hotcue"):
        cues.setdefault(c["track_id"], []).append(c)

    skipped = {"mixxx_deleted": 0, "no_location": 0, "fs_deleted": 0, "missing_on_disk": 0}
    stats = {"tracks": 0, "tempo": 0, "tempo_fail": 0, "cues": 0, "no_sr": 0}
    track_xml = []
    exported = set()

    for r in rows:
        if r["mixxx_deleted"]:
            skipped["mixxx_deleted"] += 1; continue
        path = r["path"]
        if not path:
            skipped["no_location"] += 1; continue
        if r["fs_deleted"]:
            skipped["fs_deleted"] += 1; continue
        if not os.path.isfile(path):
            skipped["missing_on_disk"] += 1; continue

        tid = r["id"]
        sr = r["samplerate"] or 0
        if sr <= 0:
            stats["no_sr"] += 1
        ext = os.path.splitext(path)[1].lower().lstrip(".")
        bpm = r["bpm"] or 0.0
        attrs = (a("TrackID", tid) + a("Name", clean(r["title"]) or os.path.basename(path))
                 + a("Artist", clean(r["artist"])) + a("Composer", clean(r["composer"]))
                 + a("Album", clean(r["album"])) + a("Grouping", clean(r["grouping"]))
                 + a("Genre", clean(r["genre"]))
                 + a("Kind", KINDS.get(ext, ext.upper() + " File"))
                 + a("Size", os.path.getsize(path))
                 + a("TotalTime", int(round(r["duration"] or 0)))
                 + a("Year", clean(r["year"]))
                 + a("AverageBpm", "%.2f" % bpm)
                 + a("DateAdded", (r["datetime_added"] or "")[:10])
                 + a("BitRate", r["bitrate"] or 0)
                 + a("SampleRate", sr)
                 + a("Comments", clean(r["comment"]))
                 + a("PlayCount", r["timesplayed"] or 0)
                 + a("Rating", RATING.get(r["rating"] or 0, 0))
                 + a("Location", location_url(path))
                 + a("Tonality", clean(r["key"])))
        children = []

        tb = decode_beats(r["beats_version"], r["beats"], sr)
        if r["beats"] and tb is None:
            stats["tempo_fail"] += 1
        if tb:
            first, gbpm = tb
            period = 60.0 / gbpm
            bar = 4 * period
            # move the anchor back by whole bars so the grid covers the track start
            if first > 0:
                first -= int(first // bar) * bar
            elif first < 0:
                first += (int(-first // bar) + 1) * bar
            children.append("<TEMPO%s%s%s%s/>" % (a("Inizio", "%.3f" % first), a("Bpm", "%.2f" % gbpm),
                                                   a("Metro", "4/4"), a("Battito", "1")))
            stats["tempo"] += 1

        marks = []
        if sr > 0:
            for c in cues.get(tid, []):
                start = c["position"] / (2.0 * sr)
                label = clean(c["label"])
                col = c["color"] & 0xFFFFFF
                rgb = a("Red", (col >> 16) & 255) + a("Green", (col >> 8) & 255) + a("Blue", col & 255)
                if c["type"] == 2:
                    marks.append("<POSITION_MARK%s%s%s%s/>" % (a("Name", label), a("Type", 0),
                                                               a("Start", "%.3f" % start), a("Num", -1)))
                elif c["type"] == 1 and 0 <= c["hotcue"] <= 7:
                    marks.append("<POSITION_MARK%s%s%s%s%s/>" % (a("Name", label), a("Type", 0),
                                                                 a("Start", "%.3f" % start),
                                                                 a("Num", c["hotcue"]), rgb))
                elif c["type"] == 4 and c["length"] > 0:
                    end = (c["position"] + c["length"]) / (2.0 * sr)
                    num = c["hotcue"] if 0 <= c["hotcue"] <= 7 else -1
                    marks.append("<POSITION_MARK%s%s%s%s%s%s/>" % (
                        a("Name", label), a("Type", 4), a("Start", "%.3f" % start),
                        a("End", "%.3f" % end), a("Num", num), rgb if num >= 0 else ""))
        if marks:
            stats["cues"] += 1
        children += marks

        if children:
            track_xml.append("    <TRACK%s>\n%s\n    </TRACK>" % (
                attrs, "\n".join("      " + c for c in children)))
        else:
            track_xml.append("    <TRACK%s/>" % attrs)
        exported.add(tid)
        stats["tracks"] += 1

    def node_xml(name, track_ids, indent):
        ids = [t for t in track_ids if t in exported]
        pad = " " * indent
        body = "".join("%s  <TRACK%s/>\n" % (pad, a("Key", t)) for t in ids)
        return "%s<NODE%s%s%s%s>\n%s%s</NODE>\n" % (pad, a("Name", clean(name)), a("Type", 1),
                                                   a("KeyType", 0), a("Entries", len(ids)), body, pad)

    playlists = con.execute("SELECT id, name FROM Playlists WHERE hidden = 0 ORDER BY position, id").fetchall()
    pl_nodes = []
    for p in playlists:
        ids = [x[0] for x in con.execute(
            "SELECT track_id FROM PlaylistTracks WHERE playlist_id = ? ORDER BY position", (p["id"],))]
        pl_nodes.append(node_xml(p["name"], ids, 6))

    crates = con.execute("SELECT id, name FROM crates ORDER BY name").fetchall()
    cr_nodes = []
    for c in crates:
        ids = [x[0] for x in con.execute(
            "SELECT track_id FROM crate_tracks WHERE crate_id = ? ORDER BY track_id", (c["id"],))]
        cr_nodes.append(node_xml(c["name"], ids, 8))
    con.close()

    out = [
        '<?xml version="1.0" encoding="UTF-8"?>\n',
        '<DJ_PLAYLISTS Version="1.0.0">\n',
        '  <PRODUCT Name="rekordbox" Version="7.0.0" Company="AlphaTheta"/>\n',
        '  <COLLECTION Entries="%d">\n' % len(track_xml),
        "\n".join(track_xml), "\n  </COLLECTION>\n",
        "  <PLAYLISTS>\n",
        '    <NODE Type="0" Name="ROOT" Count="%d">\n' % (len(pl_nodes) + 1),
        "".join(pl_nodes),
        '      <NODE Type="0" Name="Crates" Count="%d">\n' % len(cr_nodes),
        "".join(cr_nodes),
        "      </NODE>\n    </NODE>\n  </PLAYLISTS>\n</DJ_PLAYLISTS>\n",
    ]
    os.makedirs(os.path.dirname(args.out), exist_ok=True)
    tmp = args.out + ".tmp"
    with open(tmp, "w", encoding="utf-8") as fh:
        fh.write("".join(out))
    os.replace(tmp, args.out)

    print("output:", args.out)
    print("tracks: %(tracks)d  with_beatgrid: %(tempo)d  beatgrid_decode_failed: %(tempo_fail)d  "
          "with_cues: %(cues)d  no_samplerate: %(no_sr)d" % stats)
    print("playlists: %d  crates: %d" % (len(pl_nodes), len(cr_nodes)))
    print("skipped:", skipped)

if __name__ == "__main__":
    main()
