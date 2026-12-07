#!/usr/bin/env python3
"""Strict automated parity gate: Waveform Visuals, Red Bar Dividers, RGB 3-Band Palette,
Loop/Cue Markers & Zoom Parity (Mixxx vs Rekordbox 7).

Verifies:
  1. waveformrenderbeat.{h,cpp}: Beat-1 2.0px bar line + dark contrast halo + vivid red
     top/bottom triangles (>= 6.0px), subordinate beats 2/3/4, HiDPI Retina pixel snapping,
     centered beat alignment, and exact draw order.
  2. waveformrendermark.cpp: Crisp 2.0px HiDPI-aligned center playhead texture with dark
     contrast halo, slip-mode positionType propagation, and left-edge mark culling.
  3. horizontal.xml: Stacked scrolling waveforms ([Channel1]/[Channel2]) exact Rekordbox 7
     3-Band/RGB palette, #FF1616 BarColor, single #E6E6E6 BarLineColor, #FF1818 PlayPosColor,
     #E0641B translucent loop overlay, non-obscuring edge-aligned cue/hotcue/loop markers,
     and correct ZoomRail wiring (+ = waveform_zoom_down, - = waveform_zoom_up, RST = default).
  4. deck1.xml & deck2.xml: Overview waveforms (WOverview) exact 3-Band/RGB palette parity,
     #FF1818 PlayPosColor, #00000070 PlayedOverlayColor, hotcue/cue marks, and #E0641B loop range.
  5. Zoom bounds & defaults in waveformwidgetrenderer.cpp / basetrackplayer.cpp / mixxx.cfg.
  6. tools/rb_skin/xml_lint.py passes 100%.
  7. Clean incremental ninja -C build compile of modified waveform objects (0 warnings/errors).
"""

from __future__ import annotations

import argparse
import math
import re
import subprocess
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
BEAT_H = REPO_ROOT / "src/waveform/renderers/allshader/waveformrenderbeat.h"
BEAT_CPP = REPO_ROOT / "src/waveform/renderers/allshader/waveformrenderbeat.cpp"
MARK_H = REPO_ROOT / "src/waveform/renderers/allshader/waveformrendermark.h"
MARK_CPP = REPO_ROOT / "src/waveform/renderers/allshader/waveformrendermark.cpp"
WF_RENDERER_CPP = REPO_ROOT / "src/waveform/renderers/waveformwidgetrenderer.cpp"
BASETRACKPLAYER_CPP = REPO_ROOT / "src/mixer/basetrackplayer.cpp"

HORIZONTAL_XML = REPO_ROOT / "res/skins/Rekordbox7/horizontal.xml"
DECK1_XML = REPO_ROOT / "res/skins/Rekordbox7/deck1.xml"
DECK2_XML = REPO_ROOT / "res/skins/Rekordbox7/deck2.xml"
XML_LINT_PY = REPO_ROOT / "tools/rb_skin/xml_lint.py"
BUILD_DIR = REPO_ROOT / "build"

MIXXX_CFG = Path.home() / (
    "Library/Containers/org.mixxx.mixxx/Data/Library/Application Support/Mixxx/mixxx.cfg"
)

NINJA_TARGETS = [
    "CMakeFiles/mixxx-lib.dir/src/waveform/renderers/allshader/waveformrenderbeat.cpp.o",
    "CMakeFiles/mixxx-lib.dir/src/waveform/renderers/allshader/waveformrendermark.cpp.o",
]

# Expected Rekordbox 7 3-Band / RGB & divider palette
EXPECTED_LOW = "#1478FF"
EXPECTED_MID = "#F09820"
EXPECTED_HIGH = "#F4F4F4"
EXPECTED_BAR_COLOR = "#FF1616"
EXPECTED_BAR_LINE_COLOR = "#E6E6E6"
EXPECTED_BEAT_COLOR = "#5A5A5A"
EXPECTED_PLAYPOS_COLOR = "#FF1818"
EXPECTED_LOOP_COLOR = "#E0641B"
EXPECTED_PLAYED_OVERLAY = "#00000070"


