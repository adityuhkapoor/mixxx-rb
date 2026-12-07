#!/usr/bin/env python3
"""Generate rekordbox-layout deck templates for the LateNightRB skin.

Writes decks/deck_full_left.xml (decks 1/3) and decks/deck_full_right.xml
(decks 2/4, mirrored bottom row like rekordbox).
"""
import sys
from pathlib import Path

SKIN = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parents[2] / "res/skins/LateNightRB"

G = '<Variable name="Group"/>'
CH = '<Variable name="ChanNum"/>'


def btn(name, w, h, text, left, right=None, extra="", states=2, text_on=None, align="center"):
    t_on = text_on if text_on is not None else text
    conns = f'<Connection><ConfigKey>{G},{left}</ConfigKey><ButtonState>LeftButton</ButtonState></Connection>'
    if right:
        conns += f'<Connection><ConfigKey>{G},{right}</ConfigKey><ButtonState>RightButton</ButtonState></Connection>'
    st = "".join(
        f'<State><Number>{i}</Number><Text>{text if i == 0 else t_on}</Text><Alignment>{align}</Alignment></State>'
        for i in range(states))
    return f"""<PushButton><ObjectName>{name}</ObjectName><Size>{w}f,{h}f</Size>
  <NumberStates>{states}</NumberStates><RightClickIsPushButton>{'true' if right else 'false'}</RightClickIsPushButton>
  {st}{conns}{extra}</PushButton>"""


