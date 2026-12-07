#!/usr/bin/env python3
"""Automated Rekordbox 7 Library Browser, Instant Search, Harmonic Key Highlighting,
Played-Track Indicator & Column Layout Parity Gate.

Verifies:
  1. Harmonic key highlighting rules (exact 24x24 Camelot/OpenKey wheel: same key,
     +/-1 Camelot step with 12<->1 wraparound, and relative major/minor A<->B),
     bright Rekordbox 7 green (#2FD96B), numeric KEY_ID resolution, live Master/
     playing/volume/crossfader updates in WTrackTableView & DefaultDelegate, and
     key notation + 1-decimal BPM precision.
  2. Instant search debounce latency (<= 200ms gate, Rekordbox <= 150ms) across
     WSearchLineEdit, mixxx.cfg, and rb-apply-config.py, plus per-session played-
     track visual tracking across BaseTrackTableModel, BaseSqlTableModel,
     SetlogFeature, TrackDAO, and Rekordbox7/style.qss.
  3. rb_library_columns.py Rekordbox 7 12-column order, non-clipped header widths,
     safe importability, protobuf round-trip integrity, and clean viewport fit on
     both 1440px and 1512px MacBook displays.
  4. Mixxx library DB (mixxxdb.sqlite) read-only sanity, PRAGMA quick_check,
     playlist/track referential integrity, valid key_id domain, and persisted
     header_state_pb column order & viewport fit.
"""

from __future__ import annotations

import base64
import importlib.util
import re
import sqlite3
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MIXXX_DATA = Path.home() / "Library/Containers/org.mixxx.mixxx/Data/Library/Application Support/Mixxx"
MIXXX_CFG = MIXXX_DATA / "mixxx.cfg"
MIXXX_DB = MIXXX_DATA / "mixxxdb.sqlite"

TRACK_TABLE_VIEW_H = ROOT / "src/widget/wtracktableview.h"
TRACK_TABLE_VIEW_CPP = ROOT / "src/widget/wtracktableview.cpp"
DEFAULT_DELEGATE_CPP = ROOT / "src/library/tabledelegates/defaultdelegate.cpp"
SEARCH_LINE_EDIT_H = ROOT / "src/widget/wsearchlineedit.h"
BASE_TRACK_MODEL_H = ROOT / "src/library/basetracktablemodel.h"
BASE_TRACK_MODEL_CPP = ROOT / "src/library/basetracktablemodel.cpp"
BASE_SQL_MODEL_CPP = ROOT / "src/library/basesqltablemodel.cpp"
SETLOG_FEATURE_CPP = ROOT / "src/library/trackset/setlogfeature.cpp"
TRACK_DAO_CPP = ROOT / "src/library/dao/trackdao.cpp"
KEY_UTILS_CPP = ROOT / "src/track/keyutils.cpp"
SKIN_LIBRARY_XML = ROOT / "res/skins/Rekordbox7/library.xml"
SKIN_STYLE_QSS = ROOT / "res/skins/Rekordbox7/style.qss"
RB_COLUMNS_PY = ROOT / "tools/rb_skin/rb_library_columns.py"
RB_APPLY_CONFIG_PY = ROOT / "tools/rb-apply-config.py"

EXPECTED_RB7_COLUMNS = [
    "position",
    "preview",
    "coverart",
    "title",
    "artist",
    "album",
    "genre",
    "bpm",
    "key",
    "rating",
    "duration",
    "grouping",
]

# Minimum non-clipped header/cell widths (10pt Arial + 10px padding + sort arrow)
MIN_COLUMN_WIDTHS = {
    "position": 32,   # "#"
    "preview": 96,    # "Preview" + mini waveform/play button
    "coverart": 70,   # "Cover Art" (unclipped)
    "title": 200,     # "Title"
    "artist": 150,    # "Artist"
    "album": 120,     # "Album"
    "genre": 85,      # "Genre"
    "bpm": 68,        # "BPM" + lock icon + 128.0
    "key": 48,        # "Key" + green harmonic badge
    "rating": 80,     # "Rating" + 5 stars
    "duration": 66,   # "Duration" (unclipped)
    "grouping": 80,   # "Grouping"
}

