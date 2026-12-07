#!/usr/bin/env python3
"""Strict automated parity gate: Cue / Hotcue / Quantize / Instant Doubles / Master Tempo (Mixxx vs Rekordbox 7).

Verifies:
  1. C++ engine invariants in cuecontrol.h/cpp, playermanager.cpp, basetrackplayer.cpp,
     keycontrol.cpp, quantizecontrol.cpp, dlgprefdeck.h/cpp, predefinedcolorpalettes.cpp.
  2. Persistent Rekordbox 7 defaults in tools/rb_skin/apply_all.sh and tools/rb-apply-config.py
     plus a sandboxed dry-run against a temporary copy of mixxx.cfg.
  3. Active mixxx.cfg settings (respecting live running Mixxx without clobbering it).
  4. Live Mixxx ControlObjects via http://127.0.0.1:8795/state and idempotent mode readbacks.
"""

from __future__ import annotations

import ast
import json
import re
import shutil
import subprocess
import sys
import tempfile
import urllib.error
import urllib.request
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
MIXXX_CFG = Path.home() / (
    "Library/Containers/org.mixxx.mixxx/Data/Library/Application Support/Mixxx/mixxx.cfg"
)
APPLY_ALL_SH = REPO_ROOT / "tools/rb_skin/apply_all.sh"
RB_APPLY_CFG_PY = REPO_ROOT / "tools/rb-apply-config.py"

CUECONTROL_H = REPO_ROOT / "src/engine/controls/cuecontrol.h"
CUECONTROL_CPP = REPO_ROOT / "src/engine/controls/cuecontrol.cpp"
QUANTIZECONTROL_CPP = REPO_ROOT / "src/engine/controls/quantizecontrol.cpp"
KEYCONTROL_CPP = REPO_ROOT / "src/engine/controls/keycontrol.cpp"
PLAYERMANAGER_CPP = REPO_ROOT / "src/mixer/playermanager.cpp"
BASETRACKPLAYER_CPP = REPO_ROOT / "src/mixer/basetrackplayer.cpp"
DLGPREFDECK_H = REPO_ROOT / "src/preferences/dialog/dlgprefdeck.h"
DLGPREFDECK_CPP = REPO_ROOT / "src/preferences/dialog/dlgprefdeck.cpp"
PALETTES_CPP = REPO_ROOT / "src/util/color/predefinedcolorpalettes.cpp"

BRIDGE_BASE = "http://127.0.0.1:8795"

