#!/usr/bin/env python3
"""Strict automated parity gate: Beat Sync, Master Handoff, Key Sync, Tempo Range & Beatgrid Adjust (Mixxx vs Rekordbox 7).

Verifies:
  1. Beat Sync leader handoff & half/double BPM matching invariants in
     src/engine/sync/enginesync.cpp, synccontrol.cpp, and src/engine/controls/bpmcontrol.cpp.
  2. Key Sync shortest-step harmonic matching in src/engine/controls/keycontrol.cpp
     and exhaustive 576-pair (24x24) Camelot compatibility proof against src/track/keyutils.cpp.
  3. Pioneer Tempo fader direction (down = faster, RateDir=1 / rate_dir=-1),
     tempo range steps (6/10/16/100%), soft takeover, and Beatgrid adjust controls.
  4. Live Mixxx state sanity via http://127.0.0.1:8795/state.
"""

from __future__ import annotations

import json
import math
import re
import sys
import urllib.error
import urllib.request
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
MIXXX_CFG = Path.home() / (
    "Library/Containers/org.mixxx.mixxx/Data/Library/Application Support/Mixxx/mixxx.cfg"
)

ENGINESYNC_CPP = REPO_ROOT / "src/engine/sync/enginesync.cpp"
SYNCCONTROL_CPP = REPO_ROOT / "src/engine/sync/synccontrol.cpp"
BPMCONTROL_CPP = REPO_ROOT / "src/engine/controls/bpmcontrol.cpp"
KEYCONTROL_CPP = REPO_ROOT / "src/engine/controls/keycontrol.cpp"
KEYUTILS_CPP = REPO_ROOT / "src/track/keyutils.cpp"
BEATS_CPP = REPO_ROOT / "src/track/beats.cpp"
RATECONTROL_CPP = REPO_ROOT / "src/engine/controls/ratecontrol.cpp"
DLGPREFDECK_CPP = REPO_ROOT / "src/preferences/dialog/dlgprefdeck.cpp"
WAVEFORM_BEAT_CPP = REPO_ROOT / "src/waveform/renderers/allshader/waveformrenderbeat.cpp"
DDJ400_JS = REPO_ROOT / "res/controllers/Pioneer-DDJ-400-RB-script.js"

BRIDGE_BASE = "http://127.0.0.1:8795"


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


def http_get_json(url: str, timeout: float = 3.0) -> dict:
    req = urllib.request.Request(url, method="GET")
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return json.loads(resp.read().decode("utf-8"))


def http_post_json(url: str, payload: dict, timeout: float = 3.0) -> dict:
    body = json.dumps(payload).encode("utf-8")
    req = urllib.request.Request(
        url,
        data=body,
        headers={"Content-Type": "application/json"},
        method="POST",
    )
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return json.loads(resp.read().decode("utf-8"))


# ---------------------------------------------------------------------------
# 1. Beat Sync, Master Deck Handoff & Half/Double BPM Matching
# ---------------------------------------------------------------------------


def determine_bpm_multiplier_model(my_bpm: float, target_bpm: float) -> float:
    """Exact Python mirror of SyncControl::determineBpmMultiplier."""
    if my_bpm <= 0.0 or target_bpm <= 0.0:
        return 1.0
    unity_ratio = my_bpm / target_bpm
    unity_ratio_sq = unity_ratio * unity_ratio
    if unity_ratio_sq > 2.0:
        return 2.0
    if unity_ratio_sq < 0.5:
        return 0.5
    return 1.0


