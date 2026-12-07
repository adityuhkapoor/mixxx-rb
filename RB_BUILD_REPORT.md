# Mixxx RB build report

Environment: macOS 26.5.2 (25F84), Apple Silicon (arm64), Xcode 21.0,
CMake 4.4.3, Ninja 1.13.2, ccache 4.14.2, Mixxx 2.5.6 (commit `3ebac44`).

## 1. Diff summary

`git diff --stat` (16 files, 56 insertions, no deletions):

```text
 src/mixer/basetrackplayer.cpp    | 4 ++++
 src/mixer/basetrackplayer.h      | 3 +++
 src/util/dnd.cpp                 | 7 +++++++
 src/util/dnd.h                   | 2 ++
 src/widget/wcoverart.cpp         | 9 +++++++++
 src/widget/wcoverart.h           | 1 +
 src/widget/woverview.cpp         | 5 +++++
 src/widget/woverview.h           | 1 +
 src/widget/wspinnybase.cpp       | 5 +++++
 src/widget/wspinnybase.h         | 1 +
 src/widget/wtrackproperty.cpp    | 5 +++++
 src/widget/wtrackproperty.h      | 1 +
 src/widget/wtrackwidgetgroup.cpp | 5 +++++
 src/widget/wtrackwidgetgroup.h   | 1 +
 src/widget/wwaveformviewer.cpp   | 5 +++++
 src/widget/wwaveformviewer.h     | 1 +
 16 files changed, 56 insertions(+)
```

What changed:

- `BaseTrackPlayerImpl` now owns `m_pTrackDragHover`, a
  `ControlObject` for `ConfigKey(getGroup(), "track_drag_hover")`.
  Because decks, samplers and preview decks all use `BaseTrackPlayerImpl`,
  every player group gets one.
- `DragAndDropHelper::handleTrackDragEnterEvent()` sets the control to `1`
  only when the drag is accepted.
- New `DragAndDropHelper::handleTrackDragLeaveEvent(group)` sets it to `0`.
- `DragAndDropHelper::handleTrackDropEvent()` sets it to `0` before the
  existing load/clone logic, so it is cleared whether or not the drop loads.
- `WCoverArt`, `WOverview`, `WSpinnyBase`, `WTrackProperty`,
  `WTrackWidgetGroup` and `WWaveformViewer` now override `dragLeaveEvent()`
  and forward it to the helper before calling their base implementation.

The control is not persisted and has no MIDI mapping. Drop/load logic was not
changed.

Required source check:

```text
$ grep -rn track_drag_hover src
src/util/dnd.cpp:265:        ControlObject::set(ConfigKey(group, "track_drag_hover"), 1.0);
src/util/dnd.cpp:274:    ControlObject::set(ConfigKey(group, "track_drag_hover"), 0.0);
src/util/dnd.cpp:283:    ControlObject::set(ConfigKey(group, "track_drag_hover"), 0.0);
src/mixer/basetrackplayer.cpp:101:            ConfigKey(getGroup(), "track_drag_hover"));
```

`git diff --check` is clean. Nothing was committed or pushed.

## 2. Build commands

The environment variables used for both configure and build:

```bash
cd /path/to/mixxx-rb
export MIXXX_VCPKG_ROOT="$PWD/buildenv/mixxx-deps-2.5-arm64-osx-min1100-release-40c29ff"
export VCPKG_TARGET_TRIPLET=arm64-osx-min1100-release
```

Configure (exact command):

```bash
cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DMIXXX_VCPKG_ROOT="$MIXXX_VCPKG_ROOT" \
  -DVCPKG_TARGET_TRIPLET="$VCPKG_TARGET_TRIPLET" \
  -DMACOS_BUNDLE=ON \
  -DQT6=ON \
  -DQML=OFF \
  -DQTKEYCHAIN=OFF \
  -DBUILD_TESTING=OFF \
  -DBUILD_BENCH=OFF
```

Build (exact command; ccache was auto-detected and used):

```bash
export CCACHE_DIR="$PWD/.ccache"
export CCACHE_MAXSIZE=5G
ccache --set-config=max_size=5G
cmake --build build --parallel 12
```

The build completed with exit code 0 and no compile errors. The only linker
output was duplicate-library and section-alignment warnings.

Complete bundle installation, ad-hoc re-signing, and final test:

```bash
cmake --install build --prefix "$PWD/build/install"
codesign --force --deep --sign - build/install/Mixxx.app
./build/install/Mixxx.app/Contents/MacOS/Mixxx --version
```

`codesign --verify --deep --strict build/install/Mixxx.app` succeeds.

