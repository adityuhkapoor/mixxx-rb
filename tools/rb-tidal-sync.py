#!/usr/bin/env python3
"""Live Tidal → Mixxx inbox bridge. Never opens the Mixxx database for writing."""
import argparse
import difflib
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import sqlite3
import subprocess
import sys
import time
import uuid
from urllib.parse import quote

DEFAULTS = dict(enabled=True, mode="mock", poll_interval_sec=20,
                playlist_prefix="TIDAL: ", fetch_mode="local_then_placeholder",
                queue_autodj=False, playlists=[])
AUTH = "https://auth.tidal.com/v1/oauth2"
API = "https://api.tidal.com/v1"


def read(path, default):
    return json.loads(path.read_text()) if path.exists() else default


def write(path, value, private=False):
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_name(path.name + "." + uuid.uuid4().hex + ".tmp")
    try:
        fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600 if private else 0o644)
        with os.fdopen(fd, "w") as f:
            json.dump(value, f, indent=2)
            f.write("\n")
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, path)
    finally:
        tmp.unlink(missing_ok=True)


def binary(name):
    return shutil.which(name) or (str(Path("/opt/homebrew/bin") / name)
                                  if (Path("/opt/homebrew/bin") / name).exists() else None)


def norm(value):
    return re.sub(r"[^\w]+", " ", value.casefold()).strip()


def identity(track):
    return str(track.get("id") or hashlib.sha256(
        (norm(track.get("artist", "")) + "|" + norm(track.get("title", "")) +
         "|" + track.get("path", "")).encode()).hexdigest())


def library(settings):
    db = settings / "mixxxdb.sqlite"
    if not db.exists():
        return []
    with sqlite3.connect(db.as_uri() + "?mode=ro", uri=True, timeout=2) as conn:
        return conn.execute("""SELECT library.artist, library.title, track_locations.location
            FROM library JOIN track_locations ON library.location=track_locations.id
            WHERE library.mixxx_deleted=0""").fetchall()


def resolve(track, cfg, rows):
    path = Path(track.get("path", "")).expanduser()
    if track.get("path") and path.is_file():
        return str(path.resolve())
    artist, title = track.get("artist", ""), track.get("title", "")
    if not title:
        raise ValueError("track requires a title or existing path")
    wanted = norm(artist + " " + title)
    best, score = None, 0.0
    for a, t, location in rows:
        candidate = norm((a or "") + " " + (t or ""))
        ratio = difflib.SequenceMatcher(None, wanted, candidate).ratio()
        if norm(title) == norm(t or "") and norm(artist) == norm(a or ""):
            ratio = 1
        if ratio > score and Path(location).is_file():
            best, score = location, ratio
    if best and score >= .9:
        return best
    cache = Path(cfg.get("cache_dir", "~/Music/Mixxx/TidalCache")).expanduser()
    cache.mkdir(parents=True, exist_ok=True)
    slug = re.sub(r"[^\w-]+", "-", artist + "-" + title).strip("-")[:100]
    target = cache / (slug + "-" + identity(track)[:12] + ".m4a")
    if target.is_file() and target.stat().st_size > 0:
        return str(target)
    ffmpeg = binary("ffmpeg")
    if not ffmpeg:
        raise RuntimeError("ffmpeg required for unresolved tracks")
    tmp = target.with_name(target.stem + "." + uuid.uuid4().hex + ".m4a")
    try:
        mode = cfg.get("fetch_mode", DEFAULTS["fetch_mode"])
        if mode == "ytdlp":
            ytdlp = binary("yt-dlp")
            if not ytdlp:
                raise RuntimeError("yt-dlp required for fetch_mode=ytdlp")
            source = tmp.with_name(tmp.stem + ".source.%(ext)s")
            subprocess.run([ytdlp, "--no-playlist", "-x",
                            "--audio-format", "m4a", "--ffmpeg-location", str(Path(ffmpeg).parent),
                            "-o", str(source), "ytsearch1:" + artist + " - " + title],
                           check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=100)
            audio = tmp.with_name(tmp.stem + ".source.m4a")
            try:
                subprocess.run([ffmpeg, "-v", "error", "-y", "-i", str(audio), "-c", "copy",
                                "-metadata", "artist=" + artist, "-metadata", "title=" + title,
                                str(tmp)], check=True, timeout=20)
            finally:
                audio.unlink(missing_ok=True)
        elif mode == "local_then_placeholder":
            subprocess.run([ffmpeg, "-v", "error", "-y", "-f", "lavfi", "-i",
                            "anullsrc=r=44100:cl=stereo", "-t", "12", "-c:a", "aac",
                            "-metadata", "artist=" + artist, "-metadata", "title=" + title,
                            str(tmp)], check=True, timeout=20)
        else:
            raise ValueError("unknown fetch_mode")
        os.replace(tmp, target)
    finally:
        tmp.unlink(missing_ok=True)
    return str(target)