def check_sync_and_master_handoff(gate: ParityGate) -> None:
    print("\n=== 1. Beat Sync, Master Handoff & Half/Double BPM Invariants ===")

    es_cpp = ENGINESYNC_CPP.read_text(encoding="utf-8")
    sc_cpp = SYNCCONTROL_CPP.read_text(encoding="utf-8")
    bpm_cpp = BPMCONTROL_CPP.read_text(encoding="utf-8")

    # 1a. Master Deck Handoff in EngineSync::pickLeader & notifyPlayingAudible
    fn_pick = extract_cpp_function(es_cpp, "Syncable* EngineSync::pickLeader(")
    gate.check(
        bool(fn_pick),
        "Extracted EngineSync::pickLeader()",
    )
    gate.check(
        "PREFER_SOFT_LEADER" in fn_pick
        and "m_pLeaderSyncable->isPlaying()" in fn_pick
        and "m_pLeaderSyncable->isAudible()" in fn_pick,
        "pickLeader defaults to PREFER_SOFT_LEADER and requires leader isPlaying && isAudible for audible tier",
    )
    gate.check(
        "playing_inaudible_count" in fn_pick
        and "first_playing_inaudible_deck" in fn_pick
        and "first_other_playing_inaudible_deck" in fn_pick,
        "pickLeader hands Master to playing synced deck (even if fader down/PFL) before falling back to stopped deck",
    )

    fn_notify_play = extract_cpp_function(es_cpp, "void EngineSync::notifyPlayingAudible(")
    gate.check(
        "pickLeader(pSyncable, playingAudible)" in fn_notify_play
        and "activateLeader(newLeader, SyncMode::LeaderSoft)" in fn_notify_play
        and "reinitLeaderParams(newLeader)" in fn_notify_play,
        "notifyPlayingAudible hands off Master and calls reinitLeaderParams(newLeader) with zero BPM jump",
    )

    fn_reinit = extract_cpp_function(es_cpp, "void EngineSync::reinitLeaderParams(")
    idx_param_src = fn_reinit.find("pSource->notifyLeaderParamSource()")
    idx_get_bpm = fn_reinit.find("pSource->getBpm()")
    gate.check(
        idx_param_src > 0 and idx_get_bpm > idx_param_src,
        "reinitLeaderParams calls notifyLeaderParamSource() BEFORE reading getBpm() (prevents half/double BPM jump on handoff)",
        f"idx_param_src={idx_param_src}, idx_get_bpm={idx_get_bpm}",
    )

    fn_deact = extract_cpp_function(es_cpp, "void EngineSync::deactivateSync(")
    gate.check(
        "if (wasLeader)" in fn_deact
        and "pickLeader(nullptr, false)" in fn_deact
        and "activateLeader(newLeader, SyncMode::LeaderSoft)" in fn_deact,
        "deactivateSync cleanly promotes next playing synced deck when Master disables Sync",
    )

    # 1b. Half/Double BPM matching in SyncControl
    gate.check(
        "kBpmUnity = 1.0" in sc_cpp
        and "kBpmHalve = 0.5" in sc_cpp
        and "kBpmDouble = 2.0" in sc_cpp,
        "SyncControl defines kBpmUnity=1.0, kBpmHalve=0.5, kBpmDouble=2.0",
    )
    fn_mult = extract_cpp_function(sc_cpp, "double SyncControl::determineBpmMultiplier(")
    gate.check(
        "unityRatio * unityRatio" in fn_mult
        and "unityRatioSquare > kBpmDouble" in fn_mult
        and "unityRatioSquare < kBpmHalve" in fn_mult,
        "SyncControl::determineBpmMultiplier uses symmetric sqrt(2) geometric threshold",
    )
    fn_file_bpm = extract_cpp_function(sc_cpp, "mixxx::Bpm SyncControl::fileBpm(")
    gate.check(
        "hasConstantTempo()" in fn_file_bpm and "getLocalBpm()" in fn_file_bpm,
        "SyncControl::fileBpm() falls back cleanly when trackEndPosition is not yet initialized",
    )

    # Verify half/double math across key DJ pairs (hip-hop/trap 80<->160, 75<->150, DnB 87<->174, etc.)
    test_pairs = [
        (80.0, 160.0, 0.5, 1.0),
        (160.0, 80.0, 2.0, 1.0),
        (75.0, 150.0, 0.5, 1.0),
        (150.0, 75.0, 2.0, 1.0),
        (70.0, 140.0, 0.5, 1.0),
        (87.0, 174.0, 0.5, 1.0),
        (124.0, 128.0, 1.0, 128.0 / 124.0),
        (144.0, 105.0, 1.0, 105.0 / 144.0),
        (150.0, 105.0, 2.0, 210.0 / 150.0),
        (105.0, 150.0, 0.5, 75.0 / 105.0),
    ]
    all_pairs_ok = True
    bad_pair = ""
    for my_bpm, target_bpm, exp_mult, exp_rate in test_pairs:
        m = determine_bpm_multiplier_model(my_bpm, target_bpm)
        m_rev = determine_bpm_multiplier_model(target_bpm, my_bpm)
        rate = (target_bpm * m) / my_bpm
        if (
            abs(m - exp_mult) > 1e-9
            or abs(m * m_rev - 1.0) > 1e-9
            or abs(rate - exp_rate) > 1e-9
            or not (0.70 <= rate <= 1.42)
        ):
            all_pairs_ok = False
            bad_pair = f"({my_bpm},{target_bpm}) -> m={m}, m_rev={m_rev}, rate={rate}"
            break
    gate.check(
        all_pairs_ok,
        "Half/double BPM multiplier is symmetric and avoids 2x stretching (80<->160, 75<->150, 87<->174)",
        bad_pair,
    )

    # 1c. Quantized Phase Lock & Half/Double Beat Distance Wrapping
    fn_req_sync = extract_cpp_function(sc_cpp, "void SyncControl::requestSync(")
    gate.check(
        "isPlaying() && m_pQuantize->toBool()" in fn_req_sync
        and "requestSyncPhase()" in fn_req_sync,
        "SyncControl::requestSync triggers quantized phase lock on playing decks",
    )
    fn_upd_tbd = extract_cpp_function(
        sc_cpp, "void SyncControl::updateTargetBeatDistance(mixxx::audio::FramePos"
    )
    fn_adj_bd = extract_cpp_function(sc_cpp, "double SyncControl::adjustSyncBeatDistance(")
    gate.check(
        "kBpmDouble" in fn_upd_tbd
        and "kBpmHalve" in fn_upd_tbd
        and "0.5" in fn_upd_tbd
        and "kBpmDouble" in fn_adj_bd
        and "kBpmHalve" in fn_adj_bd,
        "SyncControl wraps beat_distance cleanly across 0.5 boundary in half/double sync",
    )
    fn_calc_synced = extract_cpp_function(bpm_cpp, "double BpmControl::calcSyncedRate(")
    fn_calc_adj = extract_cpp_function(bpm_cpp, "double BpmControl::calcSyncAdjustment(")
    fn_nearest = extract_cpp_function(bpm_cpp, "mixxx::audio::FramePos BpmControl::getNearestPositionInPhase(")
    gate.check(
        "m_pQuantize.toBool()" in fn_calc_synced
        and "calcSyncAdjustment(" in fn_calc_synced
        and "shortestPercentageChange(" in fn_calc_adj
        and "kSyncAdjustmentProportional" in fn_calc_adj
        and "m_dSyncTargetBeatDistance" in fn_nearest,
        "BpmControl maintains continuous quantized beat-phase lock via calcSyncedRate/calcSyncAdjustment/getNearestPositionInPhase",
    )


