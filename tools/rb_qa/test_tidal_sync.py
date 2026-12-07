#!/usr/bin/env python3
"""Script regression checks plus opt-in installed-app live watcher smoke test."""
import importlib.util
import json
import os
from pathlib import Path
import shutil
import signal
import sqlite3
import subprocess
import sys
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "tools/rb-tidal-sync.py"
spec = importlib.util.spec_from_file_location("tidal_sync", SCRIPT)
sync = importlib.util.module_from_spec(spec)
spec.loader.exec_module(sync)


def run(settings, *args):
    return subprocess.run([sys.executable, str(SCRIPT), "--settings-path", str(settings), *args],
                          check=True, capture_output=True, text=True).stdout.strip()


def wait_for(predicate, timeout=45):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        value = predicate()
        if value:
            return value
        time.sleep(.2)
    raise AssertionError("Timed out waiting for live sync")


class ScriptTests(unittest.TestCase):
    def test_local_resolution_and_idempotent_jobs(self):
        with tempfile.TemporaryDirectory() as tmp:
            settings = Path(tmp)
            audio = settings / "existing.wav"
            audio.write_bytes(b"local")
            run(settings, "--add-mock", "Artist - Title", "--file", str(audio))
            run(settings, "--sync")
            jobs = list((settings / "rb-inbox").glob("*.json"))
            self.assertEqual(len(jobs), 1)
            self.assertEqual(json.loads(jobs[0].read_text())["files"], [str(audio.resolve())])
            # Simulate a process dying after inbox publication but before state persistence.
            (settings / "tidal-sync-state.json").unlink()
            run(settings, "--sync")
            self.assertEqual(len(list((settings / "rb-inbox").glob("*.json"))), 1)
            run(settings, "--sync")
            self.assertEqual(len(list((settings / "rb-inbox").glob("*.json"))), 1)

    def test_readonly_library_resolution(self):
        with tempfile.TemporaryDirectory() as tmp:
            settings = Path(tmp)
            audio = settings / "track.m4a"
            audio.touch()
            db = settings / "mixxxdb.sqlite"
            with sqlite3.connect(db) as c:
                c.executescript("""CREATE TABLE library(artist,title,location,mixxx_deleted);
                    CREATE TABLE track_locations(id,location);""")
                c.execute("INSERT INTO library VALUES(?,?,1,0)", ("Daft Punk", "One More Time"))
                c.execute("INSERT INTO track_locations VALUES(1,?)", (str(audio),))
            before = db.read_bytes()
            resolved = sync.resolve(dict(artist="Daft Punk", title="One More Time"), {}, sync.library(settings))
            self.assertEqual(resolved, str(audio))
            self.assertEqual(db.read_bytes(), before)

    def test_refresh_and_playlist_pagination_with_saved_session(self):
        # Exercise the network protocol using controlled responses; no account credentials needed.
        import requests
        from unittest.mock import patch
        with tempfile.TemporaryDirectory() as tmp:
            settings = Path(tmp)
            sync.write(settings / "tidal-session.json", dict(access_token="old",
                       refresh_token="refresh", client_id="test", expires_at=0, user_id=123), True)
            calls = []

            class Response:
                def __init__(self, data):
                    self.data = data
                def raise_for_status(self):
                    pass
                def json(self):
                    return self.data

            def get(_, url, params, timeout):
                calls.append(url)
                if url.endswith("/playlists"):
                    return Response(dict(items=[dict(uuid="abc")], totalNumberOfItems=1))
                if url.endswith("/items"):
                    return Response(dict(items=[dict(item=dict(id=42, title="Song",
                        artist=dict(name="Artist")))], totalNumberOfItems=1))
                return Response(dict(title="Test", lastUpdated="today"))

            with patch.object(sync, "oauth_post", return_value=dict(access_token="new", expires_in=3600)), \
                    patch.object(requests.Session, "get", get):
                result = sync.tidal_playlists(settings, {}, {})
                self.assertEqual(result[0]["tracks"][0]["id"], 42)
                self.assertEqual((settings / "tidal-session.json").stat().st_mode & 0o777, 0o600)
                calls.clear()
                self.assertEqual(sync.tidal_playlists(settings, {}, {
                    "tidal:abc": dict(lastUpdated="today", complete=True)}), [])
                self.assertFalse(any(url.endswith("/items") for url in calls))


