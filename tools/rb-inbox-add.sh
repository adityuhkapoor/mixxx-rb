#!/usr/bin/env bash
set -euo pipefail

if [ "$#" -lt 2 ]; then
    echo "Usage: $0 \"Playlist Name\" PATH..." >&2
    exit 1
fi

inbox="$HOME/Library/Containers/org.mixxx.mixxx/Data/Library/Application Support/Mixxx/rb-inbox"

if [ ! -d "$inbox" ]; then
    echo "Error: inbox folder does not exist: $inbox" >&2
    exit 1
fi

playlist="$1"
shift

tmp="$inbox/$(date +%s%N)-$$.json.tmp"

python3 - "$playlist" "$tmp" "$@" <<'PY'
import json
import sys

playlist = sys.argv[1]
output = sys.argv[2]
files = sys.argv[3:]

payload = json.dumps({"cmd": "add_to_playlist", "playlist": playlist, "files": files})
with open(output, "w", encoding="utf-8") as f:
    f.write(payload)
PY

final="${tmp%.tmp}"
mv "$tmp" "$final"
echo "$final"