class ParityGate:
    def __init__(self) -> None:
        self.passed = 0
        self.failed: list[str] = []

    def check(self, cond: bool, name: str, detail: str = "") -> None:
        if cond:
            self.passed += 1
            print(f"  [PASS] {name}")
        else:
            msg = f"{name}: {detail}" if detail else name
            self.failed.append(msg)
            print(f"  [FAIL] {msg}")

    def section(self, title: str) -> None:
        print(f"\n=== {title} ===")


def _child_texts(elem: ET.Element, tag: str) -> list[str]:
    return [(c.text or "").strip() for c in elem.findall(tag)]


def _first_text(elem: ET.Element, tag: str) -> str:
    child = elem.find(tag)
    return (child.text or "").strip() if child is not None else ""


def check_beat_renderer(gate: ParityGate) -> None:
    gate.section("1. WaveformRenderBeat Beat-1 Bar Geometry & HiDPI Parity")
    h_src = BEAT_H.read_text(encoding="utf-8")
    cpp_src = BEAT_CPP.read_text(encoding="utf-8")

    gate.check(
        "VertexData m_barHaloVertices;" in h_src,
        "waveformrenderbeat.h declares m_barHaloVertices",
    )
    gate.check(
        "QColor(0xFF, 0x16, 0x16)" in cpp_src,
        "waveformrenderbeat.cpp BarColor fallback is vivid #FF1616",
    )
    gate.check(
        "QColor(0xE6, 0xE6, 0xE6)" in cpp_src,
        "waveformrenderbeat.cpp BarLineColor fallback is crisp #E6E6E6",
    )

    m_bar_w = re.search(r"const float barLineW\s*=\s*([0-9.]+)f;", cpp_src)
    m_beat_w = re.search(r"const float beatLineW\s*=\s*([0-9.]+)f;", cpp_src)
    m_halo_p = re.search(r"const float haloPad\s*=\s*([0-9.]+)f;", cpp_src)
    bar_w = float(m_bar_w.group(1)) if m_bar_w else -1.0
    beat_w = float(m_beat_w.group(1)) if m_beat_w else -1.0
    halo_p = float(m_halo_p.group(1)) if m_halo_p else -1.0

    gate.check(
        abs(bar_w - 2.0) < 1e-6,
        f"Beat-1 barLineW == 2.0px (got {bar_w})",
    )
    gate.check(
        abs(beat_w - 1.0) < 1e-6 and beat_w < bar_w,
        f"Subordinate beats 2/3/4 beatLineW == 1.0px < barLineW (got {beat_w})",
    )
    gate.check(
        halo_p >= 1.0,
        f"Dark contrast halo pad >= 1.0px around Beat-1 bar line (got {halo_p})",
    )

    m_bar_cap = re.search(
        r"barCapH\s*=\s*snapPx\(std::clamp\(lineBreadth \* ([0-9.]+)f,\s*([0-9.]+)f,\s*([0-9.]+)f\)\);",
        cpp_src,
    )
    m_beat_cap = re.search(
        r"beatCapH\s*=\s*snapPx\(std::clamp\(lineBreadth \* ([0-9.]+)f,\s*([0-9.]+)f,\s*([0-9.]+)f\)\);",
        cpp_src,
    )
    gate.check(
        m_bar_cap is not None
        and float(m_bar_cap.group(2)) >= 6.0
        and float(m_bar_cap.group(3)) <= 8.5,
        "Beat-1 red triangle height clamped to [6.0, 8.5]px with HiDPI snapPx",
        f"match={m_bar_cap.groups() if m_bar_cap else None}",
    )
    gate.check(
        m_beat_cap is not None
        and float(m_beat_cap.group(3)) <= 5.0
        and m_bar_cap is not None
        and float(m_beat_cap.group(3)) < float(m_bar_cap.group(2)),
        "Beats 2/3/4 triangle height strictly subordinate to Beat-1 (<=5.0px vs >=6.0px)",
        f"match={m_beat_cap.groups() if m_beat_cap else None}",
    )

    gate.check(
        "qRound(xBeatPoint * devicePixelRatio) / devicePixelRatio" in cpp_src
        and "std::round(value * devicePixelRatio) / devicePixelRatio" in cpp_src
        and "std::floor(lineBreadth * devicePixelRatio) / devicePixelRatio" in cpp_src,
        "HiDPI Retina devicePixelRatio snapping for X, cap dimensions, and flush bottomY",
    )
    gate.check(
        "const float barLeft = snapPx(xCenter - barLineW * 0.5f);" in cpp_src
        and "const float beatLeft = snapPx(xCenter - beatLineW * 0.5f);" in cpp_src,
        "Beat-1 and Beat 2/3/4 lines centered on xBeatPoint (aligned with playhead & cues)",
    )
    gate.check(
        "{xc - barCapHalfW, topY}, {xc + barCapHalfW, topY}, {xc, topY + barCapH}" in cpp_src
        and "{xc - barCapHalfW, bottomY}," in cpp_src
        and "{xc, bottomY - barCapH}" in cpp_src,
        "Beat-1 top & bottom inward-pointing red triangles sit flush at topY/bottomY",
    )

    m_halo_col = re.search(r"QColor barHalo\(0,\s*0,\s*0,\s*(\d+)\);", cpp_src)
    halo_alpha = int(m_halo_col.group(1)) if m_halo_col else 0
    gate.check(
        150 <= halo_alpha <= 220,
        f"Beat-1 dark contrast halo alpha in [150, 220] (got {halo_alpha})",
    )
    gate.check(
        "barLine.setAlphaF(1.0f);" in cpp_src and "barCap.setAlphaF(1.0f);" in cpp_src,
        "Beat-1 bar line & red triangles render at full opacity (1.0)",
    )

    # Verify draw order: beat lines/caps -> bar halo -> bar line -> bar red caps on top
    draw_calls = re.findall(r"draw\((m_\w+),", cpp_src)
    expected_order = [
        "m_vertices",
        "m_shadowVertices",
        "m_barHaloVertices",
        "m_barVertices",
        "m_barCapVertices",
    ]
    gate.check(
        draw_calls == expected_order,
        f"Beat/Bar draw order puts Beat-1 halo->line->red triangles on top ({draw_calls})",
        f"got {draw_calls}, expected {expected_order}",
    )

    # Numeric HiDPI Retina geometry simulation at dpr=1.0 and dpr=2.0
    if m_bar_cap and m_beat_cap:
        bar_scale, bar_lo, bar_hi = (float(x) for x in m_bar_cap.groups())
        beat_scale, beat_lo, beat_hi = (float(x) for x in m_beat_cap.groups())
        sim_ok = True
        sim_err = ""
        for dpr in (1.0, 2.0):
            snap = lambda v, d=dpr: round(v * d) / d
            for breadth in (50.0, 65.0, 85.0):
                top_y = 0.0
                bot_y = math.floor(breadth * dpr) / dpr
                bar_h = snap(max(bar_lo, min(bar_hi, breadth * bar_scale)))
                bar_hw = snap(bar_h * 0.92)
                beat_h = snap(max(beat_lo, min(beat_hi, breadth * beat_scale)))
                x_center = round(317.3 * dpr) / dpr
                bar_left = snap(x_center - bar_w * 0.5)
                bar_right = bar_left + bar_w
                # Check exact device-pixel alignment and non-clipping bounds
                for val in (top_y, bot_y, bar_h, bar_hw, bar_left, bar_right):
                    if abs(val * dpr - round(val * dpr)) > 1e-5:
                        sim_ok = False
                        sim_err = f"non-pixel-aligned value {val} at dpr={dpr}"
                if not (6.0 <= bar_h <= 8.5 and beat_h < bar_h):
                    sim_ok = False
                    sim_err = f"invalid cap heights bar={bar_h}, beat={beat_h} at h={breadth}"
                if top_y + bar_h >= bot_y - bar_h or bot_y > breadth:
                    sim_ok = False
                    sim_err = f"triangle overlap or clip at h={breadth}, dpr={dpr}"
        gate.check(
            sim_ok,
            "Numeric HiDPI geometry simulation passes at dpr=1.0 & dpr=2.0 (heights 50/65/85px)",
            sim_err,
        )