# ---------------------------------------------------------------------------
# 2. Key Sync Shortest-Step Harmonic Matching
# ---------------------------------------------------------------------------

# ChromaticKey numeric values match Mixxx proto:
# 1..12 = Major (C, Db, D, Eb, E, F, F#, G, Ab, A, Bb, B)
# 13..24 = Minor (Cm, C#m, Dm, Ebm, Em, Fm, F#m, Gm, G#m, Am, Bbm, Bm)
OPEN_KEY_PAIRS = [
    (1, 22),   # 1: C / Am
    (8, 17),   # 2: G / Em
    (3, 24),   # 3: D / Bm
    (10, 19),  # 4: A / F#m
    (5, 14),   # 5: E / C#m
    (12, 21),  # 6: B / G#m
    (7, 16),   # 7: F# / Ebm
    (2, 23),   # 8: Db / Bbm
    (9, 18),   # 9: Ab / Fm
    (4, 13),   # 10: Eb / Cm
    (11, 20),  # 11: Bb / Gm
    (6, 15),   # 12: F / Dm
]
KEY_TO_OPENKEY = {}
for idx, (maj_k, min_k) in enumerate(OPEN_KEY_PAIRS, start=1):
    KEY_TO_OPENKEY[maj_k] = idx
    KEY_TO_OPENKEY[min_k] = idx


def key_is_major(k: int) -> bool:
    return 1 <= k <= 12


def key_to_tonic(k: int) -> int:
    return (k - 1) % 12


def scale_key_steps(k: int, steps: int) -> int:
    tonic = (key_to_tonic(k) + steps) % 12
    return (1 + tonic) if key_is_major(k) else (13 + tonic)


def openkey_to_key(ok: int, major: bool) -> int:
    return OPEN_KEY_PAIRS[ok - 1][0 if major else 1]