## 3. Where the app is

- Link output: `build/Mixxx.app`
- Complete, runnable bundle: `build/install/Mixxx.app` (152 MB, ad-hoc signed,
  includes `Contents/Resources`, `Contents/Frameworks` and `Info.plist`)

Version check:

```text
$ ./build/Mixxx.app/Contents/MacOS/Mixxx --version
Mixxx 2.5.6

$ ./build/install/Mixxx.app/Contents/MacOS/Mixxx --version
Mixxx 2.5.6
```

I also copied the completed bundle to a temporary path containing a space
(`build/verify/Mixxx RB.app`) and verified it launches `--version` there; the
temporary copy was removed afterward.

**The copy to `~/Applications/Mixxx RB.app` did not complete.** The workspace
file sandbox denied it with `Operation not permitted` / `file access denied
under workspace-write mode`. `danger-full-access` escalation was rejected
because no approval channel is available in this session. The destination does
not exist. To finish that step, run:

```bash
cd /path/to/mixxx-rb
ditto build/install/Mixxx.app "$HOME/Applications/Mixxx RB.app"
```

`/Applications/Mixxx.app` was not modified.

## 4. Failures and workarounds

1. **`tools/macos_buildenv.sh` does not support an arm64 host.** At 2.5.6 it
   only handles `HOST_ARCH=x86_64` and exits for `arm64`. I downloaded the
   same arm64 release environment the script would have selected
   (`mixxx-deps-2.5-arm64-osx-min1100-release-40c29ff.zip`) from
   `downloads.mixxx.org`, verified its SHA256 was
   `b76685e77f681baf8fdc5037297b0f16d323a405d09ce276d8844304530278e1`, and
   extracted it into `buildenv/`. No changes were made to the script.
2. **Homebrew permission errors.** `brew install ninja ccache` reported that
   several Homebrew cache/log/prefix directories were not writable. Despite
   the non-zero exit, `ninja 1.13.2` and `ccache 4.14.2` were installed and are
   the binaries CMake used.
3. **`BUILD_BENCH` defaults on when the benchmark package is present.**
   The first configure failed with `Benchmark needs Unittests` after I disabled
   tests. Reconfigured with `-DBUILD_TESTING=OFF -DBUILD_BENCH=OFF`.
4. **QML host tooling is x86_64-only in the prebuilt environment.** Qt's
   `qmlimportscanner` is an x86_64 binary and aborted under Rosetta with
   `Incompatible processor ... requires avx`. Since QML is optional for this
   task, I configured with `-DQML=OFF`. This also avoids the CMake
   `qt6_import_qml_plugins` finalization step.
5. **AGL framework was removed from the macOS 26 SDK.** The vcpkg Qt package
   adds `-framework AGL`, so the first link failed with
   `ld: framework 'AGL' not found`. I patched the downloaded environment's
   `installed/arm64-osx-min1100-release/share/Qt6/FindWrapOpenGL.cmake` to
   stop adding AGL (backup at `FindWrapOpenGL.cmake.orig`), reconfigured and
   relinked successfully.
6. **Ad-hoc signing with the Mixxx app-sandbox entitlement crashes on
   macOS 26.** `cmake --install` ad-hoc signs with
   `packaging/macos/Mixxx.entitlements`, which includes
   `com.apple.security.app-sandbox`. The first `--version` run of that bundle
   terminated in `libsecinit_appsandbox` (`EXC_BREAKPOINT`) before any GUI.
   I re-signed the bundle without entitlements
   (`codesign --force --deep --sign -`), after which `--version` works. No GUI
   was launched.
7. **Destination copy blocked by the sandbox** (see section 3). This is the
   only unfinished deliverable; the complete app bundle is ready in
   `build/install/Mixxx.app`.

## Jog display build

Implemented the new `<JogDisplay>` skin widget from
`RB_JOG_DISPLAY_SPEC.md`: a painter-drawn progress ring, 33⅓ rpm platter
marker, cue marker, slip ring, and centred BPM/tempo/range text. The
`LateNightRB` skin is not present in this repository, so no skin XML was
modified; the snippet for `LateNightRB/decks/deck_full.xml` is in section 5.

### 1. Diff summary

`git diff --stat` (20 files, 78 insertions, no deletions) contains the
previous 16-file drag-outline patch plus these tracked edits for the jog
display:

```text
 CMakeLists.txt                       |  1 +
 src/skin/legacy/legacyskinparser.cpp | 17 +++++++++++++++++
 src/skin/legacy/legacyskinparser.h   |  1 +
 src/skin/legacy/tooltips.cpp         |  3 +++
 4 files changed, 22 insertions(+)
```

