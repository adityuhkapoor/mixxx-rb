#!/usr/bin/env python3
"""Serato Vertical View parity gate (grounded in serato_binary_spec.json).

Gates the Mixxx Rekordbox7 skin's Serato Vertical view (vertical.xml,
serato1.xml, serato2.xml, Serato rules in style.qss) and a rendered capture of
it against Serato DJ Pro ground truth extracted from /Applications/Serato DJ Pro.app.

Checks (every one must pass):
  1. xml_lint                      - all skin XML valid, ConfigKeys/assets valid, Serato attrs whitelisted
  2. serato_header_typography      - Helvetica Neue, measured Serato sizes, hierarchy, zero clipping (font metrics)
  3. vertical_spine_geometry       - waveform widths, centred phase meter, overview not a toothpick, spec colours
  4. deck_surface_and_palette      - deck frame / field / gutter / accent colours equal the spec, no tinted borders
  5. platter_and_controls_symmetry - deck 2 mirrors deck 1, 8 numbered pads, dark platter, no squished labels/overlap
  6. visual_capture_checks         - rendered PNG: vertical band present, palette dE, no white platter blob,
                                     header ink unclipped, no dead voids, luminance, mirror symmetry

Checks whose Serato ground truth is NOT visible in the reference capture
(vertical anatomy, pads, platter, waveform RGB) are gated on internal criteria
(fit, symmetry, consistency with the spec) and are labelled as such.

Usage:
  serato_parity_gate.py [--capture PNG] [--skin-dir DIR] [--window-width 1510] [--json]
  serato_parity_gate.py --self-test     # before-fixtures MUST fail; reference spec sanity
"""
from __future__ import annotations

import argparse
import json
import math
import re
import subprocess
import sys
import xml.etree.ElementTree as ET
from dataclasses import asdict, dataclass, field
from pathlib import Path

import numpy as np
from PIL import Image, ImageFont

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
SKIN_DIR = ROOT / "res/skins/Rekordbox7"
SPEC_PATH = HERE / "serato_binary_spec.json"
BEFORE_DIR = HERE / "serato_fixtures/before"
HN_FONT = "/System/Library/Fonts/HelveticaNeue.ttc"
DEFAULT_CAPTURE = HERE / "serato_mixxx_after.png"
BEFORE_CAPTURE = HERE / "serato_mixxx_before.png"


@dataclass
class Check:
    name: str
    passed: bool
    grounding: str
    failures: list[str] = field(default_factory=list)
    notes: list[str] = field(default_factory=list)


# ----------------------------------------------------------------------------- colour utils
def hex_rgb(h: str) -> tuple[int, int, int]:
    h = h.strip().lstrip("#")
    if len(h) == 3:
        h = "".join(c * 2 for c in h)
    return int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16)


def rgb_to_lab(rgb) -> tuple[float, float, float]:
    def lin(c):
        c = c / 255.0
        return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4

    r, g, b = (lin(float(v)) for v in rgb[:3])
    x = (r * 0.4124564 + g * 0.3575761 + b * 0.1804375) / 0.95047
    y = r * 0.2126729 + g * 0.7151522 + b * 0.0721750
    z = (r * 0.0193339 + g * 0.1191920 + b * 0.9503041) / 1.08883

    def f(t):
        return t ** (1 / 3) if t > 0.008856 else 7.787 * t + 16 / 116

    return 116 * f(y) - 16, 500 * (f(x) - f(y)), 200 * (f(y) - f(z))


def delta_e(a, b) -> float:
    la, lb = rgb_to_lab(a), rgb_to_lab(b)
    return math.sqrt(sum((p - q) ** 2 for p, q in zip(la, lb)))


def saturation(rgb) -> float:
    mx, mn = max(rgb[:3]), min(rgb[:3])
    return 0.0 if mx == 0 else (mx - mn) / mx


# ----------------------------------------------------------------------------- QSS
COLOR_RE = re.compile(r"#[0-9A-Fa-f]{6}\b|#[0-9A-Fa-f]{3}\b")


def parse_qss(text: str) -> list[tuple[str, dict[str, str], int]]:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    rules = []
    order = 0
    for m in re.finditer(r"([^{}]+)\{([^{}]*)\}", text):
        decls = {}
        for d in m.group(2).split(";"):
            if ":" in d:
                k, v = d.split(":", 1)
                decls[k.strip().lower()] = v.strip()
        for sel in m.group(1).split(","):
            rules.append((sel.strip(), decls, order))
            order += 1
    return rules


def sel_matches(sel: str, name: str, ancestors: list[str], state: str | None) -> int | None:
    """Return specificity if `sel` (id/type descendant selector) matches widget `name`.

    Only base selectors (no pseudo state) match when state is None; when state is
    given (e.g. '[displayValue="1"]') the last compound must carry exactly that state.
    """
    parts = sel.split()
    if not parts:
        return None
    last = parts[-1]
    m = re.fullmatch(r"#([A-Za-z0-9_]+)((?:\[[^\]]+\]|:[a-z\-!]+)*)", last)
    if not m or m.group(1) != name:
        return None
    suffix = m.group(2)
    if state is None and suffix:
        return None
    if state is not None and suffix != state:
        return None
    # ancestors must appear in order (descendant combinator)
    i = 0
    for p in parts[:-1]:
        pm = re.fullmatch(r"#([A-Za-z0-9_]+)", p)
        if not pm:
            return None
        while i < len(ancestors) and ancestors[i] != pm.group(1):
            i += 1
        if i >= len(ancestors):
            return None
        i += 1
    return len(parts) * 100