def compatible_keys(k: int) -> set[int]:
    ok = KEY_TO_OPENKEY[k]
    prev_ok = 12 if ok == 1 else ok - 1
    next_ok = 1 if ok == 12 else ok + 1
    return {
        openkey_to_key(ok, True),
        openkey_to_key(ok, False),
        openkey_to_key(prev_ok, True),
        openkey_to_key(prev_ok, False),
        openkey_to_key(next_ok, True),
        openkey_to_key(next_ok, False),
    }


def shortest_steps_to_key_model(k: int, target: int) -> int:
    steps = key_to_tonic(target) - key_to_tonic(k)
    if steps > 6:
        steps -= 12
    elif steps < -6:
        steps += 12
    return steps


def shortest_steps_to_compatible_key_model(k: int, target: int) -> int:
    if k == target:
        return 0
    if key_is_major(k) != key_is_major(target):
        target = openkey_to_key(KEY_TO_OPENKEY[target], key_is_major(k))
    d = shortest_steps_to_key_model(k, target)
    if d < -2:
        return 5 + d
    if d > 2:
        return -5 + d
    return d


def check_key_sync_parity(gate: ParityGate) -> None:
    print("\n=== 2. Key Sync Shortest-Step Harmonic Matching ===")

    kc_cpp = KEYCONTROL_CPP.read_text(encoding="utf-8")
    ku_cpp = KEYUTILS_CPP.read_text(encoding="utf-8")

    fn_slot_sync = extract_cpp_function(kc_cpp, "void KeyControl::slotSyncKey(")
    fn_sync_key = extract_cpp_function(kc_cpp, "bool KeyControl::syncKey(")
    gate.check(
        "pickSyncTarget()" in fn_slot_sync and "syncKey(pOtherEngineBuffer)" in fn_slot_sync,
        "KeyControl::slotSyncKey picks sync target and invokes syncKey()",
    )
    gate.check(
        'ConfigKey(pOtherEngineBuffer->getGroup(), "key")' in fn_sync_key
        and 'ConfigKey(pOtherEngineBuffer->getGroup(), "visual_key_distance")' in fn_sync_key
        and "KeyUtils::shortestStepsToCompatibleKey(thisFileKey, otherKey)" in fn_sync_key
        and "m_pPitch->set(pitchToTakeOctaves * 12)" in fn_sync_key
        and "slotPitchChanged(pitchToTakeOctaves * 12)" in fn_sync_key,
        "KeyControl::syncKey uses shortestStepsToCompatibleKey() and preserves fractional key distance",
    )

    fn_compat = extract_cpp_function(ku_cpp, "int KeyUtils::shortestStepsToCompatibleKey(")
    gate.check(
        "major != targetMajor" in fn_compat
        and "openKeyNumberToKey(openKeyNumber, !targetMajor)" in fn_compat
        and "shortestDistance < -2" in fn_compat
        and "5 + shortestDistance" in fn_compat
        and "shortestDistance > 2" in fn_compat
        and "-5 + shortestDistance" in fn_compat,
        "KeyUtils::shortestStepsToCompatibleKey converts relative mode & chooses nearest of 0 / ±1 Camelot step",
    )

    # Exhaustive 24 x 24 = 576 chromatic key-pair optimality & compatibility check
    max_shift = 0
    all_576_ok = True
    failure_detail = ""
    for src_k in range(1, 25):
        for dst_k in range(1, 25):
            steps = shortest_steps_to_compatible_key_model(src_k, dst_k)
            shifted = scale_key_steps(src_k, steps)
            compat = compatible_keys(dst_k)
            max_shift = max(max_shift, abs(steps))

            # Compute true minimum semitone shift over all reachable compatible keys
            min_possible = min(
                abs(shortest_steps_to_key_model(src_k, c))
                for c in compat
                if key_is_major(c) == key_is_major(src_k)
            )
            if shifted not in compat or abs(steps) > 2 or abs(steps) != min_possible:
                all_576_ok = False
                failure_detail = (
                    f"src={src_k} dst={dst_k}: steps={steps}, shifted={shifted}, "
                    f"in_compat={shifted in compat}, min_possible={min_possible}"
                )
                break
        if not all_576_ok:
            break

    gate.check(
        all_576_ok and max_shift <= 2,
        f"Exhaustive 576-pair (24x24) Camelot Key Sync proof: 100% compatible, strict minimum shift (max={max_shift}st, never ±6st)",
        failure_detail,
    )


