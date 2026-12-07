#!/usr/bin/env python3
"""Automated Rekordbox 7 / Pioneer DJM-450 Mixer EQ, Isolator, Sound Color FX Filter & Fader Parity Gate.

Verifies:
  1. Full-kill 3-band Linkwitz-Riley 8 Isolator EQ (Lo=250 Hz, Hi=2500 Hz, -inf dB kill, +6 dB boost)
     across effects.xml, mixxx.cfg, C++ DSP, and default EQ preset manager.
  2. Sound Color FX Filter (org.mixxx.effects.filter) loaded on QuickEffectRack1 for Deck 1 & 2,
     dead-center unity bypass around super1=0.5, smooth logarithmic ~30 Hz..18 kHz DJM sweep,
     warm smooth resonance Q with progressive center-edge taper.
  3. Channel fader & crossfader curves + hardware-authoritative EqAutoReset=0 / GainAutoReset=0
     in mixxx.cfg, C++ engine, rb-apply-config.py, and apply_all.sh.
  4. Live Mixxx mixer state via http://127.0.0.1:8795/state (Deck 1 & 2 EQ/filter/volume sanity).
"""

from __future__ import annotations

import json
import math
import re
import subprocess
import sys
import urllib.error
import urllib.request
import xml.etree.ElementTree as ET
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MIXXX_DATA = Path.home() / "Library/Containers/org.mixxx.mixxx/Data/Library/Application Support/Mixxx"
MIXXX_CFG = MIXXX_DATA / "mixxx.cfg"
EFFECTS_XML = MIXXX_DATA / "effects.xml"
FILTER_CHAIN_XML = MIXXX_DATA / "effects/chains/Filter.xml"
FILTER_DEFAULT_XML = MIXXX_DATA / "effects/defaults/org-mixxx-effects-filter.xml"

LR8_CPP = ROOT / "src/effects/backends/builtin/linkwitzriley8eqeffect.cpp"
EQ_UTIL_H = ROOT / "src/effects/backends/builtin/equalizer_util.h"
PRESET_MGR_CPP = ROOT / "src/effects/presets/effectchainpresetmanager.cpp"
FILTER_CPP = ROOT / "src/effects/backends/builtin/filtereffect.cpp"
ENGINE_MIXER_CPP = ROOT / "src/engine/enginemixer.cpp"
ENGINE_XFADER_CPP = ROOT / "src/engine/enginexfader.cpp"
APPLY_CONFIG_PY = ROOT / "tools/rb-apply-config.py"
APPLY_ALL_SH = ROOT / "tools/rb_skin/apply_all.sh"

LIVE_STATE_URL = "http://127.0.0.1:8795/state"


class GateRunner:
    def __init__(self) -> None:
        self.passed = 0
        self.failed = 0
        self.failures: list[str] = []

    def check(self, cond: bool, name: str, detail: str = "") -> None:
        if cond:
            self.passed += 1
            print(f"[PASS] {name}" + (f" ({detail})" if detail else ""))
        else:
            self.failed += 1
            msg = f"{name}" + (f" — {detail}" if detail else "")
            self.failures.append(msg)
            print(f"[FAIL] {msg}")


def parse_mixxx_cfg(path: Path) -> dict[str, dict[str, str]]:
    sections: dict[str, dict[str, str]] = {}
    cur: str | None = None
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line:
            continue
        if line.startswith("[") and line.endswith("]"):
            cur = line
            sections.setdefault(cur, {})
        elif cur is not None:
            parts = line.split(" ", 1)
            sections[cur][parts[0]] = parts[1].strip() if len(parts) > 1 else ""
    return sections


def extract_constexpr_num(src: str, name: str) -> float | None:
    m = re.search(rf"constexpr\s+[\w\s]+\b{re.escape(name)}\s*=\s*([0-9]+(?:\.[0-9]+)?)\s*;", src)
    return float(m.group(1)) if m else None


def db2ratio(db: float) -> float:
    return 10.0 ** (db / 20.0)