def resolve(rules, name: str, ancestors: list[str], state: str | None = None) -> dict[str, str]:
    best: dict[str, tuple[int, int, str]] = {}
    for sel, decls, order in rules:
        spec = sel_matches(sel, name, ancestors, state)
        if spec is None:
            continue
        for k, v in decls.items():
            cur = best.get(k)
            if cur is None or (spec, order) >= (cur[0], cur[1]):
                best[k] = (spec, order, v)
    return {k: v[2] for k, v in best.items()}


def font_px(decls: dict[str, str]) -> float | None:
    fs = decls.get("font-size")
    if not fs:
        return None
    m = re.match(r"([\d.]+)\s*(px|pt)", fs)
    if not m:
        return None
    return float(m.group(1))  # macOS Qt logical DPI is 72: 1pt == 1px


def pad(decls: dict[str, str]) -> tuple[float, float, float, float]:
    t = r = b = l = 0.0
    if "padding" in decls:
        vals = [float(v.replace("px", "")) for v in decls["padding"].split() if v.replace("px", "").replace(".", "").isdigit()]
        if len(vals) == 1:
            t = r = b = l = vals[0]
        elif len(vals) == 2:
            t = b = vals[0]
            r = l = vals[1]
        elif len(vals) == 4:
            t, r, b, l = vals
    for side, key in (("t", "padding-top"), ("r", "padding-right"), ("b", "padding-bottom"), ("l", "padding-left")):
        if key in decls:
            v = float(re.sub(r"[^\d.]", "", decls[key]) or 0)
            if side == "t":
                t = v
            elif side == "r":
                r = v
            elif side == "b":
                b = v
            else:
                l = v
    return t, r, b, l


def border_w(decls: dict[str, str]) -> float:
    b = decls.get("border", "")
    if b.strip() in ("none", "0", "0px"):
        return 0.0
    m = re.search(r"([\d.]+)px", b)
    return float(m.group(1)) if m else 0.0


_FONT_CACHE: dict[tuple[float, int], ImageFont.FreeTypeFont] = {}


def hn(px: float, bold: bool = False) -> ImageFont.FreeTypeFont:
    key = (round(px * 4) / 4, 1 if bold else 0)
    if key not in _FONT_CACHE:
        _FONT_CACHE[key] = ImageFont.truetype(HN_FONT, max(1, int(round(key[0] * 4))), index=key[1])
    return _FONT_CACHE[key]


def text_box(text: str, px: float, bold: bool) -> tuple[float, float]:
    """(advance width, line height) in logical px for Helvetica Neue at px (rendered at 4x)."""
    f = hn(px, bold)
    asc, desc = f.getmetrics()
    return f.getlength(text) / 4.0, (asc + desc) / 4.0


# ----------------------------------------------------------------------------- XML
def parse_size(el) -> tuple[str | None, str | None]:
    s = el.findtext("Size")
    if not s:
        return None, None
    w, h = (p.strip() for p in s.split(","))
    return w, h


def fixed(v: str | None) -> float | None:
    if v and v.endswith("f"):
        return float(v[:-1])
    return None


def walk(el, ancestors=None):
    ancestors = ancestors or []
    name = el.findtext("ObjectName") or ""
    yield el, ancestors
    ch = el.find("Children")
    if ch is not None:
        for c in ch:
            yield from walk(c, ancestors + ([name] if name else []))


def load_deck(skin: Path, n: int):
    return ET.parse(skin / f"serato{n}.xml").getroot()


def deck_root(tpl):
    for el in tpl:
        return el
    return tpl


# ----------------------------------------------------------------------------- layout estimator
def qss_spacing_margins(rules, name, ancestors):
    d = resolve(rules, name, ancestors) if name else {}
    sp = float(d.get("qproperty-layoutspacing", "0") or 0)
    m = re.search(r"rect\(\s*([\d.]+)\s+([\d.]+)\s+([\d.]+)\s+([\d.]+)\s*\)", d.get("qproperty-layoutcontentsmargins", ""))
    # WWidgetGroup::setLayoutContentsMargins sets the margins on the widget AND its layout
    # (src/widget/wwidgetgroup.cpp), so the rendered margin is twice the QSS value.
    margins = tuple(2.0 * float(x) for x in m.groups()) if m else (0.0, 0.0, 0.0, 0.0)  # l t r b
    return sp, margins


def min_dims(el) -> tuple[float, float]:
    ms = el.findtext("MinimumSize")
    if ms:
        a, b = (float(x) for x in ms.split(","))
        return a, b
    return 0.0, 0.0