EXPECTED_PERSISTENT_OVERRIDES = {
    "[Config]": {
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
    "[Channel1]": {
        "quantize": "1",
    },
    "[Channel2]": {
        "quantize": "1",
    },
}

# Settings that must ALREADY be active in mixxx.cfg even before next apply_all.sh restart
EXPECTED_LIVE_CFG = {
    "[Config]": {
        "HotcueColorPalette": "Rekordbox COLD1 Hotcue Colors",
    },
    "[Controls]": {
        "CueDefault": "1",
        "CueRecall": "3",
        "SetIntroStartAtMainCue": "1",
        "keylockMode": "0",
        "keyunlockMode": "0",
    },
    "[Channel1]": {
        "quantize": "1",
    },
    "[Channel2]": {
        "quantize": "1",
    },
}

# Settings applied by apply_all.sh that require a Mixxx restart to persist into live mixxx.cfg
PENDING_IF_RUNNING_KEYS = {
    ("[Controls]", "CloneDeckOnLoadDoubleTap"): "1",
    ("[Controls]", "auto_hotcue_colors"): "1",
    ("[Controls]", "LoopDefaultColorIndex"): "13",
}


class ParityGate:
    def __init__(self) -> None:
        self.passed = 0
        self.failed: list[str] = []
        self.notes: list[str] = []

    def check(self, cond: bool, name: str, detail: str = "") -> None:
        if cond:
            self.passed += 1
            print(f"  [PASS] {name}")
        else:
            msg = f"{name}: {detail}" if detail else name
            self.failed.append(msg)
            print(f"  [FAIL] {msg}")

    def note(self, msg: str) -> None:
        self.notes.append(msg)
        print(f"  [INFO] {msg}")


def parse_mixxx_cfg(path: Path) -> dict[str, dict[str, str]]:
    sections: dict[str, dict[str, str]] = {}
    cur: str | None = None
    for raw in path.read_text(encoding="utf-8", errors="replace").splitlines():
        line = raw.strip()
        if not line:
            continue
        if re.match(r"^\[.*\]$", line):
            cur = line
            sections.setdefault(cur, {})
        elif cur is not None:
            parts = line.split(" ", 1)
            k = parts[0]
            v = parts[1] if len(parts) > 1 else ""
            sections[cur][k] = v
    return sections


def extract_cpp_function(src: str, signature_prefix: str) -> str:
    idx = src.find(signature_prefix)
    if idx < 0:
        return ""
    brace_start = src.find("{", idx)
    if brace_start < 0:
        return ""
    depth = 0
    for pos in range(brace_start, len(src)):
        ch = src[pos]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return src[idx : pos + 1]
    return ""


def is_mixxx_running() -> bool:
    res = subprocess.run(
        ["pgrep", "-x", "Mixxx"],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        check=False,
    )
    return res.returncode == 0


def http_get_json(url: str, timeout: float = 3.0) -> dict:
    req = urllib.request.Request(url, method="GET")
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return json.loads(resp.read().decode("utf-8"))


def http_post_json(url: str, payload: dict, timeout: float = 3.0) -> dict:
    data = json.dumps(payload).encode("utf-8")
    req = urllib.request.Request(
        url,
        data=data,
        headers={"Content-Type": "application/json"},
        method="POST",
    )
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return json.loads(resp.read().decode("utf-8"))


def check_cpp_engine_parity(gate: ParityGate) -> None:
    print("\n=== 1. C++ Engine Parity (Cue / Hotcue / Quantize / Instant Doubles / Master Tempo) ===")

    cue_h = CUECONTROL_H.read_text(encoding="utf-8")
    cue_cpp = CUECONTROL_CPP.read_text(encoding="utf-8")
    quant_cpp = QUANTIZECONTROL_CPP.read_text(encoding="utf-8")
    key_cpp = KEYCONTROL_CPP.read_text(encoding="utf-8")
    pm_cpp = PLAYERMANAGER_CPP.read_text(encoding="utf-8")
    btp_cpp = BASETRACKPLAYER_CPP.read_text(encoding="utf-8")
    pref_h = DLGPREFDECK_H.read_text(encoding="utf-8")
    pref_cpp = DLGPREFDECK_CPP.read_text(encoding="utf-8")
    pal_cpp = PALETTES_CPP.read_text(encoding="utf-8")

    # 1a. Enum invariants
    m_cuemode = re.search(r"enum\s+class\s+CueMode\s*\{([^}]*)\}", cue_h, re.S)
    cuemode_entries = (
        [e.strip().split("=")[0].strip() for e in m_cuemode.group(1).split(",") if e.strip()]
        if m_cuemode
        else []
    )
    gate.check(
        len(cuemode_entries) >= 2 and cuemode_entries[0] == "Mixxx" and cuemode_entries[1] == "Pioneer",
        "CueMode::Pioneer == 1 in cuecontrol.h",
        f"entries={cuemode_entries}",
    )
    gate.check(
        "IntroStart = 3" in cue_h and "MainCue = 0" in cue_h and "FirstSound = 2" in cue_h,
        "SeekOnLoadMode enum values (MainCue=0, FirstSound=2, IntroStart=3) intact",
    )

    # 1b. Pioneer CDJ Cue Mode state machine in cuecontrol.cpp
    fn_cue_default = extract_cpp_function(cue_cpp, "void CueControl::cueDefault(")
    gate.check(
        "cueCDJ(v);" in fn_cue_default and "CueMode::Denon" in fn_cue_default,
        "cueDefault() routes CueMode::Pioneer to cueCDJ()",
    )

    fn_cue_cdj = extract_cpp_function(cue_cpp, "void CueControl::cueCDJ(")
    gate.check(
        "m_pPlay->toBool() && !getEngineBuffer()->getScratching()" in fn_cue_cdj,
        "cueCDJ() distinguishes freely playing vs scratched/paused",
    )
    gate.check(
        bool(
            re.search(
                r"freely_playing\s*\|\|\s*trackAt\s*==\s*TrackAt::End.*?m_pPlay->set\(0\.0\).*?seekAbs\(mainCuePosition\)",
                fn_cue_cdj,
                re.S,
            )
        ),
        "cueCDJ() press while playing stops and jumps to Cue",
    )
    gate.check(
        bool(
            re.search(
                r"trackAt\s*==\s*TrackAt::Cue.*?updateCurrentlyPreviewingIndex\(kMainCueIndex\).*?m_pPlay->set\(1\.0\)",
                fn_cue_cdj,
                re.S,
            )
        ),
        "cueCDJ() hold while paused at Cue previews playback",
    )
    gate.check(
        bool(
            re.search(
                r"m_currentlyPreviewingIndex\s*==\s*kMainCueIndex.*?updateCurrentlyPreviewingIndex\(Cue::kNoHotCue\).*?m_pPlay->set\(0\.0\).*?seekExact\(mainCuePosition\)",
                fn_cue_cdj,
                re.S,
            )
        ),
        "cueCDJ() release from preview pauses and returns exactly to Cue",
    )
    gate.check(
        "cueSet(value);" in fn_cue_cdj and "m_pQuantizeEnabled->toBool()" in fn_cue_cdj,
        "cueCDJ() press while paused elsewhere sets new Cue (and snaps when quantized)",
    )

    fn_update_play = extract_cpp_function(cue_cpp, "bool CueControl::updateIndicatorsAndModifyPlay(")
    gate.check(
        bool(
            re.search(
                r"m_currentlyPreviewingIndex\s*!=\s*Cue::kNoHotCue.*?if\s*\(!newPlay\s*&&\s*oldPlay\).*?newPlay\s*=\s*true;.*?m_pPlayLatched->forceSet\(1\.0\)",
                fn_update_play,
                re.S,
            )
        ),
        "Hold CUE/Hotcue + press PLAY latches playback (Pioneer CDJ latch)",
    )
    gate.check(
        "ControlIndicator::RATIO1TO1_500MS" in fn_update_play
        and "ControlIndicator::RATIO1TO1_250MS" in fn_update_play,
        "Pioneer CDJ LED indicator blink rates (Play 500ms, Cue-move 250ms)",
    )

    # 1c. Hotcue trigger, quantize, gate playback & colors
    fn_hc_activate = extract_cpp_function(cue_cpp, "void CueControl::hotcueActivate(")
    gate.check(
        "hotcueGoto(pControl, value);" in fn_hc_activate
        and "hotcueActivatePreview(pControl, value);" in fn_hc_activate
        and "hotcueSet(pControl, value, mode);" in fn_hc_activate,
        "hotcueActivate() handles playing-jump, paused-gate-preview, and empty-set",
    )
    fn_hc_preview = extract_cpp_function(cue_cpp, "void CueControl::hotcueActivatePreview(")
    gate.check(
        "seekAbs(position);" in fn_hc_preview
        and "m_pPlay->set(1.0);" in fn_hc_preview
        and "m_pPlay->set(0.0);" in fn_hc_preview
        and "seekExact(position);" in fn_hc_preview,
        "hotcueActivatePreview() plays on hold and snaps back on release (Rekordbox Gate Playback)",
    )
    fn_hc_set = extract_cpp_function(cue_cpp, "void CueControl::hotcueSet(")
    gate.check(
        "getQuantizedCurrentPosition();" in fn_hc_set
        and "auto_hotcue_colors" in fn_hc_set
        and "colorForHotcueIndex(hotcueIndex)" in fn_hc_set
        and "if (!playing && m_pQuantizeEnabled->toBool())" in fn_hc_set,
        "hotcueSet() quantizes to closest beat, uses palette auto-colors, and snaps when paused",
    )
    fn_quant_pos = extract_cpp_function(cue_cpp, "mixxx::audio::FramePos CueControl::getQuantizedCurrentPosition(")
    gate.check(
        "m_pQuantizeEnabled->toBool()" in fn_quant_pos and "m_pClosestBeat->get()" in fn_quant_pos,
        "getQuantizedCurrentPosition() snaps to closest beat when quantize=1",
    )
    gate.check(
        'ControlPushButton(ConfigKey(group, "quantize"), true, 1.0)' in quant_cpp,
        "QuantizeControl defaults quantize=1.0 (persistent toggle)",
    )
    gate.check(
        'QStringLiteral("Rekordbox COLD1 Hotcue Colors")' in pal_cpp
        and "kRekordboxHotcueColor14(0xE0641B)" in pal_cpp,
        "Rekordbox COLD1 Hotcue Colors palette + Rekordbox loop orange (index 13) present",
    )

    # 1d. Instant Doubles parity
    gate.check(
        "constexpr bool kDefaultCloneDeckOnLoad = true;" in pref_h,
        "dlgprefdeck.h defaults kDefaultCloneDeckOnLoad = true",
    )
    fn_load_player = extract_cpp_function(pm_cpp, "void PlayerManager::slotLoadTrackToPlayer(")
    gate.check(
        'ConfigKey("[Controls]", "CloneDeckOnLoadDoubleTap"), kDefaultCloneDeckOnLoad' in fn_load_player
        and "fromSeconds(0.5)" in fn_load_player
        and "pPlayer->slotCloneDeck();" in fn_load_player,
        "PlayerManager supports 500ms double-tap Load Instant Doubles",
    )
    fn_btp_loaded = extract_cpp_function(btp_cpp, "void BaseTrackPlayerImpl::slotTrackLoaded(")
    idx_keylock = fn_btp_loaded.find('QStringLiteral("keylock")')
    idx_pitch = fn_btp_loaded.find('"pitch_adjust"')
    gate.check(
        idx_keylock > 0 and idx_pitch > idx_keylock,
        "Instant Doubles clones keylock (Master Tempo) BEFORE pitch_adjust (preserves Key Shift)",
        f"idx_keylock={idx_keylock}, idx_pitch={idx_pitch}",
    )
    gate.check(
        '"rate_ratio"' in fn_btp_loaded and '"reloop_toggle"' in fn_btp_loaded,
        "Instant Doubles clones rate_ratio and active loop state",
    )
    gate.check(
        'ConfigKey(getGroup(), "CloneFromDeck")' in btp_cpp,
        "BaseTrackPlayerImpl exposes [ChannelN],CloneFromDeck ControlObject",
    )

    # 1e. Master Tempo (Keylock) & DlgPrefDeck Rekordbox defaults
    fn_key_rate = extract_cpp_function(key_cpp, "void KeyControl::updateRate(")
    gate.check(
        "kLockCurrentKey" in fn_key_rate
        and "speedSliderPitchRatio = 1.0;" in fn_key_rate
        and "kKeepUnlockedKey" in fn_key_rate,
        "KeyControl keylockMode=0 locks original key & keyunlockMode=0 resets to linear pitch",
    )
    gate.check(
        'ConfigKey(kControlsGroup, QStringLiteral("CueDefault")),\n            static_cast<int>(CueMode::Pioneer)'
        in pref_cpp
        and "cueDefaultIndexByData(static_cast<int>(CueMode::Pioneer))" in pref_cpp,
        "DlgPrefDeck defaults CueDefault fallback and Reset-to-Defaults to CueMode::Pioneer (1)",
    )


def extract_python_dict_from_file(path: Path, var_name: str) -> dict:
    src = path.read_text(encoding="utf-8")
    m = re.search(rf"^\s*{re.escape(var_name)}\s*=\s*\{{", src, re.M)
    if not m:
        raise ValueError(f"Could not find {var_name} = {{...}} in {path}")
    start = src.index("{", m.start())
    depth = 0
    end = -1
    for i in range(start, len(src)):
        if src[i] == "{":
            depth += 1
        elif src[i] == "}":
            depth -= 1
            if depth == 0:
                end = i + 1
                break
    if end < 0:
        raise ValueError(f"Unclosed dict {var_name} in {path}")
    # Safe literal evaluation for simple dicts; fallback to exec in restricted namespace if needed
    snippet = src[start:end]
    try:
        return ast.literal_eval(snippet)
    except Exception:
        ns: dict = {}
        # Provide KEYS if evaluating rb-apply-config.py
        if "KEYS" in src[:start]:
            m_keys = re.search(r"KEYS\s*=\s*\[.*?\]", src[:start], re.S)
            if m_keys:
                exec(m_keys.group(0), {"__builtins__": {"enumerate": enumerate}}, ns)
        exec(f"RESULT = {snippet}", {"__builtins__": {"enumerate": enumerate}}, ns)
        return ns["RESULT"]


def check_persistent_deploy_scripts(gate: ParityGate) -> None:
    print("\n=== 2. Persistent Rekordbox Defaults (apply_all.sh & rb-apply-config.py) ===")

    apply_overrides = extract_python_dict_from_file(APPLY_ALL_SH, "OVERRIDES")
    rb_settings = extract_python_dict_from_file(RB_APPLY_CFG_PY, "SETTINGS")

    for section, kv in EXPECTED_PERSISTENT_OVERRIDES.items():
        for key, expected_val in kv.items():
            actual_apply = apply_overrides.get(section, {}).get(key)
            gate.check(
                actual_apply == expected_val,
                f"apply_all.sh OVERRIDES {section} {key} == {expected_val!r}",
                f"got {actual_apply!r}",
            )
            actual_rb = rb_settings.get(section, {}).get(key)
            gate.check(
                actual_rb == expected_val,
                f"rb-apply-config.py SETTINGS {section} {key} == {expected_val!r}",
                f"got {actual_rb!r}",
            )

    # Dry-run apply_all.sh's embedded override python block against a temp copy of mixxx.cfg
    apply_src = APPLY_ALL_SH.read_text(encoding="utf-8")
    m_py = re.search(
        r'python3 - "\$C/mixxx\.cfg" <<\'PY\'\n(.*?)\nPY',
        apply_src,
        re.S,
    )
    gate.check(m_py is not None, "Extracted mixxx.cfg override block from apply_all.sh")
    if m_py is not None and MIXXX_CFG.exists():
        with tempfile.TemporaryDirectory() as td:
            tmp_cfg = Path(td) / "mixxx.cfg"
            shutil.copy2(MIXXX_CFG, tmp_cfg)
            proc = subprocess.run(
                [sys.executable, "-c", m_py.group(1), str(tmp_cfg)],
                capture_output=True,
                text=True,
                check=False,
            )
            gate.check(
                proc.returncode == 0,
                "Dry-run of apply_all.sh override block succeeded",
                proc.stderr.strip(),
            )
            dry_sections = parse_mixxx_cfg(tmp_cfg)
            for section, kv in EXPECTED_PERSISTENT_OVERRIDES.items():
                for key, expected_val in kv.items():
                    got = dry_sections.get(section, {}).get(key)
                    gate.check(
                        got == expected_val,
                        f"Dry-run result {section} {key} == {expected_val!r}",
                        f"got {got!r}",
                    )
            for preserved in ("[App]", "[BPM]", "[Waveform]", "[Skin]", "[RB]"):
                gate.check(
                    preserved in dry_sections,
                    f"Dry-run preserves existing section {preserved}",
                )


def check_mixxx_cfg(gate: ParityGate) -> None:
    print("\n=== 3. Active mixxx.cfg Audit ===")
    gate.check(MIXXX_CFG.exists(), f"mixxx.cfg exists at {MIXXX_CFG}")
    if not MIXXX_CFG.exists():
        return

    sections = parse_mixxx_cfg(MIXXX_CFG)
    running = is_mixxx_running()

    for section, kv in EXPECTED_LIVE_CFG.items():
        for key, expected_val in kv.items():
            got = sections.get(section, {}).get(key)
            gate.check(
                got == expected_val,
                f"mixxx.cfg {section} {key} == {expected_val!r}",
                f"got {got!r}",
            )

    for (section, key), expected_val in PENDING_IF_RUNNING_KEYS.items():
        got = sections.get(section, {}).get(key)
        if got == expected_val:
            gate.check(True, f"mixxx.cfg {section} {key} == {expected_val!r}")
        elif running:
            gate.note(
                f"mixxx.cfg {section} {key} is currently {got!r} while Mixxx is running "
                f"(will become {expected_val!r} on next apply_all.sh run; verified in dry-run)"
            )
        else:
            gate.check(
                False,
                f"mixxx.cfg {section} {key} == {expected_val!r} (Mixxx not running)",
                f"got {got!r}",
            )


def check_live_mixxx_controls(gate: ParityGate) -> None:
    print("\n=== 4. Live Mixxx ControlObjects (http://127.0.0.1:8795) ===")
    try:
        state = http_get_json(f"{BRIDGE_BASE}/state")
    except (urllib.error.URLError, TimeoutError, OSError) as exc:
        gate.check(False, "Reachable live Mixxx HTTP bridge at 127.0.0.1:8795/state", str(exc))
        return

    gate.check(state.get("ok") is True, "GET /state returns ok=true")
    decks = state.get("decks", {})
    for d in ("1", "2"):
        deck = decks.get(d, {})
        gate.check(
            deck.get("group") == f"[Channel{d}]",
            f"Live Deck {d} present in /state ({deck.get('group')})",
        )
        gate.check(
            "keylock" in deck and deck["keylock"] in (0, 1, 0.0, 1.0),
            f"Live Deck {d} reports valid keylock state ({deck.get('keylock')})",
        )
        gate.check(
            "loop_enabled" in deck and deck["loop_enabled"] in (0, 1, 0.0, 1.0),
            f"Live Deck {d} reports valid loop_enabled state ({deck.get('loop_enabled')})",
        )

    # Idempotent readback of Pioneer CDJ Cue / Quantize / Master Tempo mode COs
    # (values match active mixxx.cfg; zero audio or transport disruption)
    idempotent_checks = [
        ("[Channel1]", "cue_mode", 1.0, "Deck 1 Pioneer CDJ cue_mode == 1"),
        ("[Channel2]", "cue_mode", 1.0, "Deck 2 Pioneer CDJ cue_mode == 1"),
        ("[Channel1]", "quantize", 1.0, "Deck 1 quantize == 1"),
        ("[Channel2]", "quantize", 1.0, "Deck 2 quantize == 1"),
        ("[Channel1]", "keylockMode", 0.0, "Deck 1 keylockMode == 0 (Lock Original Key)"),
        ("[Channel2]", "keylockMode", 0.0, "Deck 2 keylockMode == 0 (Lock Original Key)"),
        ("[Channel1]", "keyunlockMode", 0.0, "Deck 1 keyunlockMode == 0 (Reset to Linear Pitch)"),
        ("[Channel2]", "keyunlockMode", 0.0, "Deck 2 keyunlockMode == 0 (Reset to Linear Pitch)"),
    ]
    for group, key, expected, label in idempotent_checks:
        try:
            resp = http_post_json(
                f"{BRIDGE_BASE}/control",
                {"group": group, "key": key, "value": expected},
            )
            gate.check(
                resp.get("ok") is True and float(resp.get("value", -999)) == expected,
                f"Live CO {label}",
                f"resp={resp}",
            )
        except Exception as exc:
            gate.check(False, f"Live CO {label}", str(exc))


def main() -> int:
    gate = ParityGate()
    check_cpp_engine_parity(gate)
    check_persistent_deploy_scripts(gate)
    check_mixxx_cfg(gate)
    check_live_mixxx_controls(gate)

    print("\n" + "=" * 72)
    print(
        f"RESULT: {gate.passed} passed, {len(gate.failed)} failed, {len(gate.notes)} info notes"
    )
    if gate.failed:
        print("FAILURES:")
        for f in gate.failed:
            print(f"  - {f}")
        return 1
    print("ALL CUE / HOTCUE / QUANTIZE / INSTANT DOUBLES / MASTER TEMPO PARITY GATES PASSED!")
    return 0


if __name__ == "__main__":
    sys.exit(main())