Two new files are untracked (they do not appear in `git diff --stat`):

```text
 src/widget/wjogdisplay.h     163 lines
 src/widget/wjogdisplay.cpp   530 lines
```

What changed:

- `WJogDisplay` is a `WWidget` with a `ControlProxy` for `playposition`,
  `duration`, `cue_point`, `track_samplerate`, `track_loaded`, `play`,
  `slip_enabled`, `visual_bpm`, `rate`, `rateRange`, `rate_dir` and
  `track_color`.
- Outer ring: dim track ring, elapsed progress from 12 o'clock clockwise,
  optional track-colour tint via the `useTrackColor` qproperty.
- Spinning dot at
  `fmod(elapsedSeconds * (33.333/60) * 360, 360)`.
- Cue triangle at
  `rotationDeg + (cueSeconds - elapsedSeconds) * (33.333/60) * 360`, with
  `cueSeconds = cue_point / (track_samplerate * 2)`. Confirmed in
  `cuecontrol.cpp`/`cue.cpp` that `cue_point` is in engine stereo samples
  (`toEngineSamplePosMaybeInvalid()`) and `Cue::kNoPosition` is `-1.0`, so
  the marker is hidden when unset or no track is loaded.
- Slip mode draws a thin red inner ring.
- Centre text: large integer BPM plus smaller two decimals from
  `visual_bpm`; signed tempo percentage with one decimal from
  `rate * rateRange * 100 * rate_dir` (rounded the same way as
  `WNumberRate`); `±range` line from `rateRange * 100`.
- Repaint timer runs at 50 fps only while `play` is 1 and the widget is
  visible; stopped-state repaints happen only from control-change
  callbacks. BPM/tempo/range strings are cached so the paint path only
  uses QPainter primitives.
- QSS qproperties: `ringColor`, `ringTrackColor`, `markerColor`,
  `cueMarkerColor`, `slipColor`, `textColor`, `subTextColor`, `discColor`,
  `ringWidth` and `useTrackColor`.
- Parser registration in `legacyskinparser.cpp`/`.h` reads `<Group>` or
  `<Channel>` via `lookupNodeGroup()` like `RateRange`, and the CMake
  source list includes `src/widget/wjogdisplay.cpp`.
- Tooltip id `jog_display` added to `tooltips.cpp`.

`git diff --check` is clean. Nothing was committed or pushed.

### 2. Commands

```bash
cd /path/to/mixxx-rb
export CCACHE_DIR="$PWD/.ccache"
export CCACHE_MAXSIZE=5G
mkdir -p "$CCACHE_DIR"
cmake --build build --parallel 12
cmake --install build --prefix "$PWD/build/install"
codesign --force --deep --sign - build/install/Mixxx.app
codesign --verify --deep --strict build/install/Mixxx.app
./build/Mixxx.app/Contents/MacOS/Mixxx --version
./build/install/Mixxx.app/Contents/MacOS/Mixxx --version
```

Ninja automatically re-ran CMake after the `CMakeLists.txt` edit, then
rebuilt only `wjogdisplay.cpp`, `legacyskinparser.cpp`, the library and the
executable. The local `.ccache` directory was removed after the build.

### 3. Built app

- Link output: `build/Mixxx.app`
- Complete installed bundle: `build/install/Mixxx.app` (152 MB, arm64,
  ad-hoc signed, no entitlements)

Verification output:

```text
$ ./build/Mixxx.app/Contents/MacOS/Mixxx --version
Mixxx 2.5.6

$ ./build/install/Mixxx.app/Contents/MacOS/Mixxx --version
Mixxx 2.5.6

$ codesign --verify --deep --strict build/install/Mixxx.app
(exit 0, no output)

$ codesign -d --entitlements :- build/install/Mixxx.app
(no entitlements dictionary after the explicit re-sign)
```

`nm` on the installed executable lists `WJogDisplay::paintEvent`, and
`strings` contains the new `jog_display` tooltip text. No GUI was launched.

### 4. Workarounds

1. **ccache defaulted to `~/Library/Caches/ccache`.** The first build failed
   with `ccache: error: Operation not permitted`, and that location is both
   sandbox-blocked and outside the requested working area. I set
   `CCACHE_DIR="$PWD/.ccache"` (as in the previous build) and rebuilt
   successfully.
2. **`WWidget::setup()` is not virtual.** The first compile of the new widget
   failed because the header marked `setup()` as `override`. `WWidget` has no
   virtual setup; the parser calls each widget's setup directly. I removed
   `override`, after which compilation succeeded.
