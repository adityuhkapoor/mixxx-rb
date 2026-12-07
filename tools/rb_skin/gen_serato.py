#!/usr/bin/env python3
"""Generate the Serato Vertical view: vertical.xml, serato1.xml, serato2.xml.

Deck 2 is the exact mirror of deck 1 (body columns and header columns reversed),
so symmetry is structural, not hand-maintained. Geometry follows
serato_binary_spec.json (deck header: 24px overview/transport row + 50px
title row inside a #262626 frame with 5px padding and 3px gaps; black fields).

Only writes the three Serato files; never touches the Rekordbox 7 horizontal skin.
"""
from __future__ import annotations

import json
from pathlib import Path
from xml.sax.saxutils import escape

HERE = Path(__file__).resolve().parent
SKIN = HERE.parents[1] / "res/skins/Rekordbox7"
SPEC = json.loads((HERE / "serato_binary_spec.json").read_text())

PAL = {k: v["value"] for k, v in SPEC["palette"].items()}
RGB = PAL["waveform_rgb"]

# Layout constants (logical px)
VIEW_H = 330
SPINE_W = 300
WAVE_W = 128
PHASE_W = SPINE_W - 2 * WAVE_W  # 44
TOP_ROW_H = 24
META_H = 50
PITCH_W = 36
UTIL_W = 46
JOG = 214
VU_W = 10
VDECK_W = JOG + VU_W + 4
STEM_H = 24
ROW_H = 24


def push(name, w, h, key, text, tip=None, momentary=False, size_me=False, h_me=False):
    sz = f"<Size>{'1me' if size_me else f'{w}f'},{'1me' if h_me else f'{h}f'}</Size>"
    tip_x = f"<Tooltip>{escape(tip)}</Tooltip>" if tip else ""
    mom = "<LeftClickIsPushButton>true</LeftClickIsPushButton>" if momentary else ""
    emit = "<EmitOnPressAndRelease>true</EmitOnPressAndRelease>" if momentary else ""
    t = escape(text)
    return (f"<PushButton><ObjectName>{name}</ObjectName>{tip_x}{sz}{mom}<NumberStates>2</NumberStates>"
            f"<State><Number>0</Number><Text>{t}</Text></State>"
            f"<State><Number>1</Number><Text>{t}</Text></State>"
            f"<Connection><ConfigKey>{key}</ConfigKey>{emit}</Connection></PushButton>")


def group(name, layout, size, children, size_policy=None):
    nm = f"<ObjectName>{name}</ObjectName>" if name else ""
    sp = f"<SizePolicy>{size_policy}</SizePolicy>" if size_policy else ""
    sz = f"<Size>{size}</Size>" if size else ""
    return f"<WidgetGroup>{nm}<Layout>{layout}</Layout>{sz}{sp}<Children>{''.join(children)}</Children></WidgetGroup>"


def overview(n):
    return (f"<Overview><ObjectName>SeratoOverview{n}</ObjectName><Group>[Channel{n}]</Group>"
            f"<Size>1me,{TOP_ROW_H}f</Size><ShowMinuteTicks>true</ShowMinuteTicks>"
            f"<BgColor>{PAL['field']}</BgColor><SignalColor>#CCCCCC</SignalColor>"
            f"<SignalLowColor>{RGB['low']}</SignalLowColor><SignalMidColor>{RGB['mid']}</SignalMidColor>"
            f"<SignalHighColor>{RGB['high']}</SignalHighColor>"
            f"<SignalRGBLowColor>{RGB['low']}</SignalRGBLowColor><SignalRGBMidColor>{RGB['mid']}</SignalRGBMidColor>"
            f"<SignalRGBHighColor>{RGB['high']}</SignalRGBHighColor>"
            f"<PlayedOverlayColor>#000000A0</PlayedOverlayColor><PlayPosColor>#FFFFFF</PlayPosColor></Overview>")


def top_row(n, mirror):
    ch = f"[Channel{n}]"
    items = [
        overview(n),
        push("SeratoCue", 44, TOP_ROW_H, f"{ch},cue_default", "CUE"),
        push("SeratoPlay", 50, TOP_ROW_H, f"{ch},play", "PLAY"),
        push("SeratoSync", 56, TOP_ROW_H, f"{ch},sync_enabled", "SYNC"),
    ]
    if mirror:
        items.reverse()
    return group("SeratoTopRow", "horizontal", f"1me,{TOP_ROW_H}f", items)