def check_mark_renderer(gate: ParityGate) -> None:
    gate.section("2. WaveformRenderMark Playhead & Cue/Loop Marker Parity")
    cpp_src = MARK_CPP.read_text(encoding="utf-8")

    gate.check(
        "const float imgWidth = 12.f;" in cpp_src
        and "const float lineX = imgWidth / 2.f;" in cpp_src,
        "Playhead texture uses even 12px width centered at lineX=6.0 (exact 1x & 2x alignment)",
    )
    gate.check(
        "std::lround(imgWidth * devicePixelRatio)" in cpp_src
        and "std::lround(imgHeight * devicePixelRatio)" in cpp_src,
        "Playhead texture dimensions rounded cleanly for HiDPI Retina",
    )
    gate.check(
        "painter.fillRect(QRectF(lineX - 1.f, 0.f, 2.f, imgHeight), fgColor);" in cpp_src
        and "painter.fillRect(QRectF(lineX - 2.f, 0.f, 1.f, imgHeight), bgColor);" in cpp_src
        and "painter.fillRect(QRectF(lineX + 1.f, 0.f, 1.f, imgHeight), bgColor);" in cpp_src,
        "Playhead draws crisp 2.0px solid center line framed by 1.0px dark contrast halo",
    )
    gate.check(
        "transformSamplePositionInRendererWorld(\n                                                samplePosition, positionType)"
        in cpp_src
        or "transformSamplePositionInRendererWorld(samplePosition, positionType)" in cpp_src,
        "WaveformRenderMark passes positionType when transforming cue mark samplePosition",
    )
    gate.check(
        "drawOffset > -2.f * markHalfWidth" in cpp_src,
        "WaveformRenderMark keeps right-aligned cue badges visible across left edge",
    )