def header():
    return f"""
<WidgetGroup><ObjectName>RBHeader</ObjectName><Layout>horizontal</Layout><SizePolicy>me,f</SizePolicy>
 <MinimumSize>100,50</MinimumSize><MaximumSize>,50</MaximumSize><Children>
  <WidgetGroup><ObjectName>RBDeckNumber</ObjectName><Layout>vertical</Layout><Size>16f,44f</Size><Children>
    <Label><ObjectName>RBDeckNumberText</ObjectName><Size>16f,14f</Size><Text>{CH}</Text></Label>
    <WidgetGroup><SizePolicy>min,me</SizePolicy></WidgetGroup></Children></WidgetGroup>
  <WidgetGroup><ObjectName>RBCover</ObjectName><Layout>horizontal</Layout><Size>44f,44f</Size><Children>
    <CoverArt><TooltipId>coverart</TooltipId><Size>44f,44f</Size><Group>{G}</Group>
      <DefaultCover>skin:<Variable name="StyleScheme"/>/style/cover_default.svg</DefaultCover></CoverArt></Children></WidgetGroup>
  <WidgetGroup><ObjectName>RBTitleBlock</ObjectName><Layout>vertical</Layout><SizePolicy>me,min</SizePolicy><Children>
    <TrackProperty><ObjectName>RBTitle</ObjectName><Size>0me,26f</Size><TooltipId>track_title</TooltipId>
      <Property>title</Property><Alignment>left</Alignment><Elide>right</Elide><Channel>{CH}</Channel></TrackProperty>
    <WidgetGroup><Layout>horizontal</Layout><SizePolicy>me,f</SizePolicy><MaximumSize>,20</MaximumSize><Children>
      <TrackProperty><ObjectName>RBArtist</ObjectName><SizePolicy>me,f</SizePolicy><MinimumSize>40,20</MinimumSize>
        <MaximumSize>170,20</MaximumSize><Property>artist</Property><Elide>right</Elide><Channel>{CH}</Channel></TrackProperty>
      <Number><ObjectName>RBFileBpm</ObjectName><Size>64f,20f</Size><NumberOfDigits>2</NumberOfDigits>
        <Alignment>right</Alignment><Connection><ConfigKey>{G},bpm</ConfigKey></Connection></Number>
      <Key><ObjectName>RBKey</ObjectName><TooltipId>track_key</TooltipId><Group>{G}</Group><Size>52f,20f</Size>
        <Elide>right</Elide><Connection><ConfigKey>{G},key</ConfigKey></Connection></Key>
      <WidgetGroup><SizePolicy>me,min</SizePolicy></WidgetGroup></Children></WidgetGroup>
  </Children></WidgetGroup>
  <WidgetGroup><ObjectName>RBTimeBlock</ObjectName><Layout>horizontal</Layout><SizePolicy>min,min</SizePolicy><Children>
    <NumberPos><ObjectName>RBTimeRemain</ObjectName><TooltipId>track_time</TooltipId><Size>118f,44f</Size>
      <Alignment>right</Alignment><DisplayMode>remaining</DisplayMode><TimeStyle>rekordbox</TimeStyle>
      <Channel>{CH}</Channel><Connection><ConfigKey>{G},playposition</ConfigKey></Connection></NumberPos>
    <NumberPos><ObjectName>RBTimeElapsed</ObjectName><TooltipId>track_time</TooltipId><Size>70f,44f</Size>
      <Alignment>left</Alignment><DisplayMode>elapsed</DisplayMode><TimeStyle>rekordbox</TimeStyle>
      <Channel>{CH}</Channel><Connection><ConfigKey>{G},playposition</ConfigKey></Connection></NumberPos>
  </Children></WidgetGroup>
  <WidgetGroup><Size>14f,1min</Size></WidgetGroup>
  <WidgetGroup><ObjectName>RBSyncBlock</ObjectName><Layout>vertical</Layout><SizePolicy>min,min</SizePolicy><Children>
    <WidgetGroup><Layout>horizontal</Layout><Children>
      {btn('RBKeySync', 92, 24, 'KEY SYNC', 'sync_key', 'reset_key')}
      <WidgetGroup><Size>6f,1f</Size></WidgetGroup>
      {btn('RBBeatSync', 54, 24, 'BEAT&#10;SYNC', 'sync_enabled', 'sync_leader')}
    </Children></WidgetGroup>
    <WidgetGroup><Layout>horizontal</Layout><Children>
      {btn('RBSemiDown', 16, 20, '&#8249;', 'pitch_down', 'pitch_down_small')}
      <Key><ObjectName>RBKeyNow</ObjectName><TooltipId>track_key</TooltipId><Group>{G}</Group><Size>36f,20f</Size>
        <Elide>right</Elide><Connection><ConfigKey>{G},visual_key</ConfigKey></Connection></Key>
      <Number><ObjectName>RBKeyShift</ObjectName><Size>24f,20f</Size><NumberOfDigits>0</NumberOfDigits>
        <Connection><ConfigKey>{G},pitch_adjust</ConfigKey></Connection></Number>
      {btn('RBSemiUp', 16, 20, '&#8250;', 'pitch_up', 'pitch_up_small')}
      <WidgetGroup><Size>6f,1f</Size></WidgetGroup>
      <PushButton><ObjectName>RBMaster</ObjectName><Size>54f,18f</Size><NumberStates>3</NumberStates>
        <State><Number>0</Number><Text>MASTER</Text></State><State><Number>1</Number><Text>MASTER</Text></State>
        <State><Number>2</Number><Text>MASTER</Text></State>
        <Connection><ConfigKey>{G},sync_leader</ConfigKey><ButtonState>LeftButton</ButtonState></Connection></PushButton>
    </Children></WidgetGroup>
  </Children></WidgetGroup>
 </Children></WidgetGroup>"""


def overview():
    return f"""
<WidgetGroup><ObjectName>RBOverview</ObjectName><Layout>horizontal</Layout><SizePolicy>me,f</SizePolicy>
 <MinimumSize>100,46</MinimumSize><MaximumSize>,46</MaximumSize><Children>
  <SingletonContainer><ObjectName>DeckOverview{CH}</ObjectName></SingletonContainer></Children></WidgetGroup>"""