def meta_row(n, mirror):
    ch = f"[Channel{n}]"
    num = group("SeratoNumField", "vertical", f"24f,{META_H}f", [
        f"<Label><ObjectName>SeratoDeckNum</ObjectName><Size>24f,{META_H}f</Size><Text>{n}</Text></Label>"])
    title = group("SeratoTitleField", "vertical", f"1me,{META_H}f", [
        f"<TrackProperty><ObjectName>SeratoTitle</ObjectName><Size>1me,28f</Size><Property>title</Property>"
        f"<Elide>right</Elide><Channel>{n}</Channel></TrackProperty>",
        f"<TrackProperty><ObjectName>SeratoArtist</ObjectName><Size>1me,18f</Size><Property>artist</Property>"
        f"<Elide>right</Elide><Channel>{n}</Channel></TrackProperty>"])
    bpm = group("SeratoBpmField", "vertical", f"72f,{META_H}f", [
        f"<Number><ObjectName>SeratoBpm</ObjectName><Size>72f,28f</Size><NumberOfDigits>1</NumberOfDigits>"
        f"<Connection><ConfigKey>{ch},bpm</ConfigKey></Connection></Number>",
        f"<Key><ObjectName>SeratoKey</ObjectName><Size>72f,18f</Size><Group>{ch}</Group>"
        f"<Connection><ConfigKey>{ch},key</ConfigKey></Connection></Key>"])
    time = group("SeratoTimeField", "vertical", f"96f,{META_H}f", [
        f"<NumberPos><ObjectName>SeratoTimeRemain</ObjectName><Size>96f,28f</Size><DisplayMode>remaining</DisplayMode>"
        f"<TimeStyle>rekordbox</TimeStyle><Channel>{n}</Channel>"
        f"<Connection><ConfigKey>{ch},playposition</ConfigKey></Connection></NumberPos>",
        f"<NumberPos><ObjectName>SeratoTimeElapsed</ObjectName><Size>96f,18f</Size><DisplayMode>elapsed</DisplayMode>"
        f"<TimeStyle>rekordbox</TimeStyle><Channel>{n}</Channel>"
        f"<Connection><ConfigKey>{ch},playposition</ConfigKey></Connection></NumberPos>"])
    items = [num, title, bpm, time]
    if mirror:
        items.reverse()
    return group("SeratoMetadata", "horizontal", f"1me,{META_H}f", items)


def pitch_rail(n):
    ch = f"[Channel{n}]"
    return group("SeratoPitchRail", "vertical", f"{PITCH_W}f,1me", [
        f"<Label><ObjectName>SeratoRailLabel</ObjectName><Size>{PITCH_W}f,14f</Size><Text>PITCH</Text></Label>",
        f"<SliderComposed><ObjectName>SeratoPitch</ObjectName><Size>{PITCH_W}f,1me</Size><Horizontal>false</Horizontal>"
        f"<Slider scalemode=\"STRETCH\">icons/serato_pitch_track.svg</Slider>"
        f"<Handle scalemode=\"STRETCH_ASPECT\">icons/serato_pitch_cap.svg</Handle>"
        f"<Connection><ConfigKey>{ch},rate</ConfigKey></Connection></SliderComposed>",
        group("SeratoNudgeRow", "horizontal", f"{PITCH_W}f,20f", [
            push("SeratoNudge", 16, 20, f"{ch},rate_temp_down", "-", "Pitch bend down", momentary=True),
            push("SeratoNudge", 16, 20, f"{ch},rate_temp_up", "+", "Pitch bend up", momentary=True)]),
        f"<KnobComposed><ObjectName>SeratoRangeDial</ObjectName><Size>{PITCH_W}f,22f</Size>"
        f"<Tooltip>Pitch range</Tooltip>"
        f"<Knob>icons/rotary_indicator.svg</Knob><BackPath>icons/rotary_base.svg</BackPath>"
        f"<MinAngle>-135</MinAngle><MaxAngle>135</MaxAngle>"
        f"<Connection><ConfigKey>{ch},rateRange</ConfigKey></Connection></KnobComposed>",
    ])


STEMS = [("SeratoStemVocal", "VOCALS", "[EqualizerRack1_[Channel{n}]_Effect1],button_parameter3", "Vocal / high kill"),
         ("SeratoStemMelody", "MELODY", "[EqualizerRack1_[Channel{n}]_Effect1],button_parameter2", "Melody / mid kill"),
         ("SeratoStemBass", "BASS", "[EqualizerRack1_[Channel{n}]_Effect1],button_parameter1", "Bass / low kill"),
         ("SeratoStemDrums", "DRUMS", "[QuickEffectRack1_[Channel{n}]],enabled", "Drums / quick effect")]


