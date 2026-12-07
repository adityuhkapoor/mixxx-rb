# Spec: rekordbox-style jog display widget for Mixxx RB

## Goal
A new skin widget, `<JogDisplay>`, that draws a rekordbox / CDJ style jog
display for one deck:
- a ring showing track progress,
- a red marker that spins like a platter while the track plays,
- a cue marker on the ring,
- the BPM and tempo info in the centre.

It replaces the plain CSS circle now used in the skin (`#RBJog` in
`LateNightRB/decks/deck_full.xml`).

Draw it in code with QPainter. **Do not copy any rekordbox or Pioneer
artwork.** The design is described below.

Base: `~/dev/projects/mixxx-rb`. This is Mixxx 2.5.6 with the drag-outline
patch, uncommitted, already built in `build/`. See `RB_BUILD_REPORT.md` for
how it was configured and built (arm64 buildenv, QML=OFF, AGL patch, signing
without entitlements). Reuse that `build/` directory; don't reconfigure from
scratch unless needed.

## Behaviour (from the rekordbox 6 manual, JOG panel, and its screenshots)

**Outer ring (progress).**
- A thick ring around the edge.
- The track-colour part shows **elapsed** position from 12 o'clock clockwise;
  the rest is a dim track.
- With no track loaded, the whole ring is dim.

**Spinning marker.**
- A small bright red dot or bar on the ring at angle
  `rotationDeg = fmod(elapsedSeconds * (33.333/60.0) * 360.0, 360.0)`.
  That is 33⅓ rpm, so it spins while playing and stops when paused.
- `elapsedSeconds = playposition * duration`.

**Cue marker.**
- A small red triangle just inside the ring, at the angle the main cue point
  would sit on a spinning platter:
  `cueDeg = rotationDeg + (cueSeconds - elapsedSeconds) * (33.333/60) * 360`,
  where `cueSeconds = cue_point / (track_samplerate * 2)`. `cue_point` is in
  stereo samples; confirm the unit in `cuecontrol.cpp` and `enginebuffer.cpp`.
- Hide it when `cue_point` is -1 or no track is loaded.

**Slip.** When `slip_enabled` is 1, draw a thin inner ring in red, as
rekordbox does.

**Centre text.**
- Line 1: BPM, large, integer part bigger than the 2 decimals
  (e.g. **128**.00). Use `visual_bpm`.
- Line 2: tempo change in % with one decimal (signed, e.g. "+1.5%"), computed
  as `rate * rateRange * 100 * rate_dir` (check how `WNumberRate` computes it
  and match that).
- Line 3, small: the tempo range, "±10".

**Repaint.**
- Only while playing, at about 30–60 fps (QTimer, or Mixxx's guiTick if easy).
- When stopped, repaint only on control changes.
- Must be cheap: no allocations per frame beyond QPainter basics.

## Styling hooks (qproperties, settable from QSS)
`ringColor` (progress, default `#2f8cff`), `ringTrackColor` (default
`#3a3a40`), `markerColor` (default `#ff2a2a`), `cueMarkerColor` (default
`#ff2a2a`), `slipColor` (default `#ff2a2a`), `textColor` (default `#ffffff`),
`subTextColor` (default `#9fd4ff`), `ringWidth` (int px, default 8).
- Background is transparent except a filled dark disc inside the ring
  (`discColor`, default `#08080a`).
- Use the widget font for text, scaled to the widget size.

## Implementation
1. **New files:** `src/widget/wjogdisplay.h` and `src/widget/wjogdisplay.cpp`.
   - Class `WJogDisplay : public WWidget` (or QWidget plus the usual
     `setup(const QDomNode&, const SkinContext&)` pattern; follow `WRateRange`
     or `WSpinnyBase` for the conventions).
   - Constructor takes the group string.
   - Use `ControlProxy` / `PollingControlProxy` for:
     - `[ChannelN]`: `playposition`, `duration`, `cue_point`,
       `track_samplerate`, `track_loaded`, `play`, `slip_enabled`,
       `visual_bpm`, `rate`, `rateRange`, `rate_dir`, `track_color` (optional,
       to tint the ring with the track colour if set and the `useTrackColor`
       qproperty is true; default false).
2. **Parser:** add `JogDisplay` to `src/skin/legacy/legacyskinparser.cpp`
   (next to `RateRange` / `Spinny`), reading `<Group>` or `<Channel>` the way
   `RateRange` does. Add a `parseJogDisplay` declaration in the header.
3. **Build:** add the .cpp to `CMakeLists.txt` next to `src/widget/wraterange.cpp`.
4. **Tooltip:** add a tooltip id `jog_display` in `src/skin/legacy/tooltips.cpp`
   (one line: "Jog display: track progress, platter position, cue point, BPM
   and tempo").
5. **Style:** keep to the file's existing style. No new dependencies.

## Build and verify
- Build incrementally in `build/` (ninja), then `cmake --install build` the way
  `RB_BUILD_REPORT.md` describes. Re-sign the installed bundle **without
  entitlements** (`codesign --force --deep --sign -`), as in the previous build.
- Don't copy to `~/Applications` (the reviewer does it). Don't launch the GUI.
- Check that `--version` on the built binary runs.
- `git diff --stat`: only the new files plus the parser, tooltips and CMake
  edits on top of the previous drag patch.

## Deliverable
Append a "Jog display build" section to `RB_BUILD_REPORT.md`:
1. The diff summary.
2. The commands.
3. The path of the built `.app`.
4. Anything you worked around.
5. The exact skin XML snippet to use the widget, e.g.:
```xml
<JogDisplay>
  <ObjectName>RBJogDisplay</ObjectName>
  <TooltipId>jog_display</TooltipId>
  <Group><Variable name="Group"/></Group>
  <Size>104f,104f</Size>
</JogDisplay>
```