def layout(el, w: float, h: float, rules, ancestors, out: list, x: float = 0.0, y: float = 0.0):
    """Assign geometry to children of a WidgetGroup (QBoxLayout approximation).

    Appends (el, ancestors, w, h, x, y) with x/y relative to the laid-out root."""
    name = el.findtext("ObjectName") or ""
    out.append((el, ancestors, w, h, x, y))
    ch = el.find("Children")
    if ch is None or el.tag not in ("WidgetGroup", "TrackWidgetGroup"):
        return
    kids = [c for c in ch if c.tag != "Template"]
    if not kids:
        return
    orient = el.findtext("Layout") or "horizontal"
    sp, (ml, mt, mr, mb) = qss_spacing_margins(rules, name, ancestors)
    iw, ih = w - ml - mr, h - mt - mb
    main_avail = (iw if orient == "horizontal" else ih) - sp * (len(kids) - 1)
    fixed_sum, flex = 0.0, []
    for c in kids:
        cw, chh = parse_size(c)
        mw, mh = min_dims(c)
        v = fixed(cw if orient == "horizontal" else chh)
        if v is not None:
            fixed_sum += v
        else:
            flex.append(c)
    share = (main_avail - fixed_sum) / len(flex) if flex else 0.0
    sub_anc = ancestors + ([name] if name else [])
    cx, cy = x + ml, y + mt
    for c in kids:
        cw, chh = parse_size(c)
        if orient == "horizontal":
            cwv = fixed(cw)
            cw_ = cwv if cwv is not None else share
            ch_ = fixed(chh) if fixed(chh) is not None else ih
        else:
            chv = fixed(chh)
            ch_ = chv if chv is not None else share
            cw_ = fixed(cw) if fixed(cw) is not None else iw
        layout(c, cw_, ch_, rules, sub_anc, out, cx, cy)
        if orient == "horizontal":
            cx += cw_ + sp
        else:
            cy += ch_ + sp


# ----------------------------------------------------------------------------- checks
def check_xml_lint(skin: Path) -> Check:
    c = Check("xml_lint", True, "static")
    if skin.resolve() == SKIN_DIR.resolve():
        r = subprocess.run([sys.executable, str(HERE / "xml_lint.py")], capture_output=True, text=True)
        if r.returncode != 0:
            c.failures += [l for l in r.stdout.splitlines() if "FAIL" in l] or [r.stdout.strip()]
        else:
            c.notes.append(r.stdout.strip())
    allowed_attr = {"scalemode", "src", "persist", "currentpage"}
    for f in ("vertical.xml", "serato1.xml", "serato2.xml"):
        p = skin / f
        try:
            root = ET.parse(p).getroot()
        except ET.ParseError as e:
            c.failures.append(f"{f}: parse error {e}")
            continue
        for el in root.iter():
            bad = set(el.attrib) - allowed_attr
            if bad:
                c.failures.append(f"{f}: <{el.tag}> invalid attribute(s) {sorted(bad)}")
            if el.tag == "ConfigKey" and not re.match(r"^\[.+\],[A-Za-z0-9_.\[\]]+$", (el.text or "").strip()):
                c.failures.append(f"{f}: invalid ConfigKey {el.text!r}")
    c.passed = not c.failures
    return c


ROLE_NAMES = {
    "title": ["SeratoTitle", "Title"], "artist": ["SeratoArtist", "Artist"], "bpm": ["SeratoBpm", "DeckBpm"],
    "key": ["SeratoKey", "DeckKey"], "time_remaining": ["SeratoTimeRemain", "TimeRemain"],
    "time_elapsed": ["SeratoTimeElapsed", "TimeElapsed"], "deck_number": ["SeratoDeckNum", "SeratoBadge1", "SeratoBadge2"],
}
ROLE_SAMPLE = {"bpm": "188.8", "key": "12A", "time_remaining": "-88:88.8", "time_elapsed": "88:88.8", "deck_number": "2"}


DECK_CTX: list[str] = ["Vertical"]


def set_deck_ctx(skin: Path) -> None:
    root_v = ET.parse(skin / "vertical.xml").getroot()
    DECK_CTX[:] = [next((el.findtext("ObjectName") for el in root_v.iter("WidgetGroup")), "Vertical")]


def find_widgets(root, names):
    out = []
    for el, anc in walk(deck_root(root), list(DECK_CTX)):
        if (el.findtext("ObjectName") or "") in names:
            out.append((el, anc))
    return out


def check_typography(skin: Path, rules, spec) -> Check:
    c = Check("serato_header_typography", True,
              "pixel (title/deck-number sizes) + internal (family choice, hierarchy) + metrics (clipping)")
    typo = spec["typography"]
    fam_target = typo["family_target"]
    sizes: dict[str, float] = {}
    for n in (1, 2):
        root = load_deck(skin, n)
        for role, names in ROLE_NAMES.items():
            ws = find_widgets(root, names)
            if not ws:
                c.failures.append(f"deck{n}: no widget for role '{role}' ({'/'.join(names)})")
                continue
            el, anc = ws[0]
            name = el.findtext("ObjectName")
            d = resolve(rules, name, anc)
            px = font_px(d)
            if px is None:
                c.failures.append(f"deck{n} {name}: no font-size resolved")
                continue
            fam = d.get("font-family", "")
            if fam_target.lower() not in fam.split(",")[0].lower():
                c.failures.append(f"deck{n} {name}: font-family {fam or '(inherited Arial)'} != spec '{fam_target}'")
            bold = "bold" in d.get("font-weight", "") or d.get("font-weight", "") in ("600", "700")
            w, h = (fixed(v) for v in parse_size(el))
            t, r, b, l = pad(d)
            bw = border_w(d)
            sample = ROLE_SAMPLE.get(role, "Ag")
            tw, lh = text_box(sample, px, bold)
            avail_h = (h or 0) - t - b - 2 * bw
            if h is None or lh > avail_h + 0.01:
                c.failures.append(f"deck{n} {name}: line height {lh:.1f}px > box {avail_h:.1f}px "
                                  f"({px}px font in {h}px widget, pad {t}/{b}) -> vertical clip")
            if role in ROLE_SAMPLE and w is not None:
                avail_w = w - l - r - 2 * bw
                if tw > avail_w:
                    c.failures.append(f"deck{n} {name}: '{sample}' needs {tw:.1f}px > {avail_w:.1f}px -> horizontal clip")
            sizes.setdefault(role, px)
            if sizes[role] != px:
                c.failures.append(f"{name}: deck1/deck2 font size mismatch {sizes[role]} vs {px}")
    # Serato-measured sizes
    for role, key in (("title", "title"), ("deck_number", "deck_number")):
        if role in sizes:
            want = typo[key]["value"]
            if abs(sizes[role] - want) > 1.0:
                c.failures.append(f"{role}: {sizes[role]}px vs Serato measured {want}px (tolerance 1px)")
    s = sizes
    if all(k in s for k in ("title", "artist", "bpm", "key", "time_remaining", "time_elapsed")):
        if not (s["title"] > s["bpm"] and s["title"] > s["artist"]):
            c.failures.append(f"hierarchy: title {s['title']} must exceed bpm {s['bpm']} and artist {s['artist']}")
        if not (s["bpm"] == s["time_remaining"]):
            c.failures.append(f"hierarchy: bpm {s['bpm']} != time_remaining {s['time_remaining']}")
        if not (s["artist"] == s["key"] == s["time_elapsed"] and s["artist"] < s["bpm"]):
            c.failures.append(f"hierarchy: secondary line sizes artist/key/elapsed {s['artist']}/{s['key']}/{s['time_elapsed']} "
                              f"must be equal and below bpm {s['bpm']}")
    c.notes.append("sizes: " + ", ".join(f"{k}={v}px" for k, v in sizes.items()))
    c.passed = not c.failures
    return c