def hotcue(n, i):
    st = "".join(f"<State><Number>{s}</Number><Text>{i}</Text><Alignment>topleft</Alignment></State>" for s in range(3))
    return (f"<HotcueButton><ObjectName>SeratoPad</ObjectName><MinimumSize>40,40</MinimumSize>"
            f"<SizePolicy>me,me</SizePolicy><Group>[Channel{n}]</Group><Hotcue>{i}</Hotcue>"
            f"<NumberStates>3</NumberStates>{st}</HotcueButton>")


def cue_bank(n):
    ch = f"[Channel{n}]"
    stems = group("SeratoStemRow", "horizontal", f"1me,{STEM_H}f",
                  [push(o, 0, STEM_H, k.format(n=n), t, tip, size_me=True) for o, t, k, tip in STEMS])
    pads1 = group("SeratoPadRow", "horizontal", "1me,1me", [hotcue(n, i) for i in range(1, 5)])
    pads2 = group("SeratoPadRow", "horizontal", "1me,1me", [hotcue(n, i) for i in range(5, 9)])
    rolls = group("SeratoRollRow", "horizontal", f"1me,{ROW_H}f", [
        f"<Label><ObjectName>SeratoRowLabel</ObjectName><Size>40f,{ROW_H}f</Size><Text>ROLL</Text></Label>"] + [
        push("SeratoRollBtn", 0, ROW_H, f"{ch},beatlooproll_{v}_activate", lbl, f"Hold for {lbl} beat loop roll",
             momentary=True, size_me=True)
        for v, lbl in [("0.125", "1/8"), ("0.25", "1/4"), ("0.5", "1/2"), ("1", "1")]])
    loops = group("SeratoLoopRow", "horizontal", f"1me,{ROW_H}f", [
        f"<Label><ObjectName>SeratoRowLabel</ObjectName><Size>40f,{ROW_H}f</Size><Text>LOOP</Text></Label>"] + [
        push("SeratoLoop", 0, ROW_H, f"{ch},beatloop_{b}_toggle", str(b), f"Auto loop {b} beats", size_me=True)
        for b in (1, 2, 4, 8)] + [
        push("SeratoJumpBtn", 0, ROW_H, f"{ch},beatjump_4_backward", "< 4", "Beat jump back 4", momentary=True,
             size_me=True),
        push("SeratoJumpBtn", 0, ROW_H, f"{ch},beatjump_4_forward", "4 >", "Beat jump forward 4", momentary=True,
             size_me=True)])
    return group("SeratoCueBank", "vertical", "1me,1me", [stems, pads1, pads2, rolls, loops])


def util_col(n):
    ch = f"[Channel{n}]"
    rows = [("KEY", f"{ch},keylock", "Key lock", False), ("SLIP", f"{ch},slip_enabled", "Slip mode", False),
            ("Q", f"{ch},quantize", "Quantize", False), ("VINYL", f"{ch},scratch2_enable", "Vinyl scratch", False),
            ("REV", f"{ch},reverse", "Reverse", False), ("CNSR", f"{ch},reverseroll", "Censor (hold)", True)]
    return group("SeratoUtilCol", "vertical", f"{UTIL_W}f,1me",
                 [push("SeratoUtil", UTIL_W, 0, k, t, tip, momentary=m, h_me=True) for t, k, tip, m in rows])


def virtual_deck(n, mirror):
    ch = f"[Channel{n}]"
    spacer = "<WidgetGroup><ObjectName>SeratoSpacer</ObjectName><Layout>vertical</Layout><Size>1me,1me</Size><Children/></WidgetGroup>"
    jog = group("SeratoJogWell", "vertical", f"{JOG}f,1me", [
        spacer,
        f"<JogDisplay><ObjectName>SeratoJog{n}</ObjectName><Group>{ch}</Group><Size>{JOG}f,{JOG}f</Size>"
        f"<ShowTimes>false</ShowTimes><SeratoStyle>false</SeratoStyle></JogDisplay>",
        spacer])
    vu = (f"<VuMeter><ObjectName>SeratoVu</ObjectName><Size>{VU_W}f,1me</Size><Horizontal>false</Horizontal>"
          f"<PathVu scalemode=\"STRETCH\">icons/serato_vu.svg</PathVu>"
          f"<PathBack scalemode=\"STRETCH\">icons/serato_vu_back.svg</PathBack>"
          f"<Connection><ConfigKey>{ch},vu_meter</ConfigKey></Connection><Legacy>true</Legacy></VuMeter>")
    items = [jog, vu]
    if mirror:
        items.reverse()
    return group("SeratoVirtualDeck", "horizontal", f"{VDECK_W}f,1me", items)


