#!/usr/bin/env python3
"""Deprecated legacy entry point.

Self-graded XML/QSS Layers 1-2 have been ripped out: reading our own XML can
never verify visual UI parity.

Use:
  - tools/rb_skin/ui_parity_gate.py  (pure rendered-pixel differential gate vs locked RB7 PNG)
  - tools/rb_skin/xml_lint.py        (static XML well-formedness & ConfigKey syntax linter)
"""
from __future__ import annotations

import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent


def main() -> int:
    if "--lint" in sys.argv:
        return subprocess.call([sys.executable, str(HERE / "xml_lint.py")])
    print(
        "NOTE: parity_gate.py is deprecated (self-graded XML checks removed).\n"
        "Forwarding to tools/rb_skin/ui_parity_gate.py ...",
        file=sys.stderr,
    )
    args = sys.argv[1:] if len(sys.argv) > 1 else ["--self-test"]
    return subprocess.call([sys.executable, str(HERE / "ui_parity_gate.py"), *args])


if __name__ == "__main__":
    sys.exit(main())