3. **Installed bundle had the app-sandbox entitlement again.**
   `cmake --install` ad-hoc signed with `packaging/macos/Mixxx.entitlements`.
   As in the previous build, I re-signed with
   `codesign --force --deep --sign -` and confirmed the entitlements
   dictionary is empty.
4. **Benign `--version` stderr.** Both binaries print missing `libjack`
   `dlopen` warnings and "Could not read .../Library/Application
   Support/Mixxx/mixxx.cfg". Both commands exit 0; no config was written and
   no GUI was started.

### 5. Skin XML snippet

Replace the plain `#RBJog` circle in
`LateNightRB/decks/deck_full.xml` with:

```xml
<JogDisplay>
  <ObjectName>RBJogDisplay</ObjectName>
  <TooltipId>jog_display</TooltipId>
  <Group><Variable name="Group"/></Group>
  <Size>104f,104f</Size>
</JogDisplay>
```

Optional styling via the enclosing `<Style>` block:

```css
#RBJogDisplay {
  qproperty-ringColor: #2f8cff;
  qproperty-ringTrackColor: #3a3a40;
  qproperty-markerColor: #ff2a2a;
  qproperty-cueMarkerColor: #ff2a2a;
  qproperty-slipColor: #ff2a2a;
  qproperty-textColor: #ffffff;
  qproperty-subTextColor: #9fd4ff;
  qproperty-discColor: #08080a;
  qproperty-ringWidth: 8;
  qproperty-useTrackColor: false;
}
```

## Hotplug build

Implemented `RB_HOTPLUG_SPEC.md`.

### 1. Diff summary

Hotplug-specific tracked changes (`git diff --stat` restricted to the files
below):

```text
 CMakeLists.txt                              |   3 +
 src/controllers/controllermanager.cpp       | 185 +++++++++++++++++++++++++++-
 src/controllers/controllermanager.h         |  17 +++
 src/controllers/dlgprefcontrollers.cpp      |  25 +++-
 src/controllers/dlgprefcontrollers.h        |   5 +
 src/controllers/midi/portmidienumerator.cpp |  12 ++
 src/controllers/midi/portmidienumerator.h   |   5 +
 src/coreservices.cpp                        |  27 ++++
 src/coreservices.h                          |   6 +
 src/preferences/dialog/dlgpreferences.cpp   |  28 +++-
 src/preferences/dialog/dlgpreferences.h     |   8 ++
 src/soundio/soundmanager.cpp                | 135 ++++++++++++++++++++
 src/soundio/soundmanager.h                  |  10 ++
 13 files changed, 457 insertions(+), 9 deletions(-)
```

Two new untracked files (they do not appear in `git diff --stat`):

```text
 src/soundio/coreaudiodevicewatcher.h     55 lines
 src/soundio/coreaudiodevicewatcher.cpp  161 lines
```

The full `git diff --stat` is 32 files, 542 insertions, 9 deletions. The
other tracked files are the earlier RB drag-outline and jog-display patches
already described above. For hotplug, the first CMake line in the restricted
stat is the earlier `wjogdisplay.cpp` entry; the two new lines are
`src/soundio/coreaudiodevicewatcher.{cpp,h}` under the non-iOS `APPLE` branch.

What changed:

- **New `CoreAudioDeviceWatcher` (`Q_OS_MACOS` only).** Registers
  `AudioObjectAddPropertyListenerBlock` on `kAudioObjectSystemObject` for
  `kAudioHardwarePropertyDevices` on the main dispatch queue. On every event
  it snapshots the current CoreAudio device names, accumulates names that
  disappeared, and emits `devicesChanged(QStringList removedDeviceNames)`
  once, 750 ms after the last event. Keeping the removed-name list for the
  whole burst makes a fast unplug/replug visible even when the device is
  already back when the debounce expires.
- **`SoundManager::slotHotplugDevicesChanged`.** Main-thread recovery. It
  reopens configured devices only when (a) a device in the current
  `SoundManagerConfig` is missing, (b) a configured CoreAudio device was seen
  in the removed list, or (c) `[SoundManager],status` is not CONNECTED. It
  calls the same `clearAndQueryDevices()` then `setupDevices()` path used by
  Sound Hardware preferences. On success it logs exactly
  `RB hotplug: reopened sound devices`. If the configured device is still
  missing it leaves the devices closed and waits for the next event; it never
  falls back to another device.
- **`SoundManager::relinkConfigDevicesToCurrentHardware`.** PortAudio indices
  are not stable across `Pa_Terminate()`/`Pa_Initialize()`. Before
  `setupDevices()` compares config IDs with hardware, the config's
  `SoundDeviceId`s are remapped to the new indices by unique device name (or
  matching ALSA hw name on ALSA).