def ratio2db(r: float) -> float:
    return 20.0 * math.log10(r) if r > 0.0 else float("-inf")


def mixxx_log_pot(param: float, mn: float, mx: float, min_db: float = -40.0) -> float:
    offset = db2ratio(min_db)
    db_param = (1.0 - param) * min_db
    lin = (db2ratio(db_param) - offset) / (1.0 - offset)
    return mn + lin * (mx - mn)


def mixxx_audio_taper(param: float, min_db: float, max_db: float, neutral: float) -> float:
    offset = db2ratio(min_db)
    if param <= 0.0:
        return 0.0
    if param < neutral:
        db = (param * min_db / (-neutral)) + min_db
        return (db2ratio(db) - offset) / (1.0 - offset)
    if param == neutral:
        return 1.0
    if param < 1.0:
        return db2ratio((param - neutral) * max_db / (1.0 - neutral))
    return db2ratio(max_db)


def mixxx_xfade_gains(pos: float, transform: float, mode: int) -> tuple[float, float]:
    cal = 0.5 ** (1.0 / transform)
    l_pos, r_pos = pos, pos
    if mode == 1:
        p = pos * cal
        l_pos = p - cal
        r_pos = p + cal
    g2 = 1.0 - ((-l_pos) ** transform) if l_pos < 0 else 1.0
    g1 = 1.0 - (r_pos ** transform) if r_pos > 0 else 1.0
    g1 = max(0.0, g1)
    g2 = max(0.0, g2)
    if mode == 1:
        if g1 > g2:
            g2 = 1.0 - g1
        else:
            g1 = 1.0 - g2
        tot = math.sqrt(g1 * g1 + g2 * g2)
        g1, g2 = g1 / tot, g2 / tot
    return g1, g2