def check_spine(skin: Path, rules, spec) -> Check:
    c = Check("vertical_spine_geometry", True,
              "pixel (waveform bg/centreline, centred playhead, overview strip) + internal (widths)")
    pal = spec["palette"]
    root = ET.parse(skin / "vertical.xml").getroot()
    visuals = [el for el in root.iter("Visual")]
    phases = [el for el in root.iter("PhaseMeter")]
    overviews = [el for el in root.iter("Overview")]
    for n in (1, 2):
        overviews += list(load_deck(skin, n).iter("Overview"))
    if len(visuals) != 2:
        c.failures.append(f"expected 2 vertical waveforms, found {len(visuals)}")
    widths = [fixed(parse_size(v)[0]) for v in visuals]
    if len(set(widths)) != 1:
        c.failures.append(f"waveform widths differ {widths}")
    for v, w in zip(visuals, widths):
        g = v.findtext("Group")
        if (w or 0) < 110:
            c.failures.append(f"{g} waveform {w}px < 110px")
        if (v.findtext("Orientation") or "") != "vertical":
            c.failures.append(f"{g} waveform not vertical")
        for tag, want in (("BgColor", pal["waveform_bg"]["value"]), ("AxesColor", pal["waveform_centerline"]["value"]),
                          ("SignalRGBLowColor", pal["waveform_rgb"]["value"]["low"]),
                          ("SignalRGBMidColor", pal["waveform_rgb"]["value"]["mid"]),
                          ("SignalRGBHighColor", pal["waveform_rgb"]["value"]["high"])):
            got = (v.findtext(tag) or "").upper()
            if got != want.upper():
                c.failures.append(f"{g} <{tag}> {got or '-'} != spec {want}")
        pm = float(v.findtext("PlayMarkerPosition") or 0.5)
        if abs(pm - 0.5) > 0.01:
            c.failures.append(f"{g} play marker {pm} != 0.5 (Serato playhead is centred)")
    # phase meter centred between the two waveforms
    spine = None
    for el in root.iter("WidgetGroup"):
        ch = el.find("Children")
        if ch is not None and any(k.tag == "PhaseMeter" for k in ch):
            spine = [k.tag for k in ch]
    # Overviews may live in the spine (outer ends, if wide) or in the deck headers (Serato header strip).
    core = list(spine or [])
    while core and core[0] == "Overview":
        core.pop(0)
    while core and core[-1] == "Overview":
        core.pop()
    if core != ["Visual", "PhaseMeter", "Visual"]:
        c.failures.append(f"spine order {spine} != [Overview?, Visual, PhaseMeter, Visual, Overview?]")
    per_deck = {n: len(list(load_deck(skin, n).iter("Overview"))) for n in (1, 2)}
    in_spine = sum(1 for k in (spine or []) if k == "Overview")
    if in_spine not in (0, 2) or (in_spine == 0 and per_deck != {1: 1, 2: 1}):
        c.failures.append(f"each deck needs exactly one overview (spine {in_spine}, headers {per_deck})")
    # overviews: never a toothpick
    for o in overviews:
        w, h = parse_size(o)
        fw, fh = fixed(w), fixed(h)
        thin = min(x for x in (fw, fh) if x is not None) if (fw or fh) else None
        orient = o.findtext("Orientation") or "horizontal"
        if orient == "vertical" and (fw or 0) < 40:
            c.failures.append(f"{o.findtext('ObjectName')}: vertical overview {fw}px wide (toothpick)")
        if thin is not None and thin < 20:
            c.failures.append(f"{o.findtext('ObjectName')}: overview thickness {thin}px < 20px")
        if (o.findtext("BgColor") or "").upper() not in (pal["field"]["value"], pal["waveform_bg"]["value"]):
            c.failures.append(f"{o.findtext('ObjectName')}: overview bg {o.findtext('BgColor')} != spec field")
    c.passed = not c.failures
    return c


