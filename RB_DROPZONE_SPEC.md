# Spec: whole-deck drop target + yellow outline (skin-only)

Files to edit (staged copies, the reviewer copies them back):
- `skin-work/deck_full.xml`
- `skin-work/style_palemoon.qss`

## Goal
Dropping a track anywhere on the deck box loads it into that deck, and while
a track is dragged over any part of it, a 2px yellow (#f5c400) outline draws
around the **whole deck box**. "Any part" means:
- the header,
- the overview,
- the hot cue list,
- the loop buttons,
- CUE/PLAY,
- the jog display,
- the SLIP/Q/MT column.

Today only the header and overview (`RBDropZone`) do this.

## How (no C++ changes)
1. **Make the deck a drop target.** In `deck_full.xml`, change the deck's
   outer `<WidgetGroup>` whose `<ObjectName>` is `RBDeck` into a
   `<TrackWidgetGroup>`:
   - keep `<ObjectName>RBDeck</ObjectName>` and its Layout, SizePolicy and
     Children;
   - add `<Group><Variable name="Group"/></Group>` and
     `<TrackColorAlpha>0</TrackColorAlpha>`, so it doesn't paint the track
     colour over the deck;
   - make sure the closing tag becomes `</TrackWidgetGroup>`.

   `WTrackWidgetGroup` already calls `setAcceptDrops(true)` and loads dropped
   tracks into its group. Qt passes drags that child widgets refuse up to this
   parent.
2. **Move the outline binding** from `RBDropZone` to `RBDeck`:
   - add this to the `RBDeck` element:
     ```xml
     <Connection>
       <ConfigKey><Variable name="Group"/>,track_drag_hover</ConfigKey>
       <BindProperty>highlight</BindProperty>
     </Connection>
     ```
   - remove the same `<Connection>` from the `RBDropZone` group. Keep the
     `RBDropZone` group itself; it's just a layout wrapper.
3. **QSS** in `style_palemoon.qss`:
   - replace the two `#RBDropZone` rules with
     `#RBDeck { border: 2px solid transparent; }` and
     `#RBDeck[highlight="1"] { border: 2px solid #f5c400; }`;
   - check that the existing `#RBDeck { background-color...; border: 1px solid #26262a; }`
     rule doesn't override this. Merge them, keeping the 2px transparent
     border so the layout doesn't shift when the outline turns on.

## Verify
- `xmllint --noout skin-work/deck_full.xml` passes.
- `grep -c track_drag_hover skin-work/deck_full.xml` is 1.
- Show a unified diff of both files against the originals in `skin-work/orig/`.
- Don't edit anything else.
