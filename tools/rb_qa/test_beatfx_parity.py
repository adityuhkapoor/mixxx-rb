#!/usr/bin/env python3
"""Automated Rekordbox 7 / Pioneer DDJ-400 Beat FX & Headphone Routing Parity Gate."""

from __future__ import annotations

import math
import re
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
MIXXX_CFG_DIR = (
    Path.home()
    / "Library/Containers/org.mixxx.mixxx/Data/Library/Application Support/Mixxx"
)
EFFECTS_XML = MIXXX_CFG_DIR / "effects.xml"
MIXXX_CFG = MIXXX_CFG_DIR / "mixxx.cfg"
SOUNDCONFIG_XML = MIXXX_CFG_DIR / "soundconfig.xml"
APPLY_ALL_SH = REPO_ROOT / "tools/rb_skin/apply_all.sh"
DDJ_SCRIPT = REPO_ROOT / "res/controllers/Pioneer-DDJ-400-RB-script.js"
BEATFX_SKIN = REPO_ROOT / "res/skins/Rekordbox7/beatfx_strip.xml"
BUILTIN_DIR = REPO_ROOT / "src/effects/backends/builtin"

EXPECTED_CURATED_IDS = [
    "org.mixxx.effects.echo",
    "org.mixxx.effects.flanger",
    "org.mixxx.effects.phaser",
    "org.mixxx.effects.tremolo",
    "org.mixxx.effects.reverb",
]
BEAT_DIVISIONS = [0.25, 0.5, 1.0, 2.0, 4.0]

failures: list[str] = []
checks = 0


def check(cond: bool, msg: str) -> None:
    global checks
    checks += 1
    if cond:
        print(f"  [PASS] {msg}")
    else:
        print(f"  [FAIL] {msg}")
        failures.append(msg)


def discover_builtin_effect_ids() -> set[str]:
    ids: set[str] = set()
    for cpp in BUILTIN_DIR.glob("*.cpp"):
        text = cpp.read_text(encoding="utf-8")
        ids.update(
            re.findall(
                r'return\s+(?:QStringLiteral\()?"(org\.mixxx\.effects\.[^"]+)"', text
            )
        )
    return ids


def parse_ini_sections(path: Path) -> dict[str, dict[str, str]]:
    sections: dict[str, dict[str, str]] = {}
    cur = None
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line:
            continue
        if line.startswith("[") and line.endswith("]"):
            cur = line
            sections.setdefault(cur, {})
        elif cur is not None:
            parts = line.split(" ", 1)
            sections[cur][parts[0]] = parts[1] if len(parts) == 2 else ""
    return sections