# Mixxx ChromaticKey enum (1..24) -> (openKeyNumber 1..12, isMajor, camelotLabel)
CHROMATIC_KEYS: dict[int, tuple[int, bool, str]] = {
    1:  (1,  True,  "8B"),   # C_MAJOR
    2:  (8,  True,  "3B"),   # D_FLAT_MAJOR
    3:  (3,  True,  "10B"),  # D_MAJOR
    4:  (10, True,  "5B"),   # E_FLAT_MAJOR
    5:  (5,  True,  "12B"),  # E_MAJOR
    6:  (12, True,  "7B"),   # F_MAJOR
    7:  (7,  True,  "2B"),   # F_SHARP_MAJOR
    8:  (2,  True,  "9B"),   # G_MAJOR
    9:  (9,  True,  "4B"),   # A_FLAT_MAJOR
    10: (4,  True,  "11B"),  # A_MAJOR
    11: (11, True,  "6B"),   # B_FLAT_MAJOR
    12: (6,  True,  "1B"),   # B_MAJOR
    13: (10, False, "5A"),   # C_MINOR
    14: (5,  False, "12A"),  # C_SHARP_MINOR
    15: (12, False, "7A"),   # D_MINOR
    16: (7,  False, "2A"),   # E_FLAT_MINOR
    17: (2,  False, "9A"),   # E_MINOR
    18: (9,  False, "4A"),   # F_MINOR
    19: (4,  False, "11A"),  # F_SHARP_MINOR
    20: (11, False, "6A"),   # G_MINOR
    21: (6,  False, "1A"),   # G_SHARP_MINOR
    22: (1,  False, "8A"),   # A_MINOR
    23: (8,  False, "3A"),   # B_FLAT_MINOR
    24: (3,  False, "10A"),  # B_MINOR
}
CAMELOT_TO_ID = {label: key_id for key_id, (_, _, label) in CHROMATIC_KEYS.items()}


class GateRunner:
    def __init__(self) -> None:
        self.passed = 0
        self.failed = 0
        self.failures: list[str] = []

    def check(self, cond: bool, name: str, detail: str = "") -> None:
        if cond:
            self.passed += 1
            print(f"[PASS] {name}" + (f" ({detail})" if detail else ""))
        else:
            self.failed += 1
            msg = f"{name}" + (f" — {detail}" if detail else "")
            self.failures.append(msg)
            print(f"[FAIL] {msg}")


def parse_mixxx_cfg(path: Path) -> dict[str, dict[str, str]]:
    sections: dict[str, dict[str, str]] = {}
    cur: str | None = None
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line:
            continue
        if line.startswith("[") and line.endswith("]"):
            cur = line
            sections.setdefault(cur, {})
        elif cur is not None:
            parts = line.split(" ", 1)
            sections[cur][parts[0]] = parts[1].strip() if len(parts) > 1 else ""
    return sections


def extract_constexpr_int(src: str, name: str) -> int | None:
    m = re.search(rf"constexpr\s+int\s+{re.escape(name)}\s*=\s*(\d+)\s*;", src)
    return int(m.group(1)) if m else None


def cpp_is_key_compatible(active_id: int, candidate_id: int) -> bool:
    """Exact Python mirror of WTrackTableView::isKeyCompatible()."""
    if active_id not in CHROMATIC_KEYS or candidate_id not in CHROMATIC_KEYS:
        return False
    if candidate_id == active_id:
        return True
    active_num, active_major, _ = CHROMATIC_KEYS[active_id]
    row_num, row_major, _ = CHROMATIC_KEYS[candidate_id]
    if active_num <= 0 or row_num <= 0:
        return False
    if active_num == row_num:
        return True
    if active_major == row_major:
        delta = (row_num - active_num + 12) % 12
        return delta in (1, 11)
    return False


def camelot_expected_matches(camelot: str) -> set[str]:
    """Rekordbox 7 ground-truth harmonic matches for a Camelot key: same, +/-1, A<->B."""
    num = int(camelot[:-1])
    mode = camelot[-1]
    other_mode = "B" if mode == "A" else "A"
    prev_num = 12 if num == 1 else num - 1
    next_num = 1 if num == 12 else num + 1
    return {
        f"{num}{mode}",
        f"{prev_num}{mode}",
        f"{next_num}{mode}",
        f"{num}{other_mode}",
    }