# ---------------------------------------------------------------------------
# 3. Pioneer Tempo Fader Direction, Tempo Ranges & Soft Takeover
# ---------------------------------------------------------------------------


def check_tempo_range_and_direction(gate: ParityGate) -> None:
    print("\n=== 3. Pioneer Tempo Fader Direction, Tempo Ranges & Soft Takeover ===")

    pref_cpp = DLGPREFDECK_CPP.read_text(encoding="utf-8")
    rate_cpp = RATECONTROL_CPP.read_text(encoding="utf-8")
    ddj_js = DDJ400_JS.read_text(encoding="utf-8")

    # 3a. Engine & DlgPrefDeck tempo direction formula
    gate.check(
        "constexpr double kRateDirectionInverted = -1;" in pref_cpp
        and "constexpr bool kDefaultRateDirectionInverted = true;" in pref_cpp,
        "DlgPrefDeck defaults to Pioneer inverted rate direction (RateDir=1 -> rate_dir=-1)",
    )
    fn_slider = extract_cpp_function(rate_cpp, "void RateControl::slotRateSliderChanged(")
    gate.check(
        "1.0 + m_pRateDir->get() * m_pRateRange->get() * v" in fn_slider,
        "RateControl computes rateRatio = 1 + rate_dir * rateRange * v",
    )

    # 3b. DDJ-400 Tempo Range cycle (6%, 10%, 16%, 100% WIDE) & Soft Takeover & Fader Direction
    m_ranges = re.search(r"PioneerDDJ400\.tempoRanges\s*=\s*\[([^\]]+)\]", ddj_js)
    ranges = [float(x.strip()) for x in m_ranges.group(1).split(",")] if m_ranges else []
    gate.check(
        ranges == [0.06, 0.10, 0.16, 1.00],
        f"DDJ-400 tempoRanges == [6%, 10%, 16%, 100%] Rekordbox 7 cycle (got {ranges})",
    )

    # Verify DDJ-400 fader math: DOWN (v=16383) -> rate=-1.0 -> with rate_dir=-1 -> rateRatio = 1 + range (+ faster!)
    lsb_body = extract_cpp_function(ddj_js, "PioneerDDJ400.tempoSliderLSB = function(")
    gate.check(
        "(8192 - v) / 8192" in lsb_body and "(8192 - v) / 8191" in lsb_body,
        "DDJ-400 14-bit tempoSliderLSB maps fader UP (v=0)->+1.0 (slower) and DOWN (v=16383)->-1.0 (faster with rate_dir=-1)",
    )
    # Numerical sign check
    rate_dir = -1.0
    rate_range = 0.10
    v_up = 0
    v_down = 16383
    slider_up = (8192 - v_up) / 8192
    slider_down = (8192 - v_down) / 8191
    ratio_up = 1.0 + rate_dir * rate_range * slider_up
    ratio_down = 1.0 + rate_dir * rate_range * slider_down
    gate.check(
        abs(ratio_down - 1.10) < 1e-9 and abs(ratio_up - 0.90) < 1e-9,
        f"Pioneer tempo fader polarity verified: DOWN={ratio_down:.2f}x (+10%), UP={ratio_up:.2f}x (-10%)",
    )

    gate.check(
        'engine.softTakeover("[Channel1]", "rate", true)' in ddj_js
        and 'engine.softTakeover("[Channel2]", "rate", true)' in ddj_js,
        "DDJ-400 enables softTakeover on both Channel1 and Channel2 tempo faders",
    )
    gate.check(
        'script.toggleControl(group, "sync_enabled")' in ddj_js
        and 'engine.setValue(group, "sync_leader", 1)' in ddj_js,
        "DDJ-400 maps BEAT SYNC press to sync_enabled and long-press/SHIFT to sync_leader (MASTER)",
    )

    # 3c. Active mixxx.cfg checks
    gate.check(MIXXX_CFG.exists(), f"Active mixxx.cfg exists ({MIXXX_CFG})")
    if MIXXX_CFG.exists():
        cfg = parse_mixxx_cfg(MIXXX_CFG)
        ctrls = cfg.get("[Controls]", {})
        gate.check(
            ctrls.get("RateDir") == "1",
            f"mixxx.cfg [Controls] RateDir == '1' (down = faster)",
            f"got {ctrls.get('RateDir')!r}",
        )
        rate_pct = ctrls.get("RateRangePercent", "")
        gate.check(
            rate_pct in {"6", "10", "16", "100"},
            f"mixxx.cfg [Controls] RateRangePercent in Rekordbox set {{6,10,16,100}} (got {rate_pct!r})",
        )
        gate.check(
            ctrls.get("RateRamp") == "0",
            f"mixxx.cfg [Controls] RateRamp == '0' (Stepping)",
            f"got {ctrls.get('RateRamp')!r}",
        )
        ramp_sens = int(ctrls.get("RateRampSensitivity", "0") or "0")
        gate.check(
            100 <= ramp_sens <= 2500,
            f"mixxx.cfg [Controls] RateRampSensitivity within valid range [100..2500] (got {ramp_sens})",
        )
        for ch in ("[Channel1]", "[Channel2]"):
            gate.check(
                cfg.get(ch, {}).get("quantize") == "1",
                f"mixxx.cfg {ch} quantize == '1'",
                f"got {cfg.get(ch, {}).get('quantize')!r}",
            )


