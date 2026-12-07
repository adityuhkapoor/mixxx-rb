#!/bin/zsh
# Switch Mixxx to the Serato Vertical view via the live control bridge, capture the
# Mixxx window (looked up by owner name, so window IDs that change after a hot-reload
# are handled), then restore RB7 horizontal (or SERATO_RESTORE_LAYOUT). Never restarts Mixxx.
#   serato_capture.sh <out.png> [--keep]   (--keep leaves Mixxx in Serato view)
set -euo pipefail
OUT=${1:?usage: serato_capture.sh out.png [--keep]}
KEEP=${2:-}
API=http://127.0.0.1:8795
HERE=${0:A:h}
LISTER="$HERE/.winlist"
if [[ ! -x "$LISTER" ]]; then
  cat > "$LISTER.swift" <<'SW'
import CoreGraphics
let l = CGWindowListCopyWindowInfo([.optionOnScreenOnly], kCGNullWindowID) as! [[String: Any]]
for w in l where (w["kCGWindowOwnerName"] as? String) == CommandLine.arguments[1] && (w["kCGWindowLayer"] as? Int) == 0 {
  let b = w["kCGWindowBounds"] as! [String: Any]
  if (b["Height"] as? Double ?? 0) > 200 { print(w["kCGWindowNumber"]!); break }
}
SW
  swiftc -O "$LISTER.swift" -o "$LISTER" && rm -f "$LISTER.swift"
fi
set_layout() { curl -s -m3 -X POST "$API/control" -d "{\"controls\":[{\"group\":\"[Skin]\",\"key\":\"rb_ui_layout\",\"value\":$1}]}" >/dev/null; }
set_layout 1
sleep 1.2
WID=$("$LISTER" Mixxx)
screencapture -l "$WID" -o -x "$OUT"
echo "captured window $WID -> $OUT"
if [[ "$KEEP" != "--keep" ]]; then
  # The bridge's /state does not expose [Skin],rb_ui_layout, so the previous value can't be read
  # back. Default restore is 0 (RB7 horizontal: the manifest default, which every --skin reload
  # also falls back to). Override with SERATO_RESTORE_LAYOUT=1.
  restore=${SERATO_RESTORE_LAYOUT:-0}
  set_layout "$restore"
  echo "restored [Skin],rb_ui_layout=$restore"
fi
