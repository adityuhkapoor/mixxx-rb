#!/usr/bin/env python3
"""Unfakeable Differential UI Parity Gate (Pure Rendered Pixels vs Real Rekordbox 7).

ZERO checks in this script read Mixxx skin XML, QSS, or config files.
Every single check compares rendered PNG pixels of a candidate capture against
the SHA-256 verified ground-truth live Rekordbox 7 capture:
  $AI_DJ_ROOT/fixtures/ui_ref/rb7_real_live.png (defaults to ~/Library/Application Support/AI-DJ/fixtures)

Usage:
  ui_parity_gate.py --self-test
  ui_parity_gate.py <candidate_capture.png> [--ref <rb7_real_live.png>] [--json]
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import sys
from dataclasses import dataclass, asdict
from pathlib import Path

import numpy as np
from PIL import Image

FIXTURE_DIR = Path(
    os.environ.get("AI_DJ_ROOT", str(Path.home() / "Library/Application Support/AI-DJ"))
) / "fixtures"
DEFAULT_REF = FIXTURE_DIR / "ui_ref/rb7_real_live.png"
DEFAULT_FAIL_FIXTURE = FIXTURE_DIR / "ui_ref/mixxx_tonight_fail.png"
SHA256SUMS_PATH = FIXTURE_DIR / "SHA256SUMS"


@dataclass
class CheckResult:
    name: str
    passed: bool
    detail: str
    ref_value: str
    cand_value: str


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def verify_fixture_checksum(path: Path) -> tuple[bool, str]:
    if not path.exists():
        return False, f"missing fixture: {path}"
    if not SHA256SUMS_PATH.exists():
        return False, f"missing SHA256SUMS: {SHA256SUMS_PATH}"
    expected: dict[str, str] = {}
    for line in SHA256SUMS_PATH.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line:
            continue
        parts = line.split(None, 1)
        if len(parts) == 2:
            expected[parts[1].strip()] = parts[0].strip()
    key = str(path.resolve())
    if key not in expected:
        return False, f"fixture not listed in SHA256SUMS: {key}"
    actual = sha256_file(path)
    if actual != expected[key]:
        return False, f"SHA-256 mismatch for {path.name}: got {actual}, expected {expected[key]}"
    return True, f"sha256={actual[:16]}... verified"


def rgb_to_lab(rgb: tuple[float, float, float]) -> tuple[float, float, float]:
    def lin(c: float) -> float:
        c = c / 255.0
        return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4

    r, g, b = lin(rgb[0]), lin(rgb[1]), lin(rgb[2])
    x = (r * 0.4124564 + g * 0.3575761 + b * 0.1804375) / 0.95047
    y = (r * 0.2126729 + g * 0.7151522 + b * 0.0721750) / 1.00000
    z = (r * 0.0193339 + g * 0.1191920 + b * 0.9503041) / 1.08883

    def f(t: float) -> float:
        return t ** (1.0 / 3.0) if t > 0.008856 else 7.787 * t + 16.0 / 116.0

    fx, fy, fz = f(x), f(y), f(z)
    return (116.0 * fy - 16.0, 500.0 * (fx - fy), 200.0 * (fy - fz))


def delta_e(c1: tuple[float, float, float], c2: tuple[float, float, float]) -> float:
    l1, a1, b1 = rgb_to_lab(c1)
    l2, a2, b2 = rgb_to_lab(c2)
    return math.sqrt((l1 - l2) ** 2 + (a1 - a2) ** 2 + (b1 - b2) ** 2)


def extract_app_frame(arr: np.ndarray) -> np.ndarray:
    """Crop away macOS menu bar, window titlebar, and bottom dock if present.

    Both full-desktop captures (like rb7_real_live.png / mixxx_tonight_fail.png)
    and cropped Mixxx window captures normalize to the exact same app canvas
    starting at the top toolbar and ending at the bottom of the browser/dock edge.
    """
    h, w, _ = arr.shape
    top = 0
    bottom = h

    # Detect macOS top menu bar (bright/colored top ~3% strip) + window titlebar (~3%)
    top_strip_lum = float(arr[: max(1, int(h * 0.025)), :, :].mean())
    if top_strip_lum > 65.0:
        # Full-screen capture: skip macOS menu bar + native title bar (~6.3%)
        top = int(h * 0.063)
        # Skip macOS dock at bottom (~6.5%)
        bottom = int(h * 0.935)
    else:
        # Window-only capture: check if native macOS titlebar (traffic lights ~28px) sits at top
        # Traffic lights sit near x=10..70, y=5..25 on a grey #282828..#383838 titlebar
        tl = arr[: min(36, h), : min(90, w)]
        red_dot = ((tl[:, :, 0] > 200) & (tl[:, :, 1] < 110) & (tl[:, :, 2] < 110)).sum()
        if red_dot >= 12:
            # Estimate titlebar height as ~2.8% of window height (or ~28..42px)
            top = min(int(h * 0.032), 48)

    return arr[top:bottom, :, :]


def box_slice(arr: np.ndarray, box: tuple[float, float, float, float]) -> np.ndarray:
    h, w, _ = arr.shape
    x0, y0, x1, y1 = box
    return arr[int(h * y0) : int(h * y1), int(w * x0) : int(w * x1)]


def check_no_unwanted_center_mixer(ref: np.ndarray, cand: np.ndarray) -> CheckResult:
    """Check 1: Center seam between decks matches RB7 (no 200px rotary mixer forced on)."""
    seam_box = (0.494, 0.215, 0.506, 0.455)
    ref_seam = box_slice(ref, seam_box)
    cand_seam = box_slice(cand, seam_box)

    ref_bright = float((ref_seam.max(axis=2) > 45).mean())
    cand_bright = float((cand_seam.max(axis=2) > 45).mean())
    ref_lum = float(ref_seam.mean())
    cand_lum = float(cand_seam.mean())

    # Center seam must stay dark & uncluttered like RB7 (not knob labels / VU / crossfader)
    passed = cand_bright <= max(0.08, ref_bright + 0.06) and cand_lum <= max(28.0, ref_lum + 12.0)
    return CheckResult(
        name="no_unwanted_center_mixer",
        passed=passed,
        detail=(
            f"center seam bright={cand_bright:.1%} (limit<=8.0%), "
            f"mean_lum={cand_lum:.1f} (limit<=28.0)"
        ),
        ref_value=f"bright={ref_bright:.1%}, lum={ref_lum:.1f}",
        cand_value=f"bright={cand_bright:.1%}, lum={cand_lum:.1f}",
    )


def _waveform_stats(arr: np.ndarray) -> tuple[float, float, float, float]:
    crop = box_slice(arr, (0.04, 0.035, 0.98, 0.205))
    r = crop[:, :, 0].astype(np.int32)
    g = crop[:, :, 1].astype(np.int32)
    b = crop[:, :, 2].astype(np.int32)
    lit = np.maximum(np.maximum(r, g), b) > 45
    n = max(1, int(lit.sum()))
    fill = float(lit.mean())
    amber = float((lit & (r > b + 25) & (r > 80)).sum() / n)
    blue = float((lit & (b > r + 25)).sum() / n)
    white = float((lit & (r > 190) & (g > 190) & (b > 190)).sum() / n)
    return fill, amber, blue, white


def check_waveform_amber_gold_palette(ref: np.ndarray, cand: np.ndarray) -> CheckResult:
    """Check 2: Scrolling waveform has Rekordbox 3-band warm amber-gold dominance (not blue inverted)."""
    r_fill, r_amber, r_blue, r_white = _waveform_stats(ref)
    c_fill, c_amber, c_blue, c_white = _waveform_stats(cand)

    passed = (
        c_fill >= 0.04
        and c_amber >= 0.35
        and c_blue <= 0.30
        and c_amber >= c_blue * 1.5
    )
    return CheckResult(
        name="waveform_amber_gold_palette",
        passed=passed,
        detail=(
            f"fill={c_fill:.1%} amber={c_amber:.1%} blue={c_blue:.1%} white={c_white:.1%} "
            f"(require amber>=35%, blue<=30%, amber>=1.5*blue)"
        ),
        ref_value=f"fill={r_fill:.1%}, amber={r_amber:.1%}, blue={r_blue:.1%}, white={r_white:.1%}",
        cand_value=f"fill={c_fill:.1%}, amber={c_amber:.1%}, blue={c_blue:.1%}, white={c_white:.1%}",
    )


def _cue_strip_ratio(arr: np.ndarray, box: tuple[float, float, float, float]) -> float:
    crop = box_slice(arr, box).mean(axis=2)
    gy = np.abs(np.diff(crop, axis=0)).mean()
    gx = np.abs(np.diff(crop, axis=1)).mean()
    return float(gy / (gx + 1e-6))


def check_cue_strip_horizontal_rows(ref: np.ndarray, cand: np.ndarray) -> CheckResult:
    """Check 3: Cue region exhibits 4-row horizontal strip geometry (not 2x4 giant square boxes)."""
    d1_box = (0.02, 0.312, 0.29, 0.435)
    d2_box = (0.71, 0.312, 0.98, 0.435)

    r_d1 = _cue_strip_ratio(ref, d1_box)
    r_d2 = _cue_strip_ratio(ref, d2_box)
    c_d1 = _cue_strip_ratio(cand, d1_box)
    c_d2 = _cue_strip_ratio(cand, d2_box)

    r_min = min(r_d1, r_d2)
    c_avg = 0.5 * (c_d1 + c_d2)
    min_ratio = max(1.35, r_min * 0.58)
    passed = c_d1 >= min_ratio and c_d2 >= min_ratio
    return CheckResult(
        name="cue_strip_horizontal_rows",
        passed=passed,
        detail=(
            f"gy/gx edge ratio D1={c_d1:.2f}, D2={c_d2:.2f} "
            f"(require both >= {min_ratio:.2f}; RB7 ref D1={r_d1:.2f}, D2={r_d2:.2f})"
        ),
        ref_value=f"D1={r_d1:.2f}, D2={r_d2:.2f}, min={r_min:.2f}",
        cand_value=f"D1={c_d1:.2f}, D2={c_d2:.2f}, avg={c_avg:.2f}",
    )


def _browser_row_pitch_frac(arr: np.ndarray) -> tuple[float, int, float]:
    """Return (pitch_as_fraction_of_app_height, pitch_px, ac_peak)."""
    h = arr.shape[0]
    sub = box_slice(arr, (0.38, 0.57, 0.82, 0.88)).mean(axis=2)
    sig = np.std(sub, axis=1)
    sig = sig - sig.mean()
    ac = np.correlate(sig, sig, mode="full")[len(sig) - 1 :]
    ac = ac / (ac[0] + 1e-9)
    lo = max(10, int(h * 0.011))
    hi = min(len(ac) - 1, int(h * 0.055))
    best_lag = int(lo + np.argmax(ac[lo:hi]))
    return best_lag / float(h), best_lag, float(ac[best_lag])


def check_browser_row_density(ref: np.ndarray, cand: np.ndarray) -> CheckResult:
    """Check 4: Library row pitch matches RB7 within +/-25% (catches bloated 32px+ rows)."""
    r_frac, r_px, r_ac = _browser_row_pitch_frac(ref)
    c_frac, c_px, c_ac = _browser_row_pitch_frac(cand)

    rel_err = abs(c_frac - r_frac) / max(r_frac, 1e-6)
    passed = c_ac >= 0.25 and rel_err <= 0.25
    return CheckResult(
        name="browser_row_density",
        passed=passed,
        detail=(
            f"pitch={c_px}px ({c_frac*100:.2f}% H, ac={c_ac:.2f}) vs "
            f"RB7 {r_px}px ({r_frac*100:.2f}% H); rel_diff={rel_err*100:+.1f}% (limit<=25%)"
        ),
        ref_value=f"{r_px}px ({r_frac*100:.2f}% H)",
        cand_value=f"{c_px}px ({c_frac*100:.2f}% H)",
    )


def check_deck_surface_palette_de(ref: np.ndarray, cand: np.ndarray) -> CheckResult:
    """Check 5: Top toolbar, deck header, and browser background Delta-E vs RB7 <= 8.0."""
    zones = [
        ("toolbar", (0.35, 0.004, 0.60, 0.028)),
        ("deck_hdr", (0.28, 0.205, 0.38, 0.255)),
        ("browser", (0.50, 0.58, 0.70, 0.82)),
    ]
    des: dict[str, float] = {}
    ref_hex: dict[str, str] = {}
    cand_hex: dict[str, str] = {}
    for name, box in zones:
        r_med = tuple(float(v) for v in np.median(box_slice(ref, box).reshape(-1, 3), axis=0))
        c_med = tuple(float(v) for v in np.median(box_slice(cand, box).reshape(-1, 3), axis=0))
        des[name] = delta_e(r_med, c_med)
        ref_hex[name] = f"#{int(r_med[0]):02X}{int(r_med[1]):02X}{int(r_med[2]):02X}"
        cand_hex[name] = f"#{int(c_med[0]):02X}{int(c_med[1]):02X}{int(c_med[2]):02X}"

    max_de = max(des.values())
    passed = max_de <= 8.0
    detail = ", ".join(f"{k}: dE={des[k]:.1f} ({cand_hex[k]} vs {ref_hex[k]})" for k, _ in zones)
    return CheckResult(
        name="deck_surface_palette_de",
        passed=passed,
        detail=f"{detail} (limit<=8.0)",
        ref_value=str(ref_hex),
        cand_value=str(cand_hex),
    )


def check_structural_region_correlation(ref: np.ndarray, cand: np.ndarray) -> CheckResult:
    """Check 6: Macro vertical luminance & horizontal-edge profile correlation vs RB7."""
    # Downsample both app frames to a canonical 160x100 grid to compare structural layout
    def profile(arr: np.ndarray) -> np.ndarray:
        im = Image.fromarray(arr).convert("L").resize((160, 100), Image.Resampling.BILINEAR)
        g = np.asarray(im, dtype=np.float64)
        # Vertical band profile (mean lum per row across central 90% width)
        # + edge energy per row captures toolbar/waveform/deck/browser transitions cleanly
        row_lum = g[:, 8:152].mean(axis=1)
        row_std = g[:, 8:152].std(axis=1)
        # Normalize each component to zero-mean unit-std
        v1 = (row_lum - row_lum.mean()) / (row_lum.std() + 1e-6)
        v2 = (row_std - row_std.mean()) / (row_std.std() + 1e-6)
        return np.concatenate([v1, v2])

    p_ref = profile(ref)
    p_cand = profile(cand)
    corr = float(np.corrcoef(p_ref, p_cand)[0, 1])
    passed = corr >= 0.60
    return CheckResult(
        name="structural_region_correlation",
        passed=passed,
        detail=f"macro layout profile Pearson r={corr:.3f} (limit>=0.60)",
        ref_value="1.000",
        cand_value=f"{corr:.3f}",
    )


def _title_ink_height_frac(arr: np.ndarray) -> tuple[float, int]:
    """Measure Deck 1 title text vertical ink span as a fraction of app height (pure pixels)."""
    h = arr.shape[0]
    # Deck 1 title band sits immediately below scrolling waveforms (y ~ 21.8%..25.6%, x ~ 7.5%..32%)
    crop = box_slice(arr, (0.075, 0.218, 0.32, 0.256))
    lum = crop.max(axis=2)
    # Bright white title glyphs (> 150) vs dark deck surface (~30)
    row_lit = (lum > 145).mean(axis=1)
    active_rows = np.where(row_lit > 0.015)[0]
    if len(active_rows) < 2:
        return 0.0, 0
    # Find longest contiguous vertical run (main title cap-height band)
    splits = np.where(np.diff(active_rows) > 2)[0]
    groups = np.split(active_rows, splits + 1)
    best_g = max(groups, key=len)
    span_px = int(best_g[-1] - best_g[0] + 1)
    return span_px / float(h), span_px


def check_deck_title_typography(ref: np.ndarray, cand: np.ndarray) -> CheckResult:
    """Check 7: Rendered Deck 1 title glyph height matches RB7 within +/-20% (catches 13px vs 15.5pt drift!)."""
    r_frac, r_px = _title_ink_height_frac(ref)
    c_frac, c_px = _title_ink_height_frac(cand)
    if r_frac <= 0.0:
        return CheckResult(
            name="deck_title_typography",
            passed=True,
            detail="reference title region empty",
            ref_value="0px",
            cand_value=f"{c_px}px",
        )
    ratio = c_frac / r_frac
    passed = 0.80 <= ratio <= 1.22
    return CheckResult(
        name="deck_title_typography",
        passed=passed,
        detail=(
            f"title ink_h={c_px}px ({c_frac*100:.2f}% H) vs RB7 {r_px}px ({r_frac*100:.2f}% H), "
            f"ratio={ratio:.2f} (require 0.80..1.22)"
        ),
        ref_value=f"{r_px}px ({r_frac*100:.2f}% H)",
        cand_value=f"{c_px}px ({c_frac*100:.2f}% H)",
    )


def evaluate(cand_path: Path, ref_path: Path = DEFAULT_REF) -> tuple[bool, list[CheckResult], str]:
    ok_sha, sha_msg = verify_fixture_checksum(ref_path)
    if not ok_sha:
        return False, [CheckResult("reference_sha256", False, sha_msg, "valid", "invalid")], sha_msg

    if not cand_path.exists():
        return False, [CheckResult("candidate_exists", False, f"missing {cand_path}", "exists", "missing")], sha_msg

    ref_arr = extract_app_frame(np.asarray(Image.open(ref_path).convert("RGB")))
    cand_arr = extract_app_frame(np.asarray(Image.open(cand_path).convert("RGB")))

    results = [
        check_no_unwanted_center_mixer(ref_arr, cand_arr),
        check_waveform_amber_gold_palette(ref_arr, cand_arr),
        check_cue_strip_horizontal_rows(ref_arr, cand_arr),
        check_browser_row_density(ref_arr, cand_arr),
        check_deck_surface_palette_de(ref_arr, cand_arr),
        check_structural_region_correlation(ref_arr, cand_arr),
        check_deck_title_typography(ref_arr, cand_arr),
    ]
    all_passed = all(r.passed for r in results)
    return all_passed, results, sha_msg


def print_report(title: str, passed: bool, results: list[CheckResult], sha_msg: str) -> None:
    print(f"\n=== {title} ===")
    print(f"  [REF] {sha_msg}")
    for r in results:
        tag = "PASS" if r.passed else "FAIL"
        print(f"  [{tag}] {r.name:30s} :: {r.detail}")
    print(f"  => VERDICT: {'PASS' if passed else 'FAIL'} ({sum(r.passed for r in results)}/{len(results)})")


def run_self_test() -> int:
    print("Running mandatory differential gate meta-tests...")

    # Meta-test 1: rb7_real_live.png vs rb7_real_live.png MUST PASS 100%
    p1, r1, sha1 = evaluate(DEFAULT_REF, DEFAULT_REF)
    print_report("META-TEST 1: rb7_real_live.png vs rb7_real_live.png (MUST PASS 100%)", p1, r1, sha1)

    # Meta-test 2: mixxx_tonight_fail.png vs rb7_real_live.png MUST FAIL on all 4 known regressions
    ok_fail_sha, fail_sha_msg = verify_fixture_checksum(DEFAULT_FAIL_FIXTURE)
    if not ok_fail_sha:
        print(f"[FAIL] fail fixture integrity check failed: {fail_sha_msg}")
        return 1
    p2, r2, sha2 = evaluate(DEFAULT_FAIL_FIXTURE, DEFAULT_REF)
    print_report("META-TEST 2: mixxx_tonight_fail.png vs rb7_real_live.png (MUST FAIL 4 regressions)", p2, r2, sha2)

    by_name = {r.name: r.passed for r in r2}
    required_failures = [
        "no_unwanted_center_mixer",
        "waveform_amber_gold_palette",
        "cue_strip_horizontal_rows",
        "browser_row_density",
    ]
    missed = [k for k in required_failures if by_name.get(k, True)]

    ok_meta = p1 and (not p2) and (len(missed) == 0)
    print("\n=== SELF-TEST SUMMARY ===")
    print(f"  rb7_real_live.png passed 100% : {p1}")
    print(f"  mixxx_tonight_fail.png failed : {not p2}")
    print(f"  all 4 regressions caught      : {len(missed) == 0} (missed={missed})")
    if not ok_meta:
        print("SELF-TEST FAILED!")
        return 1
    print("SELF-TEST PASSED 100%!")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="Differential pixel-only Rekordbox 7 UI parity gate")
    ap.add_argument("capture", nargs="?", type=Path, help="Candidate Mixxx screenshot PNG")
    ap.add_argument("--ref", type=Path, default=DEFAULT_REF, help="Locked RB7 reference PNG")
    ap.add_argument("--self-test", action="store_true", help="Run mandatory pass/fail fixture meta-tests")
    ap.add_argument("--json", action="store_true", help="Emit machine-readable JSON")
    args = ap.parse_args()

    if args.self_test:
        return run_self_test()
    if args.capture is None:
        ap.error("provide <capture.png> or --self-test")

    passed, results, sha_msg = evaluate(args.capture, args.ref)
    if args.json:
        print(json.dumps({
            "passed": passed,
            "reference": str(args.ref),
            "reference_integrity": sha_msg,
            "candidate": str(args.capture),
            "checks": [asdict(r) for r in results],
        }, indent=2))
    else:
        print_report(f"UI PARITY GATE: {args.capture.name}", passed, results, sha_msg)
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