def oauth_post(endpoint, data):
    import requests
    response = requests.post(AUTH + endpoint, data=data, timeout=20)
    response.raise_for_status()
    return response.json()


def save_session(settings, token, previous):
    session = dict(previous, **token)
    session["expires_at"] = time.time() + token.get("expires_in", 3600) - 60
    write(settings / "tidal-session.json", session, private=True)
    return session


def login(settings, cfg):
    # Register a Tidal developer application with device authorization enabled.
    client = cfg.get("client_id") or os.environ.get("TIDAL_CLIENT_ID")
    if not client:
        raise ValueError("Set client_id in tidal-sync.json or TIDAL_CLIENT_ID to your Tidal app client ID")
    data = dict(client_id=client, scope=cfg.get("scope", "r_usr w_usr"))
    if cfg.get("client_secret"):
        data["client_secret"] = cfg["client_secret"]
    device = oauth_post("/device_authorization", data)
    print(device.get("verification_uri_complete") or device.get("verification_uri") or
          device.get("verificationUriComplete") or device.get("verificationUri", ""),
          "Code:", device.get("user_code", device.get("userCode")), flush=True)
    deadline = time.monotonic() + device.get("expires_in", device.get("expiresIn", 300))
    interval = device.get("interval", 5)
    import requests
    while time.monotonic() < deadline:
        time.sleep(interval)
        response = requests.post(AUTH + "/token", data=dict(data,
            grant_type="urn:ietf:params:oauth:grant-type:device_code",
            device_code=device.get("device_code", device.get("deviceCode"))), timeout=20)
        token = response.json()
        if response.ok:
            save_session(settings, token, dict(client_id=client))
            cfg["mode"] = "tidal"
            write(settings / "tidal-sync.json", cfg)
            print("Tidal login saved.")
            return
        if token.get("error") == "slow_down":
            interval += 5
        elif token.get("error") != "authorization_pending":
            raise RuntimeError("Tidal device authorization failed: " + str(token.get("error")))
    raise RuntimeError("Tidal device authorization expired")


def tidal_playlists(settings, cfg, state):
    import requests
    session = read(settings / "tidal-session.json", {})
    if not session.get("access_token"):
        raise ValueError("Run --login first")
    client = session.get("client_id") or cfg.get("client_id")
    if session.get("expires_at", 0) <= time.time():
        data = dict(grant_type="refresh_token", refresh_token=session["refresh_token"], client_id=client)
        if cfg.get("client_secret"):
            data["client_secret"] = cfg["client_secret"]
        session = save_session(settings, oauth_post("/token", data), session)
    http = requests.Session()
    http.headers["Authorization"] = "Bearer " + session["access_token"]
    country = cfg.get("country_code", session.get("user", {}).get("countryCode", "US"))

    def get(endpoint, **params):
        response = http.get(API + endpoint, params=dict(countryCode=country, **params), timeout=20)
        response.raise_for_status()
        return response.json()

    def pages(endpoint):
        result, offset = [], 0
        while True:
            page = get(endpoint, limit=100, offset=offset)
            items = page.get("items", [])
            result.extend(items)
            offset += len(items)
            if not items or offset >= page.get("totalNumberOfItems", offset):
                return result

    configured = cfg.get("playlists", [])
    if not configured:
        user = session.get("user_id") or session.get("user", {}).get("userId")
        if not user:
            user = get("/sessions")["userId"]
        configured = [x.get("uuid", x.get("id")) for x in pages("/users/" + str(user) + "/playlists")]
    result = []
    for item in configured:
        pid = str(item.get("id", item.get("uuid"))) if isinstance(item, dict) else str(item)
        meta = get("/playlists/" + quote(pid, safe=""))
        key = "tidal:" + pid
        old = state.get(key, {})
        updated = meta.get("lastUpdated")
        if updated and old.get("lastUpdated") == updated and old.get("complete"):
            continue
        tracks = []
        for entry in pages("/playlists/" + quote(pid, safe="") + "/items"):
            t = entry.get("item", entry)
            tracks.append(dict(id=t["id"], title=t.get("title", ""),
                               artist=t.get("artist", {}).get("name", "")))
        result.append(dict(key=key, name=meta.get("title", pid), tracks=tracks, lastUpdated=updated))
    return result