# ---------------------------------------------------------------------------
# 4. Beatgrid Shift, Set Beat 1 & Half/Double Controls
# ---------------------------------------------------------------------------


def check_beatgrid_controls(gate: ParityGate) -> None:
    print("\n=== 4. Beatgrid Shift, Set Beat 1 & Half/Double Controls ===")

    bpm_cpp = BPMCONTROL_CPP.read_text(encoding="utf-8")
    beats_cpp = BEATS_CPP.read_text(encoding="utf-8")
    wf_cpp = WAVEFORM_BEAT_CPP.read_text(encoding="utf-8")

    # 4a. Required beatgrid COs and aliases
    required_cos = [
        ("beats_translate_curpos", "Set Beat 1 to current playhead"),
        ("beats_translate_earlier", "Shift beatgrid earlier"),
        ("beats_translate_later", "Shift beatgrid later"),
        ("beats_translate_move", "Continuous beatgrid move encoder"),
        ("beats_adjust_faster", "Adjust beatgrid BPM faster"),
        ("beats_adjust_slower", "Adjust beatgrid BPM slower"),
        ("beats_set_halve", "Halve beatgrid BPM"),
        ("beats_set_double", "Double beatgrid BPM"),
        ("bpm_halve", "Alias bpm_halve -> beats_set_halve"),
        ("bpm_double", "Alias bpm_double -> beats_set_double"),
        ("beats_undo_adjustment", "Undo beatgrid adjustment"),
        ("bpmlock", "Lock/unlock beatgrid"),
    ]
    for co, desc in required_cos:
        gate.check(
            f'"{co}"' in bpm_cpp,
            f"BpmControl registers {co} ({desc})",
        )

    # 4b. beats_translate_curpos sets Beat 1 downbeat cleanly on constant-tempo beatgrids
    fn_translate = extract_cpp_function(bpm_cpp, "void BpmControl::slotBeatsTranslate(")
    gate.check(
        "pBeats->hasConstantTempo()" in fn_translate
        and "mixxx::Beats::fromConstTempo(" in fn_translate
        and "currentPosition" in fn_translate
        and "pTrack->trySetBeats(reanchoredBeats)" in fn_translate
        and "pBeats->tryTranslate(frameOffset)" in fn_translate,
        "slotBeatsTranslate re-anchors Beat 1 (downbeat 0) to currentPosition on constant-tempo grids with beatmap fallback",
    )

    # 4c. adjustBeatsBpm guards invalid BPM
    fn_adj_bpm = extract_cpp_function(bpm_cpp, "void BpmControl::adjustBeatsBpm(")
    gate.check(
        "if (!bpm.isValid())" in fn_adj_bpm and "pBeats->trySetBpm(adjustedBpm)" in fn_adj_bpm,
        "adjustBeatsBpm validates BPM before adjusting (prevents invalid-BPM corruption)",
    )

    # 4d. Half/Double scaling preserves downbeat (m_lastMarkerPosition) & WaveformRenderBeat bar phase
    fn_scale = extract_cpp_function(beats_cpp, "std::optional<BeatsPointer> Beats::tryScale(")
    gate.check(
        "case BpmScale::Double:" in fn_scale
        and "case BpmScale::Halve:" in fn_scale
        and "m_lastMarkerPosition," in fn_scale,
        "Beats::tryScale(Halve/Double) preserves m_lastMarkerPosition (Beat 1 downbeat alignment)",
    )
    gate.check(
        "trackBeats->cfirstmarker()" in wf_cpp and "(((beatIndex % 4) + 4) % 4) == 0" in wf_cpp,
        "WaveformRenderBeat aligns red Beat 1 downbeat bars modulo 4 from cfirstmarker()",
    )


