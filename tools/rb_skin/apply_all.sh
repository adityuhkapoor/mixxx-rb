#!/bin/zsh
# Build, verify and atomically deploy the versioned Rekordbox fork.
set -euo pipefail
ROOT=${0:A:h:h:h}
C="$HOME/Library/Containers/org.mixxx.mixxx/Data/Library/Application Support/Mixxx"
INSTALL=0
LAUNCH=1
while (( $# )); do
  case "$1" in
    --install) INSTALL=1 ;;
    --no-launch) LAUNCH=0 ;;
    *) print -u2 "Unknown option: $1"; exit 2 ;;
  esac
  shift
done
osascript -e 'tell application "/Applications/Mixxx.app" to quit' 2>/dev/null || true
for i in {1..20}; do
  pgrep -x Mixxx >/dev/null || break
  sleep 0.5
done
if pgrep -x Mixxx >/dev/null; then
  print -u2 'Mixxx did not exit within 10 seconds. Close it before applying settings.'
  exit 1
fi
if (( INSTALL )); then
  export MIXXX_VCPKG_ROOT="$ROOT/buildenv/mixxx-deps-2.5-arm64-osx-min1100-release-40c29ff"
  export VCPKG_TARGET_TRIPLET=arm64-osx-min1100-release
  export CCACHE_DIR="$ROOT/.ccache" CCACHE_MAXSIZE=5G
  cmake --build "$ROOT/build" --parallel 12
  cmake --install "$ROOT/build" --prefix "$ROOT/build/install"
  APP="$ROOT/build/install/Mixxx.app"
  mkdir -p "$APP/Contents/Resources/tools"
  cp "$ROOT/tools/rb-tidal-sync.py" "$APP/Contents/Resources/tools/"
  chmod +x "$APP/Contents/Resources/tools/rb-tidal-sync.py"
  SIGN_ID=$(security find-identity -v -p codesigning 2>/dev/null | awk '/Apple Development:/{print $2; exit}')
  codesign --force --deep --sign "${SIGN_ID:--}" "$APP"
  codesign --verify --deep --strict "$APP"
  [[ ! -e /Applications/Mixxx.app.new && ! -e /Applications/Mixxx.app.prev ]] || {
    print -u2 'Stale .new or .prev app exists; inspect it before retrying.'; exit 1
  }
  ditto "$APP" /Applications/Mixxx.app.new
  codesign --verify --deep --strict /Applications/Mixxx.app.new
  /Applications/Mixxx.app.new/Contents/MacOS/Mixxx --version
  [[ ! -e /Applications/Mixxx.app ]] || mv /Applications/Mixxx.app /Applications/Mixxx.app.prev
  if ! mv /Applications/Mixxx.app.new /Applications/Mixxx.app; then
    [[ ! -e /Applications/Mixxx.app.prev ]] || mv /Applications/Mixxx.app.prev /Applications/Mixxx.app
    exit 1
  fi
  rm -rf /Applications/Mixxx.app.prev
fi
mkdir -p "$C/skins/Rekordbox7" "$C/skins/LateNightRB" "$C/controllers" "$C/tools"
cp "$ROOT/tools/rb-tidal-sync.py" "$C/tools/rb-tidal-sync.py"
chmod +x "$C/tools/rb-tidal-sync.py"
if [[ ! -e "$C/tidal-sync.json" ]]; then
  print -r -- '{"enabled":true,"mode":"mock","poll_interval_sec":20,"playlist_prefix":"TIDAL: ","fetch_mode":"local_then_placeholder","queue_autodj":false,"playlists":[]}' > "$C/tidal-sync.json"
fi
rsync -a --delete "$ROOT/res/skins/Rekordbox7/" "$C/skins/Rekordbox7/"
rsync -a --delete "$ROOT/res/skins/LateNightRB/" "$C/skins/LateNightRB/"
cp "$ROOT/res/controllers/Pioneer-DDJ-400-RB.midi.xml" "$ROOT/res/controllers/Pioneer-DDJ-400-RB-script.js" "$C/controllers/"
python3 "$ROOT/tools/rb-apply-config.py"
# Apply Rekordbox7 skin parity defaults: 2-deck horizontal without center mixer by default
# (1-click toggleable via MIXER), authentic 3-band amber-gold dominant waveform gains,
# tight 17pt browser row pitch (~20-23px rendered), and BPMDetectionEnabled=0 to protect Beat This! BPMs.
python3 - "$C/mixxx.cfg" <<'PY'
from pathlib import Path
import re, sys