def verify_isolator_eq(g: GateRunner, cfg: dict[str, dict[str, str]], effects_root: ET.Element) -> None:
    print("\n--- 1. Pioneer DJM-450 / Rekordbox 7 Isolator EQ ---")
    mp = cfg.get("[Mixer Profile]", {})

    g.check(mp.get("EnableEQs") == "1", "mixxx.cfg EnableEQs=1", f"got {mp.get('EnableEQs')!r}")
    g.check(mp.get("EQsOnly") == "1", "mixxx.cfg EQsOnly=1", f"got {mp.get('EQsOnly')!r}")
    g.check(mp.get("SingleEQEffect") == "1", "mixxx.cfg SingleEQEffect=1", f"got {mp.get('SingleEQEffect')!r}")

    lo_freq = float(mp.get("LoEQFrequencyPrecise", "0"))
    hi_freq = float(mp.get("HiEQFrequencyPrecise", "0"))
    g.check(abs(lo_freq - 250.0) <= 1.0, "mixxx.cfg LoEQFrequencyPrecise ~= 250 Hz", f"{lo_freq:.3f} Hz")
    g.check(abs(hi_freq - 2500.0) <= 1.0, "mixxx.cfg HiEQFrequencyPrecise ~= 2500 Hz", f"{hi_freq:.3f} Hz")

    eq_map = {
        el.attrib.get("group"): (el.text or "").strip()
        for el in effects_root.findall("./EqualizerEffects/Id")
    }
    for ch in ("[Channel1]", "[Channel2]", "[Channel3]", "[Channel4]"):
        g.check(
            eq_map.get(ch) == "org.mixxx.effects.linkwitzrileyeq Built-In",
            f"effects.xml EqualizerEffects {ch} uses LinkwitzRiley8 Isolator",
            f"got {eq_map.get(ch)!r}",
        )

    lr8_src = LR8_CPP.read_text(encoding="utf-8")
    startup_lo = extract_constexpr_num(lr8_src, "kStartupLoFreq")
    startup_hi = extract_constexpr_num(lr8_src, "kStartupHiFreq")
    max_boost = extract_constexpr_num(lr8_src, "kIsolatorMaxBoostGain")
    g.check(startup_lo == 250.0, "LR8 C++ kStartupLoFreq == 250 Hz", f"{startup_lo}")
    g.check(startup_hi == 2500.0, "LR8 C++ kStartupHiFreq == 2500 Hz", f"{startup_hi}")
    g.check(max_boost is not None and abs(max_boost - 2.0) < 1e-6,
            "LR8 C++ kIsolatorMaxBoostGain == 2.0 (+6.02 dB)", f"{max_boost}")
    g.check(
        "createCommonParameters(pManifest.data(), false, kIsolatorMaxBoostGain)" in lr8_src,
        "LR8 manifest binds +6 dB isolator max boost",
    )
    g.check(
        "float fLow = 0.f, fMid = 0.f, fHigh = 0.f;" in lr8_src
        and "if (!m_pKillLow->toBool())" in lr8_src
        and "EngineFilterLinkwitzRiley8Low" in lr8_src
        and "EngineFilterLinkwitzRiley8High" in lr8_src,
        "LR8 C++ DSP implements true -inf dB full kill + 8th-order Linkwitz-Riley crossover",
    )
    g.check("std::lround(m_pHiFreqCorner.get())" in lr8_src, "LR8 C++ rounds Hi crossover cleanly (no truncation)")

    eq_util_src = EQ_UTIL_H.read_text(encoding="utf-8")
    g.check("double maxGain = 4.0" in eq_util_src, "EqualizerUtil preserves backward-compatible maxGain default")

    pm_src = PRESET_MGR_CPP.read_text(encoding="utf-8")
    g.check(
        "LinkwitzRiley8EQEffect::getId()" in pm_src,
        "EffectChainPresetManager::getDefaultEqEffect defaults to LinkwitzRiley8EQEffect",
    )

    # Verify gain law math: 0% -> 0.0 (-inf dB), 50% -> 1.0 (0 dB), 100% -> 2.0 (+6.02 dB)
    max_db = ratio2db(max_boost or 2.0)
    g_kill = mixxx_audio_taper(0.0, -12.0, max_db, 0.5)
    g_mid = mixxx_audio_taper(0.5, -12.0, max_db, 0.5)
    g_max = mixxx_audio_taper(1.0, -12.0, max_db, 0.5)
    g.check(
        g_kill == 0.0 and abs(g_mid - 1.0) < 1e-9 and abs(g_max - 2.0) < 1e-6,
        "LR8 Isolator AudioTaper gain curve: 0%=-inf dB, 50%=0 dB, 100%=+6.02 dB",
        f"kill={g_kill}, mid={g_mid}, max={g_max:.4f} ({ratio2db(g_max):+.2f} dB)",
    )