def check_horizontal_xml(gate: ParityGate) -> None:
    gate.section("3. horizontal.xml Scrolling Waveforms, Markers & ZoomRail Parity")
    root = ET.parse(HORIZONTAL_XML).getroot()

    # ZoomRail button direction check (+ = waveform_zoom_down, - = waveform_zoom_up, RST = default)
    zoom_map: dict[str, str] = {}
    for btn in root.iter("PushButton"):
        if _first_text(btn, "ObjectName") == "ZoomBtn":
            st = btn.find("State")
            label = _first_text(st, "Text") if st is not None else ""
            conn = btn.find("Connection")
            ck = _first_text(conn, "ConfigKey") if conn is not None else ""
            zoom_map[label] = ck

    gate.check(
        zoom_map.get("+") == "[Channel1],waveform_zoom_down",
        f"ZoomRail '+' zooms IN via [Channel1],waveform_zoom_down (got {zoom_map.get('+')})",
    )
    gate.check(
        zoom_map.get("RST") == "[Channel1],waveform_zoom_set_default",
        f"ZoomRail 'RST' resets via [Channel1],waveform_zoom_set_default (got {zoom_map.get('RST')})",
    )
    gate.check(
        zoom_map.get("−") == "[Channel1],waveform_zoom_up",
        f"ZoomRail '−' zooms OUT via [Channel1],waveform_zoom_up (got {zoom_map.get('−')})",
    )

    visuals = list(root.iter("Visual"))
    gate.check(len(visuals) == 2, f"horizontal.xml defines 2 stacked <Visual> waveforms (got {len(visuals)})")

    for idx, expected_group in enumerate(("[Channel1]", "[Channel2]")):
        if idx >= len(visuals):
            break
        v = visuals[idx]
        grp = _first_text(v, "Group")
        tag = f"Visual[{grp}]"
        gate.check(grp == expected_group, f"{tag} group matches {expected_group}")
        gate.check(
            _first_text(v, "Size") == "1me,65f"
            and _first_text(v, "Orientation") == "horizontal"
            and _first_text(v, "PlayMarkerPosition") == "0.5",
            f"{tag} preserves Rekordbox 7 layout (1me,65f, horizontal, PlayMarkerPosition=0.5)",
        )

        # Single BarLineColor (no duplicate tag regression!)
        bar_lines = _child_texts(v, "BarLineColor")
        gate.check(
            bar_lines == [EXPECTED_BAR_LINE_COLOR],
            f"{tag} has single <BarLineColor>{EXPECTED_BAR_LINE_COLOR}</BarLineColor>",
            f"got {bar_lines}",
        )
        gate.check(
            _first_text(v, "BarColor").upper() == EXPECTED_BAR_COLOR
            and _first_text(v, "BeatColor").upper() == EXPECTED_BEAT_COLOR
            and _first_text(v, "PlayPosColor").upper() == EXPECTED_PLAYPOS_COLOR,
            f"{tag} divider & playhead colors exact (Bar={EXPECTED_BAR_COLOR}, Beat={EXPECTED_BEAT_COLOR}, PlayPos={EXPECTED_PLAYPOS_COLOR})",
            f"got Bar={_first_text(v, 'BarColor')} Beat={_first_text(v, 'BeatColor')} PlayPos={_first_text(v, 'PlayPosColor')}",
        )

        # 3-Band / RGB palette parity
        palette_ok = (
            _first_text(v, "SignalColor").upper() == EXPECTED_MID
            and _first_text(v, "SignalLowColor").upper() == EXPECTED_LOW
            and _first_text(v, "SignalMidColor").upper() == EXPECTED_MID
            and _first_text(v, "SignalHighColor").upper() == EXPECTED_HIGH
            and _first_text(v, "SignalRGBLowColor").upper() == EXPECTED_LOW
            and _first_text(v, "SignalRGBMidColor").upper() == EXPECTED_MID
            and _first_text(v, "SignalRGBHighColor").upper() == EXPECTED_HIGH
        )
        gate.check(
            palette_ok,
            f"{tag} 3-Band/RGB palette exact (Low={EXPECTED_LOW}, Mid={EXPECTED_MID}, High={EXPECTED_HIGH})",
            f"got Low={_first_text(v, 'SignalLowColor')}/{_first_text(v, 'SignalRGBLowColor')} "
            f"Mid={_first_text(v, 'SignalMidColor')}/{_first_text(v, 'SignalRGBMidColor')} "
            f"High={_first_text(v, 'SignalHighColor')}/{_first_text(v, 'SignalRGBHighColor')}",
        )

        # Loop MarkRange parity
        loop_mr = None
        for mr in v.findall("MarkRange"):
            if _first_text(mr, "StartControl") == "loop_start_position":
                loop_mr = mr
                break
        gate.check(
            loop_mr is not None
            and _first_text(loop_mr, "EndControl") == "loop_end_position"
            and _first_text(loop_mr, "EnabledControl") == "loop_enabled"
            and _first_text(loop_mr, "Color").upper() == EXPECTED_LOOP_COLOR
            and 0.25 <= float(_first_text(loop_mr, "Opacity") or "0") <= 0.45,
            f"{tag} active loop MarkRange uses Rekordbox orange {EXPECTED_LOOP_COLOR} translucent",
            f"got Color={_first_text(loop_mr, 'Color') if loop_mr is not None else None} "
            f"Opacity={_first_text(loop_mr, 'Opacity') if loop_mr is not None else None}",
        )

        # Hotcue & Cue marks do NOT center over Beat-1 red triangles
        dm = v.find("DefaultMark")
        dm_align = _first_text(dm, "Align").lower() if dm is not None else ""
        gate.check(
            dm is not None
            and "hcenter" not in dm_align
            and dm_align == "bottom|right"
            and _first_text(dm, "Color").upper() == EXPECTED_LOOP_COLOR,
            f"{tag} DefaultMark edge-aligned '{dm_align}' (never obscures Beat-1 center triangle)",
        )

        marks_by_ctrl = {_first_text(m, "Control"): m for m in v.findall("Mark")}
        for ctrl, exp_align in (
            ("cue_point", "bottom|left"),
            ("loop_start_position", "top|right"),
            ("loop_end_position", "top|left"),
        ):
            m = marks_by_ctrl.get(ctrl)
            align = _first_text(m, "Align").lower() if m is not None else ""
            col = _first_text(m, "Color").upper() if m is not None else ""
            gate.check(
                m is not None and align == exp_align and "hcenter" not in align and col == EXPECTED_LOOP_COLOR,
                f"{tag} Mark[{ctrl}] aligned '{align}' color {col} (clear of Beat-1 red triangles)",
                f"expected align={exp_align}, color={EXPECTED_LOOP_COLOR}; got align={align}, color={col}",
            )