cfg = Path(sys.argv[1])
if cfg.exists():
    OVERRIDES = {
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
        "[Skin]": {
            "show_mixer": "0",
            "rb_show_beatfx": "0",
        },
        "[BPM]": {
            "BPMDetectionEnabled": "0",
        },
        "[Waveform]": {
            "WaveformType": "25",
            "WaveformOverviewType": "0",
            "VisualGain_0": "1.05",
            "VisualGain_1": "0.65",
            "VisualGain_2": "1.75",
            "VisualGain_3": "0.22",
            "beatGridAlpha": "55",
        },
        "[Library]": {
            "RowHeight": "17",
            "Font": "Arial,11,-1,5,400,0,0,0,0,0,0,0,0,0,0,1",
        },
        "[Master]": {
            "headDelay": "0",
            "headSplit": "0",
            "mono_mixdown": "0",
        },
        "[EffectRack1_EffectUnit1]": {
            "focused_effect": "1",
        },
        "[Mixer Profile]": {
            "EQsOnly": "1",
            "EnableEQs": "1",
            "EqAutoReset": "0",
            "GainAutoReset": "0",
            "HiEQFrequencyPrecise": "2500.000000",
            "LoEQFrequencyPrecise": "250.000000",
            "SingleEQEffect": "1",
            "xFaderCurve": "1",
            "xFaderMode": "0",
            "xFaderReverse": "0",
        },
    }
    sections, order, cur = {}, [], None
    for line in cfg.read_text().splitlines():
        if re.match(r"^\[.*\]$", line):
            cur = line
            order.append(cur)
            sections.setdefault(cur, [])
        elif cur is not None and line.strip():
            sections[cur].append(line)
    for sec, kv in OVERRIDES.items():
        if sec not in sections:
            order.append(sec)
            sections[sec] = []
        lines = [l for l in sections[sec] if l.split(" ", 1)[0] not in kv]
        lines += [f"{k} {v}" for k, v in kv.items()]
        sections[sec] = sorted(lines)
    cfg.write_text("\n".join(f"{s}\n" + "\n".join(sections[s]) + "\n" for s in order))
    print("applied Rekordbox7 parity overrides to", cfg)
PY
python3 "$ROOT/tools/rb_skin/rb_library_columns.py"
SYNC_BPM_SCRIPT="${AI_COPILOT_ROOT:-$ROOT/../ai-copilot-rs}/sync_bpm_to_mixxx.py"
if [[ -f "$SYNC_BPM_SCRIPT" ]]; then
  python3 "$SYNC_BPM_SCRIPT" || print -u2 "Warning: sync_bpm_to_mixxx.py exited non-zero"
fi
# Keep one latest timestamped legacy backup of each type, rather than dozens.
python3 - "$C" "$ROOT" <<'PY'
from pathlib import Path
import sys
import re
import xml.etree.ElementTree as ET
c = Path(sys.argv[1])
for pattern in ['mixxx.cfg.before_rbparity-*', 'mixxxdb.sqlite.before_rbcolumns-*']:
    backups = sorted(c.glob(pattern), key=lambda p: p.stat().st_mtime, reverse=True)
    for old in backups[1:]:
        old.unlink()
# loaded_effect is 1-indexed into this explicit curated list. next/prev wrap it.
# Order: 1=Echo, 2=Flanger, 3=Phaser, 4=Tremolo (Trans), 5=Reverb (Rekordbox DDJ-400 parity).
p = c / 'effects.xml'
t = ET.parse(p)
root = t.getroot()

# Pre-load EffectUnit1 Effect 1 with Echo (1 beat, quantized, -3 dB feedback/send)
# while keeping slots 2..4 empty for single-slot Rekordbox Beat FX parity.
rack = root.find('Rack')
if rack is None:
    rack = ET.SubElement(root, 'Rack')
chains = rack.find('Chains')
if chains is None:
    chains = ET.SubElement(rack, 'Chains')
chain_list = chains.findall('EffectChain')
if not chain_list:
    unit1 = ET.SubElement(chains, 'EffectChain')
else:
    unit1 = chain_list[0]
for tag, val in [('Name', ''), ('MixMode', 'DRY/WET'), ('SuperParameterValue', '0.5')]:
    el = unit1.find(tag)
    if el is None:
        el = ET.SubElement(unit1, tag)
    el.text = val
effects_el = unit1.find('Effects')
if effects_el is None:
    effects_el = ET.SubElement(unit1, 'Effects')