def pad(n):
    letter = "ABCDEFGH"[n - 1]
    st = "".join(
        f'<State><Number>{i}</Number><Text> {letter}</Text><Alignment>topleft</Alignment></State>' for i in range(3))
    return f"""<HotcueButton><TooltipId>hotcue</TooltipId><ObjectName>RBPad</ObjectName>
  <SizePolicy>me,me</SizePolicy><MinimumSize>40,36</MinimumSize><Group>{G}</Group><Hotcue>{n}</Hotcue>
  <RekordboxStyle>true</RekordboxStyle>
  <NumberStates>3</NumberStates><DimBrightThreshold><Variable name="DimBrightThresholdHotcueBtn"/></DimBrightThreshold>
  {st}</HotcueButton>"""


PAD_MODES = ["HOT CUE", "HOT CUE", "BEAT LOOP", "BEAT JUMP", "SAMPLER", "KEYBOARD", "PAD FX1", "PAD FX2", "KEY SHIFT"]
LOOP_SIZES = [("1/4", "0.25"), ("1/2", "0.5"), ("1", "1"), ("2", "2"),
              ("4", "4"), ("8", "8"), ("16", "16"), ("32", "32")]
JUMPS = [(1, "RBJumpArrowRed"), (2, "RBJumpArrowOrange"), (4, "RBJumpArrowOrange"), (8, "RBJumpArrowRed")]


def grid(cells_top, cells_bottom):
    return f"""<WidgetGroup><ObjectName>RBPadGrid</ObjectName><Layout>vertical</Layout><SizePolicy>me,me</SizePolicy><Children>
    <WidgetGroup><Layout>horizontal</Layout><SizePolicy>me,me</SizePolicy><Children>{cells_top}</Children></WidgetGroup>
    <WidgetGroup><Layout>horizontal</Layout><SizePolicy>me,me</SizePolicy><Children>{cells_bottom}</Children></WidgetGroup>
  </Children></WidgetGroup>"""


def hotcue_page():
    return grid("".join(pad(n) for n in range(1, 5)), "".join(pad(n) for n in range(5, 9)))


def loop_pad(label, size):
    return f"""<PushButton><ObjectName>RBLoopPad</ObjectName><SizePolicy>me,me</SizePolicy><MinimumSize>40,36</MinimumSize>
  <NumberStates>2</NumberStates>
  <State><Number>0</Number><Text>{label}</Text></State><State><Number>1</Number><Text>{label}</Text></State>
  <Connection><ConfigKey>{G},beatloop_{size}_toggle</ConfigKey><ButtonState>LeftButton</ButtonState><ConnectValueToWidget>false</ConnectValueToWidget></Connection>
  <Connection><ConfigKey>{G},beatloop_{size}_enabled</ConfigKey><ConnectValueFromWidget>false</ConnectValueFromWidget></Connection>
</PushButton>"""


def loop_page():
    cells = [loop_pad(l, v) for l, v in LOOP_SIZES]
    return grid("".join(cells[:4]), "".join(cells[4:]))


def jump_pair(n, arrow):
    def arr(direction, glyph):
        return f"""<PushButton><ObjectName>{arrow}</ObjectName><SizePolicy>me,me</SizePolicy><MinimumSize>20,36</MinimumSize>
  <NumberStates>1</NumberStates><State><Number>0</Number><Text>{glyph}</Text></State>
  <Connection><ConfigKey>{G},beatjump_{n}_{direction}</ConfigKey><ButtonState>LeftButton</ButtonState></Connection></PushButton>"""
    return f"""<WidgetGroup><ObjectName>RBJumpPair</ObjectName><Layout>horizontal</Layout><SizePolicy>me,me</SizePolicy><Children>
  {arr('backward', '&#9664;')}
  <Label><ObjectName>RBJumpNum</ObjectName><SizePolicy>min,me</SizePolicy><MinimumSize>16,36</MinimumSize><Text>{n}</Text></Label>
  {arr('forward', '&#9654;')}
</Children></WidgetGroup>"""


def jump_page():
    cells = [jump_pair(n, a) for n, a in JUMPS]
    return grid("".join(cells[:2]), "".join(cells[2:]))