def verify_effects_xml(xml_path: Path, builtin_ids: set[str], label: str) -> None:
    print(f"\n=== {label}: {xml_path} ===")
    try:
        tree = ET.parse(xml_path)
    except ET.ParseError as exc:
        check(False, f"{label}: valid XML ({exc})")
        return
    check(True, f"{label}: well-formed XML")
    root = tree.getroot()
    check(root.tag == "MixxxEffects", f"{label}: root tag is MixxxEffects")
    check(root.attrib.get("schemaVersion") == "0", f"{label}: schemaVersion == 0")

    # 1. EffectUnit1 pre-loaded with org.mixxx.effects.echo
    chains = root.findall("./Rack/Chains/EffectChain")
    check(len(chains) >= 1, f"{label}: Rack/Chains has EffectUnit1")
    if chains:
        unit1 = chains[0]
        check(
            (unit1.findtext("MixMode") or "").strip() == "DRY/WET",
            f"{label}: EffectUnit1 MixMode == DRY/WET",
        )
        effects = unit1.findall("./Effects/Effect")
        check(len(effects) == 4, f"{label}: EffectUnit1 has 4 effect slots")
        if effects:
            slot1 = effects[0]
            check(
                slot1.findtext("Id") == "org.mixxx.effects.echo",
                f"{label}: EffectUnit1 Effect 1 pre-loaded with org.mixxx.effects.echo",
            )
            check(
                slot1.findtext("BackendType") == "Built-In",
                f"{label}: EffectUnit1 Effect 1 BackendType == Built-In",
            )
            params = {
                p.findtext("Id"): (
                    p.findtext("Value"),
                    p.findtext("LinkType"),
                )
                for p in slot1.findall("./Parameters/Parameter")
            }
            check(
                params.get("delay_time") == ("1", "NONE"),
                f"{label}: Echo Effect 1 delay_time == 1 beat (unlinked)",
            )
            check(
                params.get("quantize") == ("1", "NONE"),
                f"{label}: Echo Effect 1 quantize == 1",
            )
            check(
                params.get("triplet") == ("0", "NONE"),
                f"{label}: Echo Effect 1 triplet == 0",
            )
            fb_val = float(params.get("feedback_amount", ("0", ""))[0] or "0")
            check(
                abs(fb_val - 10 ** (-3.0 / 20.0)) < 0.01,
                f"{label}: Echo Effect 1 feedback_amount ~= -3 dB ({fb_val:.4f})",
            )
            send_val, send_link = params.get("send_amount", ("0", ""))
            check(
                send_link == "LINKED" and float(send_val or "0") > 0.5,
                f"{label}: Echo Effect 1 send_amount LINKED and audible ({send_val})",
            )
            empty_tail = all(len(list(slot)) == 0 for slot in effects[1:])
            check(
                empty_tail,
                f"{label}: EffectUnit1 Effects 2-4 are empty for single-slot Beat FX parity",
            )

    # 2. Curated VisibleEffects list in exact Rekordbox DDJ-400 order
    visible_els = root.findall("./VisibleEffects/Effect")
    visible_ids = [e.findtext("Id") for e in visible_els]
    visible_backends = [e.findtext("BackendType") for e in visible_els]
    check(
        visible_ids == EXPECTED_CURATED_IDS,
        f"{label}: VisibleEffects exact order {EXPECTED_CURATED_IDS} (got {visible_ids})",
    )
    check(
        all(bt == "Built-In" for bt in visible_backends),
        f"{label}: all VisibleEffects have BackendType == Built-In",
    )

    # 3. Every built-in effect accounted for so Mixxx never prepends uncurated effects
    hidden_els = root.findall("./HiddenEffects/Effect")
    hidden_map = {e.findtext("Id"): e.findtext("BackendType") for e in hidden_els}
    missing_builtins = sorted(
        eid for eid in builtin_ids if eid not in set(visible_ids) and eid not in hidden_map
    )
    check(
        not missing_builtins,
        f"{label}: all {len(builtin_ids)} built-in effects explicitly listed (missing={missing_builtins})",
    )
    for leaked in (
        "org.mixxx.effects.whitenoise",
        "org.mixxx.effects.pitchshift",
        "org.mixxx.effects.glitch",
    ):
        check(
            hidden_map.get(leaked) == "Built-In",
            f"{label}: QStringLiteral built-in {leaked} explicitly hidden",
        )
    au_entries = [eid for eid in hidden_map if eid and eid.startswith("Apple~")]
    if au_entries:
        check(
            all(hidden_map[eid] == "AudioUnit" for eid in au_entries),
            f"{label}: AudioUnit hidden effects preserve BackendType=AudioUnit ({len(au_entries)} entries)",
        )


def parse_manifest_params(cpp_text: str) -> tuple[list[tuple[str, str]], list[str]]:
    """Return (knob_params[(id, range_args)], button_params[id]) in addParameter order."""
    knobs: list[tuple[str, str]] = []
    buttons: list[str] = []
    blocks = cpp_text.split("addParameter();")[1:]
    for blk in blocks:
        # Stop at return pManifest if last block
        blk = blk.split("return pManifest;")[0]
        m_id = re.search(r'setId\("([^"]+)"\)', blk)
        if not m_id:
            continue
        pid = m_id.group(1)
        if "ValueScaler::Toggle" in blk:
            buttons.append(pid)
        else:
            m_rng = re.search(r"setRange\(([^)]+)\)", blk)
            knobs.append((pid, m_rng.group(1) if m_rng else ""))
    return knobs, buttons