def check_deck_overviews(gate: ParityGate) -> None:
    gate.section("4. deck1.xml & deck2.xml Overview Waveform (WOverview) Parity")
    for deck_path, exp_name, exp_group in (
        (DECK1_XML, "Overview1", "[Channel1]"),
        (DECK2_XML, "Overview2", "[Channel2]"),
    ):
        root = ET.parse(deck_path).getroot()
        ov = next(root.iter("Overview"), None)
        tag = f"{deck_path.name}:{exp_name}"
        gate.check(ov is not None, f"{tag} element present")
        if ov is None:
            continue
        gate.check(
            _first_text(ov, "ObjectName") == exp_name
            and _first_text(ov, "Group") == exp_group
            and _first_text(ov, "Size") == "1me,32f"
            and _first_text(ov, "BottomAligned").lower() == "true"
            and _first_text(ov, "ShowMinuteTicks").lower() == "true",
            f"{tag} preserves Rekordbox 7 overview geometry & BottomAligned/ShowMinuteTicks",
        )
        gate.check(
            _first_text(ov, "PlayPosColor").upper() == EXPECTED_PLAYPOS_COLOR
            and _first_text(ov, "PlayedOverlayColor").upper() == EXPECTED_PLAYED_OVERLAY,
            f"{tag} PlayPosColor={EXPECTED_PLAYPOS_COLOR} & PlayedOverlayColor={EXPECTED_PLAYED_OVERLAY}",
        )
        palette_ok = (
            _first_text(ov, "SignalColor").upper() == EXPECTED_MID
            and _first_text(ov, "SignalLowColor").upper() == EXPECTED_LOW
            and _first_text(ov, "SignalMidColor").upper() == EXPECTED_MID
            and _first_text(ov, "SignalHighColor").upper() == EXPECTED_HIGH
            and _first_text(ov, "SignalRGBLowColor").upper() == EXPECTED_LOW
            and _first_text(ov, "SignalRGBMidColor").upper() == EXPECTED_MID
            and _first_text(ov, "SignalRGBHighColor").upper() == EXPECTED_HIGH
        )
        gate.check(
            palette_ok,
            f"{tag} 3-Band/RGB palette matches scrolling waveform ({EXPECTED_LOW}/{EXPECTED_MID}/{EXPECTED_HIGH})",
        )

        # Hotcues, main cue, loop range, and automix preview range on overview
        dm = ov.find("DefaultMark")
        gate.check(
            dm is not None and _first_text(dm, "Align").lower() == "top|right",
            f"{tag} defines top-aligned DefaultMark for hotcues in overview headroom lane",
        )
        cue_m = next((m for m in ov.findall("Mark") if _first_text(m, "Control") == "cue_point"), None)
        gate.check(
            cue_m is not None and _first_text(cue_m, "Color").upper() == EXPECTED_LOOP_COLOR,
            f"{tag} defines main cue_point Mark in Rekordbox orange {EXPECTED_LOOP_COLOR}",
        )
        mrs = {_first_text(mr, "StartControl"): mr for mr in ov.findall("MarkRange")}
        loop_mr = mrs.get("loop_start_position")
        gate.check(
            loop_mr is not None
            and _first_text(loop_mr, "EndControl") == "loop_end_position"
            and _first_text(loop_mr, "EnabledControl") == "loop_enabled"
            and _first_text(loop_mr, "Color").upper() == EXPECTED_LOOP_COLOR,
            f"{tag} defines active loop MarkRange in Rekordbox orange {EXPECTED_LOOP_COLOR}",
        )
        gate.check(
            "automix_preview_start" in mrs,
            f"{tag} preserves automix_preview_start MarkRange",
        )