def sync(settings, cfg):
    state_path = settings / "tidal-sync-state.json"
    state = read(state_path, {})
    if cfg.get("mode") == "tidal":
        playlists = tidal_playlists(settings, cfg, state)
    elif cfg.get("mode", "mock") == "mock":
        mock_path = settings / "tidal-mock-playlist.json"
        if not mock_path.exists():
            write(mock_path, {"playlists": [{"name": "Upcoming", "tracks": []}]})
        playlists = [dict(p, key="mock:" + p["name"])
                     for p in read(mock_path, {})["playlists"]]
    else:
        raise ValueError("mode must be mock or tidal")
    rows = None
    count = 0
    for playlist in playlists:
        key = playlist["key"]
        tracks = playlist.get("tracks", [])
        old = state.get(key, {})
        seen = set(old.get("tracks", []))
        pending = [t for t in tracks if identity(t) not in seen]
        if pending:
            if rows is None:
                rows = library(settings)
            files = [resolve(t, cfg, rows) for t in pending]
            # Stable job key makes retries idempotent across a crash between job and state writes.
            digest = hashlib.sha256(json.dumps([key, sorted(identity(t) for t in pending),
                cfg.get("playlist_prefix"), cfg.get("queue_autodj")]).encode()).hexdigest()[:24]
            inbox = settings / "rb-inbox"
            job = "tidal-" + digest + ".json"
            if not any((inbox / d / job).exists() for d in ("", "done")):
                if (inbox / "failed" / job).exists():
                    raise RuntimeError("Previous inbox job failed; inspect rb-inbox/failed/" + job)
                write(inbox / job, dict(cmd="add_to_playlist",
                      playlist=cfg.get("playlist_prefix", "TIDAL: ") + playlist["name"],
                      files=files, queue_autodj=cfg.get("queue_autodj", False)))
            count += len(pending)
        state[key] = dict(tracks=[identity(t) for t in tracks],
                          lastUpdated=playlist.get("lastUpdated"), complete=True)
        write(state_path, state)
    print("Tidal sync: %d new track(s), %d playlist(s)" % (count, len(playlists)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--sync", action="store_true")
    action.add_argument("--login", action="store_true")
    action.add_argument("--add-mock", metavar="ARTIST - TITLE")
    parser.add_argument("--playlist", default="Upcoming")
    parser.add_argument("--file")
    parser.add_argument("--settings-path", type=Path, default=Path.home() /
        "Library/Containers/org.mixxx.mixxx/Data/Library/Application Support/Mixxx")
    args = parser.parse_args()
    settings = args.settings_path.expanduser().resolve()
    settings.mkdir(parents=True, exist_ok=True)
    # Serialize CLI helpers and timer processes; advisory lock never touches Mixxx SQLite.
    import fcntl
    with (settings / "tidal-sync.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        cfg_path = settings / "tidal-sync.json"
        cfg = dict(DEFAULTS, **read(cfg_path, {}))
        if not cfg_path.exists():
            write(cfg_path, cfg)
        if args.add_mock:
            artist, sep, title = args.add_mock.partition(" - ")
            if not sep or not title.strip():
                raise ValueError('Use --add-mock "Artist - Title"')
            path = settings / "tidal-mock-playlist.json"
            mock = read(path, {"playlists": []})
            playlist = next((p for p in mock["playlists"] if p["name"] == args.playlist), None)
            if playlist is None:
                playlist = dict(name=args.playlist, tracks=[])
                mock["playlists"].append(playlist)
            track = dict(artist=artist.strip(), title=title.strip())
            if args.file:
                track["path"] = str(Path(args.file).expanduser().resolve())
            playlist["tracks"].append(track)
            write(path, mock)
            print("Mock track added:", args.add_mock)
        elif args.login:
            login(settings, cfg)
        else:
            sync(settings, cfg)


if __name__ == "__main__":
    try:
        main()
    except Exception as error:
        # Don't expose HTTP request bodies, tokens or session contents.
        print("Tidal sync failed: " + (str(error) if isinstance(error, (ValueError, RuntimeError))
                                      else type(error).__name__), file=sys.stderr)
        sys.exit(1)