def live():
    settings = Path("/tmp/mixxx-rb-tidal-smoke")
    if settings.exists():
        raise RuntimeError("Smoke directory already exists; inspect before running")
    settings.mkdir()
    log_path = Path("/tmp/mixxx-rb-tidal-smoke.log")
    process = None
    try:
        (settings / "mixxx.cfg").write_text("[Config]\nResizableSkin LateNightRB\n")
        cfg = dict(sync.DEFAULTS, cache_dir=str(settings / "cache"))
        sync.write(settings / "tidal-sync.json", cfg)
        with log_path.open("w") as log:
            process = subprocess.Popen(["/Applications/Mixxx.app/Contents/MacOS/Mixxx",
                "--settings-path", str(settings)], stdout=log, stderr=subprocess.STDOUT)
            wait_for(lambda: (settings / "tidal-mock-playlist.json").exists(), 90)
            started = time.monotonic()
            print(run(settings, "--add-mock", "Daft Punk - One More Time", "--playlist", "Upcoming"))

            def results():
                return [(p, json.loads(p.read_text())) for p in
                        (settings / "rb-inbox/done").glob("*.result.json")]

            wait_for(lambda: any(r["ok"] and r["added"] == 1 and
                     r["playlist"] == "TIDAL: Upcoming" for _, r in results()))
            elapsed = time.monotonic() - started
            with sqlite3.connect(settings / "mixxxdb.sqlite") as db:
                track = db.execute("""SELECT library.artist, library.title, track_locations.location
                    FROM Playlists JOIN PlaylistTracks ON Playlists.id=PlaylistTracks.playlist_id
                    JOIN library ON library.id=PlaylistTracks.track_id
                    JOIN track_locations ON library.location=track_locations.id
                    WHERE Playlists.name='TIDAL: Upcoming'""").fetchall()
            assert len(track) == 1, track
            path = track[0][2]
            metadata = subprocess.check_output([sync.binary("ffprobe"), "-v", "quiet",
                "-show_entries", "format_tags=artist,title", "-of", "json", path], text=True)
            tags = json.loads(metadata)["format"]["tags"]
            assert tags["artist"] == "Daft Punk" and tags["title"] == "One More Time", tags
            print("PASS live automatic watcher sync: ok=true added=1, DB playlist/track present in %.2fs" % elapsed)
            sync.write(settings / "rb-inbox/autodj-test.json", dict(cmd="add_to_autodj", files=[path]))
            wait_for(lambda: (settings / "rb-inbox/done/autodj-test.result.json").exists())
            result = json.loads((settings / "rb-inbox/done/autodj-test.result.json").read_text())
            assert result["ok"] and result["added"] == 1, result
            # Verify optional combined named-playlist + queue route.
            sync.write(settings / "rb-inbox/combined-test.json", dict(cmd="add_to_playlist",
                       playlist="Combined", files=[path], queue_autodj=True))
            wait_for(lambda: (settings / "rb-inbox/done/combined-test.result.json").exists())
            result = json.loads((settings / "rb-inbox/done/combined-test.result.json").read_text())
            assert result["ok"] and result["added"] == 1, result
            with sqlite3.connect(settings / "mixxxdb.sqlite") as db:
                count = db.execute("""SELECT count(*) FROM PlaylistTracks JOIN Playlists
                    ON Playlists.id=PlaylistTracks.playlist_id
                    WHERE Playlists.name='Auto DJ' AND Playlists.hidden=1""").fetchone()[0]
                assert count == 2, count
            print("PASS add_to_autodj and queue_autodj: hidden Auto DJ queue has 2 entries")
            # A duplicate poll must not enqueue another job.
            run(settings, "--sync")
            assert len(list((settings / "rb-inbox/done").glob("tidal-*.result.json"))) == 1
            subprocess.run(["osascript", "-e",
                'tell application "/Applications/Mixxx.app" to quit'], check=True)
            assert process.wait(timeout=15) == 0, process.returncode
            print("PASS clean shutdown: exit 0")
    finally:
        if process and process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=15)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
        shutil.rmtree(settings)
        print("Cleaned", settings, "; log:", log_path)


if __name__ == "__main__":
    if "--live" in sys.argv:
        live()
    else:
        unittest.main()