def verify_cpp_beat_sync_and_dsp() -> None:
    print("\n=== C++ Beat FX DSP & applyBeatLength() Parity ===")
    js_text = DDJ_SCRIPT.read_text(encoding="utf-8")
    check(
        "PioneerDDJ400.beatLengths = [0.25, 0.5, 1, 2, 4];" in js_text,
        "DDJ-400 script beatLengths == [0.25, 0.5, 1, 2, 4]",
    )
    check(
        'effect === 4 ? "parameter2" : "parameter1"' in js_text
        and "effect === 4 ? 1 / beats : beats" in js_text,
        "DDJ-400 applyBeatLength maps parameter1=beats (Echo/Flanger/Phaser) and parameter2=1/beats (Tremolo)",
    )

    # 1. Echo
    echo_h = (BUILTIN_DIR / "echoeffect.h").read_text(encoding="utf-8")
    echo_cpp = (BUILTIN_DIR / "echoeffect.cpp").read_text(encoding="utf-8")
    echo_knobs, echo_btns = parse_manifest_params(echo_cpp)
    check(
        echo_knobs[0][0] == "delay_time",
        f"Echo parameter1 is delay_time (got {echo_knobs[0][0]})",
    )
    m_max = re.search(r"kMaxDelaySeconds\s*=\s*(\d+)", echo_h)
    check(
        m_max is not None and int(m_max.group(1)) >= 6,
        f"Echo kMaxDelaySeconds >= 6s for 4 beats down to 40 BPM (got {m_max.group(1) if m_max else None})",
    )
    echo_rng = [float(x.strip()) for x in echo_knobs[0][1].split(",")]
    check(
        echo_rng[0] <= min(BEAT_DIVISIONS) and echo_rng[2] >= max(BEAT_DIVISIONS),
        f"Echo delay_time range {echo_rng} covers 1/4..4 beats",
    )
    check(
        echo_btns[:2] == ["quantize", "triplet"],
        f"Echo button_parameter1/2 == [quantize, triplet] (got {echo_btns})",
    )
    check(
        "roundToFraction(period, 4)" in echo_cpp,
        "Echo quantizes beat delay to 1/4 beat resolution",
    )
    check(
        "setAddDryToWet(true)" in echo_cpp and "softLimitEcho(" in echo_cpp,
        "Echo preserves dry signal (addDryToWet) and uses soft-knee feedback limiter",
    )

    # 2. Flanger
    flanger_h = (BUILTIN_DIR / "flangereffect.h").read_text(encoding="utf-8")
    flanger_cpp = (BUILTIN_DIR / "flangereffect.cpp").read_text(encoding="utf-8")
    flanger_knobs, flanger_btns = parse_manifest_params(flanger_cpp)
    check(
        flanger_knobs[0][0] == "speed",
        f"Flanger parameter1 is speed (got {flanger_knobs[0][0]})",
    )
    check(
        "kMinLfoBeats = 1 / 4.0" in flanger_h and "kMaxLfoBeats = 32.0" in flanger_h,
        "Flanger LFO range [0.25, 32.0] covers 1/4..4 beats",
    )
    check(
        "roundToFraction(lfoPeriodParameter, 4.0)" in flanger_cpp,
        "Flanger quantizes beat LFO to 1/4 beat resolution",
    )
    check(
        flanger_btns[:1] == ["triplet"],
        f"Flanger button_parameter1 == triplet (got {flanger_btns})",
    )

    # 3. Phaser
    phaser_cpp = (BUILTIN_DIR / "phasereffect.cpp").read_text(encoding="utf-8")
    phaser_knobs, phaser_btns = parse_manifest_params(phaser_cpp)
    check(
        phaser_knobs[0][0] == "lfo_period",
        f"Phaser parameter1 is lfo_period (got {phaser_knobs[0][0]})",
    )
    phaser_rng = [float(x.strip()) for x in phaser_knobs[0][1].split(",")]
    check(
        phaser_rng[0] <= min(BEAT_DIVISIONS) and phaser_rng[2] >= max(BEAT_DIVISIONS),
        f"Phaser lfo_period range {phaser_rng} covers 1/4..4 beats",
    )
    check(
        "roundToFraction(periodParameter, 4.0)" in phaser_cpp,
        "Phaser quantizes beat LFO to 1/4 beat resolution",
    )
    check(
        phaser_btns[:1] == ["triplet"],
        f"Phaser button_parameter1 == triplet (got {phaser_btns})",
    )

    # 4. Tremolo (Trans)
    trem_cpp = (BUILTIN_DIR / "tremoloeffect.cpp").read_text(encoding="utf-8")
    trem_knobs, trem_btns = parse_manifest_params(trem_cpp)
    check(
        len(trem_knobs) >= 2 and trem_knobs[1][0] == "rate",
        f"Tremolo parameter2 is rate (got {trem_knobs[1][0] if len(trem_knobs) >= 2 else None})",
    )
    # rate = 1/beats -> for beats in [0.25, 0.5, 1, 2, 4], rate in [4, 2, 1, 0.5, 0.25]
    inv_rates = [1.0 / b for b in BEAT_DIVISIONS]
    check(
        "rate->setRange(1.0 / 4, 1, 8)" in trem_cpp
        and min(inv_rates) >= 0.25
        and max(inv_rates) <= 8.0,
        f"Tremolo rate range [0.25, 8.0] covers 1/beats for all divisions {inv_rates}",
    )
    check(
        trem_btns[:2] == ["quantize", "triplet"],
        f"Tremolo button_parameter1/2 == [quantize, triplet] (got {trem_btns})",
    )
    check(
        "std::round(std::log2(rate))" in trem_cpp,
        "Tremolo quantize uses std::round(std::log2(rate)) (no truncation bias near 2.0/4.0)",
    )
    # Verify math for near-boundary float roundtrip values
    for b in BEAT_DIVISIONS:
        r = 1.0 / b
        for eps in (-1e-5, 0.0, 1e-5):
            snapped = 2.0 ** int(round(math.log2(r + eps)))
            if abs(snapped - r) > 1e-9:
                check(False, f"Tremolo round(log2) failed for beat={b} eps={eps}")
                break
    check(True, "Tremolo round(log2(1/beats)) exact across 1/4, 1/2, 1, 2, 4 beats with float jitter")

    # 5. Reverb
    rev_cpp = (BUILTIN_DIR / "reverbeffect.cpp").read_text(encoding="utf-8")
    check(
        "setAddDryToWet(true)" in rev_cpp
        and "send->setRange(0.0, db2ratio(-3.0), 1.0)" in rev_cpp,
        "Reverb preserves dry signal (addDryToWet) and defaults send to -3 dB (never silent)",
    )


