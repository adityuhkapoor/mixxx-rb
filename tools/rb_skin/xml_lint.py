#!/usr/bin/env python3
"""Lightweight XML well-formedness & ConfigKey syntax linter for Rekordbox7 skin.

NOTE: This is strictly a static XML/syntax linter (NOT a UI parity gate).
For visual UI parity verification, run tools/rb_skin/ui_parity_gate.py.
"""
from __future__ import annotations

import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

SKIN_DIR = Path(__file__).resolve().parents[2] / "res/skins/Rekordbox7"
CONFIGKEY_RE = re.compile(r"^\[.+\],[A-Za-z0-9_.\[\]]+$")


def main() -> int:
    xml_files = sorted(SKIN_DIR.glob("*.xml"))
    if not xml_files:
        print(f"ERROR: no XML files found in {SKIN_DIR}")
        return 1

    errors: list[str] = []
    key_count = 0
    for path in xml_files:
        try:
            root = ET.parse(path).getroot()
        except ET.ParseError as exc:
            errors.append(f"{path.name}: XML parse error: {exc}")
            continue

        # Validate ConfigKey elements and attribute config_key values
        for elem in root.iter("ConfigKey"):
            val = (elem.text or "").strip()
            key_count += 1
            if not CONFIGKEY_RE.match(val):
                errors.append(f"{path.name}: invalid ConfigKey '{val}'")
        for elem in root.iter("attribute"):
            ck = elem.attrib.get("config_key", "")
            if ck:
                key_count += 1
                if not CONFIGKEY_RE.match(ck):
                    errors.append(f"{path.name}: invalid manifest config_key '{ck}'")
        for elem in root.iter("Template"):
            src = elem.attrib.get("src", "")
            if src.startswith("skin:"):
                target = SKIN_DIR / src.removeprefix("skin:")
                if not target.exists():
                    errors.append(f"{path.name}: missing template '{src}'")
        for tag in ("PathBack", "PathVu", "PathStatusLight", "Knob", "BackPath", "Slider", "Handle", "Unpressed", "Pressed"):
            for elem in root.iter(tag):
                rel = (elem.text or "").strip()
                if rel and not rel.startswith("skin:"):
                    if not (SKIN_DIR / rel).exists():
                        errors.append(f"{path.name}: missing asset '{rel}' in <{tag}>")

    if errors:
        for err in errors:
            print(f"[FAIL] {err}")
        return 1

    print(f"[PASS] xml_lint: {len(xml_files)} XML files parsed cleanly, {key_count} ConfigKeys & all templates/assets valid.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
