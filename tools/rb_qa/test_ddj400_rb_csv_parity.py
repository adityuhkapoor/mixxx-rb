#!/usr/bin/env python3
"""Strict automated parity gate: Rekordbox 7 DDJ-400.midi.csv vs Mixxx Pioneer-DDJ-400-RB.midi.xml."""

import csv
import os
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
DEFAULT_RB_CSV = Path(
    "/Applications/rekordbox 7/rekordbox.app/Contents/Resources/MidiMappings/DDJ-400.midi.csv"
)
XML_PATH = REPO_ROOT / "res/controllers/Pioneer-DDJ-400-RB.midi.xml"
JS_PATH = REPO_ROOT / "res/controllers/Pioneer-DDJ-400-RB-script.js"

# Hardware utility-mode settings on channel 16 (0x9F) that Rekordbox lists under
# `# illumination` with type=Value; the DDJ-400 faceplate has no physical switches for these.
KNOWN_HARDWARE_UTILITY_EXCEPTIONS = {
    (0x9F, 0x47): "MasterMonoStereoSetting (hardware utility setting, no faceplate switch)",
    (0x9F, 0x49): "MasterPeakLimiterSetting (hardware utility setting, no faceplate switch)",
}


def expand_csv_codes(base: str, decks: list[str]) -> list[tuple[str, int, int]]:
    """Expand a Rekordbox CSV input/output column + deck1..4 offsets into (deck, status, midino)."""
    results: list[tuple[str, int, int]] = []
    if base:
        val = int(base, 16)
        status = (val >> 8) & 0xFF
        midino = val & 0xFF
        if any(decks):
            for idx, dv in enumerate(decks, 1):
                if dv:
                    results.append((f"deck{idx}", (status & 0xF0) | int(dv), midino))
        else:
            results.append(("global", status, midino))
    else:
        for idx, dv in enumerate(decks, 1):
            if dv:
                val = int(dv, 16)
                results.append((f"deck{idx}", (val >> 8) & 0xFF, val & 0xFF))
    return results


def parse_rb_csv(csv_path: Path):
    """Return (active_inputs, excluded_inputs) parsed from Rekordbox DDJ-400.midi.csv."""
    active_inputs = []
    excluded_inputs = []

    with csv_path.open("r", encoding="utf-8-sig", newline="") as f:
        reader = csv.reader(f)
        for lineno, row in enumerate(reader, 1):
            if not row or all(cell.strip() == "" for cell in row):
                continue
            first = row[0].strip()
            if first.startswith("@") or first.startswith("#"):
                continue

            row = (row + [""] * 15)[:15]
            name, func, typ, inp = [c.strip() for c in row[:4]]
            in_decks = [c.strip() for c in row[4:8]]
            comment = row[14].strip()

            if not inp and not any(in_decks):
                continue

            if (
                "No function assigned here" in comment
                or "unused" in comment.lower()
                or typ == "Parameter"
            ):
                excluded_inputs.append((lineno, name, func, typ, inp, comment))
                continue

            for dk, status, midino in expand_csv_codes(inp, in_decks):
                active_inputs.append(
                    {
                        "line": lineno,
                        "name": name,
                        "function": func,
                        "type": typ,
                        "deck": dk,
                        "status": status,
                        "midino": midino,
                        "comment": comment,
                    }
                )

    return active_inputs, excluded_inputs


def parse_xml(xml_path: Path):
    """Parse Mixxx MIDI XML; validate well-formedness and collect inputs/outputs/duplicates."""
    tree = ET.parse(xml_path)
    root = tree.getroot()

    inputs = {}
    dup_inputs = []
    for ctrl in root.findall(".//controls/control"):
        status = int(ctrl.findtext("status", "").strip(), 16)
        midino = int(ctrl.findtext("midino", "").strip(), 16)
        group = ctrl.findtext("group", "").strip()
        key = ctrl.findtext("key", "").strip()
        opts_el = ctrl.find("options")
        options = [child.tag.lower() for child in opts_el] if opts_el is not None else []
        entry = {"group": group, "key": key, "options": options}
        if (status, midino) in inputs:
            dup_inputs.append(((status, midino), inputs[(status, midino)], entry))
        inputs[(status, midino)] = entry

    outputs = {}
    dup_outputs = []
    for out in root.findall(".//outputs/output"):
        status = int(out.findtext("status", "").strip(), 16)
        midino = int(out.findtext("midino", "").strip(), 16)
        group = out.findtext("group", "").strip()
        key = out.findtext("key", "").strip()
        entry = {"group": group, "key": key}
        if (status, midino) in outputs:
            dup_outputs.append(((status, midino), outputs[(status, midino)], entry))
        outputs[(status, midino)] = entry

    return inputs, dup_inputs, outputs, dup_outputs


