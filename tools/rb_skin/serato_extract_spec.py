#!/usr/bin/env python3
"""Extract Serato DJ Pro ground truth into serato_binary_spec.json.

Sources, in order of authority:
  1. `pixel`   - measured from a capture of the running Serato DJ Pro window
                 (tools/rb_skin/serato_real_ref.png, `screencapture -l <wid> -o -x`).
  2. `strings` - hex colours / mode names embedded in the Serato DJ Pro executable.
  3. `both`    - present in the executable AND measured in the capture.
  4. `doc`     - Serato support documentation (secondary source).
  5. `unverified` - design choice with no Serato ground truth available.

The dj_resources_*.bin / userio_resources.bin bundles are encrypted (Shannon
entropy ~8.0 bits/byte, no container magic), so they are fingerprinted, not parsed.

Usage: serato_extract_spec.py [--ref serato_real_ref.png] [--out serato_binary_spec.json]
"""
from __future__ import annotations

import argparse
import collections
import hashlib
import json
import math
import plistlib
import re
import subprocess
from pathlib import Path

import numpy as np
from PIL import Image, ImageFont

HERE = Path(__file__).resolve().parent
APP = Path("/Applications/Serato DJ Pro.app")
RES = APP / "Contents/Resources"
EXE = APP / "Contents/MacOS/Serato DJ Pro"
HN_FONT = "/System/Library/Fonts/HelveticaNeue.ttc"


def hx(c) -> str:
    return "#%02X%02X%02X" % tuple(int(v) for v in c[:3])


def entropy(path: Path, n: int = 262144) -> float:
    d = path.read_bytes()[:n]
    c = collections.Counter(d)
    return -sum(v / len(d) * math.log2(v / len(d)) for v in c.values())


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def exe_strings() -> list[str]:
    out = subprocess.run(["strings", "-n", "6", str(EXE)], capture_output=True, text=True, errors="ignore").stdout
    return out.splitlines()


def region_modes(a: np.ndarray, box, n=4):
    x0, y0, x1, y1 = box
    c = collections.Counter(map(tuple, a[y0:y1, x0:x1].reshape(-1, 3)))
    tot = sum(c.values())
    return [(hx(k), round(v / tot, 3)) for k, v in c.most_common(n)]


def ink(a: np.ndarray, box, thr: int):
    x0, y0, x1, y1 = box
    s = a[y0:y1, x0:x1]
    m = s.mean(2) > thr
    ys = np.where(m.any(1))[0]
    xs = np.where(m.any(0))[0]
    if not len(ys):
        return None
    col = collections.Counter(map(tuple, s[m])).most_common(1)[0][0]
    return {"ink_h_px": int(ys[-1] - ys[0] + 1), "ink_w_px": int(xs[-1] - xs[0] + 1), "color": hx(col)}


def runs(line: np.ndarray, min_len: int):
    out, s = [], 0
    for i in range(1, len(line) + 1):
        if i == len(line) or tuple(line[i]) != tuple(line[s]):
            if i - s >= min_len:
                out.append((s, i - s, hx(line[s])))
            s = i
    return out


