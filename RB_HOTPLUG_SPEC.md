# Spec: auto-reconnect the DJ controller (audio + MIDI) after a USB drop (Mixxx RB)

## Problem (reproduced by the user)
On macOS, if the DDJ-400's USB cable drops for a second and comes back, Mixxx
2.5.6 never re-opens it:
- **Audio:** the PortAudio stream to "DDJ-400 Audio Out" is dead, so there is
  no main or headphone output.
- **Controller:** the PortMidi device is dead, so pads, faders and jogs do
  nothing.

Only a full Mixxx restart recovers, which unloads every deck. Mixxx doesn't
hot-plug devices:
- `ControllerManager::updateControllerList()` says "only called on startup";
- PortAudio and PortMidi cache the device list at initialise time.

## Goal
When a configured sound device or enabled controller disappears and comes
back, Mixxx RB re-opens it automatically, typically within 1–2 s:
- **without** restarting;
- **without** unloading or stopping decks (the engine keeps running; audio
  resumes as soon as the device is back);
- **without** any dialog.

## Design (keep it small and safe)
Base: `~/dev/projects/mixxx-rb` (Mixxx 2.5.6 plus the earlier uncommitted
RB patches). Build as in `RB_BUILD_REPORT.md` (arm64 buildenv, `build/`,
QML=OFF, AGL patch, re-sign without entitlements).

1. **Device-change detection (macOS):** a small `CoreAudioDeviceWatcher`
   (new files `src/soundio/coreaudiodevicewatcher.{h,cpp}`, `Q_OS_MACOS` only)
   that registers an `AudioObjectAddPropertyListenerBlock` on
   `kAudioObjectSystemObject` for `kAudioHardwarePropertyDevices`. It emits a
   Qt signal (queued to the main thread) whenever the device list changes.
   Debounce it: coalesce events and act ~750 ms after the last change, since
   USB re-enumeration fires several events. Link `CoreAudio`
   (`-framework CoreAudio`, already linked by PortAudio; confirm in CMake).
2. **Audio recovery (main thread, in `SoundManager`):** on a debounced change:
   - if any device in the current `SoundManagerConfig` was missing and is now
     present again, **or** the sound status is error/disconnected, call
     `clearAndQueryDevices()` then `setupDevices()`. This is the same path the
     Sound Hardware preferences Apply/Query uses.
   - Log one Info line, `"RB hotplug: reopened sound devices"`.
   - If the configured device is still missing, do nothing and keep waiting.
     Don't fall back to other devices.
3. **Controller recovery (in the controller thread):** after audio is handled:
   - Invoke a new `ControllerManager::slotHotplugRescan()` via
     `QMetaObject::invokeMethod(..., Qt::QueuedConnection)`; ControllerManager
     lives on its own thread.
   - It closes open controllers, re-initialises PortMidi so new devices are
     seen (add `PortMidiEnumerator::reinitialize()` doing
     `Pm_Terminate(); Pm_Initialize();`, only after all its devices are
     closed), then runs the existing `slotSetUpDevices()` logic. That reloads
     the configured mapping and opens the device again.
   - Do the same for the HID enumerator only if needed; the DDJ-400 uses MIDI.
     Keep HID unchanged unless trivial.
   - **Safety:** skip the controller rescan while the Preferences dialog is
     open (`DlgPreferences` visible). Retry on the next device change or after
     the dialog closes, because the prefs dialog holds controller pointers
     (see the comment in `updateControllerList`).
   - Only rescan controllers if the set of enabled controller names changed
     (device gone → back). Don't churn on unrelated audio device changes
     (AirPods connecting and so on).
   - Log `"RB hotplug: reopened controller <name>"`.
4. **Engine state:** don't touch decks, the play state or loaded tracks.
   Playback position keeps advancing while the device is gone, which is
   acceptable. Mixxx's normal behaviour without output already continues the
   engine via the network clock.

## Wiring
- Create the watcher in `CoreServices` (or `SoundManager`) after the sound
  manager and controller manager exist. Connect it to a `CoreServices` (or
  `SoundManager`) slot that runs the audio step, then queues the controller
  step.
- Add the new .cpp files to `CMakeLists.txt` under an `APPLE` condition.

## Verify
- Build incrementally, then `cmake --install build --prefix "$PWD/build/install"`.
- Re-sign the bundle without entitlements.
- Don't copy to ~/Applications and don't launch the GUI; the reviewer does
  both.
- `git diff --stat` shows only the files named above plus CMake.
- Explain in the report:
  - exactly which functions run on which thread;
  - why there is no use-after-free with the prefs dialog closed.

## Deliverable
Append a "Hotplug build" section to `RB_BUILD_REPORT.md` with:
1. The diff summary.
2. The thread model.
3. The commands.
4. Any risks you saw.