effects_el.clear()
echo_el = ET.SubElement(effects_el, 'Effect')
ET.SubElement(echo_el, 'MetaParameterValue').text = '0.707946'
ET.SubElement(echo_el, 'Id').text = 'org.mixxx.effects.echo'
ET.SubElement(echo_el, 'BackendType').text = 'Built-In'
params_el = ET.SubElement(echo_el, 'Parameters')
for pid, pval, plink in [
    ('delay_time', '1', 'NONE'),
    ('feedback_amount', '0.707946', 'NONE'),
    ('pingpong_amount', '0', 'NONE'),
    ('send_amount', '0.707946', 'LINKED'),
    ('quantize', '1', 'NONE'),
    ('triplet', '0', 'NONE'),
]:
    pe = ET.SubElement(params_el, 'Parameter')
    ET.SubElement(pe, 'Id').text = pid
    ET.SubElement(pe, 'Value').text = pval
    ET.SubElement(pe, 'LinkType').text = plink
    ET.SubElement(pe, 'LinkInversion').text = '0'
    ET.SubElement(pe, 'Hidden').text = '0'
for _ in range(3):
    ET.SubElement(effects_el, 'Effect')

v = root.find('VisibleEffects')
if v is None:
    v = ET.SubElement(root, 'VisibleEffects')
# Mixxx prepends any built-in absent from BOTH lists. Explicitly hide
# every non-curated built-in (including QStringLiteral IDs) while preserving
# non-Built-In BackendType entries so loaded_effect indices remain deterministic.
h = root.find('HiddenEffects')
if h is None:
    h = ET.SubElement(root, 'HiddenEffects')
known = {}
for elem in list(v) + list(h):
    eid = elem.findtext('Id')
    btype = elem.findtext('BackendType') or 'Built-In'
    if eid:
        known[eid] = btype
for source in (Path(sys.argv[2]) / 'src/effects/backends/builtin').glob('*.cpp'):
    for eid in re.findall(r'return\s+(?:QStringLiteral\()?"(org\.mixxx\.effects\.[^"]+)"', source.read_text()):
        known[eid] = 'Built-In'
curated_order = ['org.mixxx.effects.' + n for n in ['echo', 'flanger', 'phaser', 'tremolo', 'reverb']]
curated_set = set(curated_order)
h.clear()
for effect_id in sorted(x for x in known if x and x not in curated_set):
    e = ET.SubElement(h, 'Effect')
    ET.SubElement(e, 'Id').text = effect_id
    ET.SubElement(e, 'BackendType').text = known[effect_id]
v.clear()
for effect_id in curated_order:
    e = ET.SubElement(v, 'Effect')
    ET.SubElement(e, 'Id').text = effect_id
    ET.SubElement(e, 'BackendType').text = 'Built-In'
ET.indent(t)
t.write(p, encoding='utf-8', xml_declaration=True)

# Preserve Rekordbox 7 / Pioneer DJM-450 Isolator EQ (LR8) & Sound Color FX Filter on all decks.
eq_el = root.find('EqualizerEffects')
if eq_el is None:
    eq_el = ET.SubElement(root, 'EqualizerEffects')
eq_el.clear()
for ch in ['[Channel1]', '[Channel2]', '[Channel3]', '[Channel4]']:
    id_el = ET.SubElement(eq_el, 'Id', group=ch)
    id_el.text = 'org.mixxx.effects.linkwitzrileyeq Built-In'

qe_el = root.find('QuickEffectChains')
if qe_el is None:
    qe_el = ET.SubElement(root, 'QuickEffectChains')
qe_el.clear()
for ch in ['[Channel1]', '[Channel2]', '[Channel3]', '[Channel4]']:
    name_el = ET.SubElement(qe_el, 'ChainPresetName', group=ch)
    name_el.text = 'Filter'

ET.indent(t)
t.write(p, encoding='utf-8', xml_declaration=True)

# Sync saved Sound Color FX Filter preset XMLs to DJM-450 sweep (30 Hz..18 kHz, warm Q=1.15).
for rel in ['effects/chains/Filter.xml', 'effects/defaults/org-mixxx-effects-filter.xml']:
    fp = c / rel
    if not fp.exists():
        continue
    ft = ET.parse(fp)
    for param in ft.findall('.//Parameter'):
        pid = param.findtext('Id')
        val_el = param.find('Value')
        if val_el is None:
            continue
        if pid == 'lpf':
            val_el.text = '18000'
        elif pid == 'q':
            val_el.text = '1.15'
        elif pid == 'hpf':
            val_el.text = '30'
    ET.indent(ft)
    ft.write(fp, encoding='utf-8', xml_declaration=True)
PY
if (( LAUNCH )); then
  open -a /Applications/Mixxx.app
fi