def verify_harmonic_key_highlighting(g: GateRunner, cfg: dict[str, dict[str, str]]) -> None:
    print("\n--- 1. Rekordbox 7 Harmonic Key Highlighting & Key/BPM Notation ---")

    # 1a. Exhaustive 24x24 harmonic wheel verification
    mismatches: list[str] = []
    for active_id, (_, _, active_cam) in CHROMATIC_KEYS.items():
        actual = {
            cand_cam
            for cand_id, (_, _, cand_cam) in CHROMATIC_KEYS.items()
            if cpp_is_key_compatible(active_id, cand_id)
        }
        expected = camelot_expected_matches(active_cam)
        if actual != expected:
            mismatches.append(f"{active_cam}: got {sorted(actual)}, expected {sorted(expected)}")
    g.check(
        len(mismatches) == 0,
        "24x24 Camelot/OpenKey harmonic compatibility matrix (exact 4 matches per key)",
        "all 24 keys verified (576 pairs)" if not mismatches else "; ".join(mismatches[:3]),
    )

    # Explicit canonical examples including 8A and 12<->1 wraparound
    matches_8a = {
        cam for kid, (_, _, cam) in CHROMATIC_KEYS.items()
        if cpp_is_key_compatible(CAMELOT_TO_ID["8A"], kid)
    }
    g.check(
        matches_8a == {"8A", "7A", "9A", "8B"},
        "8A (Am) highlights exact Rekordbox 7 quartet {8A, 7A, 9A, 8B}",
        f"got {sorted(matches_8a)}",
    )
    matches_12a = {
        cam for kid, (_, _, cam) in CHROMATIC_KEYS.items()
        if cpp_is_key_compatible(CAMELOT_TO_ID["12A"], kid)
    }
    g.check(
        matches_12a == {"12A", "11A", "1A", "12B"},
        "12A wraparound highlights {12A, 11A, 1A, 12B}",
        f"got {sorted(matches_12a)}",
    )
    g.check(
        not cpp_is_key_compatible(0, CAMELOT_TO_ID["8A"])
        and not cpp_is_key_compatible(CAMELOT_TO_ID["8A"], 0),
        "INVALID key (0) never produces false-positive harmonic match",
    )

    # 1b. Verify C++ implementation in WTrackTableView
    ttv_h = TRACK_TABLE_VIEW_H.read_text(encoding="utf-8")
    ttv_cpp = TRACK_TABLE_VIEW_CPP.read_text(encoding="utf-8")

    g.check(
        "isKeyCompatible(" in ttv_h and "bool WTrackTableView::isKeyCompatible(" in ttv_cpp,
        "WTrackTableView exposes static isKeyCompatible() harmonic matcher",
    )
    g.check(
        "if (activeNum == rowNum)" in ttv_cpp
        and "KeyUtils::keyIsMajor(activeKey) == KeyUtils::keyIsMajor(candidateKey)" in ttv_cpp
        and "const int delta = (rowNum - activeNum + 12) % 12;" in ttv_cpp
        and "return delta == 1 || delta == 11;" in ttv_cpp,
        "WTrackTableView::isKeyCompatible implements same + relative A<->B + +/-1 wheel step",
    )

    required_proxies = [
        ('[Channel1]', 'play'),
        ('[Channel1]', 'key'),
        ('[Channel1]', 'sync_leader'),
        ('[Channel1]', 'volume'),
        ('[Channel2]', 'play'),
        ('[Channel2]', 'key'),
        ('[Channel2]', 'sync_leader'),
        ('[Channel2]', 'volume'),
        ('[Master]', 'crossfader'),
    ]
    missing_proxies = [
        f"{grp},{ctrl}"
        for grp, ctrl in required_proxies
        if f'QStringLiteral("{grp}"), QStringLiteral("{ctrl}")' not in ttv_cpp
    ]
    g.check(
        len(missing_proxies) == 0,
        "WTrackTableView connects live ControlProxies for play/key/sync_leader/volume/crossfader",
        "all 9 live proxies wired" if not missing_proxies else f"missing: {missing_proxies}",
    )
    g.check(
        ttv_cpp.count("connectValueChanged(this, &WTrackTableView::slotActiveDeckKeyChanged)") >= 9,
        "All 9 deck/master/fader proxies trigger slotActiveDeckKeyChanged()",
        f"count={ttv_cpp.count('connectValueChanged(this, &WTrackTableView::slotActiveDeckKeyChanged)')}",
    )
    g.check(
        "pNewTrackModel->columnIndexFromSortColumnId(TrackModel::SortColumnId::Key)" in ttv_cpp,
        "WTrackTableView::loadTrackModel tracks m_keyColumn across library/playlist/crate models",
    )

    # 1c. Verify DefaultDelegate Rekordbox 7 green (#2FD96B) & KEY_ID resolution
    dd_cpp = DEFAULT_DELEGATE_CPP.read_text(encoding="utf-8")
    g.check(
        "QColor(0x2F, 0xD9, 0x6B)" in dd_cpp and "QColor(0x2F, 0xD9, 0x6B," in dd_cpp,
        "DefaultDelegate paints harmonic-compatible keys in Rekordbox 7 green (#2FD96B)",
    )
    g.check(
        "COLUMN_LIBRARYTABLE_KEY_ID" in dd_cpp and "resolveRowKey(index, opt.text)" in dd_cpp,
        "DefaultDelegate resolves exact numeric KEY_ID with display-text fallback (notation-safe)",
    )
    g.check(
        "static QHash<QString" not in dd_cpp,
        "DefaultDelegate has no stale static key-text cache across notation switches",
    )

    # 1d. Verify Key Notation & BPM 1-decimal precision
    key_sec = cfg.get("[Key]", {})
    key_notation = key_sec.get("KeyNotation", "")
    valid_notations = {"Custom", "Lancelot", "OpenKey", "Traditional", "OpenKey/Traditional", "Lancelot/Traditional"}
    g.check(
        key_notation in valid_notations,
        "mixxx.cfg [Key] KeyNotation is valid",
        f"KeyNotation={key_notation!r}",
    )
    if key_notation == "Custom":
        custom_keys = [key_sec.get(f"CustomKeyNotation{i}", "") for i in range(1, 25)]
        g.check(
            all(bool(k) for k in custom_keys) and len(set(custom_keys)) == 24,
            "mixxx.cfg [Key] CustomKeyNotation1..24 defines 24 unique non-empty keys",
            f"sample={custom_keys[:4]}..{custom_keys[21:]}",
        )

    lib_sec = cfg.get("[Library]", {})
    bpm_prec_cfg = lib_sec.get("BpmColumnPrecision", "")
    btm_h = BASE_TRACK_MODEL_H.read_text(encoding="utf-8")
    bpm_prec_default = extract_constexpr_int(btm_h, "kBpmColumnPrecisionDefault")
    g.check(
        bpm_prec_cfg == "1" and bpm_prec_default == 1,
        "BPM column displays 1 decimal place like Rekordbox (e.g. 128.0)",
        f"mixxx.cfg={bpm_prec_cfg!r}, C++ default={bpm_prec_default}",
    )