def sampler_page(chan_offset):
    def sp(i):
        return f"""<PushButton><ObjectName>RBSamplerPad</ObjectName><SizePolicy>me,me</SizePolicy><MinimumSize>40,36</MinimumSize>
  <NumberStates>2</NumberStates>
  <State><Number>0</Number><Text> {i}</Text><Alignment>topleft</Alignment></State>
  <State><Number>1</Number><Text> {i}</Text><Alignment>topleft</Alignment></State>
  <Connection><ConfigKey>[Sampler{i}],cue_gotoandplay</ConfigKey><ButtonState>LeftButton</ButtonState><ConnectValueToWidget>false</ConnectValueToWidget></Connection>
  <Connection><ConfigKey>[Sampler{i}],play_indicator</ConfigKey><ConnectValueFromWidget>false</ConnectValueFromWidget></Connection>
</PushButton>"""
    return grid("".join(sp(i) for i in range(chan_offset + 1, chan_offset + 5)),
                "".join(sp(i) for i in range(chan_offset + 5, chan_offset + 9)))


def blank_page(name):
    cell = f"""<Label><ObjectName>RBPadBlank</ObjectName><SizePolicy>me,me</SizePolicy><MinimumSize>40,36</MinimumSize><Text></Text></Label>"""
    return grid(cell * 4, cell * 4)


def performance_page(key_shift=False):
    cells = []
    values = [-4, -3, -2, -1, 1, 2, 3, 4] if key_shift else ["0.125", "0.25", "0.5", "1", "2", "4", "8", "16"]
    for value in values:
        label = f"{value:+d}" if key_shift else f"ROLL {value}"
        control = "pitch_adjust" if key_shift else f"beatlooproll_{value}_activate"
        extra = f"<Transform><IsEqual>{(value + 3) / 6}</IsEqual></Transform><EmitOnDownPress>true</EmitOnDownPress>" if key_shift else "<EmitOnPressAndRelease>true</EmitOnPressAndRelease>"
        # pitch_adjust spans -3..3 semitones with out-of-bounds values enabled.
        cells.append(f"""<PushButton><ObjectName>RBPerformancePad</ObjectName><SizePolicy>me,me</SizePolicy><MinimumSize>40,36</MinimumSize>
          <NumberStates>1</NumberStates><State><Number>0</Number><Text>{label}</Text></State>
          <Connection><ConfigKey>{G},{control}</ConfigKey><ButtonState>LeftButton</ButtonState>{extra}<ConnectValueToWidget>false</ConnectValueToWidget></Connection></PushButton>""")
    return grid("".join(cells[:4]), "".join(cells[4:]))


def pads(mirror):
    sampler_offset = 8 if mirror else 0
    pages = [hotcue_page(), hotcue_page(), loop_page(), jump_page(), sampler_page(sampler_offset),
             blank_page("kb"), performance_page(), blank_page("fx2"), performance_page(True)]
    stack = f"""<WidgetStack currentpage="[Skin],rb_padmode_deck{{{{ChanNum}}}}" persist="false"><SizePolicy>me,me</SizePolicy>
    <Children>{''.join(f'<WidgetGroup><Layout>vertical</Layout><SizePolicy>me,me</SizePolicy><Children>{pg}</Children></WidgetGroup>' for pg in pages)}</Children>
  </WidgetStack>"""
    states = "".join(f'<State><Number>{i}</Number><Text>{m}  &#8964;</Text></State>' for i, m in enumerate(PAD_MODES))
    selector = f"""<PushButton><ObjectName>RBPadModeButton</ObjectName><Size>118f,24f</Size><NumberStates>9</NumberStates>
    {states}
    <Connection><ConfigKey>[Skin],rb_padmode_deck{CH}</ConfigKey><ButtonState>LeftButton</ButtonState></Connection></PushButton>"""
    spacer = '<WidgetGroup><SizePolicy>me,min</SizePolicy></WidgetGroup>'
    row = (spacer + selector) if mirror else (selector + spacer)
    return f"""
<WidgetGroup><ObjectName>RBPadArea</ObjectName><Layout>vertical</Layout><SizePolicy>me,min</SizePolicy><Children>
  {stack}
  <WidgetGroup><ObjectName>RBPadModeRow</ObjectName><Layout>horizontal</Layout><SizePolicy>me,f</SizePolicy>
    <MinimumSize>40,28</MinimumSize><MaximumSize>,28</MaximumSize><Children>{row}</Children></WidgetGroup>
</Children></WidgetGroup>"""