- **`ControllerManager::slotHotplugRescan()`.** Controller-thread recovery.
  It skips while preferences are visible, ignores unrelated audio changes,
  closes all open controllers, calls `PortMidiEnumerator::reinitialize()`,
  then runs the existing `slotSetUpDevices()` logic to reload mappings and
  open devices again. It logs `RB hotplug: reopened controller <name>`.
- **`PortMidiEnumerator::reinitialize()`.** `Pm_Terminate(); Pm_Initialize();`
  after all PortMidi devices have been closed by the controller manager.
- **Preferences safety.** `DlgPreferences::isAnyDialogVisible()` is a
  `std::atomic<int>` maintained from GUI show/hide events. The controller
  thread reads it without touching widgets. `DlgPrefControllers` now creates
  its per-controller pages in `slotShow()` and destroys them in `slotHide()`,
  so a hidden preferences dialog holds no `Controller*` at all. While the
  dialog is visible the rescan is deferred and a 1 s retry timer on the
  controller thread retries until it is hidden. `DlgPreferences::removePageWidget()`
  now also removes the page from `m_allPages`, so destroyed controller pages
  are not later dereferenced by `pendingConfigValidOnAllPages()`.
- **`CoreServices` wiring.** The watcher is created at the end of
  `CoreServices::initialize()` and destroyed first in `finalize()`. A queued
  watcher connection runs the sound step on the main thread, records the
  removed names for the controller manager, and queues
  `slotHotplugRescan`.
- **CMake.** New watcher sources are added under the `APPLE` non-iOS branch.
  `CoreAudio` was already linked as a weak framework.

`git diff --check` is clean. Nothing was committed or pushed.

### 2. Thread model

| Code | Thread |
| --- | --- |
| CoreAudio listener block (`AudioObjectAddPropertyListenerBlock`) | macOS main dispatch queue |
| `CoreAudioDeviceWatcher::slotDeviceListChanged()` / `slotDebounceTimeout()` | Qt main (GUI) thread |
| `CoreServices` watcher lambda | Qt main (GUI) thread (queued connection) |
| `SoundManager::slotHotplugDevicesChanged()` | Qt main (GUI) thread |
| `clearAndQueryDevices()`, `queryDevices()`, `relinkConfigDevicesToCurrentHardware()`, `setupDevices()`, `closeDevices()` | Qt main (GUI) thread |
| `ControllerManager::setHotplugAudioDeviceNames()` | Caller is the GUI thread; only touches `m_hotplugAudioDeviceNames` under `m_mutex` |
| `ControllerManager::slotHotplugRescan()` | `Controller` `QThread` (HighPriority) |
| `slotSetUpDevices()`, `updateControllerList()`, `PortMidiEnumerator::queryDevices()`, `PortMidiEnumerator::reinitialize()` | `Controller` `QThread` |
| `DlgPreferences::onShow()` / `onHide()`, `DlgPrefControllers::slotShow()` / `slotHide()` | Qt main (GUI) thread |
| `DlgPreferences::isAnyDialogVisible()` | Any thread; atomic load only |
| `m_hotplugRetryTimer` | `Controller` `QThread` |

Ordering: the CoreAudio block only queues a call, so no CoreAudio or Qt
object is touched from the block. The main-thread watcher slot debounces and
emits. `CoreServices` first calls the sound-manager slot (which may block in
PortAudio while streams are closed/reopened), then stores the removed names
and queues the controller slot. The controller slot therefore always runs
after the audio step has returned, and it cannot run concurrently with the
sound manager.

Why there is no use-after-free with the preferences dialog closed:

1. All Controller object deletion/recreation happens on the `Controller`
   thread. The only other consumer of `Controller*` is the preferences UI on
   the GUI thread.
2. When the preferences dialog is hidden, it no longer holds any
   `Controller*`: `DlgPrefControllers::slotHide()` destroys all
   `DlgPrefController` pages. The visibility count is decremented only after
   those pages are gone, so the controller thread cannot start a rescan in
   the middle of that teardown.
3. When the preferences dialog is visible, `slotHotplugRescan()` returns
   before closing or deleting anything. The retry timer re-checks the atomic
   flag; it does not touch widgets.
4. If a rescan happened while the dialog was hidden, the subsequent
   `devicesChanged` signal (queued to the GUI thread) rebuilds the
   preferences pages from the new controller list on the next show.
5. The watcher is destroyed before `SoundManager` and `ControllerManager` in
   `CoreServices::finalize()`, so no queued hotplug event can reach destroyed
   managers.