def deck(n):
    mirror = n == 2
    body = [pitch_rail(n), cue_bank(n), util_col(n), virtual_deck(n, mirror)]
    if mirror:
        body.reverse()
    return (f"<Template><TrackWidgetGroup><Group>[Channel{n}]</Group><TrackColorAlpha>0</TrackColorAlpha>"
            f"<ObjectName>SeratoDeck{n}</ObjectName><Layout>vertical</Layout><Size>1me,{VIEW_H}f</Size><Children>"
            + top_row(n, mirror) + meta_row(n, mirror)
            + group("SeratoBody", "horizontal", "1me,1me", body)
            + "</Children></TrackWidgetGroup></Template>")


def visual(n):
    return (f"<Visual><ObjectName>SeratoWave{n}</ObjectName><Group>[Channel{n}]</Group><Size>{WAVE_W}f,1me</Size>"
            f"<Orientation>vertical</Orientation><PlayMarkerPosition>0.5</PlayMarkerPosition>"
            f"<BgColor>{PAL['waveform_bg']}</BgColor><AxesColor>{PAL['waveform_centerline']}</AxesColor>"
            f"<BeatColor>#5F5F5F</BeatColor><BarColor>#CCCCCC</BarColor><BarLineColor>#FFFFFF</BarLineColor>"
            f"<PlayPosColor>#FFFFFF</PlayPosColor><SignalColor>#CCCCCC</SignalColor>"
            f"<SignalLowColor>{RGB['low']}</SignalLowColor><SignalMidColor>{RGB['mid']}</SignalMidColor>"
            f"<SignalHighColor>{RGB['high']}</SignalHighColor>"
            f"<SignalRGBLowColor>{RGB['low']}</SignalRGBLowColor><SignalRGBMidColor>{RGB['mid']}</SignalRGBMidColor>"
            f"<SignalRGBHighColor>{RGB['high']}</SignalRGBHighColor>"
            f"<DefaultMark><Align>bottom|hcenter</Align><Color>{PAL['accent_blue']}</Color>"
            f"<TextColor>#FFFFFF</TextColor><Text> %1 </Text></DefaultMark>"
            f"<Mark><Control>cue_point</Control><Text>CUE</Text><Align>bottom|hcenter</Align>"
            f"<Color>{PAL['accent_key']}</Color><TextColor>#000000</TextColor></Mark>"
            f"<MarkRange><StartControl>loop_start_position</StartControl><EndControl>loop_end_position</EndControl>"
            f"<EnabledControl>loop_enabled</EnabledControl><Color>#5ECD3C</Color><Opacity>0.28</Opacity>"
            f"<DisabledColor>#808080</DisabledColor><DisabledOpacity>0.16</DisabledOpacity></MarkRange></Visual>")


def vertical():
    spine = group("SeratoSpine", "horizontal", f"{SPINE_W}f,1me", [
        visual(1),
        f"<PhaseMeter><ObjectName>SeratoPhase</ObjectName><Size>{PHASE_W}f,1me</Size>"
        f"<Orientation>vertical</Orientation></PhaseMeter>",
        visual(2)])
    return ("<Template>" + group("Vertical", "horizontal", f"1me,{VIEW_H}f", [
        '<Template src="skin:serato1.xml" />', spine, '<Template src="skin:serato2.xml" />']) + "</Template>")


def pretty(xml: str) -> str:
    import xml.dom.minidom as md
    out = md.parseString(xml).toprettyxml(indent="  ")
    lines = [l for l in out.splitlines() if l.strip() and not l.startswith("<?xml")]
    return "\n".join(lines) + "\n"


def main() -> int:
    (SKIN / "vertical.xml").write_text(pretty(vertical()))
    (SKIN / "serato1.xml").write_text(pretty(deck(1)))
    (SKIN / "serato2.xml").write_text(pretty(deck(2)))
    print("wrote vertical.xml serato1.xml serato2.xml")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