def loop_block():
    au = f"""<PushButton><ObjectName>RBLoopAuto</ObjectName><TooltipId>beatloop_activate</TooltipId><Size>40f,24f</Size>
  <NumberStates>2</NumberStates><RightClickIsPushButton>true</RightClickIsPushButton>
  <State><Number>0</Number><Text>AU</Text></State><State><Number>1</Number><Text>AU</Text></State>
  <Connection><ConfigKey>{G},beatloop_activate</ConfigKey><ButtonState>LeftButton</ButtonState><ConnectValueToWidget>false</ConnectValueToWidget></Connection>
  <Connection><ConfigKey>{G},beatlooproll_activate</ConfigKey><ButtonState>RightButton</ButtonState><ConnectValueToWidget>false</ConnectValueToWidget></Connection>
  <Connection><ConfigKey>{G},loop_enabled</ConfigKey><ConnectValueFromWidget>false</ConnectValueFromWidget></Connection></PushButton>"""
    return f"""
<WidgetGroup><ObjectName>RBLoopBlock</ObjectName><Layout>vertical</Layout><SizePolicy>min,min</SizePolicy><Children>
  <BeatSpinBox><TooltipId>beatloop_size</TooltipId><ObjectName>RBLoopSize</ObjectName><Size>86f,32f</Size>
    <Value>{G},beatloop_size</Value></BeatSpinBox>
  <WidgetGroup><Layout>horizontal</Layout><Children>
    {btn('RBJumpBack', 43, 30, '&#8249;', 'beatjump_backward', 'beatjump_1_backward')}
    {btn('RBJumpFwd', 43, 30, '&#8250;', 'beatjump_forward', 'beatjump_1_forward')}
  </Children></WidgetGroup>
  <WidgetGroup><Layout>horizontal</Layout><Children>
    {au}
    <WidgetGroup><Size>6f,1f</Size></WidgetGroup>
    {btn('RBReloop', 40, 24, 'MA', 'reloop_toggle', 'reloop_andstop')}
  </Children></WidgetGroup>
</Children></WidgetGroup>"""


def cue_play():
    return f"""
<WidgetGroup><ObjectName>RBCuePlay</ObjectName><Layout>vertical</Layout><SizePolicy>min,min</SizePolicy><Children>
  <Label><ObjectName>RBIntLabel</ObjectName><Size>44f,20f</Size><Text>INT &#8964;</Text></Label>
  <PushButton><TooltipId>cue_default_cue_gotoandstop</TooltipId><ObjectName>RBCue</ObjectName><Size>44f,44f</Size>
    <NumberStates>2</NumberStates><RightClickIsPushButton>true</RightClickIsPushButton>
    <State><Number>0</Number><Text>CUE</Text></State><State><Number>1</Number><Text>CUE</Text></State>
    <Connection><ConfigKey>{G},cue_default</ConfigKey><ButtonState>LeftButton</ButtonState></Connection>
    <Connection><ConfigKey>{G},cue_gotoandstop</ConfigKey><ButtonState>RightButton</ButtonState></Connection>
    <Connection><ConfigKey>{G},cue_indicator</ConfigKey><ConnectValueFromWidget>false</ConnectValueFromWidget></Connection></PushButton>
  <PushButton><TooltipId>play_cue_set</TooltipId><ObjectName>RBPlay</ObjectName><Size>44f,44f</Size>
    <NumberStates>2</NumberStates><RightClickIsPushButton>true</RightClickIsPushButton>
    <State><Number>0</Number><Text>&#9654;</Text></State><State><Number>1</Number><Text>&#9654;</Text></State>
    <Connection><ConfigKey>{G},play</ConfigKey><ButtonState>LeftButton</ButtonState><ConnectValueToWidget>false</ConnectValueToWidget></Connection>
    <Connection><ConfigKey>{G},cue_set</ConfigKey><ButtonState>RightButton</ButtonState></Connection>
    <Connection><ConfigKey>{G},play_latched</ConfigKey><ConnectValueFromWidget>false</ConnectValueFromWidget></Connection></PushButton>
</Children></WidgetGroup>"""


