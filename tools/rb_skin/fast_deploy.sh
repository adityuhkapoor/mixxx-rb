#!/bin/zsh
# Fast Zero-Downtime Deploy & Live Hot-Reload for Mixxx + Rekordbox7 Skin
#
# Modes:
#   --qss       Sync style.qss and trigger instant live QSS hot-reload (<0.1s, ZERO audio dropout)
#   --skin      Sync full Rekordbox7 skin XML/icons/QSS and trigger live rebootMixxxView (<0.6s, ZERO audio dropout)
#   --cpp       Incremental ninja build of `mixxx` target only + atomic binary copy & codesign (~10s, skips full .app bundle)
#   --symlink   One-time setup: symlink user Rekordbox7 skin dir directly to repo res/skins/Rekordbox7
#
# Extra flags:
#   --no-trigger  Sync files without writing /tmp/mixxx_hot_reload.cmd
#   --dev-sign    With --cpp, sign with Apple Development identity instead of ad-hoc `-`
#   --restart     With --cpp, cleanly quit and relaunch /Applications/Mixxx.app after installing binary

set -euo pipefail

ROOT=${0:A:h:h:h}
SKIN_SRC="$ROOT/res/skins/Rekordbox7"
USER_SKIN_DST="$HOME/Library/Containers/org.mixxx.mixxx/Data/Library/Application Support/Mixxx/skins/Rekordbox7"
APP_BUNDLE="/Applications/Mixxx.app"
APP_SKIN_DST="$APP_BUNDLE/Contents/Resources/skins/Rekordbox7"
CMD_FILE="/tmp/mixxx_hot_reload.cmd"
STATUS_FILE="/tmp/mixxx_hot_reload.status"

MODE=""
TRIGGER=1
DEV_SIGN=1
RESTART=0

usage() {
  cat <<'EOF'
Usage: fast_deploy.sh (--qss | --skin | --cpp | --symlink) [--no-trigger] [--dev-sign] [--restart]

  --qss        Sync style.qss and live-reload QSS in running Mixxx (<50ms, zero audio dropout)
  --skin       Sync full Rekordbox7 skin (XML+icons+QSS) and live-reload UI (~0.5s, zero audio dropout)
  --cpp        Incremental build of Mixxx binary only + atomic copy & codesign into /Applications/Mixxx.app
  --symlink    Symlink user Rekordbox7 skin folder to repo res/skins/Rekordbox7 for instant Cmd+S reload
EOF
}

while (( $# )); do
  case "$1" in
    --qss) MODE="qss" ;;
    --skin) MODE="skin" ;;
    --cpp) MODE="cpp" ;;
    --symlink) MODE="symlink" ;;
    --no-trigger) TRIGGER=0 ;;
    --dev-sign) DEV_SIGN=1 ;;
    --restart) RESTART=1 ;;
    -h|--help) usage; exit 0 ;;
    *) print -u2 "Unknown option: $1"; usage >&2; exit 2 ;;
  esac
  shift
done

if [[ -z "$MODE" ]]; then
  usage >&2
  exit 2
fi

now_ms() {
  python3 -c 'import time; print(int(time.time() * 1000))'
}

status_ts() {
  python3 - "$STATUS_FILE" <<'PY' 2>/dev/null || echo 0
import json, sys, pathlib
p = pathlib.Path(sys.argv[1])
if not p.exists():
    print(0)
else:
    try:
        print(int(json.loads(p.read_text()).get("timestamp_ms", 0)))
    except Exception:
        print(0)
PY
}

trigger_hot_reload() {
  local cmd="$1"
  local timeout_ms="$2"

  if (( ! TRIGGER )); then
    print "[fast_deploy] --no-trigger set; skipping hot-reload signal."
    return 0
  fi

  if ! pgrep -x Mixxx >/dev/null 2>&1; then
    print "[fast_deploy] Mixxx is not running; files synced (hot-reload skipped)."
    return 0
  fi

  local prev_ts
  prev_ts=$(status_ts)
  local t_trig
  t_trig=$(now_ms)

  # Atomic write so Mixxx never reads a partial command file.
  printf '%s %s\n' "$cmd" "$t_trig" > "${CMD_FILE}.tmp"
  mv -f "${CMD_FILE}.tmp" "$CMD_FILE"

  local waited=0
  local cur_ts=0
  while (( waited < timeout_ms )); do
    cur_ts=$(status_ts)
    if (( cur_ts > prev_ts )); then
      local t_done
      t_done=$(now_ms)
      local roundtrip=$(( t_done - t_trig ))
      python3 - "$STATUS_FILE" "$roundtrip" <<'PY'
import json, sys, pathlib
st = json.loads(pathlib.Path(sys.argv[1]).read_text())
rt = int(sys.argv[2])
print(f"[fast_deploy] LIVE HOT-RELOAD OK: mode={st.get('mode')} mixxx_ms={st.get('elapsed_ms')}ms roundtrip={rt}ms skin={st.get('detail')}")
PY
      return 0
    fi
    sleep 0.02
    waited=$(( waited + 20 ))
  done

  print -u2 "[fast_deploy] Triggered '$cmd' -> $CMD_FILE (no status ack within ${timeout_ms}ms — running Mixxx binary may predate hot-reload; deploy once with --cpp --restart)."
  return 0
}

is_same_dir() {
  local a="$1" b="$2"
  [[ -e "$a" && -e "$b" ]] && [[ "${a:A}" == "${b:A}" ]]
}