def verify_search_and_played_indicator(g: GateRunner, cfg: dict[str, dict[str, str]]) -> None:
    print("\n--- 2. Instant Search Debounce & Session Played-Track Indicator ---")

    # 2a. Instant search debounce <= 200ms (Rekordbox <= 150ms)
    sle_h = SEARCH_LINE_EDIT_H.read_text(encoding="utf-8")
    min_ms = extract_constexpr_int(sle_h, "kMinDebouncingTimeoutMillis")
    def_ms = extract_constexpr_int(sle_h, "kDefaultDebouncingTimeoutMillis")
    g.check(
        min_ms is not None and def_ms is not None and min_ms <= def_ms <= 150,
        "WSearchLineEdit::kDefaultDebouncingTimeoutMillis <= 150ms (instant search)",
        f"min={min_ms}ms, default={def_ms}ms",
    )

    lib_sec = cfg.get("[Library]", {})
    cfg_debounce = int(lib_sec.get("SearchDebouncingTimeoutMillis", "9999"))
    g.check(
        100 <= cfg_debounce <= 200,
        "mixxx.cfg [Library] SearchDebouncingTimeoutMillis <= 200ms",
        f"{cfg_debounce}ms",
    )

    apply_cfg_src = RB_APPLY_CONFIG_PY.read_text(encoding="utf-8")
    m_apply = re.search(r'"SearchDebouncingTimeoutMillis"\s*:\s*"(\d+)"', apply_cfg_src)
    apply_debounce = int(m_apply.group(1)) if m_apply else None
    g.check(
        apply_debounce is not None and 100 <= apply_debounce <= 150
        and '"BpmColumnPrecision": "1"' in apply_cfg_src
        and '"ApplyPlayedTrackColor": "1"' in apply_cfg_src,
        "rb-apply-config.py persists instant search (<=150ms), BPM 1-dec, and played color",
        f"SearchDebouncingTimeoutMillis={apply_debounce}ms",
    )

    # 2b. Session played-track indicator
    btm_h = BASE_TRACK_MODEL_H.read_text(encoding="utf-8")
    btm_cpp = BASE_TRACK_MODEL_CPP.read_text(encoding="utf-8")
    bsql_cpp = BASE_SQL_MODEL_CPP.read_text(encoding="utf-8")
    setlog_cpp = SETLOG_FEATURE_CPP.read_text(encoding="utf-8")
    tdao_cpp = TRACK_DAO_CPP.read_text(encoding="utf-8")
    qss = SKIN_STYLE_QSS.read_text(encoding="utf-8")
    dd_cpp = DEFAULT_DELEGATE_CPP.read_text(encoding="utf-8")

    g.check(
        lib_sec.get("ApplyPlayedTrackColor") == "1"
        and "kApplyPlayedTrackColorDefault = true;" in btm_h,
        "Played-track coloring enabled in mixxx.cfg and BaseTrackTableModel default",
        f"mixxx.cfg ApplyPlayedTrackColor={lib_sec.get('ApplyPlayedTrackColor')!r}",
    )
    g.check(
        "if (s_bApplyPlayedTrackColor)" in btm_cpp
        and "ColumnCache::COLUMN_LIBRARYTABLE_PLAYED" in btm_cpp
        and "return QVariant::fromValue(m_trackPlayedColor);" in btm_cpp,
        "BaseTrackTableModel::data(Qt::ForegroundRole) highlights played tracks",
    )
    g.check(
        "emit dataChanged(topLeft, bottomRight);" in bsql_cpp
        and "currentPlayingTrack->updatePlayCounter();" in setlog_cpp
        and 'UPDATE library SET played=0 where played>0' in tdao_cpp,
        "Session played lifecycle wired (SetlogFeature -> live dataChanged -> clean-exit reset)",
    )
    m_played_col = re.search(r"qproperty-trackPlayedColor:\s*(#[0-9A-Fa-f]{6})\s*;", qss)
    played_hex = m_played_col.group(1).upper() if m_played_col else None
    g.check(
        played_hex is not None and played_hex in ("#38D878", "#2FD96B"),
        "Rekordbox7 style.qss defines crisp green qproperty-trackPlayedColor",
        f"color={played_hex}",
    )
    g.check(
        "setHighlightedTextColor(opt, index);" in dd_cpp
        and "index.data(Qt::ForegroundRole)" in dd_cpp,
        "DefaultDelegate preserves played-track color tint when row is selected",
    )