def check_zoom_and_config(gate: ParityGate) -> None:
    gate.section("5. Waveform Zoom Range, Defaults & Config Parity")
    wf_src = WF_RENDERER_CPP.read_text(encoding="utf-8")
    btp_src = BASETRACKPLAYER_CPP.read_text(encoding="utf-8")

    m_min = re.search(r"s_waveformMinZoom\s*=\s*([0-9.]+);", wf_src)
    m_max = re.search(r"s_waveformMaxZoom\s*=\s*([0-9.]+);", wf_src)
    m_def = re.search(r"s_waveformDefaultZoom\s*=\s*([0-9.]+);", wf_src)
    z_min = float(m_min.group(1)) if m_min else -1.0
    z_max = float(m_max.group(1)) if m_max else -1.0
    z_def = float(m_def.group(1)) if m_def else -1.0

    gate.check(
        z_min == 1.0 and z_max == 10.0 and 2.5 <= z_def <= 4.0,
        f"Zoom bounds [1.0, 10.0] & default {z_def} smooth for Rekordbox 7",
        f"got min={z_min}, max={z_max}, default={z_def}",
    )
    gate.check(
        "m_pWaveformZoom->set(m_pWaveformZoom->get() + 1.0);" in btp_src
        and "m_pWaveformZoom->set(m_pWaveformZoom->get() - 1.0);" in btp_src
        and 'ConfigKey("[Waveform]", "DefaultZoom")' in btp_src,
        "BaseTrackPlayerImpl waveform_zoom_up/down/set_default step and clamp cleanly",
    )

    if MIXXX_CFG.exists():
        wf_kv: dict[str, str] = {}
        in_wf = False
        for raw in MIXXX_CFG.read_text(encoding="utf-8", errors="replace").splitlines():
            line = raw.strip()
            if line.startswith("[") and line.endswith("]"):
                in_wf = line == "[Waveform]"
            elif in_wf and " " in line:
                k, v = line.split(" ", 1)
                wf_kv[k.strip()] = v.strip()
        gate.check(
            wf_kv.get("WaveformType") == "25",
            f"Live mixxx.cfg WaveformType=25 (AllShader Stacked 3-Band) (got {wf_kv.get('WaveformType')})",
        )
        gate.check(
            wf_kv.get("ZoomSynchronization") == "1",
            f"Live mixxx.cfg ZoomSynchronization=1 keeps Deck 1 & 2 synced (got {wf_kv.get('ZoomSynchronization')})",
        )
        dz = float(wf_kv.get("DefaultZoom", "3.0"))
        gate.check(
            z_min <= dz <= z_max,
            f"Live mixxx.cfg DefaultZoom={dz} inside [{z_min}, {z_max}]",
        )