case "$MODE" in
  symlink)
    mkdir -p "${USER_SKIN_DST:h}"
    if [[ -L "$USER_SKIN_DST" ]]; then
      rm -f "$USER_SKIN_DST"
    elif [[ -d "$USER_SKIN_DST" ]]; then
      local backup="${USER_SKIN_DST}.bak.$(date +%Y%m%d_%H%M%S)"
      mv "$USER_SKIN_DST" "$backup"
      print "[fast_deploy] Backed up existing user skin dir -> $backup"
    fi
    ln -s "$SKIN_SRC" "$USER_SKIN_DST"
    print "[fast_deploy] Symlinked $USER_SKIN_DST -> $SKIN_SRC"
    print "[fast_deploy] Any edit to $SKIN_SRC/style.qss now auto-reloads live in Mixxx!"
    ;;

  qss)
    t0=$(now_ms)
    if ! is_same_dir "$SKIN_SRC" "$USER_SKIN_DST"; then
      mkdir -p "$USER_SKIN_DST"
      cp -f "$SKIN_SRC/style.qss" "$USER_SKIN_DST/style.qss"
    fi
    if [[ -d "$APP_SKIN_DST" ]] && ! is_same_dir "$SKIN_SRC" "$APP_SKIN_DST"; then
      cp -f "$SKIN_SRC/style.qss" "$APP_SKIN_DST/style.qss"
    fi
    t1=$(now_ms)
    print "[fast_deploy] Synced style.qss in $(( t1 - t0 ))ms"
    trigger_hot_reload "qss" 1500
    ;;

  skin)
    t0=$(now_ms)
    if ! is_same_dir "$SKIN_SRC" "$USER_SKIN_DST"; then
      mkdir -p "$USER_SKIN_DST"
      rsync -a --delete "$SKIN_SRC/" "$USER_SKIN_DST/"
    fi
    if [[ -d "$APP_BUNDLE/Contents/Resources/skins" ]] && ! is_same_dir "$SKIN_SRC" "$APP_SKIN_DST"; then
      mkdir -p "$APP_SKIN_DST"
      rsync -a --delete "$SKIN_SRC/" "$APP_SKIN_DST/"
    fi
    t1=$(now_ms)
    print "[fast_deploy] Synced Rekordbox7 skin in $(( t1 - t0 ))ms"
    trigger_hot_reload "skin" 3500
    ;;

  cpp)
    export MIXXX_VCPKG_ROOT="$ROOT/buildenv/mixxx-deps-2.5-arm64-osx-min1100-release-40c29ff"
    export VCPKG_TARGET_TRIPLET=arm64-osx-min1100-release
    export CCACHE_DIR="$ROOT/.ccache" CCACHE_MAXSIZE=5G

    t_build0=$(now_ms)
    cmake --build "$ROOT/build" --target mixxx --parallel 12
    t_build1=$(now_ms)

    SRC_BIN="$ROOT/build/Mixxx.app/Contents/MacOS/Mixxx"
    DST_BIN="$APP_BUNDLE/Contents/MacOS/Mixxx"
    TMP_BIN="$APP_BUNDLE/Contents/MacOS/Mixxx.new.$$"

    if [[ ! -x "$SRC_BIN" ]]; then
      print -u2 "[fast_deploy] Built binary missing: $SRC_BIN"
      exit 1
    fi
    if [[ ! -d "$APP_BUNDLE/Contents/MacOS" ]]; then
      print -u2 "[fast_deploy] Target app bundle missing: $APP_BUNDLE (run full apply_all.sh --install once first)"
      exit 1
    fi

    t_copy0=$(now_ms)
    cp -f "$SRC_BIN" "$TMP_BIN"
    SIGN_ID="-"
    if (( DEV_SIGN )); then
      FOUND_ID=$(security find-identity -v -p codesigning 2>/dev/null | awk '/Apple Development:/{print $2; exit}')
      [[ -n "$FOUND_ID" ]] && SIGN_ID="$FOUND_ID"
    fi
    codesign --force --sign "$SIGN_ID" -i org.mixxx.mixxx "$TMP_BIN" 2>&1
    # Atomic swap preserves running process's old inode (no crash mid-mix!).
    mv -f "$TMP_BIN" "$DST_BIN"
    t_copy1=$(now_ms)

    build_ms=$(( t_build1 - t_build0 ))
    install_ms=$(( t_copy1 - t_copy0 ))
    total_ms=$(( t_copy1 - t_build0 ))
    print "[fast_deploy] C++ incremental deploy DONE: build=${build_ms}ms copy+codesign=${install_ms}ms total=${total_ms}ms (sign=${SIGN_ID})"

    if (( RESTART )); then
      print "[fast_deploy] --restart requested: relaunching Mixxx..."
      osascript -e 'tell application "/Applications/Mixxx.app" to quit' 2>/dev/null || true
      for i in {1..20}; do
        pgrep -x Mixxx >/dev/null || break
        sleep 0.25
      done
      open -a "$APP_BUNDLE" --args --settings-path "$HOME/Library/Containers/org.mixxx.mixxx/Data/Library/Application Support/Mixxx"
    elif pgrep -x Mixxx >/dev/null 2>&1; then
      print "[fast_deploy] Mixxx is still playing uninterrupted. New binary takes effect on next Mixxx restart (or pass --restart)."
    fi
    ;;
esac