def jog():
    return f"""
<JogDisplay><ObjectName>RBJogDisplay</ObjectName><TooltipId>jog_display</TooltipId><Group>{G}</Group>
  <Size>124f,124f</Size></JogDisplay>"""


def right_buttons():
    return f"""
<WidgetGroup><ObjectName>RBRightButtons</ObjectName><Layout>vertical</Layout><SizePolicy>min,min</SizePolicy><Children>
  {btn('RBSlip', 44, 24, 'SLIP', 'slip_enabled')}
  <WidgetGroup><Size>1f,6f</Size></WidgetGroup>
  {btn('RBQuant', 44, 24, 'Q', 'quantize')}
  {btn('RBVinyl', 44, 22, 'CDJ', 'cdj_jog_vinyl_mode', text_on='VINYL')}
  <WidgetGroup><SizePolicy>min,me</SizePolicy></WidgetGroup>
  {btn('RBKeylock', 44, 24, 'MT', 'keylock')}
</Children></WidgetGroup>"""


def gap(w=8):
    return f'<WidgetGroup><Size>{w}f,1f</Size></WidgetGroup>'


def bottom(mirror):
    parts = [pads(mirror), gap(10), loop_block(), gap(10), cue_play(), gap(6), jog(), gap(6), right_buttons()]
    if mirror:
        parts = [right_buttons(), gap(6), jog(), gap(6), cue_play(), gap(10), loop_block(), gap(10), pads(mirror)]
        # rekordbox deck 2: CUE/PLAY | jog | SLIP Q MT | loop | pads
        parts = [cue_play(), gap(6), jog(), gap(6), right_buttons(), gap(10), loop_block(), gap(10), pads(mirror)]
    return f"""
<WidgetGroup><ObjectName>RBBottom</ObjectName><Layout>horizontal</Layout><SizePolicy>me,f</SizePolicy>
 <MinimumSize>100,140</MinimumSize><MaximumSize>,140</MaximumSize><Children>
 {''.join(parts)}
 </Children></WidgetGroup>"""


def deck(mirror):
    return f"""<!-- GENERATED by tools/rb_skin/gen_deck.py — edit the generator, not this file. -->
<Template>
 <WidgetGroup><ObjectName>DeckContainer</ObjectName><Layout>horizontal</Layout><SizePolicy>me,min</SizePolicy><Children>
  <TrackWidgetGroup><ObjectName>RBDeck</ObjectName><Layout>vertical</Layout><SizePolicy>me,min</SizePolicy>
   <Group>{G}</Group><TrackColorAlpha>0</TrackColorAlpha><Children>
    <WidgetGroup><ObjectName>RBDropZone</ObjectName><Layout>vertical</Layout><SizePolicy>me,min</SizePolicy><Children>
     {header()}
     {overview()}
    </Children></WidgetGroup>
    {bottom(mirror)}
   </Children>
   <Connection><ConfigKey>{G},track_drag_hover</ConfigKey><BindProperty>highlight</BindProperty></Connection>
  </TrackWidgetGroup>
 </Children></WidgetGroup>
</Template>
"""


for side, mirror in (("left", False), ("right", True)):
    out = SKIN / "decks" / f"deck_full_{side}.xml"
    out.write_text(deck(mirror))
    print("wrote", out)