def hn_px_for_ink(text: str, ink_logical: float) -> float:
    """Helvetica Neue pixel size whose rendered ink height of `text` equals ink_logical."""
    f = ImageFont.truetype(HN_FONT, 200, index=0)
    l, t, r, b = f.getbbox(text)
    return round(ink_logical * 200.0 / (b - t), 1)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--ref", type=Path, default=HERE / "serato_real_ref.png")
    ap.add_argument("--out", type=Path, default=HERE / "serato_binary_spec.json")
    args = ap.parse_args()

    info = plistlib.loads((APP / "Contents/Info.plist").read_bytes())
    bins = {}
    for name in ["dj_resources_dark.bin", "dj_resources_fonts.bin", "dj_resources_common.bin",
                 "dj_resources_shaders.bin", "sdj_variant_resources.bin", "userio_resources.bin"]:
        p = RES / name
        bins[name] = {"bytes": p.stat().st_size, "entropy_bits_per_byte": round(entropy(p), 3),
                      "head_hex": p.read_bytes()[:8].hex(),
                      "status": "encrypted (no container magic, entropy ~8.0); not parseable offline"}

    strs = exe_strings()
    blob = "\n".join(strs)
    exe_hex = sorted(set(m.upper() for m in re.findall(r"#[0-9A-Fa-f]{6}\b", blob)))
    modes = sorted(set(m.strip() for m in re.findall(r": (Vertical|Extended|Stack) Mode", blob)))
    classes = sorted(set(re.findall(r"(CGUIVerticalFlowContainer|BeatMatchingDisplay|CGUISeratoTempoMatchingDisplay|"
                                    r"CUserIOPlatterControl|PlatterRingLedControl|WaveformView)", blob)))

    im = Image.open(args.ref).convert("RGB")
    a = np.asarray(im).astype(int)
    scale = 2 if im.width > 2400 else 1
    L = lambda v: round(v / scale, 1)  # noqa: E731

    regions = {
        "toolbar": (0, 70, a.shape[1], 135),
        "deck1_header_block": (8, 139, 1323, 310),
        "deck2_header_block": (1700, 139, 3016, 310),
        "center_mixer_block": (1335, 139, 1690, 310),
        "waveform_area": (8, 315, 3016, 640),
        "library_table": (420, 760, 2500, 1700),
    }
    region_palette = {k: region_modes(a, b) for k, b in regions.items()}

    title_ink = ink(a, (126, 205, 1040, 290), 40)
    decknum_ink = ink(a, (15, 205, 62, 290), 60)
    sync_ink = ink(a, (1160, 150, 1250, 185), 60)
    off_ink = ink(a, (1110, 150, 1150, 185), 30)
    row_ink = ink(a, (570, 770, 760, 805), 60)
    hdr_ink = ink(a, (570, 735, 640, 760), 60)

    # Header geometry from run-length profiles through the deck 1 block.
    col_profile = runs(a[100:660, 600], 3)
    row_title = runs(a[250, 0:1330], 6)
    row_transport = runs(a[170, 0:1330], 6)

    key_px = [tuple(c) for c in a[825:850, 1960:2000].reshape(-1, 3) if sum(c) > 300]
    key_accent = hx(collections.Counter(key_px).most_common(1)[0][0])
    blue_btn = region_modes(a, (120, 85, 140, 115), 1)[0][0]
    meter_px = [tuple(c) for c in a[85:120, 2930:2960].reshape(-1, 3) if c[1] > 150 and c[0] < 140]
    meter_green = hx(collections.Counter(meter_px).most_common(1)[0][0])

    measured = {r[0] for v in region_palette.values() for r in v}
    measured |= {title_ink["color"], decknum_ink["color"], sync_ink["color"], off_ink["color"],
                 row_ink["color"], hdr_ink["color"], key_accent, blue_btn, meter_green}
    both = sorted(set(exe_hex) & measured)

    def P(value, prov, **extra):
        d = {"value": value, "provenance": prov}
        d.update(extra)
        return d

    deck_frame = region_palette["deck1_header_block"][1][0]
    spec = {
        "schema": "serato_binary_spec/v2",
        "app": {"path": str(APP), "bundle_id": info.get("CFBundleIdentifier"),
                "version": info.get("CFBundleShortVersionString"), "build": info.get("CFBundleVersion"),
                "executable_sha256": sha256(EXE)[:32], "executable_bytes": EXE.stat().st_size,
                "toolkit": "Qt (QML; bundled QtWebEngine) + JUCE symbols"},
        "resource_bundles": bins,
        "reference_capture": {"path": str(args.ref.relative_to(HERE.parents[1])), "sha256": sha256(args.ref),
                              "size_px": [im.width, im.height], "scale": scale,
                              "serato_view": "offline 2-deck (Horizontal/Library) view, no track loaded, sign-in toast",
                              "limitations": "Vertical mode, loaded-track header text, platter, pads and waveform "
                                             "colours are NOT visible in this capture."},
        "executable_strings": {"display_modes": modes, "gui_classes": classes,
                               "embedded_hex_colors": exe_hex,
                               "embedded_hex_note": "From embedded SVG icons (two-tone crate/track colour pairs "
                                                    "#5Fxxxx dark / #99xxxx light) and a few UI neutrals.",
                               "hex_also_measured_in_capture": both},
        "palette": {
            "window_gutter": P(region_palette["toolbar"][0][0], "pixel", note="toolbar + 4px gutters between deck blocks"),
            "deck_frame": P(deck_frame, "both" if deck_frame in exe_hex else "pixel",
                            note="deck header block frame; identical for deck 1 and deck 2 (no per-deck border tint)"),
            "field": P(region_palette["deck1_header_block"][0][0], "pixel",
                       note="black inset fields (overview, title, BPM, time)"),
            "button_inactive_bg": P("#1D1D1D", "pixel", note="OFF button body"),
            "waveform_bg": P(region_palette["waveform_area"][0][0], "pixel"),
            "waveform_centerline": P(region_palette["waveform_area"][1][0], "pixel", width_logical_px=1),
            "library_bg": P(region_palette["library_table"][0][0], "pixel"),
            "library_row_alt": P(region_palette["library_table"][1][0], "pixel"),
            "selection": P(region_palette["library_table"][2][0], "pixel"),
            "text_primary": P(decknum_ink["color"], "pixel", note="deck number"),
            "text_button": P(sync_ink["color"], "pixel", note="SYNC label, inactive"),
            "text_button_alt": P("#CCCCCC", "both", note="column header text; also a top executable string"),
            "text_disabled": P(off_ink["color"], "pixel", note="OFF label"),
            "text_placeholder": P(title_ink["color"], "pixel", note="'Drag Song Here'"),
            "text_library": P(row_ink["color"], "pixel"),
            "accent_blue": P(blue_btn, "pixel", note="measured on the selected deck-count toolbar button; executable carries near-match #2B75A4. "
                                                       "Use for active SYNC/toggles is an assumption (no active SYNC in capture)"),
            "accent_key": P(key_accent, "pixel", note="key text colour in library"),
            "meter_green": P(meter_green, "pixel", note="master level meter lit segment"),
            "waveform_rgb": P({"low": "#FF2A2A", "mid": "#2CE660", "high": "#2896FF"}, "unverified",
                              note="no track loaded in reference; kept Mixxx RGB triad"),
        },
        "typography": {
            "family_match": P(["Helvetica Neue", "SF Pro", "Arial"], "pixel-approx",
                              note="closest installed neo-grotesque, not an identification: font_match.py top hit per "
                                   "crop was SF Regular (title), Arial (SYNC), HN Medium (row), SF Semibold (artist, "
                                   "header); HN regular was top-3 on 4/5. Real face is inside encrypted "
                                   "dj_resources_fonts.bin"),
            "family_target": "Helvetica Neue",
            "family_target_provenance": "design choice (internal): best overall system match across crops",
            "deck_number": P(round(hn_px_for_ink("1", L(decknum_ink["ink_h_px"])), 0), "pixel",
                             ink_logical=L(decknum_ink["ink_h_px"]), color=decknum_ink["color"], weight="normal"),
            "title": P(round(hn_px_for_ink("Drag Song Here", L(title_ink["ink_h_px"])), 0), "pixel",
                       ink_logical=L(title_ink["ink_h_px"]), weight="normal",
                       note="measured on placeholder text in the title field"),
            "button": P(round(hn_px_for_ink("SYNC", L(sync_ink["ink_h_px"])), 0), "pixel",
                        ink_logical=L(sync_ink["ink_h_px"]), weight="normal"),
            "column_header": P(round(hn_px_for_ink("SONG", L(hdr_ink["ink_h_px"])), 0), "pixel",
                               ink_logical=L(hdr_ink["ink_h_px"]), weight="medium"),
            "library_row": P(round(hn_px_for_ink("Lovecrimes", L(row_ink["ink_h_px"])), 0), "pixel",
                             ink_logical=L(row_ink["ink_h_px"])),
            "hierarchy_rule": P("title > bpm = time_remaining = deck_number > artist = key = time_elapsed > button",
                                "unverified", note="loaded-track header not visible in reference"),
        },
        "geometry_logical_px": {
            "deck_block_height": P(L(308 - 136), "pixel"),
            "deck_frame_padding": P(L(10), "pixel"),
            "deck_frame_inner_gap": P(L(6), "pixel"),
            "transport_overview_row_height": P(L(46), "pixel",
                                               note="top row: horizontal track overview + transport + SYNC"),
            "title_row_height": P(L(100), "pixel"),
            "deck_gutter": P(L(8), "pixel"),
            "overview_orientation": P("horizontal, inside each deck header (top row, left of transport)", "pixel",
                                      note="the 930x46px black strip left of the transport buttons"),
            "profile_x600": col_profile, "profile_title_row": row_title, "profile_transport_row": row_transport,
        },
        "vertical_mode_anatomy": P(
            {"decks": "deck 1 on the left, deck 2 on the right, mirrored",
             "center": "vertical scrolling waveforms for both decks down the middle",
             "deck_header": "deck number, track overview, title/artist, BPM/key, time (same header as other modes)"},
            "doc", source="https://support.serato.com/hc/en-us/articles/14173738028175-Software-Overview-Serato-DJ-Pro-4-0",
            strings=modes),
        "fixed_in_cpp_not_skinnable": {
            "WPhaseMeter": "hardcoded #080808 bg, #00A8FF / #FF8A00 deck colours",
            "WJogDisplay seratoStyle=true": "hardcoded white face; Serato skin routes around it with seratoStyle=false",
            "WHotcueButton serato_pad": "hardcoded #22262c body, #343b44 strip; Serato skin uses default (QSS) mode",
        },
    }
    args.out.write_text(json.dumps(spec, indent=2) + "\n")
    print(f"wrote {args.out}")
    print(json.dumps({k: v["value"] for k, v in spec["palette"].items()}, indent=1))
    print(json.dumps({k: v["value"] for k, v in spec["typography"].items() if isinstance(v, dict)}, indent=1))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