def verify_columns_and_viewport_fit(g: GateRunner) -> object:
    print("\n--- 3. Rekordbox 7 Column Order, Widths & 1440px/1512px Fit ---")

    # Import rb_library_columns safely (must NOT run main() on import!)
    db_mtime_before = MIXXX_DB.stat().st_mtime_ns if MIXXX_DB.exists() else None
    spec = importlib.util.spec_from_file_location("rb_library_columns", RB_COLUMNS_PY)
    assert spec and spec.loader
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    db_mtime_after = MIXXX_DB.stat().st_mtime_ns if MIXXX_DB.exists() else None

    g.check(
        db_mtime_before == db_mtime_after,
        "Importing rb_library_columns.py does not mutate mixxxdb.sqlite (guarded __main__)",
    )

    rb_order: list[tuple[str, int]] = list(mod.RB_ORDER)
    col_names = [n for n, _ in rb_order]
    col_widths = dict(rb_order)
    g.check(
        col_names == EXPECTED_RB7_COLUMNS,
        "rb_library_columns.py RB_ORDER matches exact Rekordbox 7 12-column order",
        f"{col_names}",
    )

    # Check non-clipped individual widths
    clipped = [
        f"{col}={col_widths.get(col)}px < min {min_w}px"
        for col, min_w in MIN_COLUMN_WIDTHS.items()
        if col_widths.get(col, 0) < min_w
    ]
    g.check(
        len(clipped) == 0,
        "Every column width meets non-clipped header/cell minimum",
        f"coverart={col_widths.get('coverart')}px, duration={col_widths.get('duration')}px"
        if not clipped else "; ".join(clipped),
    )

    # Parse actual Rekordbox7 skin chrome widths from library.xml & style.qss
    lib_root = ET.parse(SKIN_LIBRARY_XML).getroot()
    sidebar_w = 204
    rail_w = 24
    for wg in lib_root.iter("WidgetGroup"):
        obj = wg.findtext("ObjectName")
        sz = wg.findtext("Size") or ""
        m = re.match(r"(\d+)f,", sz.strip())
        if obj == "Sidebar" and m:
            sidebar_w = int(m.group(1))
        elif obj == "LibraryUtilityRail" and m:
            rail_w = int(m.group(1))

    qss = SKIN_STYLE_QSS.read_text(encoding="utf-8")
    m_sb = re.search(r"QScrollBar:vertical\s*\{[^}]*width:\s*(\d+)px", qss, re.S)
    scrollbar_w = int(m_sb.group(1)) if m_sb else 6

    avail_1440 = 1440 - sidebar_w - rail_w - scrollbar_w
    avail_1512 = 1512 - sidebar_w - rail_w - scrollbar_w
    total_12 = sum(w for _, w in rb_order)
    total_11 = sum(w for n, w in rb_order if n != "position")

    g.check(
        total_12 <= avail_1440,
        "12-column Playlist/AutoDJ width fits 1440px screen with zero horizontal overflow",
        f"total={total_12}px <= avail={avail_1440}px (1440 - {sidebar_w} - {rail_w} - {scrollbar_w})",
    )
    g.check(
        total_12 <= avail_1512 and total_11 <= avail_1440,
        "11-column Library & 12-column Playlist fit cleanly on 1440px & 1512px MacBooks",
        f"lib={total_11}px, playlist={total_12}px, avail_1512={avail_1512}px",
    )

    # Synthetic protobuf round-trip test (zero DB writes)
    sample_fields = []
    for idx, (col, w) in enumerate(reversed(rb_order)):
        entry = mod.emit([(1, 0, 0), (2, 0, w), (4, 0, idx), (5, 2, col.encode())])
        sample_fields.append((1, 2, entry))
    raw_pb = mod.emit(sample_fields)
    hs, rest = mod.headers(raw_pb)
    g.check(
        len(hs) == len(rb_order) and len(rest) == 0 and {mod.name(h) for h in hs} == set(col_names),
        "rb_library_columns.py protobuf encode/decode round-trip lossless",
        f"decoded {len(hs)} columns",
    )
    return mod