6. PortMidi ports are closed before `Pm_Terminate()`, and the controller
   list is replaced only after the new enumeration completes.

The engine, decks, play state and loaded tracks are never touched by the
hotplug code. Playback keeps advancing on the network clock while the device
is absent.

### 3. Commands

```bash
cd /path/to/mixxx-rb
export MIXXX_VCPKG_ROOT="$PWD/buildenv/mixxx-deps-2.5-arm64-osx-min1100-release-40c29ff"
export VCPKG_TARGET_TRIPLET=arm64-osx-min1100-release
export CCACHE_DIR="$PWD/.ccache"
export CCACHE_MAXSIZE=5G

cmake --build build --parallel 12
cmake --install build --prefix "$PWD/build/install"
codesign --force --deep --sign - build/install/Mixxx.app
codesign --verify --deep --strict build/install/Mixxx.app
codesign -d --entitlements :- build/install/Mixxx.app
./build/Mixxx.app/Contents/MacOS/Mixxx --version
./build/install/Mixxx.app/Contents/MacOS/Mixxx --version
```

The incremental build regenerated CMake, compiled the new watcher, changed
sound/controller/preferences files, relinked `libmixxx-lib.a` and the app, and
exited 0. The only linker output was the existing duplicate-library and
section-alignment warnings. `codesign --verify --deep --strict` exits 0 and
the explicit re-sign leaves no entitlements dictionary. The installed bundle
is arm64 and reports `Mixxx 2.5.6`; no GUI was launched.

`nm` on the built executable contains
`CoreAudioDeviceWatcher`, `SoundManager::slotHotplugDevicesChanged`,
`SoundManager::relinkConfigDevicesToCurrentHardware`,
`ControllerManager::slotHotplugRescan` and
`PortMidiEnumerator::reinitialize`. The `RB hotplug:` log strings are present
in both `build/Mixxx.app` and `build/install/Mixxx.app`.

### 4. Risks

1. **Very fast drop entirely inside one main-loop stall.** If the main thread
   does not process the removal notification before the device is already
   back, the watcher sees only the final device list. Because the configured
   device is then present and `[SoundManager],status` may still be connected,
   the audio step can decide there is nothing to reopen. The 750 ms debounce
   and main-queue listener make this unlikely for a normal 1 s USB drop, and
   a changed PortAudio index is caught by the config relink, but it is not a
   hard guarantee.
2. **Device names are not unique.** The config relink only replaces an ID
   when exactly one current device has the same name (or the ALSA hw name
   matches). Two identical interfaces would keep their old ID and may make
   `setupDevices()` report the device missing.
3. **PortMidi re-initialisation is process-global.** `Pm_Terminate()` fails
   if any PortMidi stream is still open, so the controller manager closes
   every controller first. A future component that opens PortMidi outside
   `ControllerManager` would need the same treatment.
4. **HID is not re-initialised.** The DDJ-400 path is MIDI and is covered.
   HID devices are closed and re-opened through the existing enumerator, but
   `HidEnumerator` itself is not re-initialised.
5. **Controller-mapping wizard.** The learning wizard is a separate dialog
   that keeps its `Controller*` while it temporarily hides the preferences
   dialog. A hotplug exactly during the learning wizard would still
   invalidate that pointer. This is outside the prefs-dialog-visible guard.
6. **Brief audio gap.** Recovery goes through `clearAndQueryDevices()` and
   `setupDevices()`, so all sound devices are closed and reopened. This is
   the same path as Apply/Query in Sound Hardware preferences; decks keep
   running, but output is interrupted during the reopen.
7. **Unrelated changes while disconnected.** If `[SoundManager],status` is
   not CONNECTED for any reason, every debounced CoreAudio change will retry
   `setupDevices()`, including unrelated device changes. That is intentional
   retry behaviour but can cause repeated reopen attempts while no output is
   available.

## Inbox build

Files changed:
- `src/library/rbcommandinbox.h` (overwritten) and
  `src/library/rbcommandinbox.cpp` (new): folder watcher, debounced scan,
  100-track chunks, per-command result JSON.
- `src/coreservices.h` / `src/coreservices.cpp`: forward declaration and
  `std::unique_ptr<RbCommandInbox> m_pRbInbox`; created after `m_pLibrary`,
  reset at the start of `finalize()`.
- `CMakeLists.txt`: added `src/library/rbcommandinbox.cpp` to `mixxx-lib`.
- `tools/rb-inbox-add.sh`: new, executable; exercised with a temporary
  `$HOME` and quoting.