def check_palette(skin: Path, rules, spec) -> Check:
    c = Check("deck_surface_and_palette", True, "pixel (frame/field/gutter/text/accents measured in Serato capture)")
    pal = {k: v["value"] for k, v in spec["palette"].items()}
    neutral = lambda h: saturation(hex_rgb(h)) < 0.08  # noqa: E731

    def bg(d):
        v = d.get("background-color") or d.get("background") or ""
        m = COLOR_RE.search(v)
        return m.group(0).upper() if m else None

    def expect(name, anc, prop, want, state=None):
        d = resolve(rules, name, anc, state)
        got = bg(d) if prop == "bg" else (COLOR_RE.search(d.get(prop, "")) or [None])[0]
        got = got.upper() if got else None
        if got != want.upper():
            c.failures.append(f"#{name}{state or ''} {prop}: {got} != spec {want}")

    root_v = ET.parse(skin / "vertical.xml").getroot()
    vname = next((el.findtext("ObjectName") for el in root_v.iter("WidgetGroup")), "Vertical")
    expect(vname, [], "bg", pal["window_gutter"])
    for n in (1, 2):
        root = deck_root(load_deck(skin, n))
        dn = root.findtext("ObjectName")
        anc = [vname]
        expect(dn, anc, "bg", pal["deck_frame"])
        d = resolve(rules, dn, anc)
        for k, v in d.items():
            if k.startswith("border"):
                for col in COLOR_RE.findall(v):
                    if not neutral(col):
                        c.failures.append(f"#{dn} {k} tinted {col}: Serato deck blocks have neutral frames")
        # fields: every *Field group must be a black inset
        fields = [(el, a) for el, a in walk(root, list(DECK_CTX)) if (el.findtext("ObjectName") or "").endswith("Field")]
        if not fields:
            c.failures.append(f"deck{n}: no black inset header fields (Serato title/BPM/time wells)")
        for el, a in fields:
            expect(el.findtext("ObjectName"), a, "bg", pal["field"])
        # text colours
        for names, want in ((["SeratoTitle", "Title"], pal["text_primary"]),
                            (["SeratoKey", "DeckKey"], pal["accent_key"]),
                            (["SeratoDeckNum", "SeratoBadge1", "SeratoBadge2"], pal["text_primary"])):
            ws = find_widgets(load_deck(skin, n), names)
            if ws:
                el, a = ws[0]
                expect(el.findtext("ObjectName"), a, "color", want)
        ws = find_widgets(load_deck(skin, n), ["SeratoSync"])
        if ws:
            el, a = ws[0]
            expect("SeratoSync", a, "bg", pal["accent_blue"], '[displayValue="1"]')
            expect("SeratoSync", a, "color", pal["text_button"])
    c.passed = not c.failures
    return c


def tree_signature(root):
    sig = []
    for el, _ in walk(deck_root(root)):
        w, h = parse_size(el)
        sig.append((el.tag, re.sub(r"[12]$", "N", el.findtext("ObjectName") or ""), w, h))
    return sig


