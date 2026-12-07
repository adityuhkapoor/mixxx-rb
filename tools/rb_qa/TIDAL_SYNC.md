# Live Tidal sync

Mixxx creates `tidal-sync.json` in its settings directory on first launch.
The default mock mode watches `tidal-mock-playlist.json` and syncs edits after
a 500 ms debounce; normal polls run every 20 seconds. The TIDAL toolbar pill
forces a refresh and turns blue while the asynchronous worker is active.

## Quick mock demo

Use the same settings directory as the running Mixxx instance:

```sh
python3 tools/rb-tidal-sync.py --add-mock "Daft Punk - One More Time" --playlist Upcoming --settings-path "/path/to/settings"
```

Existing local paths and matching library tracks take precedence. The default
`local_then_placeholder` mode creates **12 seconds of silent audio** with real
artist/title tags for missing tracks. These files are demonstration assets.
Set `fetch_mode` to `ytdlp` to enable external audio lookup instead; this requires
yt-dlp and ffmpeg. Existing cache entries are reused; remove a placeholder's
cache file before resolving that track again with a different fetch mode.
The default cache is `~/Music/Mixxx/TidalCache`.

## Real Tidal

Register a Tidal developer application with device authorization enabled.
Set its `client_id` in `tidal-sync.json` (or export `TIDAL_CLIENT_ID`); add
`client_secret` only if required by your registered application. Device login
requires that application's appropriate Tidal API access/scopes; not all client
registrations permit the v1 user playlist endpoints used by this bridge.

```sh
python3 tools/rb-tidal-sync.py --login --settings-path "/path/to/settings"
```

Open the printed verification URL, enter the printed code, and authorize.
Successful login saves `tidal-session.json` with mode 0600 and switches
`mode` to `tidal`. Expired access tokens refresh automatically. Configure
`playlists` as an array of playlist UUID strings, or leave it empty to query
the user's playlists. Optional `country_code` defaults to the session's
country or US. Track audio resolution follows the same policy as mock mode;
the playlist API provides metadata rather than downloadable Tidal audio.

To return to mock mode, edit `"mode": "mock"` in `tidal-sync.json`.
Set `enabled` false to stop automatic sync; the pill still forces one run.
`poll_interval_sec` clamps to 5–600 seconds. Failed workers back off at
20, 40, 80, 160, then 300 seconds. A successful run resets the backoff.

Set `queue_autodj` true to append newly imported named-playlist tracks to
Auto DJ too. Inbox clients may submit `{"cmd":"add_to_autodj","files":[...]}`
without a playlist name. Duplicate named-playlist files are skipped. This is
an additive sync: removals and order edits do not delete or reorder Mixxx
playlists or Auto DJ, and renaming a source playlist does not rename an
existing Mixxx playlist.

Commands publish atomically into `rb-inbox`. Results are in
`rb-inbox/done/*.result.json`; inspect `ok`, `added`, and `missing`.
Failed commands move to `rb-inbox/failed`. Sync state tracks publication,
so a failed import requires correction and manual inbox retry or removal of
the affected entry from `tidal-sync-state.json`. Do not edit SQLite while Mixxx
runs. The resolver opens SQLite read-only.

## Verification

```sh
python3 tools/rb_qa/test_tidal_sync.py
python3 tools/rb_qa/test_tidal_sync.py --live
```

The live test launches the installed app using the isolated
`/tmp/mixxx-rb-tidal-smoke` settings directory, adds a mock song without
refresh/restart, verifies the automatic inbox result, playlist membership,
audio tags, both Auto DJ routes and duplicate-poll suppression, then requests
normal macOS Quit and asserts exit 0. It removes its settings/cache directory
and leaves `/tmp/mixxx-rb-tidal-smoke.log` for diagnostics. It refuses to
overwrite a pre-existing smoke directory. Run with no other Mixxx instance.
Real-account login and API behavior require account verification separately.