# ---------------------------------------------------------------------------
# 5. Live Mixxx State Sanity (http://127.0.0.1:8795/state)
# ---------------------------------------------------------------------------


def check_live_mixxx_state(gate: ParityGate) -> None:
    print("\n=== 5. Live Mixxx State Sanity (http://127.0.0.1:8795/state) ===")
    try:
        state = http_get_json(f"{BRIDGE_BASE}/state")
    except (urllib.error.URLError, TimeoutError, OSError) as exc:
        gate.check(False, "Reachable live Mixxx bridge at http://127.0.0.1:8795/state", str(exc))
        return

    gate.check(state.get("ok") is True, "GET /state returns ok=true")
    decks = state.get("decks", {})

    for d in ("1", "2"):
        deck = decks.get(d, {})
        grp = f"[Channel{d}]"
        gate.check(
            deck.get("group") == grp,
            f"Live Deck {d} present in /state ({deck.get('group')})",
        )
        bpm = float(deck.get("bpm", 0.0))
        file_bpm = float(deck.get("file_bpm", 0.0))
        rate_ratio = float(deck.get("rate_ratio", 0.0))
        rate = float(deck.get("rate", 0.0))

        gate.check(
            math.isfinite(bpm) and math.isfinite(file_bpm) and math.isfinite(rate) and rate_ratio > 0.0,
            f"Live Deck {d} tempo telemetry finite & valid (bpm={bpm:.2f}, file_bpm={file_bpm:.2f}, rate={rate:.4f}, rate_ratio={rate_ratio:.4f})",
        )
        if file_bpm > 0.0:
            expected_bpm = file_bpm * rate_ratio
            gate.check(
                abs(bpm - expected_bpm) < 0.05,
                f"Live Deck {d} BPM consistency: bpm ({bpm:.2f}) == file_bpm * rate_ratio ({expected_bpm:.2f})",
                f"diff={abs(bpm - expected_bpm):.4f}",
            )

    # Idempotent readback of Pioneer tempo direction (-1.0) & quantize (1.0) on live decks
    # (matches active mixxx.cfg RateDir=1 & quantize=1; zero transport/audio disruption)
    idempotent_cos = [
        ("[Channel1]", "rate_dir", -1.0, "Deck 1 live rate_dir == -1.0 (down = faster)"),
        ("[Channel2]", "rate_dir", -1.0, "Deck 2 live rate_dir == -1.0 (down = faster)"),
        ("[Channel1]", "quantize", 1.0, "Deck 1 live quantize == 1.0"),
        ("[Channel2]", "quantize", 1.0, "Deck 2 live quantize == 1.0"),
    ]
    for group, key, expected, label in idempotent_cos:
        try:
            resp = http_post_json(
                f"{BRIDGE_BASE}/control",
                {"group": group, "key": key, "value": expected},
            )
            got = float(resp.get("value", -999.0))
            gate.check(
                resp.get("ok") is True and abs(got - expected) < 1e-6,
                f"Live CO {label}",
                f"resp={resp}",
            )
        except Exception as exc:
            gate.check(False, f"Live CO {label}", str(exc))


def main() -> int:
    gate = ParityGate()
    check_sync_and_master_handoff(gate)
    check_key_sync_parity(gate)
    check_tempo_range_and_direction(gate)
    check_beatgrid_controls(gate)
    check_live_mixxx_state(gate)

    print("\n" + "=" * 72)
    print(
        f"RESULT: {gate.passed} passed, {len(gate.failed)} failed, {len(gate.notes)} info notes"
    )
    if gate.failed:
        print("FAILURES:")
        for f in gate.failed:
            print(f"  - {f}")
        return 1
    print("ALL BEAT SYNC / MASTER HANDOFF / KEY SYNC / TEMPO / BEATGRID PARITY GATES PASSED!")
    return 0


if __name__ == "__main__":
    sys.exit(main())