def check_symmetry(skin: Path, rules, spec, window_w: float) -> Check:
    c = Check("platter_and_controls_symmetry", True, "internal (mirror, fit) + pixel (neutral dark platter surfaces)")
    r1, r2 = load_deck(skin, 1), load_deck(skin, 2)
    s1, s2 = sorted(map(str, tree_signature(r1))), sorted(map(str, tree_signature(r2)))
    if s1 != s2:
        diff = set(s1) ^ set(s2)
        c.failures.append(f"deck1/deck2 widget multisets differ ({len(diff)} items, e.g. {sorted(diff)[:3]})")

    def body_order(root):
        for el, _ in walk(deck_root(root)):
            if el.findtext("ObjectName") == "SeratoBody" and el.find("Children") is not None:
                return [k.findtext("ObjectName") or k.tag for k in el.find("Children")]
        return []

    b1, b2 = body_order(r1), body_order(r2)
    if not b1 or b1 != list(reversed(b2)):
        c.failures.append(f"deck body not mirrored: {b1} vs {b2}")
    for n, root in ((1, r1), (2, r2)):
        pads = list(root.iter("HotcueButton"))
        if sorted(int(p.findtext("Hotcue")) for p in pads) != list(range(1, 9)):
            c.failures.append(f"deck{n}: expected hotcues 1..8, got {len(pads)}")
        labels = sorted({(p.find("State").findtext("Text") or "") for p in pads})
        if labels != [str(i) for i in range(1, 9)]:
            c.failures.append(f"deck{n}: pad labels {labels} != Serato numbering 1..8")
        if any(p.findtext("DisplayMode") == "serato_pad" for p in pads):
            c.failures.append(f"deck{n}: serato_pad paint mode hardcodes bluish #22262c/#343b44 (off-spec)")
        jogs = list(root.iter("JogDisplay"))
        if len(jogs) != 1:
            c.failures.append(f"deck{n}: expected 1 platter, got {len(jogs)}")
        else:
            j = jogs[0]
            w, h = (fixed(v) for v in parse_size(j))
            if not w or w != h or w < 180:
                c.failures.append(f"deck{n}: platter {w}x{h} must be square and >= 180px")
            jn = j.findtext("ObjectName")
            d = resolve(rules, jn, list(DECK_CTX) + ["SeratoDeck%d" % n])
            serato_white = (d.get("qproperty-seratostyle") or (j.findtext("SeratoStyle") or "false")).strip() == "true"
            if serato_white:
                c.failures.append(f"deck{n}: platter uses seratoStyle white face (C++ hardcoded #FFFFFF disc)")
            disc = (d.get("qproperty-disccolor") or "").upper()
            if disc != spec["palette"]["field"]["value"]:
                c.failures.append(f"deck{n}: platter disc {disc or '-'} != spec field {spec['palette']['field']['value']}")
        keys = {(k.text or "").split(",")[1] for k in root.iter("ConfigKey")}
        for need in ("play", "cue_default", "sync_enabled", "rate", "keylock", "slip_enabled", "quantize"):
            if need not in keys:
                c.failures.append(f"deck{n}: missing control {need}")
    # fit / overlap: geometry estimate at the real window width
    root_v = ET.parse(skin / "vertical.xml").getroot()
    vgroup = next(iter(root_v.iter("WidgetGroup")))
    vname = vgroup.findtext("ObjectName") or ""
    sp, (ml, mt, mr, mb) = qss_spacing_margins(rules, vname, [])
    vh = fixed(parse_size(vgroup)[1]) or 330
    spine_w = 0.0
    for k in vgroup.find("Children"):
        if k.tag != "Template":
            spine_w = fixed(parse_size(k)[0]) or 0
    deck_w = (window_w - spine_w - ml - mr - 2 * sp) / 2
    for n, root in ((1, r1), (2, r2)):
        out: list = []
        layout(deck_root(root), deck_w, vh - mt - mb, rules, [vname], out)
        for el, anc, w, h, _x, _y in out:
            name = el.findtext("ObjectName") or el.tag
            mw, mh = min_dims(el)
            fw, fh = (fixed(v) for v in parse_size(el))
            if w < max(mw, 8) - 0.5 or h < max(mh, 8) - 0.5:
                c.failures.append(f"deck{n} {name}: squeezed to {w:.0f}x{h:.0f} (min {mw:.0f}x{mh:.0f})")
            if el.tag in ("PushButton", "Label"):
                text = el.findtext("Text") or (el.find("State").findtext("Text") if el.find("State") is not None else "")
                d = resolve(rules, el.findtext("ObjectName") or "", anc)
                px = font_px(d) or 11
                bold = "bold" in d.get("font-weight", "") or d.get("font-weight", "") in ("600", "700")
                tw, lh = text_box(text, px, bold)
                t, r, b, l = pad(d)
                if tw > w - l - r - 2 * border_w(d) - 2 or lh > h + 1:
                    c.failures.append(f"deck{n} {name} '{text}': needs {tw:.0f}x{lh:.0f}px, has {w:.0f}x{h:.0f} -> squished")
        c.notes.append(f"deck{n}: {len(out)} widgets laid out in {deck_w:.0f}x{vh - mt - mb:.0f}")
    c.passed = not c.failures
    return c


# ----------------------------------------------------------------------------- capture
def find_band(a: np.ndarray, scale: int, view_h: int):
    # toolbar bottom border (#262626) and performance/library divider (#282828), exact greys
    px = a[:, :, :3].astype(int)
    grey = (np.abs(px - px[:, :, :1]).max(2) <= 1) & ((np.abs(px[:, :, 0] - 0x26) <= 1) | (np.abs(px[:, :, 0] - 0x28) <= 1))
    m = grey.mean(1) > 0.9
    runs, y = [], 0
    while y < len(m):
        if m[y]:
            s = y
            while y < len(m) and m[y]:
                y += 1
            runs.append((s, y))
        y += 1
    for (s0, e0), (s1, _e1) in zip(runs, runs[1:]):
        if abs((s1 - e0) / scale - view_h) <= 3:
            return e0, s1
    return None