def check_xml_lint(gate: ParityGate) -> None:
    gate.section("6. tools/rb_skin/xml_lint.py Static Gate")
    proc = subprocess.run(
        [sys.executable, str(XML_LINT_PY)],
        cwd=str(REPO_ROOT),
        capture_output=True,
        text=True,
    )
    out = (proc.stdout + proc.stderr).strip()
    gate.check(
        proc.returncode == 0 and "[PASS]" in out,
        f"xml_lint.py passed 100% ({out})",
        f"rc={proc.returncode}, output={out}",
    )


def check_ninja_compile(gate: ParityGate, force_recompile: bool = False) -> None:
    gate.section("7. Incremental Ninja Compile Gate (0 warnings/errors)")
    if force_recompile:
        for rel in NINJA_TARGETS:
            obj = BUILD_DIR / rel
            if obj.exists():
                obj.unlink()
    proc = subprocess.run(
        ["ninja", "-C", str(BUILD_DIR), *NINJA_TARGETS],
        cwd=str(REPO_ROOT),
        capture_output=True,
        text=True,
    )
    combined = (proc.stdout + "\n" + proc.stderr).strip()
    has_warn_or_err = bool(re.search(r"\b(warning|error):", combined, re.IGNORECASE))
    gate.check(
        proc.returncode == 0 and not has_warn_or_err,
        "ninja -C build waveformrenderbeat.cpp.o & waveformrendermark.cpp.o compiled with 0 warnings/errors",
        f"rc={proc.returncode}\n{combined}",
    )


def main() -> int:
    ap = argparse.ArgumentParser(description="Rekordbox 7 Waveform & Bar Divider Parity Gate")
    ap.add_argument(
        "--force-recompile",
        action="store_true",
        help="Remove target .o files before running ninja to verify full warning-free compilation",
    )
    args = ap.parse_args()

    gate = ParityGate()
    check_beat_renderer(gate)
    check_mark_renderer(gate)
    check_horizontal_xml(gate)
    check_deck_overviews(gate)
    check_zoom_and_config(gate)
    check_xml_lint(gate)
    check_ninja_compile(gate, force_recompile=args.force_recompile)

    total = gate.passed + len(gate.failed)
    print(f"\n=== WAVEFORM PARITY GATE VERDICT: {gate.passed}/{total} PASSED ===")
    if gate.failed:
        print("FAILURES:")
        for f in gate.failed:
            print(f"  - {f}")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
