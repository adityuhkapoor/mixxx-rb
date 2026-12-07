# Spec: Mixxx RB live inbox. Every decision is made; just implement it.

Goal: add tracks and playlists while Mixxx runs, with no restart, by
dropping a JSON file into a folder.

## Files to create or edit (exactly these)
1. `src/library/rbcommandinbox.h`. A partial version already exists;
   overwrite it.
2. `src/library/rbcommandinbox.cpp`.
3. `src/coreservices.h` and `src/coreservices.cpp`: wire it in.
4. `CMakeLists.txt`: add `src/library/rbcommandinbox.cpp` next to the other
   `src/library/*.cpp` entries in the mixxx-lib source list.
5. `tools/rb-inbox-add.sh`.

## Behaviour
- **Folder:** `QDir(CmdlineArgs::Instance().getSettingsPath()).filePath("rb-inbox")`.
  Create it, plus its `done/` and `failed/` subfolders, at startup.
- **Watching:** a `QFileSystemWatcher` on the folder triggers a
  `QTimer::singleShot(500)` scan. Also scan once at startup.
- **What to process:** files matching `*.json` in the top level only,
  sorted by name, one at a time. Skip names ending `.result.json`.
- **Command:** `{"cmd":"add_to_playlist","playlist":"Name","files":[...]}`.
  - `cmd` defaults to `add_to_playlist`. The only other value is
    `create_playlist` (needs only `playlist`).
  - Missing optional keys: append at the end, create the playlist if
    missing, skip duplicates.
- **`files` entries are absolute paths:**
  - a **directory** expands recursively to audio files (`mp3 m4a wav flac aac
    aif aiff ogg opus`, case-insensitive), sorted by full path;
  - a **file** that doesn't exist goes into `missing` and is skipped.
- **Playlist:** `PlaylistDAO& dao = trackCollectionManager->internalCollection()->getPlaylistDAO();`
  - `int id = dao.getPlaylistIdFromName(name);`
  - if `id == -1`: `id = dao.createPlaylist(name);`.
- **Adding tracks:** this is what drag-and-drop uses, so the UI updates.
  - Process paths in **chunks of 100**. For each chunk:
    `QList<TrackId> ids = trackCollectionManager->resolveTrackIdsFromUrls(urls, true);`
    with `urls` built by `QUrl::fromLocalFile(path)`.
  - Drop any id that's already in the playlist; read the existing ids once
    up front with `dao.getTrackIdsInPlaylistOrder(id)` or the equivalent DAO
    getter (use whichever exists).
  - Then `dao.appendTracksToPlaylist(newIds, id);`.
  - After each chunk, schedule the next chunk with `QTimer::singleShot(0, this, ...)`,
    so the GUI and audio never block for long.
- **When a command finishes:**
  - move the JSON into `done/`, or into `failed/` on a parse error or missing
    `playlist`;
  - write `done/<basename>.result.json` (basename = name without `.json`)
    containing `{"ok":bool,"playlist":..,"playlist_id":..,"added":N,"skipped":N,"missing":[...],"error":".."}`;
  - then process the next file.
- **Logging:** one `qInfo()` line per command start and finish, prefixed
  `RB inbox:`.

## Wiring
- In `CoreServices::initialize()`, after `m_pLibrary` exists:
  `m_pRbInbox = std::make_unique<RbCommandInbox>(m_pLibrary->trackCollectionManager());`
- Member in `coreservices.h`: `std::unique_ptr<RbCommandInbox> m_pRbInbox;`,
  with a forward declaration of the class.
- In `finalize()`: `m_pRbInbox.reset();` before the library is destroyed.
- `RbCommandInbox` is a `QObject` living on the main thread. It holds a raw
  `TrackCollectionManager*`, which isn't owned.

## tools/rb-inbox-add.sh
- Usage: `rb-inbox-add.sh "Playlist Name" PATH...`.
- Inbox path: `$HOME/Library/Containers/org.mixxx.mixxx/Data/Library/Application Support/Mixxx/rb-inbox`.
- If that folder doesn't exist, print an error and exit 1.
- Build the JSON with `python3` (`json.dumps`) to handle quoting. Write it to
  `<inbox>/$(date +%s%N)-$$.json.tmp`, then `mv` it to `.json`.
- Print the path written.

## Build (don't deliberate; just do it)
- `cmake --build build --parallel 12`
- `cmake --install build --prefix "$PWD/build/install"`
- `codesign --force --deep --sign - build/install/Mixxx.app`
- Check that `build/install/Mixxx.app/Contents/MacOS/Mixxx --version` runs.

## Hard rules
- Do NOT launch, quit or signal Mixxx.
- Do NOT touch `~/Applications` or `~/Library/Containers/org.mixxx.mixxx`.
  The user is performing live.
- Don't commit.
- If a DAO or manager method name differs from what's written here, open the
  header, use the real one, and move on.

## Report
Append an "Inbox build" section to `RB_BUILD_REPORT.md`: the files changed,
the build result, and the exact API calls used. Keep it short.