def largest_uniform_rect(block: np.ndarray, cell: int) -> tuple[int, int, int]:
    """Largest axis-aligned rectangle (cells) where every cell is uniform and the same colour."""
    H, W = block.shape[0] // cell, block.shape[1] // cell
    if H == 0 or W == 0:
        return 0, 0, 0
    b = block[: H * cell, : W * cell].reshape(H, cell, W, cell, 3).astype(int)
    mx, mn = b.max(axis=(1, 3)), b.min(axis=(1, 3))
    uni = (mx - mn).max(2) <= 4
    col = (b[:, 0, :, 0, 0] // 8) * 1024 + (b[:, 0, :, 0, 1] // 8) * 32 + b[:, 0, :, 0, 2] // 8
    best = (0, 0, 0)
    for colour in np.unique(col[uni]):
        mask = uni & (col == colour)
        hgt = np.zeros(W, int)
        for r in range(H):
            hgt = np.where(mask[r], hgt + 1, 0)
            stack = []
            for i in range(W + 1):
                cur = hgt[i] if i < W else 0
                start = i
                while stack and stack[-1][1] >= cur:
                    start, hh = stack.pop()
                    area = hh * (i - start)
                    if area > best[0]:
                        best = (area, i - start, hh)
                stack.append((start, cur))
    return best


def check_capture(cap: Path, skin: Path, spec) -> Check:
    c = Check("visual_capture_checks", True, "pixel (rendered Mixxx capture vs Serato-measured palette)")
    if not cap.exists():
        c.passed = False
        c.failures.append(f"capture missing: {cap}")
        return c
    a = np.asarray(Image.open(cap).convert("RGB"))
    scale = 2 if a.shape[1] > 2400 else 1
    root_v = ET.parse(skin / "vertical.xml").getroot()
    vgroup = next(iter(root_v.iter("WidgetGroup")))
    view_h = int(fixed(parse_size(vgroup)[1]) or 330)
    spine_w = 0
    for k in vgroup.find("Children"):
        if k.tag != "Template":
            spine_w = int(fixed(parse_size(k)[0]) or 0)
    band = find_band(a, scale, view_h)
    if not band:
        c.failures.append(f"Serato vertical band ({view_h}px) not found: capture is not the vertical view")
        c.passed = False
        return c
    y0, y1 = band
    W = a.shape[1]
    cx = W // 2
    sw = spine_w * scale // 2
    edge = 6 * scale
    d1 = a[y0:y1, edge: cx - sw - edge]
    d2 = a[y0:y1, cx + sw + edge: W - edge]
    sp = a[y0:y1, cx - sw + 2 * scale: cx + sw - 2 * scale]
    pal = {k: v["value"] for k, v in spec["palette"].items() if isinstance(v["value"], str)}

    def modes(img, n=3):
        q = img.reshape(-1, 3)
        vals, cnt = np.unique(q, axis=0, return_counts=True)
        idx = np.argsort(-cnt)[:n]
        return [(tuple(int(x) for x in vals[i]), cnt[i] / len(q)) for i in idx]

    # palette: deck surfaces are frame grey + black fields
    for nm, d in (("deck1", d1), ("deck2", d2)):
        top = modes(d, 2)
        targets = [hex_rgb(pal["deck_frame"]), hex_rgb(pal["field"])]
        for col, frac in top:
            de = min(delta_e(col, t) for t in targets)
            if de > 2.0:
                c.failures.append(f"{nm}: dominant surface #{''.join('%02X' % v for v in col)} ({frac:.0%}) "
                                  f"dE {de:.1f} from Serato frame/field {pal['deck_frame']}/{pal['field']}")
        ring = np.concatenate([d[: 2 * scale].reshape(-1, 3), d[-2 * scale:].reshape(-1, 3)])
        sat = np.array([saturation(p) > 0.45 and max(p) > 120 for p in ring[:: max(1, len(ring) // 4000)]])
        if sat.mean() > 0.05:
            c.failures.append(f"{nm}: {sat.mean():.0%} of top/bottom edge pixels saturated (tinted deck border)")
        lum = d.mean(2)
        white = (lum > 225).mean()
        if white > 0.03:
            c.failures.append(f"{nm}: {white:.1%} near-white pixels (white platter face / glare); Serato surfaces are dark")
        ml = lum.mean()
        if not (6 <= ml <= 45):
            c.failures.append(f"{nm}: mean luminance {ml:.1f} outside Serato dark-surface range 6..45")
        # dead voids: deck body only (header wells are text fields sized for long titles)
        body = d[(6 + 24 + 3 + 50 + 3) * scale:]
        area, cw, ch = largest_uniform_rect(body, 4 * scale)
        tot = (d.shape[0] // (4 * scale)) * (d.shape[1] // (4 * scale))
        if tot and area / tot > 0.06 and min(cw, ch) * 4 >= 40:
            c.failures.append(f"{nm}: dead void {cw * 4}x{ch * 4}px uniform block ({area / tot:.0%} of deck)")
    # spine background: the darkest frequent colour (signal-free pixels) must be Serato black
    q = sp.reshape(-1, 3)
    dark = q[q.astype(int).sum(1) < 90]
    if len(dark) < 0.02 * len(q):
        c.failures.append("spine: no signal-free background visible")
    else:
        vals, cnt = np.unique(dark, axis=0, return_counts=True)
        bgc = tuple(int(v) for v in vals[np.argmax(cnt)])
        if delta_e(bgc, hex_rgb(pal["waveform_bg"])) > 2.0:
            c.failures.append(f"spine bg #{''.join('%02X' % v for v in bgc)} != Serato waveform bg {pal['waveform_bg']}")
    # header text: exact widget rects from the layout estimator
    rules = parse_qss((skin / "style.qss").read_text())
    vname = vgroup.findtext("ObjectName") or ""
    vsp, (vml, vmt, vmr, vmb) = qss_spacing_margins(rules, vname, [])
    win_w = W / scale
    deck_w = (win_w - spine_w - vml - vmr - 2 * vsp) / 2
    deck_x = {1: vml, 2: vml + deck_w + vsp + spine_w + vsp}
    roles = {"SeratoTitle": "title", "SeratoArtist": "line", "SeratoBpm": "num", "SeratoKey": "num",
             "SeratoTimeRemain": "num", "SeratoTimeElapsed": "num", "SeratoDeckNum": "num",
             "Title": "title", "Artist": "line", "DeckBpm": "num", "DeckKey": "num", "TimeRemain": "num",
             "TimeElapsed": "num"}
    for n in (1, 2):
        out: list = []
        layout(deck_root(load_deck(skin, n)), deck_w, view_h - vmt - vmb, rules, [vname], out)
        for el, _anc, w, h, x, y in out:
            nm = el.findtext("ObjectName") or ""
            if nm not in roles:
                continue
            X0, Y0 = int((deck_x[n] + x) * scale), int((y0 / scale + vmt + y) * scale)
            X1, Y1 = int(X0 + w * scale), int(Y0 + h * scale)
            reg = a[Y0:Y1, X0:X1].astype(int).mean(2)
            inkm = reg > 110
            rows, cols = np.where(inkm.any(1))[0], np.where(inkm.any(0))[0]
            if len(rows) == 0:
                c.notes.append(f"deck{n} {nm}: empty (no track/value)")
                continue
            if rows[0] == 0 or rows[-1] == reg.shape[0] - 1:
                c.failures.append(f"deck{n} {nm}: ink touches widget top/bottom (rows {rows[0]}..{rows[-1]}/{reg.shape[0]}) -> clipped")
            if roles[nm] == "num" and (cols[0] == 0 or cols[-1] == reg.shape[1] - 1):
                c.failures.append(f"deck{n} {nm}: ink touches widget side -> clipped")
            ih = (rows[-1] - rows[0] + 1) / scale
            if roles[nm] == "title":
                tmin = 0.66 * spec["typography"]["title"]["value"]
                c.notes.append(f"deck{n} {nm}: ink {ih:.1f}px in {h:.0f}px box")
                if ih < tmin:
                    c.failures.append(f"deck{n} {nm}: title ink {ih:.1f}px < {tmin:.1f}px "
                                      f"(Serato {spec['typography']['title']['value']}px title)")
    # mirror symmetry of the deck body (below header), edge maps on 4px blocks
    by = (5 + 24 + 3 + 50 + 3) * scale
    b1 = d1[by:].mean(2)
    b2 = d2[by:, ::-1].mean(2)
    wmin = min(b1.shape[1], b2.shape[1])
    b1, b2 = b1[:, :wmin], b2[:, -wmin:] if b2.shape[1] > wmin else b2

    def edges(g):
        gx = np.abs(np.diff(g, axis=1))[:-1]
        gy = np.abs(np.diff(g, axis=0))[:, :-1]
        e = (gx + gy) > 18
        k = 4 * scale
        H, Wd = e.shape[0] // k, e.shape[1] // k
        return e[: H * k, : Wd * k].reshape(H, k, Wd, k).any(axis=(1, 3))

    e1, e2 = edges(b1), edges(b2)
    inter, union = (e1 & e2).sum(), (e1 | e2).sum()
    iou = inter / union if union else 0
    c.notes.append(f"deck body mirror edge IoU {iou:.2f}")
    if iou < 0.55:
        c.failures.append(f"deck1 vs mirrored deck2 body structure IoU {iou:.2f} < 0.55")
    c.passed = not c.failures
    return c


# ----------------------------------------------------------------------------- driver
def evaluate(skin: Path, capture: Path | None, window_w: float) -> list[Check]:
    spec = json.loads(SPEC_PATH.read_text())
    rules = parse_qss((skin / "style.qss").read_text())
    set_deck_ctx(skin)
    checks = [check_xml_lint(skin), check_typography(skin, rules, spec), check_spine(skin, rules, spec),
              check_palette(skin, rules, spec), check_symmetry(skin, rules, spec, window_w)]
    if capture is not None:
        checks.append(check_capture(capture, skin, spec))
    return checks


def report(title: str, checks: list[Check]) -> bool:
    ok = all(c.passed for c in checks)
    print(f"\n=== {title} ===")
    for c in checks:
        print(f"[{'PASS' if c.passed else 'FAIL'}] {c.name}  ({c.grounding})")
        for f in c.failures[:12]:
            print(f"    - {f}")
        if len(c.failures) > 12:
            print(f"    ... {len(c.failures) - 12} more")
        for n in c.notes:
            print(f"    . {n}")
    print(f"RESULT: {sum(c.passed for c in checks)}/{len(checks)} checks passed -> {'PASS' if ok else 'FAIL'}")
    return ok


def self_test(window_w: float) -> int:
    spec = json.loads(SPEC_PATH.read_text())
    ok = True
    # 1. spec sanity: measured anchors present and grounded
    for k in ("deck_frame", "field", "waveform_bg", "window_gutter"):
        if spec["palette"][k]["provenance"] not in ("pixel", "both"):
            print(f"[SELF-TEST FAIL] palette.{k} is not pixel-grounded")
            ok = False
    # 2. before fixtures must FAIL every design check (lint skipped: fixtures dir is partial)
    tmp = HERE / "serato_fixtures/_before_skin"
    tmp.mkdir(parents=True, exist_ok=True)
    for f in ("vertical.xml", "serato1.xml", "serato2.xml", "style.qss"):
        (tmp / f).write_text((BEFORE_DIR / f).read_text())
    checks = evaluate(tmp, BEFORE_CAPTURE, window_w)
    report("SELF-TEST: before fixtures + serato_mixxx_before.png (MUST FAIL)", checks)
    must_fail = {"serato_header_typography", "vertical_spine_geometry", "deck_surface_and_palette",
                 "platter_and_controls_symmetry", "visual_capture_checks"}
    for c in checks:
        if c.name in must_fail and c.passed:
            print(f"[SELF-TEST FAIL] {c.name} passed on the known-bad before state")
            ok = False
    print(f"\nSELF-TEST: {'PASS' if ok else 'FAIL'}")
    return 0 if ok else 1


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--capture", type=Path, default=DEFAULT_CAPTURE)
    ap.add_argument("--no-capture", action="store_true")
    ap.add_argument("--skin-dir", type=Path, default=SKIN_DIR)
    ap.add_argument("--window-width", type=float, default=1510.0, help="logical window width for fit checks")
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--self-test", action="store_true")
    args = ap.parse_args()
    if args.self_test:
        return self_test(args.window_width)
    checks = evaluate(args.skin_dir, None if args.no_capture else args.capture, args.window_width)
    if args.json:
        print(json.dumps([asdict(c) for c in checks], indent=2))
        return 0 if all(c.passed for c in checks) else 1
    return 0 if report("SERATO PARITY GATE", checks) else 1


if __name__ == "__main__":
    raise SystemExit(main())