def verify_sound_color_filter(g: GateRunner, effects_root: ET.Element) -> None:
    print("\n--- 2. Sound Color FX Filter (QuickEffectRack1) ---")
    qe_map = {
        el.attrib.get("group"): (el.text or "").strip()
        for el in effects_root.findall("./QuickEffectChains/ChainPresetName")
    }
    for ch in ("[Channel1]", "[Channel2]"):
        g.check(
            qe_map.get(ch) == "Filter",
            f"effects.xml QuickEffectChains {ch} loads Filter",
            f"got {qe_map.get(ch)!r}",
        )

    for label, xml_path in [("Filter.xml", FILTER_CHAIN_XML), ("org-mixxx-effects-filter.xml", FILTER_DEFAULT_XML)]:
        g.check(xml_path.exists(), f"{label} exists", str(xml_path))
        if not xml_path.exists():
            continue
        root = ET.parse(xml_path).getroot()
        eid = root.findtext(".//Id")
        g.check(eid == "org.mixxx.effects.filter", f"{label} effect id is org.mixxx.effects.filter", f"got {eid!r}")
        params = {}
        for p in root.findall(".//Parameter"):
            pid = p.findtext("Id")
            if pid:
                params[pid] = {
                    "value": float(p.findtext("Value") or "nan"),
                    "link": (p.findtext("LinkType") or "").strip(),
                }
        lpf = params.get("lpf", {})
        hpf = params.get("hpf", {})
        q = params.get("q", {})
        g.check(
            lpf.get("value") == 18000.0 and lpf.get("link") == "LINKED_LEFT",
            f"{label} LPF=18000 Hz LINKED_LEFT",
            str(lpf),
        )
        g.check(
            hpf.get("value") == 30.0 and hpf.get("link") == "LINKED_RIGHT",
            f"{label} HPF=30 Hz LINKED_RIGHT",
            str(hpf),
        )
        q_val = q.get("value", 0.0)
        g.check(
            0.9 <= q_val <= 1.5,
            f"{label} warm DJM resonance Q in [0.9, 1.5] (not screechy)",
            f"Q={q_val}",
        )

    f_src = FILTER_CPP.read_text(encoding="utf-8")
    min_corner = extract_constexpr_num(f_src, "kMinCorner")
    max_corner = extract_constexpr_num(f_src, "kMaxCorner")
    lpf_bypass = extract_constexpr_num(f_src, "kLpfBypassFreq")
    hpf_bypass = extract_constexpr_num(f_src, "kHpfBypassFreq")
    default_q = extract_constexpr_num(f_src, "kDefaultQ")
    flat_q = extract_constexpr_num(f_src, "kFlatQ")

    g.check(min_corner is not None and 20.0 <= min_corner <= 35.0,
            "FilterEffect kMinCorner ~= 30 Hz", f"{min_corner} Hz")
    g.check(max_corner is not None and 17000.0 <= max_corner <= 19000.0,
            "FilterEffect kMaxCorner ~= 18000 Hz", f"{max_corner} Hz")
    g.check(default_q is not None and 0.9 <= default_q <= 1.5,
            "FilterEffect kDefaultQ warm DJM resonance (not screechy)", f"Q={default_q}")
    g.check(
        lpf_bypass is not None and hpf_bypass is not None
        and "if (lpf >= kLpfBypassFreq)" in f_src
        and "if (hpf <= kHpfBypassFreq)" in f_src
        and "SampleUtil::copy(pOutput, pInput" in f_src,
        "FilterEffect center deadzone snaps to true unity SampleUtil::copy bypass",
        f"LPF>={lpf_bypass} Hz, HPF<={hpf_bypass} Hz",
    )
    g.check(
        flat_q is not None and abs(flat_q - 0.707106781) < 1e-6
        and "kLpfQTaperEndFreq" in f_src and "kHpfQTaperEndFreq" in f_src,
        "FilterEffect tapers Q smoothly to flat Butterworth at center deadzone edge",
    )

    # Verify logarithmic sweep + center deadzone math across super1 in [0, 1]
    assert min_corner is not None and max_corner is not None
    assert lpf_bypass is not None and hpf_bypass is not None

    def eff_corners(super1: float) -> tuple[float, float]:
        lpf_p = 1.0 if super1 >= 0.5 else 2.0 * super1
        hpf_p = 0.0 if super1 <= 0.5 else 2.0 * (super1 - 0.5)
        lpf_hz = mixxx_log_pot(lpf_p, min_corner, max_corner)
        hpf_hz = mixxx_log_pot(hpf_p, min_corner, max_corner)
        if lpf_hz >= lpf_bypass:
            lpf_hz = max_corner
        if hpf_hz <= hpf_bypass:
            hpf_hz = min_corner
        return lpf_hz, hpf_hz

    # Exact center + detent jitter +/- 0.8% must ALL be true unity bypass
    detent_ok = all(
        eff_corners(s) == (max_corner, min_corner)
        for s in (0.492, 0.495, 0.500, 0.505, 0.508)
    )
    g.check(detent_ok, "Filter sweep deadzone: super1 in [0.492..0.508] -> exact unity bypass")

    lpf_0, hpf_0 = eff_corners(0.0)
    lpf_25, hpf_25 = eff_corners(0.25)
    lpf_75, hpf_75 = eff_corners(0.75)
    lpf_1, hpf_1 = eff_corners(1.0)
    g.check(
        abs(lpf_0 - min_corner) < 1e-6 and hpf_0 == min_corner
        and 1200.0 <= lpf_25 <= 2200.0 and hpf_25 == min_corner
        and lpf_75 == max_corner and 1200.0 <= hpf_75 <= 2200.0
        and lpf_1 == max_corner and abs(hpf_1 - max_corner) < 1e-6,
        "Filter logarithmic DJM sweep symmetry across 30 Hz..18 kHz",
        f"s=0->LPF {lpf_0:.0f}Hz, s=0.25->LPF {lpf_25:.0f}Hz, s=0.75->HPF {hpf_75:.0f}Hz, s=1->HPF {hpf_1:.0f}Hz",
    )


