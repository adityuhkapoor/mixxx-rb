# Spec: rekordbox-style drop outline for Mixxx decks (custom build "Mixxx RB")

## Goal
When a track is dragged from the library (or Finder) over a deck, that deck's
track-info area shows a yellow outline, like rekordbox. The outline disappears
when the drag leaves the deck, is dropped, or is cancelled.

Base: Mixxx 2.5.6 source, already cloned at `~/dev/projects/mixxx-rb`
(tag 2.5.6, commit 3ebac44). macOS 26, Apple Silicon, Xcode installed,
cmake via Homebrew. ninja and ccache are not installed yet.

## Part 1: code change (keep it small and contained)

1. **New control per deck/sampler/preview player:** `[ChannelN],track_drag_hover`
   (and the same for samplers and preview decks, since they all use
   `BaseTrackPlayerImpl`).
   - Add `std::unique_ptr<ControlObject> m_pTrackDragHover;` to
     `BaseTrackPlayerImpl` in `src/mixer/basetrackplayer.h`.
   - Create it in the constructor in `src/mixer/basetrackplayer.cpp` with
     `ConfigKey(getGroup(), "track_drag_hover")`, default 0. Read-only from the
     skin's point of view, so no persistence and no midi learn needed.

2. **Set and clear it from the drag helper**, in `src/util/dnd.h/.cpp`
   (`DragAndDropHelper`):
   - In `handleTrackDragEnterEvent(pEvent, group, pConfig)`: if the event is
     accepted (a loadable track), set `ConfigKey(group, "track_drag_hover")` to 1.
     Use `ControlObject::set(...)` (static) or a `ControlProxy`; it must be a
     no-op if the control doesn't exist.
   - Add `static void handleTrackDragLeaveEvent(const QString& group);` that sets
     it to 0.
   - In `handleTrackDropEvent(...)`: set it to 0 (whether the drop loads or not).

3. **Forward drag-leave from every widget that already handles drag-enter.**
   These files call `handleTrackDragEnterEvent` today:
   - `src/widget/wcoverart.cpp`
   - `src/widget/woverview.cpp`
   - `src/widget/wspinnybase.cpp`
   - `src/widget/wtrackproperty.cpp`
   - `src/widget/wtrackwidgetgroup.cpp`
   - `src/widget/wwaveformviewer.cpp`

   In each one, add `void dragLeaveEvent(QDragLeaveEvent* pEvent) override;`
   to the class in its header, calling
   `DragAndDropHelper::handleTrackDragLeaveEvent(m_group)` and then the base
   class implementation (or `pEvent->accept()`). Use the same group member the
   widget already passes to `handleTrackDragEnterEvent`.

Rules:
- No behaviour change other than the new control. Don't touch the drop and
  load logic.
- Follow the file's existing style. No new dependencies.
- Moving between two child widgets of the same deck fires leave then enter.
  That flicker is acceptable.

## Part 2: build

- Use Mixxx's own macOS build environment: `source tools/macos_buildenv.sh setup`
  (it downloads the prebuilt vcpkg dependencies, about 1–2 GB, into
  `buildenv/`). Install `ninja` and `ccache` with Homebrew if needed.
- Configure a release build in `build/`, following the 2.5 macOS build docs or
  the CI workflow `.github/workflows/build.yml` for the arm64 macOS job:
  cmake with Ninja, `CMAKE_BUILD_TYPE=RelWithDebInfo`, the toolchain/env vars
  that `macos_buildenv.sh setup` exports, `-DMACOS_BUNDLE=ON`, and `-DQTKEYCHAIN=OFF`
  if keychain causes trouble. Don't enable anything else optional that needs
  extra dependencies.
- Build it. Produce the app bundle `build/mixxx.app` (or whatever the bundle
  target is called). If code signing is required, sign ad hoc (`codesign -s -`).
- Copy the result to `~/Applications/Mixxx RB.app`. **Do not touch
  `/Applications/Mixxx.app`** (the official build stays installed).

## Part 3: verify (report results honestly)
- The build finishes with no errors. Report the exact cmake and build commands
  you used.
- `~/Applications/Mixxx RB.app/Contents/MacOS/mixxx --version` (or the
  equivalent) runs.
- `grep -rn track_drag_hover src` shows the new control, and `git diff --stat`
  is limited to the files listed above (plus their headers).
- Do NOT launch the GUI app against the user's settings. The reviewer will do
  the GUI test.

## Out of scope (the reviewer will do these)
- The skin change (yellow border on the deck header bound to
  `[ChannelN],track_drag_hover`).
- Launching with the user's settings path
  (`--settings-path ~/Library/Containers/org.mixxx.mixxx/Data/Library/Application Support/Mixxx/`).

## Deliverable
A short report:
1. The diff summary.
2. The build commands.
3. Where the app is.
4. Anything that failed or that you worked around.