API calls used:
- `QDir(CmdlineArgs::Instance().getSettingsPath()).filePath("rb-inbox")`
- `m_pLibrary->trackCollectionManager()`
- `PlaylistDAO::getPlaylistIdFromName`, `createPlaylist`, `getTrackIds`,
  `appendTracksToPlaylist`
- `TrackCollectionManager::resolveTrackIdsFromUrls(urls, true)`

Build result:
- `cmake --build build --parallel 12` exit 0.
- `cmake --install build --prefix "$PWD/build/install"` exit 0.
- `codesign --force --deep --sign - build/install/Mixxx.app` exit 0;
  `codesign --verify --deep --strict` exit 0.
- `build/install/Mixxx.app/Contents/MacOS/Mixxx --version` prints
  `Mixxx 2.5.6` and exits 0. No GUI launch; `~/Applications` and the live
  `~/Library/Containers/org.mixxx.mixxx` were not touched.


## Auto audio build (2026-11-21)

Problem: live `soundconfig.xml` had no outputs, so Mixxx started with only the
network stream and showed the "no audio output" prompt even with the DDJ-400
plugged in.

Change (`src/soundio/soundmanager.{h,cpp}`):
- `applyRbAutoAudio()` runs in the `SoundManager` constructor and on CoreAudio
  hotplug. When eligible it routes Main to ch 1-2 and Headphones to ch 3-4 of
  the first output device matching `\b(DDJ|XDJ|DJM|CDJ)-`; with no controller
  it falls back to "…Speakers" (aggregate devices skipped).
- Eligible = no real outputs configured, or `[RB] AutoAudio 1`. The flag is set
  (and `mixxx.cfg` saved immediately) whenever auto routing runs, and cleared
  in `setConfig()` if the user picks different devices in Sound Hardware prefs.
- On hotplug in auto mode while not on a controller, devices are re-enumerated
  and reopened, so plugging the DDJ in mid-session switches to it. Unplugging
  the DDJ while on it keeps the existing "wait for it to return" behaviour.

Verified with `--settings-path` on a copy of the live settings: empty config →
DDJ main+headphones, no prompt, controller mapping opened; speakers config with
flag → switched to DDJ; flag persisted from an empty config. Not verified:
startup with the DDJ unplugged (speakers fallback) and live plug-in hotplug.
Backup of the pre-change diff: `backups/2026-11-21/pre-autoaudio.patch`.

## Rekordbox look-and-feel pass (2026-11-21)

Method: captured rekordbox 7 and Mixxx windows (`screencapture -l <windowid>`),
cropped matching regions side by side, and sampled pixel colours. Fonts taken
from the rekordbox binary (`.SFNSText`/`.SFNSDisplay` → macOS system font).
rekordbox's bundled image assets were not copied.

C++:
- Beat grid (`allshader/waveformrenderbeat.cpp`): hairline per beat with small
  inward triangles at top and bottom; downbeats (every 4th) white line + red
  triangles. Skin keys `BeatColor`, `BarColor`, `BarLineColor`.
- Until-mark readout: "<bars>.<beats>Bars" in rekordbox blue (glyph atlas
  extended with `-Bars`).
- Overview (`woverview.cpp`): `<BottomAligned>true</BottomAligned>` draws the
  waveform up from the bottom edge, no axis, played part desaturated.
- `WNumberPos`: `<DisplayMode>elapsed|remaining</DisplayMode>` and
  `<TimeStyle>rekordbox</TimeStyle>` (MM:SS.d).
- `WJogDisplay`: `qproperty-showTimes`.
- `WPushButton`: `topleft` state alignment (pad letters).
- Star rating: empty stars drawn as outlines.
- Skin parser: `{{Var}}` in `<Template src>` (left/right deck templates).

Skin/config (scripts in `tools/`; snapshot in `skin-work/LateNightRB/`):
- `tools/rb_skin/gen_deck.py` → `deck_full_left.xml` / `deck_full_right.xml`
  (deck 2 mirrored: CUE/PLAY | jog | SLIP/Q/MT | loop | pads; 4x2 pads).
- `tools/rb_skin/rb_parity.qss` appended to `style_palemoon.qss`.
- `tools/rb-apply-config.py`: stacked 3-band waveform, rekordbox key names,
  bars countdown, waveform gains, library row height/font.
- `tools/rb_skin/rb_library_columns.py`: column order # Preview Artwork Title
  Artist Album Genre BPM Key Rating Time Grouping (header protobuf in DB).
- `tools/rb_skin/apply_all.sh [--install] [tracks…]`: quit, install, re-apply
  everything, relaunch.