def verify_library_db_readonly(g: GateRunner, cols_mod: object) -> None:
    print("\n--- 4. Mixxx Library DB (mixxxdb.sqlite) Read-Only Sanity & Integrity ---")

    g.check(MIXXX_DB.exists(), "mixxxdb.sqlite exists", str(MIXXX_DB))
    if not MIXXX_DB.exists():
        return

    # Strict read-only SQLite URI so we NEVER interfere with a live Mixxx instance
    con = sqlite3.connect(f"file:{MIXXX_DB}?mode=ro", uri=True)
    try:
        qc = con.execute("PRAGMA quick_check").fetchone()[0]
        g.check(qc == "ok", "SQLite PRAGMA quick_check == ok", f"got {qc!r}")

        active_tracks = con.execute("SELECT COUNT(*) FROM library WHERE mixxx_deleted=0").fetchone()[0]
        g.check(active_tracks > 0, "Library contains active tracks", f"{active_tracks} tracks")

        orphan_loc = con.execute(
            "SELECT COUNT(*) FROM library WHERE mixxx_deleted=0 AND location NOT IN (SELECT id FROM track_locations)"
        ).fetchone()[0]
        g.check(orphan_loc == 0, "Zero active tracks with missing track_locations FK", f"orphans={orphan_loc}")

        visible_playlists = con.execute("SELECT COUNT(*) FROM Playlists WHERE hidden=0").fetchone()[0]
        g.check(visible_playlists > 0, "Library contains visible user playlists", f"{visible_playlists} playlists")

        orphan_pt_tracks = con.execute(
            "SELECT COUNT(*) FROM PlaylistTracks WHERE track_id NOT IN (SELECT id FROM library)"
        ).fetchone()[0]
        orphan_pt_pl = con.execute(
            "SELECT COUNT(*) FROM PlaylistTracks WHERE playlist_id NOT IN (SELECT id FROM Playlists)"
        ).fetchone()[0]
        g.check(
            orphan_pt_tracks == 0 and orphan_pt_pl == 0,
            "PlaylistTracks referential integrity (0 orphan track_id / playlist_id rows)",
            f"orphan_tracks={orphan_pt_tracks}, orphan_playlists={orphan_pt_pl}",
        )

        invalid_key_ids = con.execute(
            "SELECT COUNT(*) FROM library WHERE key_id IS NOT NULL AND (key_id < 0 OR key_id > 24)"
        ).fetchone()[0]
        keyed_tracks = con.execute(
            "SELECT COUNT(*) FROM library WHERE mixxx_deleted=0 AND key_id BETWEEN 1 AND 24"
        ).fetchone()[0]
        g.check(
            invalid_key_ids == 0 and keyed_tracks > 0,
            "Library key_id domain valid (0..24) and populated for harmonic highlighting",
            f"keyed_tracks={keyed_tracks}, invalid_key_ids={invalid_key_ids}",
        )

        # Verify persisted header_state_pb entries decode cleanly and follow RB7 order
        rows = con.execute(
            "SELECT name, value FROM settings WHERE name LIKE '%.header_state_pb'"
        ).fetchall()
        g.check(len(rows) >= 2, "Persisted library/playlist header_state_pb entries present", f"count={len(rows)}")

        expected_no_pos = [c for c in EXPECTED_RB7_COLUMNS if c != "position"]
        for name, val in rows:
            hs, _ = cols_mod.headers(base64.b64decode(val))
            vis = sorted((h.get(4, 0), cols_mod.name(h), h.get(2, 0)) for h in hs if not h.get(1, 0))
            vis_names = [n for _, n, _ in vis]
            vis_total = sum(w for _, _, w in vis)
            if "playlist" in name or "autodj" in name:
                g.check(
                    vis_names == EXPECTED_RB7_COLUMNS and vis_total <= 1206,
                    f"DB {name} matches RB7 12-column order & fits 1440px/1512px",
                    f"total={vis_total}px",
                )
            elif "library" in name or "prepare" in name:
                g.check(
                    vis_names == expected_no_pos and vis_total <= 1206,
                    f"DB {name} matches RB7 11-column order & fits 1440px/1512px",
                    f"total={vis_total}px",
                )
    finally:
        con.close()


def main() -> int:
    print("=== Feature #8: Rekordbox 7 Library Browser, Search & Harmonic Highlighting Parity Gate ===")
    g = GateRunner()

    g.check(MIXXX_CFG.exists(), "mixxx.cfg exists", str(MIXXX_CFG))
    cfg = parse_mixxx_cfg(MIXXX_CFG) if MIXXX_CFG.exists() else {}

    verify_harmonic_key_highlighting(g, cfg)
    verify_search_and_played_indicator(g, cfg)
    cols_mod = verify_columns_and_viewport_fit(g)
    verify_library_db_readonly(g, cols_mod)

    total = g.passed + g.failed
    print(f"\n=== SUMMARY: {g.passed}/{total} PASSED, {g.failed} FAILED ===")
    if g.failed:
        for f in g.failures:
            print(f"  FAIL: {f}")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