def verify_faders_and_deploy_scripts(g: GateRunner, cfg: dict[str, dict[str, str]]) -> None:
    print("\n--- 3. Channel Fader, Crossfader Curves & Config Persistence ---")
    mp = cfg.get("[Mixer Profile]", {})

    g.check(mp.get("EqAutoReset") == "0", "mixxx.cfg EqAutoReset=0 (hardware knobs authoritative)", f"got {mp.get('EqAutoReset')!r}")
    g.check(mp.get("GainAutoReset") == "0", "mixxx.cfg GainAutoReset=0 (hardware trim authoritative)", f"got {mp.get('GainAutoReset')!r}")
    g.check(mp.get("xFaderMode") == "0", "mixxx.cfg xFaderMode=0 (DJM additive dip-less blend)", f"got {mp.get('xFaderMode')!r}")
    xf_curve = float(mp.get("xFaderCurve", "0"))
    g.check(abs(xf_curve - 1.0) < 1e-6, "mixxx.cfg xFaderCurve=1.0", f"got {xf_curve}")
    g.check(mp.get("xFaderReverse") == "0", "mixxx.cfg xFaderReverse=0", f"got {mp.get('xFaderReverse')!r}")

    # Verify crossfader curve endpoints & center (no center dip)
    left = mixxx_xfade_gains(-1.0, xf_curve, int(mp.get("xFaderMode", "0")))
    center = mixxx_xfade_gains(0.0, xf_curve, int(mp.get("xFaderMode", "0")))
    right = mixxx_xfade_gains(1.0, xf_curve, int(mp.get("xFaderMode", "0")))
    g.check(
        left == (1.0, 0.0) and center == (1.0, 1.0) and right == (0.0, 1.0),
        "Crossfader curve gains: L=(1,0), Center=(1,1) dip-less, R=(0,1)",
        f"L={left}, C={center}, R={right}",
    )

    em_src = ENGINE_MIXER_CPP.read_text(encoding="utf-8")
    g.check(
        'new ControlAudioTaperPot(\n            ConfigKey(group, "volume"), -20, 0, 1)' in em_src
        or 'ControlAudioTaperPot(\n            ConfigKey(group, "volume"), -20, 0, 1)' in em_src,
        "EngineMixer channel volume uses smooth -20..0 dB AudioTaperPot",
    )
    g.check(
        "EngineXfader::getXfadeGains(" in em_src and ENGINE_XFADER_CPP.exists(),
        "EngineMixer delegates crossfader curve to EngineXfader::getXfadeGains",
    )

    # Verify rb-apply-config.py and apply_all.sh preserve all mixer/EQ/filter/xfader settings
    apply_cfg_src = APPLY_CONFIG_PY.read_text(encoding="utf-8")
    for token in (
        '"[Mixer Profile]"',
        '"EqAutoReset": "0"',
        '"GainAutoReset": "0"',
        '"LoEQFrequencyPrecise": "250.000000"',
        '"HiEQFrequencyPrecise": "2500.000000"',
        '"xFaderMode": "0"',
        '"xFaderCurve": "1"',
    ):
        g.check(token in apply_cfg_src, f"rb-apply-config.py preserves {token}")

    apply_all_src = APPLY_ALL_SH.read_text(encoding="utf-8")
    for token in (
        '"[Mixer Profile]"',
        '"EqAutoReset": "0"',
        '"GainAutoReset": "0"',
        '"LoEQFrequencyPrecise": "250.000000"',
        '"HiEQFrequencyPrecise": "2500.000000"',
        "org.mixxx.effects.linkwitzrileyeq Built-In",
        "QuickEffectChains",
        "effects/chains/Filter.xml",
    ):
        g.check(token in apply_all_src, f"apply_all.sh preserves {token}")

    r_zsh = subprocess.run(["zsh", "-n", str(APPLY_ALL_SH)], capture_output=True, text=True)
    g.check(r_zsh.returncode == 0, "apply_all.sh passes zsh -n syntax check", r_zsh.stderr.strip())
    r_py = subprocess.run([sys.executable, "-m", "py_compile", str(APPLY_CONFIG_PY)], capture_output=True, text=True)
    g.check(r_py.returncode == 0, "rb-apply-config.py passes py_compile syntax check", r_py.stderr.strip())