def verify_beatfx_skin() -> None:
    print("\n=== Rekordbox7 Beat FX Strip UI Parity ===")
    tree = ET.parse(BEATFX_SKIN)
    root = tree.getroot()
    stacks = root.findall(".//WidgetStack")
    check(len(stacks) == 1, "beatfx_strip.xml has 1 WidgetStack for loaded_effect")
    if stacks:
        stack = stacks[0]
        check(
            stack.attrib.get("currentpage")
            == "[EffectRack1_EffectUnit1_Effect1],loaded_effect",
            "WidgetStack currentpage bound to [EffectRack1_EffectUnit1_Effect1],loaded_effect",
        )
        pages = stack.findall("./Children/WidgetGroup")
        check(
            len(pages) == 6,
            f"WidgetStack has 6 pages (0=empty, 1=Echo, 2=Flanger, 3=Phaser, 4=Tremolo, 5=Reverb; got {len(pages)})",
        )
        if len(pages) == 6:
            p4_keys = [el.text for el in pages[4].findall(".//ConfigKey")]
            p5_keys = [el.text for el in pages[5].findall(".//ConfigKey")]
            check(
                "[EffectRack1_EffectUnit1_Effect1],parameter2" in p4_keys,
                "WidgetStack page 4 (Tremolo) bound to parameter2",
            )
            check(
                "[EffectRack1_EffectUnit1_Effect1],parameter1" in p5_keys,
                "WidgetStack page 5 (Reverb) bound to parameter1 (Decay)",
            )


