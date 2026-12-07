#!/usr/bin/env python3
"""Apply Rekordbox-parity settings to a Mixxx mixxx.cfg (Mixxx must be closed)."""
import re, sys, shutil
from pathlib import Path

cfg = Path(sys.argv[1] if len(sys.argv) > 1 else Path.home() /
           "Library/Containers/org.mixxx.mixxx/Data/Library/Application Support/Mixxx/mixxx.cfg")

KEYS = ["C","Db","D","Eb","E","F","F#","G","Ab","A","Bb","B",
        "Cm","C#m","Dm","Ebm","Em","Fm","F#m","Gm","G#m","Am","Bbm","Bm"]
SETTINGS = {
    "[Config]": {
        "ResizableSkin": "Rekordbox7",
        "HotcueColorPalette": "Rekordbox COLD1 Hotcue Colors",
    },
    "[Controls]": {
        "CueDefault": "1",
        "CloneDeckOnLoadDoubleTap": "1",
        "CueRecall": "3",
        "SetIntroStartAtMainCue": "1",
        "keylockMode": "0",
        "keyunlockMode": "0",
        "auto_hotcue_colors": "1",
        "LoopDefaultColorIndex": "13",
    },
    "[Channel1]": {"quantize": "1"},
    "[Channel2]": {"quantize": "1"},
    "[Waveform]": {
        "VSync": "0",
        "WaveformType": "25",          # Stacked (all-shaders) = rekordbox 3Band
        "WaveformOverviewType": "0",   # Filtered overview, same 3-band colours
        "UntilMarkShowBeats": "1",     # "43.3Bars"-style countdown to next cue
        "UntilMarkShowTime": "0",
        "UntilMarkAlign": "0",         # top, like rekordbox
        "UntilMarkTextPointSize": "13",
        "beatGridAlpha": "90",
        "PlayMarkerPosition": "0.5",
        # band balance: rekordbox 3Band reads mostly orange with white peaks
        "VisualGain_0": "0.32",   # overall: rekordbox leaves headroom
        "VisualGain_1": "1.0",   # low  (blue)
        "VisualGain_2": "1.0",   # mid  (orange)
        "VisualGain_3": "0.22",  # high (white)
    },
    # rekordbox: two stacked waveforms take ~16% of the window height.
    "[Skin]": {"show_mixer": "0"},
    # Speaker is on the DDJ's RCA MASTER OUT: main on DDJ 1-2, headphones 3-4.
    # Set MainOnComputerSpeakers to 1 to play the main mix on the laptop instead.
    "[RB]": {"AutoAudio": "1", "MainOnComputerSpeakers": "0"},
    "[Library]": {
        **{f"Show{n}Library": "0" for n in ["Banshee", "Rhythmbox", "ITunes", "Serato", "Traktor"]},
        "ApplyPlayedTrackColor": "1",
        "BpmColumnPrecision": "1",
        "RowHeight": "24",
        "SearchDebouncingTimeoutMillis": "150",
        "Font": ".AppleSystemUIFont,11,-1,5,400,0,0,0,0,0,0,0,0,0,0,1",
    },
    # Pioneer DJM-450 / Rekordbox 7 Isolator EQ (250 Hz / 2500 Hz), additive dip-less crossfader,
    # and hardware-authoritative EQ/Gain knobs (no auto-reset on track load).
    "[Mixer Profile]": {
        "EQsOnly": "1",
        "EnableEQs": "1",
        "EqAutoReset": "0",
        "GainAutoReset": "0",
        "HiEQFrequencyPrecise": "2500.000000",
        "LoEQFrequencyPrecise": "250.000000",
        "SingleEQEffect": "1",
        "xFaderCurve": "1",
        "xFaderMode": "0",
        "xFaderReverse": "0",
    },
    "[Key]": {"KeyNotation": "Custom",
              **{f"CustomKeyNotation{i+1}": k for i, k in enumerate(KEYS)}},
}

text = cfg.read_text()
if not cfg.with_suffix(".cfg.bak").exists():
    shutil.copy2(cfg, cfg.with_suffix(".cfg.bak"))
sections, order, cur = {}, [], None
for line in text.splitlines():
    m = re.match(r"^\[.*\]$", line)
    if m:
        cur = line; order.append(cur); sections.setdefault(cur, [])
    elif cur is not None and line.strip():
        sections[cur].append(line)
for sec, kv in SETTINGS.items():
    if sec not in sections:
        order.append(sec); sections[sec] = []
    lines = [l for l in sections[sec] if l.split(" ", 1)[0] not in kv]
    lines += [f"{k} {v}" for k, v in kv.items()]
    sections[sec] = sorted(lines)
cfg.write_text("\n".join(f"{s}\n" + "\n".join(sections[s]) + "\n" for s in order))
print("updated", cfg)

# Audio buffer index 2 requests 128 frames; macOS PLL uses VSync 0.
snd = cfg.with_name("soundconfig.xml")
if snd.exists():
    t = snd.read_text()
    t2 = re.sub(r'latency="\d+"', 'latency="2"', t, count=1)
    if t2 != t:
        snd.write_text(t2)
        print("audio buffer -> 128 frames (2.9 ms)")