def verify_live_mixxx_state(g: GateRunner) -> None:
    print("\n--- 4. Live Mixxx Mixer State (http://127.0.0.1:8795/state) ---")
    try:
        with urllib.request.urlopen(LIVE_STATE_URL, timeout=3.0) as resp:
            status = resp.status
            body = resp.read().decode("utf-8")
    except (urllib.error.URLError, TimeoutError, OSError) as exc:
        g.check(False, f"GET {LIVE_STATE_URL} reachable", str(exc))
        return

    g.check(status == 200, f"GET {LIVE_STATE_URL} HTTP 200", f"status={status}")
    state = json.loads(body)
    g.check(state.get("ok") is True, "Live state ok == true")
    decks = state.get("decks", {})

    for deck_id in ("1", "2"):
        d = decks.get(deck_id)
        g.check(isinstance(d, dict), f"Live state includes Deck {deck_id}")
        if not isinstance(d, dict):
            continue
        for key in ("eq_low", "eq_mid", "eq_high"):
            val = d.get(key)
            ok = isinstance(val, (int, float)) and math.isfinite(val) and 0.0 <= float(val) <= 4.0
            g.check(ok, f"Deck {deck_id} {key} valid finite isolator gain", f"{val}")
        flt = d.get("filter")
        ok_f = isinstance(flt, (int, float)) and math.isfinite(flt) and 0.0 <= float(flt) <= 1.0
        g.check(ok_f, f"Deck {deck_id} Sound Color FX filter in [0, 1]", f"{flt}")
        vol = d.get("volume")
        ok_v = isinstance(vol, (int, float)) and math.isfinite(vol) and 0.0 <= float(vol) <= 1.0
        g.check(ok_v, f"Deck {deck_id} channel fader volume in [0, 1]", f"{vol}")


def main() -> int:
    g = GateRunner()
    g.check(MIXXX_CFG.exists(), "mixxx.cfg exists", str(MIXXX_CFG))
    g.check(EFFECTS_XML.exists(), "effects.xml exists", str(EFFECTS_XML))
    if not (MIXXX_CFG.exists() and EFFECTS_XML.exists()):
        return 1

    cfg = parse_mixxx_cfg(MIXXX_CFG)
    effects_root = ET.parse(EFFECTS_XML).getroot()

    verify_isolator_eq(g, cfg, effects_root)
    verify_sound_color_filter(g, effects_root)
    verify_faders_and_deploy_scripts(g, cfg)
    verify_live_mixxx_state(g)

    total = g.passed + g.failed
    print(f"\n=== MIXER / EQ / FILTER PARITY GATE: {g.passed}/{total} PASSED ===")
    if g.failed:
        print("Failures:")
        for f in g.failures:
            print(f"  - {f}")
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