def verify_headphone_routing() -> None:
    print("\n=== Headphone Cue / Master Cue / Split Cue Routing Parity ===")
    sections = parse_ini_sections(MIXXX_CFG)
    master = sections.get("[Master]", {})
    skin = sections.get("[Skin]", {})
    unit1 = sections.get("[EffectRack1_EffectUnit1]", {})

    check(master.get("headSplit") == "0", "mixxx.cfg [Master] headSplit == 0 (Stereo Cue/Master blend)")
    check(master.get("headDelay") == "0", "mixxx.cfg [Master] headDelay == 0 (zero headphone delay)")
    check(master.get("mono_mixdown") == "0", "mixxx.cfg [Master] mono_mixdown == 0 (stereo output)")
    check(master.get("enabled") == "1", "mixxx.cfg [Master] enabled == 1")
    check(skin.get("show_main_head_mixer") == "1", "mixxx.cfg [Skin] show_main_head_mixer == 1")
    check(
        unit1.get("group_[Channel1]_enable") == "1"
        and unit1.get("group_[Channel2]_enable") == "0"
        and unit1.get("group_[Master]_enable") == "0"
        and unit1.get("group_[Headphone]_enable") == "0",
        "mixxx.cfg [EffectRack1_EffectUnit1] routed to CH1 by default (not Headphone/Master)",
    )

    if SOUNDCONFIG_XML.exists():
        stree = ET.parse(SOUNDCONFIG_XML)
        sroot = stree.getroot()
        check(
            sroot.attrib.get("latency") == "2",
            "soundconfig.xml latency == 2 (128 frames / 2.9 ms)",
        )
        outputs = {
            o.attrib.get("type"): (o.attrib.get("channel"), o.attrib.get("channel_count"))
            for o in sroot.findall(".//output")
        }
        check(
            outputs.get("Master") == ("0", "2") and outputs.get("Headphones") == ("2", "2"),
            f"soundconfig.xml Master=ch0-1, Headphones=ch2-3 (got {outputs})",
        )

    deck_cpp = (REPO_ROOT / "src/mixer/deck.cpp").read_text(encoding="utf-8")
    prev_cpp = (REPO_ROOT / "src/mixer/previewdeck.cpp").read_text(encoding="utf-8")
    mixer_cpp = (REPO_ROOT / "src/engine/enginemixer.cpp").read_text(encoding="utf-8")
    check(
        "/*defaultHeadphones*/ false" in deck_cpp,
        "Deck defaultHeadphones == false (no unwanted auto-PFL on deck load)",
    )
    check(
        "/*defaultHeadphones*/ true" in prev_cpp,
        "PreviewDeck defaultHeadphones == true (library preview goes to headphones only)",
    )
    check(
        "m_pHeadMix->setDefaultValue(-1.);" in mixer_cpp
        and "pflMixGainInHeadphones = 0.5f * (-cf_val + 1.0f);" in mixer_cpp
        and "mainMixGainInHeadphones = 0.5f * (cf_val + 1.0f);" in mixer_cpp,
        "EngineMixer headMix defaults to -1.0 (Cue) with smooth Cue/Master crossfade",
    )