### Jog, overview, pads follow-up (2026-11-21)
- `WJogDisplay`: geometry measured from rekordbox (thin white ring 3.4%, blue
  ring at ~39% radius), notch is a gap, cue is a red diamond, BPM regular
  weight, tempo "0.0%" with red "±10".
- Overview: layered envelope (white = total, orange = low+mid share, blue =
  low share), 38% headroom, played part greyed.
- Waveform split default 146/644 (`[Skin],stackedWaveforms_splitSize`).
- `WHotcueButton` `<RekordboxStyle>`: dark pad, cue-coloured letter badge,
  MM:SS cue time.
- Pads: `WidgetStack` per deck bound to `[Skin],rb_padmode_deckN` (set by the
  DDJ-400 pad-mode buttons or the on-screen mode button): HOT CUE, BEAT LOOP
  (1/4–32, active outlined), BEAT JUMP (◀ 1/2/4/8 ▶), SAMPLER; KEYBOARD/PAD
  FX/KEY SHIFT show blank pads. Parser: `{{Var}}` in `currentpage`.

### Measured parity pass (2026-11-21)
Tools (in `tools/rb_skin/`):
- `measure.py rb.png mx.png boxes.json`: per-element ink height, ink colour,
  stroke-weight proxy and background from two window captures
  (`boxes.json` holds the element boxes in 1x points).
- `font_match.py crop.png=TEXT …`: renders the exact string in candidate
  fonts and scores width and shape against a rekordbox crop.
- `wave_palette.py rb.png mx.png rbBox mxBox`: share of blue, amber, brown and
  white waveform pixels, plus lane fill.

Findings:
- Font is Arial. `font_match.py` ranks Arial Regular first for list rows,
  digits and headers, and a bold grotesque for titles and buttons. The
  research agent confirmed it with `lsof` (rekordbox has `Arial.ttf` and
  `Arial Bold.ttf` open) and the rekordbox settings (`MenuFontName="Arial"`).
  rekordbox is JUCE 8.0.8.
- Waveform: Deep Symmetry beat-link (`WaveformFinder`/`WaveformDetailComponent`
  @1483c006) supplies the 3-band colours LOW #2053D9, MID #F2AA3C, overlap
  #A96B27 and HIGH #FFFFFF, plus the layering (blue/amber by which band
  dominates, brown overlap, white on top). Overview: cumulative 0.49/0.32/0.25.
  Implemented in `allshader/waveformrendererfiltered.cpp` (stacked) and
  `WOverview::drawNextPixmapPartRekordbox`. After the gain tune, the palette
  shares match within 2 percentage points and lane fill within 0.1.
- Text sizes now within ±8% of rekordbox, apart from loop size (+11%). Colours match
  (#878787 secondary, #e0e0e0 jog, #646464 pad letters, #f2f2f2 rows). Library rows
  are 15 pt.
- Inherited LateNight rules set Helvetica Neue weight 500 on every widget;
  explicit `font-weight: normal` was added where rekordbox is regular.
- Remaining gap: Qt glyph rasterisation stays heavier than JUCE (weight
  proxy ~0.43 vs ~0.30 on the same pad letter, same font and colour).
  `AppleFontSmoothing` 0 vs 2 gave byte-identical measurements, so the
  statically linked Qt ignores it. `NoSubpixelAntialias|PreferNoHinting` on the
  app font changed nothing measurable. Closing the gap needs Qt's text gamma
  (`FontSmoothingGamma` style hint) or a custom glyph path; Qt is prebuilt in
  `buildenv`, so that was not attempted.

### Live-set QA (2026-11-21)
- Speaker fix: rekordbox here sends master to the laptop speakers
  (`PCSpeakerSelected_23=1`, `MasterOutMode=2` in rekordbox3.settings).
  New `[RB] MainOnComputerSpeakers 1`: main on "MacBook Pro Speakers",
  headphones on DDJ-400 channels 3-4. Verified: 3 output devices opened, clock
  reference = MacBook Pro Speakers, DDJ-400 controller open.
- Unplug fallback: in auto mode, a missing controller re-routes main to the
  remaining device instead of waiting silently; the controller is re-added on
  replug.
- Controller hotplug: MIDI rescan retries every 1.5 s, up to 8 times, if the DDJ
  is not back yet (Fable review: the one-shot rescan could leave it dead).
- Fable review (no blocking issues for a normal set): stale builds in
  ~/Applications ("Mixxx RB.app", ".prev-*", "Mixxx Launcher.app") share the
  same settings; the inbox imports on the GUI thread; prefs Learning Wizard
  plus hotplug can dangle. Unplug/replug still needs a real hardware test.