def parse_js_handlers(js_path: Path) -> set[str]:
    text = js_path.read_text(encoding="utf-8")
    return set(re.findall(r"PioneerDDJ400\.([A-Za-z0-9_]+)\s*=\s*function", text))


def main() -> int:
    csv_path = Path(sys.argv[1]) if len(sys.argv) > 1 else DEFAULT_RB_CSV
    if not csv_path.exists():
        print(f"FAIL: Rekordbox CSV not found at {csv_path}", file=sys.stderr)
        return 1

    errors: list[str] = []

    # 1. Parse XML, CSV, and JS
    try:
        xml_inputs, dup_inputs, xml_outputs, dup_outputs = parse_xml(XML_PATH)
    except ET.ParseError as exc:
        print(f"FAIL: Malformed XML in {XML_PATH}: {exc}", file=sys.stderr)
        return 1

    active_csv_inputs, excluded_csv_inputs = parse_rb_csv(csv_path)
    js_handlers = parse_js_handlers(JS_PATH)

    # 2. Zero duplicate (status, midino) conflicts
    if dup_inputs:
        for (st, mi), first, second in dup_inputs:
            errors.append(
                f"Duplicate XML input (0x{st:02X}, 0x{mi:02X}): {first} vs {second}"
            )
    if dup_outputs:
        for (st, mi), first, second in dup_outputs:
            errors.append(
                f"Duplicate XML output (0x{st:02X}, 0x{mi:02X}): {first} vs {second}"
            )

    # 3. Verify every referenced PioneerDDJ400.* handler exists in JS and uses script-binding
    for (st, mi), entry in sorted(xml_inputs.items()):
        key = entry["key"]
        if key.startswith("PioneerDDJ400."):
            fn = key.split(".", 1)[1]
            if fn not in js_handlers:
                errors.append(
                    f"Missing JS handler {key} referenced by (0x{st:02X}, 0x{mi:02X})"
                )
            if "script-binding" not in entry["options"]:
                errors.append(
                    f"JS binding {key} at (0x{st:02X}, 0x{mi:02X}) missing <Script-Binding/> option"
                )

    # 4. Compare active CSV inputs against XML
    matched = []
    missing = []
    for item in active_csv_inputs:
        code = (item["status"], item["midino"])
        if code in xml_inputs:
            matched.append(item)
        else:
            missing.append(item)

    total_active = len(active_csv_inputs)
    coverage_pct = (100.0 * len(matched) / total_active) if total_active else 0.0

    unexpected_missing = [
        m for m in missing if (m["status"], m["midino"]) not in KNOWN_HARDWARE_UTILITY_EXCEPTIONS
    ]
    if coverage_pct < 99.0:
        errors.append(
            f"Input coverage {coverage_pct:.2f}% ({len(matched)}/{total_active}) is below 99.0% gate"
        )
    if unexpected_missing:
        for m in unexpected_missing:
            errors.append(
                f"Unmapped active CSV input L{m['line']} {m['name']} ({m['function']}) "
                f"0x{m['status']:02X} 0x{m['midino']:02X}"
            )

    # 5. Assert required Rekordbox 7 parity bindings & LEDs explicitly
    required_inputs = {
        (0xB6, 0x64): "PioneerDDJ400.waveformZoom",
        (0x96, 0x68): "MoveFocusBackward",
        (0x96, 0x7A): "PioneerDDJ400.toggleBrowseView",
        (0x96, 0x78): "MoveFocusForward",
        (0xB0, 0x26): "PioneerDDJ400.jogSearch",
        (0xB1, 0x26): "PioneerDDJ400.jogSearch",
        (0xB0, 0x05): "PioneerDDJ400.tempoSliderMSB",
        (0xB0, 0x25): "PioneerDDJ400.tempoSliderLSB",
        (0xB1, 0x05): "PioneerDDJ400.tempoSliderMSB",
        (0xB1, 0x25): "PioneerDDJ400.tempoSliderLSB",
        (0x90, 0x14): "PioneerDDJ400.fourBeatLoopLongPress",
        (0x91, 0x14): "PioneerDDJ400.fourBeatLoopLongPress",
        (0x90, 0x12): "PioneerDDJ400.cueLoopCallLeft",
        (0x91, 0x12): "PioneerDDJ400.cueLoopCallLeft",
        (0x90, 0x13): "PioneerDDJ400.cueLoopCallRight",
        (0x91, 0x13): "PioneerDDJ400.cueLoopCallRight",
        (0x90, 0x66): "PioneerDDJ400.faderStartPlay",
        (0x91, 0x66): "PioneerDDJ400.faderStartPlay",
        (0x90, 0x52): "PioneerDDJ400.faderStartCue",
        (0x91, 0x52): "PioneerDDJ400.faderStartCue",
        (0x94, 0x66): "PioneerDDJ400.beatFxAutoBeat",
        (0x94, 0x6B): "PioneerDDJ400.beatFxTapBeat",
    }
    for st in (0x97, 0x98, 0x99, 0x9A):
        for n in range(8):
            required_inputs[(st, 0x40 + n)] = "PioneerDDJ400.keyboardPad"
            required_inputs[(st, 0x50 + n)] = "PioneerDDJ400.padFx2"

    for code, expected_key in sorted(required_inputs.items()):
        actual = xml_inputs.get(code)
        if not actual or actual["key"] != expected_key:
            errors.append(
                f"Required binding (0x{code[0]:02X}, 0x{code[1]:02X}) expected key "
                f"'{expected_key}', got {actual}"
            )

    required_outputs = {
        (0x90, 0x17): ("[Channel1]", "cdj_jog_vinyl_mode"),
        (0x91, 0x17): ("[Channel2]", "cdj_jog_vinyl_mode"),
        (0x90, 0x48): ("[Channel1]", "cue_indicator"),
        (0x91, 0x48): ("[Channel2]", "cue_indicator"),
    }
    for code, (exp_group, exp_key) in sorted(required_outputs.items()):
        actual = xml_outputs.get(code)
        if not actual or actual["group"] != exp_group or actual["key"] != exp_key:
            errors.append(
                f"Required output LED (0x{code[0]:02X}, 0x{code[1]:02X}) expected "
                f"({exp_group}, {exp_key}), got {actual}"
            )

    # 6. Summary report
    perf_total = total_active - len(KNOWN_HARDWARE_UTILITY_EXCEPTIONS)
    perf_matched = sum(
        1
        for m in matched
        if (m["status"], m["midino"]) not in KNOWN_HARDWARE_UTILITY_EXCEPTIONS
    )
    print(f"Rekordbox CSV: {csv_path}")
    print(f"Mixxx XML:     {XML_PATH} (well-formed, {len(xml_inputs)} inputs, {len(xml_outputs)} outputs)")
    print(f"JS Script:     {JS_PATH} ({len(js_handlers)} PioneerDDJ400 handlers)")
    print(f"Active CSV input bindings:      {len(matched)}/{total_active} ({coverage_pct:.2f}%)")
    print(f"Performance/control inputs:     {perf_matched}/{perf_total} ({100.0*perf_matched/perf_total:.2f}%)")
    print(f"Excluded CSV rows (unused/N/A): {len(excluded_csv_inputs)}")
    print(f"Duplicate XML inputs/outputs:   {len(dup_inputs)} / {len(dup_outputs)}")
    if missing:
        print("Documented hardware-utility exceptions:")
        for m in missing:
            code = (m["status"], m["midino"])
            note = KNOWN_HARDWARE_UTILITY_EXCEPTIONS.get(code, "UNEXPECTED")
            print(f"  - 0x{m['status']:02X} 0x{m['midino']:02X} {m['name']}: {note}")

    if errors:
        print("\nFAILURES:", file=sys.stderr)
        for err in errors:
            print(f"  * {err}", file=sys.stderr)
        return 1

    print("\nPASS: DDJ-400 Rekordbox 7 CSV parity gate (>= 99.0% input coverage, 0 conflicts, all JS handlers verified)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