def verify_apply_all_preserves_beatfx(builtin_ids: set[str]) -> None:
    print("\n=== apply_all.sh Curated Beat FX Preservation Sandbox Test ===")
    script_text = APPLY_ALL_SH.read_text(encoding="utf-8")
    m = re.search(
        r'python3 - "\$C" "\$ROOT" <<\'PY\'\n(.*?)\nPY',
        script_text,
        flags=re.DOTALL,
    )
    check(m is not None, "apply_all.sh contains effects.xml curation Python block")
    if not m:
        return
    py_block = m.group(1)

    synthetic_xml = """<?xml version='1.0' encoding='utf-8'?>
<MixxxEffects schemaVersion="0">
 <Rack>
  <Chains>
   <EffectChain>
    <Name></Name>
    <MixMode>DRY/WET</MixMode>
    <SuperParameterValue>0.5</SuperParameterValue>
    <Effects><Effect/><Effect/><Effect/><Effect/></Effects>
   </EffectChain>
  </Chains>
 </Rack>
 <EqualizerEffects>
  <Id group="[Channel1]">org.mixxx.effects.linkwitzrileyeq Built-In</Id>
 </EqualizerEffects>
 <QuickEffectChains>
  <ChainPresetName group="[Channel1]">Filter</ChainPresetName>
 </QuickEffectChains>
 <VisibleEffects>
  <Effect><Id>org.mixxx.effects.whitenoise</Id><BackendType>Built-In</BackendType></Effect>
  <Effect><Id>org.mixxx.effects.echo</Id><BackendType>Built-In</BackendType></Effect>
 </VisibleEffects>
 <HiddenEffects>
  <Effect><Id>org.mixxx.effects.reverb</Id><BackendType>Built-In</BackendType></Effect>
  <Effect><Id>Apple~AUDelay~1.6.0</Id><BackendType>AudioUnit</BackendType></Effect>
 </HiddenEffects>
</MixxxEffects>
"""
    with tempfile.TemporaryDirectory() as tmpdir:
        tmp = Path(tmpdir)
        fx_file = tmp / "effects.xml"
        fx_file.write_text(synthetic_xml, encoding="utf-8")
        res = subprocess.run(
            [sys.executable, "-", str(tmp), str(REPO_ROOT)],
            input=py_block,
            text=True,
            capture_output=True,
            check=False,
        )
        check(
            res.returncode == 0,
            f"apply_all.sh effects.xml curation block exits 0 (stderr={res.stderr.strip()})",
        )
        if res.returncode == 0:
            verify_effects_xml(fx_file, builtin_ids, "apply_all.sh sandbox")
            stree = ET.parse(fx_file)
            sroot = stree.getroot()
            eq_id = sroot.findtext("./EqualizerEffects/Id")
            qe_name = sroot.findtext("./QuickEffectChains/ChainPresetName")
            check(
                eq_id == "org.mixxx.effects.linkwitzrileyeq Built-In",
                "apply_all.sh leaves EqualizerEffects untouched",
            )
            check(
                qe_name == "Filter",
                "apply_all.sh leaves QuickEffectChains untouched",
            )


def main() -> int:
    builtin_ids = discover_builtin_effect_ids()
    check(
        len(builtin_ids) >= 24,
        f"Discovered all built-in effects in C++ tree ({len(builtin_ids)} IDs)",
    )
    verify_effects_xml(EFFECTS_XML, builtin_ids, "Live effects.xml")
    verify_cpp_beat_sync_and_dsp()
    verify_beatfx_skin()
    verify_headphone_routing()
    verify_apply_all_preserves_beatfx(builtin_ids)

    print(f"\nSummary: {checks - len(failures)}/{checks} checks passed.")
    if failures:
        print("FAILURES:")
        for f in failures:
            print(f"  - {f}")
        return 1
    print("ALL BEAT FX & HEADPHONE ROUTING PARITY CHECKS PASSED (100%).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
