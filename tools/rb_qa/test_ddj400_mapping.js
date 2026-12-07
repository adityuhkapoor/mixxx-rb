// Deterministic routing/state tests; no MIDI device required.
const fs = require('fs'), vm = require('vm'), assert = require('assert');
const values = new Map(), calls = [], midiSent = [], timers = new Map(); let timer = 0;
const engine = new Proxy({
    getValue: (g, k) => values.get(g + ',' + k) || 0,
    setValue: (g, k, v) => { values.set(g + ',' + k, v); calls.push([g, k, v]); },
    setParameter: (g, k, v) => values.set(g + ',' + k, v),
    beginTimer: (ms, fn) => { timers.set(++timer, fn); return timer; },
    stopTimer: id => timers.delete(id),
    isScratching: () => false,
    brake: (d, on, f) => calls.push(['brake', d, on, f]),
    spinback: (d, on, f) => calls.push(['spinback', d, on, f]),
}, { get: (o, k) => o[k] || ((...args) => calls.push([k, ...args])) });
const ctx = {
    engine,
    midi: {
        trySendShortMsg: (s, c, v) => midiSent.push([s, c, v]),
        sendSysexMsg: () => {},
    },
    script: {
        toggleControl: (g, k) => engine.setValue(g, k, engine.getValue(g, k) ? 0 : 1),
    },
};
vm.createContext(ctx);
vm.runInContext(fs.readFileSync('res/controllers/Pioneer-DDJ-400-RB-script.js', 'utf8'), ctx);
const p = ctx.PioneerDDJ400, g = '[Channel1]';
p.init();
assert.equal(engine.getValue('[EffectRack1_EffectUnit1]', 'focused_effect'), 1);
assert.equal(engine.getValue(g, 'cdj_jog_vinyl_mode'), 1);
assert(midiSent.some(([s, c, v]) => s === 0x90 && c === 0x17 && v === 0x7F));
assert(midiSent.some(([s, c, v]) => s === 0x91 && c === 0x17 && v === 0x7F));

// 1. Native C++ CDJ jog routing when cdj_jog_bypass === 0
engine.setValue(g, 'cdj_jog_bypass', 0);
p.jogTurn(0, 0x21, 65, 0xB0, g); assert.deepEqual(calls.pop(), ['cdjJogTurn', 1, 1, false, false]);
p.jogTurn(0, 0x22, 63, 0xB0, g); assert.deepEqual(calls.pop(), ['cdjJogTurn', 1, -1, true, false]);
p.jogTurn(0, 0x23, 65, 0xB0, g); assert.deepEqual(calls.pop(), ['cdjJogTurn', 1, 1, true, false]);
p.jogSearch(0, 0x29, 65, 0xB0, g); assert.deepEqual(calls.pop(), ['cdjJogTurn', 1, 1, false, true]);
p.jogSearch(0, 0x26, 63, 0xB0, g); assert.deepEqual(calls.pop(), ['cdjJogTurn', 1, -1, false, true]);
p.jogTouch(0, 0x67, 127, 0x90, g); assert.deepEqual(calls.pop(), ['cdjJogTouch', 1, true, true]);

// 2. Live JS Rekordbox 7 1000Hz C++ scratchEnable/scratchTick jog parity when cdj_jog_bypass === 1
engine.setValue(g, 'cdj_jog_bypass', 1);
engine.setValue(g, 'play', 1);
engine.setValue(g, 'duration', 180);
engine.setValue(g, 'playposition', 0.25);
calls.length = 0;
p.jogTouch(0, 0x36, 127, 0x90, g);
assert(calls.some(c => c[0] === 'scratchEnable' && c[1] === 1 && c[2] === 720 && c[5] === 0.0125 && c[6] === false));
assert.equal(engine.getValue(g, 'scratch2'), 0);
p.jogTurn(0, 0x22, 66, 0xB0, g);
assert(calls.some(c => c[0] === 'scratchTick' && c[1] === 1 && c[2] === 2));
p.jogTouch(0, 0x36, 0, 0x90, g);
assert(calls.some(c => c[0] === 'scratchDisable' && c[1] === 1));
// Outer rim pitch bend while playing must be bounded and never reverse (after 80ms release guard)
p.rbJogState[1].guardUntilMs = 0;
p.jogTurn(0, 0x21, 66, 0xB0, g);
assert(engine.getValue(g, 'wheel') > 0 && engine.getValue(g, 'wheel') <= 0.35);
const posBefore = engine.getValue(g, 'playposition');
p.jogSearch(0, 0x26, 74, 0xB0, g);
assert(engine.getValue(g, 'playposition') > posBefore);
p.vinylToggle(0, 0x50, 127, 0x90, g);
assert.equal(engine.getValue(g, 'cdj_jog_vinyl_mode'), 0);
assert(midiSent.some(([s, c, v]) => s === 0x90 && c === 0x17 && v === 0x00));
p.vinylToggle(0, 0x50, 127, 0x90, g);
assert.equal(engine.getValue(g, 'cdj_jog_vinyl_mode'), 1);

// 3. 14-bit TempoSlider (normal + Shift)
p.tempoSliderLSB(0, 0x20, 127, 0xB0, g); assert.equal(engine.getValue(g, 'rate'), 0);
for (const [raw, expected] of [[0, 1], [8192, 0], [16383, -1]]) {
    p.tempoSliderMSB(0, 0x00, raw >> 7, 0xB0, g);
    p.tempoSliderLSB(0, 0x20, raw & 127, 0xB0, g);
    assert.equal(engine.getValue(g, 'rate'), expected);
}
p.tempoSliderMSB(0, 0x05, 0, 0xB0, g);
p.tempoSliderLSB(0, 0x25, 0, 0xB0, g);
assert.equal(engine.getValue(g, 'rate'), 1);

// 4. Deck-local beatjump, loop timer & 4-beat long press, loop half/double
p.increaseBeatjumpSizes(0, 0, 127, 0, g);
assert.equal(p.beatjumpSizes[g][0x21], 16);
assert.equal(p.beatjumpSizes['[Channel2]'][0x21], 1);
p.loopInPressed(0, 0x10, 127, 0, g); p.loopInPressed(0, 0x10, 0, 0, g);
assert(calls.some(c => c[1] === 'loop_in'));
p.loopInPressed(0, 0x10, 127, 0, g); timers.get(timer)();
assert.equal(engine.getValue(g, 'beatloop_4_activate'), 1);
engine.setValue(g, 'beatloop_4_activate', 0);
p.fourBeatLoopLongPress(0, 0x14, 127, 0x90, g);
assert.equal(engine.getValue(g, 'beatloop_4_activate'), 1);
p.cueLoopCallLeft(0, 0x12, 127, 0x90, g); assert.equal(engine.getValue(g, 'loop_scale'), 0.5);
p.cueLoopCallRight(0, 0x13, 127, 0x90, g); assert.equal(engine.getValue(g, 'loop_scale'), 2.0);

// 5. Browser zoom, browse view toggle, fader start, Beat FX auto/tap beat
engine.setValue('[Channel1]', 'waveform_zoom', 5);
engine.setValue('[Channel2]', 'waveform_zoom', 5);
p.waveformZoom(6, 0x64, 65, 0xB6, '[Master]');
assert.equal(engine.getValue('[Channel1]', 'waveform_zoom'), 6);
assert.equal(engine.getValue('[Channel2]', 'waveform_zoom'), 6);
p.waveformZoom(6, 0x64, 63, 0xB6, '[Master]');
assert.equal(engine.getValue('[Channel1]', 'waveform_zoom'), 5);
p.toggleBrowseView(6, 0x7A, 127, 0x96, '[Skin]');
assert.equal(engine.getValue('[Skin]', 'show_maximized_library'), 1);
engine.setValue(g, 'play', 0);
p.faderStartPlay(0, 0x66, 127, 0x90, g); assert.equal(engine.getValue(g, 'play'), 1);
p.faderStartCue(0, 0x52, 127, 0x90, g); assert.equal(engine.getValue(g, 'cue_gotoandstop'), 1);
p.beatIndex = 4;
p.beatFxAutoBeat(4, 0x66, 127, 0x94, '[EffectRack1_EffectUnit1]'); assert.equal(p.beatIndex, 2);
p.beatFxTapBeat(4, 0x6B, 127, 0x94, '[EffectRack1_EffectUnit1]'); assert.equal(engine.getValue(g, 'bpm_tap'), 1);

// 6. Pad FX1, Pad FX2, Keyboard, Key Shift
p.padFx(7, 0x10, 127, 0x97, g); assert.equal(engine.getValue(g, 'beatlooproll_0.125_activate'), 1);
p.padFx(7, 0x10, 0, 0x97, g); assert.equal(engine.getValue(g, 'beatlooproll_0.125_activate'), 0);
p.padFx2(7, 0x50, 127, 0x97, g); assert.equal(engine.getValue(g, 'reverseroll'), 1);
p.padFx2(7, 0x53, 127, 0x97, g); assert.equal(engine.getValue(g, 'slip_enabled'), 1);
p.padFx2(7, 0x54, 127, 0x97, g); assert.equal(engine.getValue(g, 'beatlooproll_0.25_activate'), 1);
engine.setValue(g, 'hotcue_1_enabled', 1);
p.keyboardPad(7, 0x43, 127, 0x97, g);
assert.equal(engine.getValue(g, 'pitch_adjust'), 3);
assert.equal(engine.getValue(g, 'hotcue_1_activate'), 1);
p.keyboardPad(8, 0x42, 127, 0x98, g);
assert.equal(engine.getValue(g, 'pitch_adjust'), -5);
p.keyShift(7, 0x70, 127, 0x97, g); assert.equal(engine.getValue(g, 'pitch_adjust'), -4);
p.keyShift(7, 0x77, 127, 0x97, g); assert.equal(engine.getValue(g, 'pitch_adjust'), 4);

p.shutdown(); assert(p.closing);
console.log('PASS: CDJ jog routing + RB7 JS jog parity, shift/rim, 14-bit fader, loop/FX/fader-start, keyboard/padFx2/keyShift pads and shutdown');

// 7. XML structural assertions for Rekordbox 7 parity bindings & LEDs
const xml = fs.readFileSync('res/controllers/Pioneer-DDJ-400-RB.midi.xml', 'utf8');
const controls = [...xml.matchAll(/<control>([\s\S]*?)<\/control>/g)].map(m => m[1]);
const outputs = [...xml.matchAll(/<output>([\s\S]*?)<\/output>/g)].map(m => m[1]);
const findCtrl = (status, note) => controls.find(c =>
    parseInt(c.match(/<status>(.*?)<\/status>/)[1], 16) === status &&
    parseInt(c.match(/<midino>(.*?)<\/midino>/)[1], 16) === note);
const findOut = (status, note) => outputs.find(o =>
    parseInt(o.match(/<status>(.*?)<\/status>/)[1], 16) === status &&
    parseInt(o.match(/<midino>(.*?)<\/midino>/)[1], 16) === note);

for (const status of [0x97, 0x99]) {
    for (let n = 0; n < 8; n++) {
        assert(findCtrl(status, 0x70 + n).includes('PioneerDDJ400.keyShift'));
        assert(findCtrl(status, 0x10 + n).includes('PioneerDDJ400.padFx'));
        assert(findCtrl(status, 0x40 + n).includes('PioneerDDJ400.keyboardPad'));
        assert(findCtrl(status, 0x50 + n).includes('PioneerDDJ400.padFx2'));
        assert(findCtrl(status, 0x60 + n).includes('beatloop_'));
    }
}
for (const status of [0x98, 0x9A]) {
    for (let n = 0; n < 8; n++) {
        assert(findCtrl(status, 0x40 + n).includes('PioneerDDJ400.keyboardPad'));
        assert(findCtrl(status, 0x50 + n).includes('PioneerDDJ400.padFx2'));
    }
}
assert(findCtrl(0xB6, 0x64).includes('PioneerDDJ400.waveformZoom'));
assert(findCtrl(0x96, 0x68).includes('MoveFocusBackward'));
assert(findCtrl(0x96, 0x7A).includes('PioneerDDJ400.toggleBrowseView'));
assert(findCtrl(0x96, 0x78).includes('MoveFocusForward'));
for (const [ch, stB, st9] of [[0, 0xB0, 0x90], [1, 0xB1, 0x91]]) {
    assert(findCtrl(stB, 0x26).includes('PioneerDDJ400.jogSearch'));
    assert(findCtrl(stB, 0x05).includes('PioneerDDJ400.tempoSliderMSB'));
    assert(findCtrl(stB, 0x25).includes('PioneerDDJ400.tempoSliderLSB'));
    assert(findCtrl(st9, 0x14).includes('PioneerDDJ400.fourBeatLoopLongPress'));
    assert(findCtrl(st9, 0x12).includes('PioneerDDJ400.cueLoopCallLeft'));
    assert(findCtrl(st9, 0x13).includes('PioneerDDJ400.cueLoopCallRight'));
    assert(findCtrl(st9, 0x66).includes('PioneerDDJ400.faderStartPlay'));
    assert(findCtrl(st9, 0x52).includes('PioneerDDJ400.faderStartCue'));
    assert(findOut(st9, 0x17).includes('cdj_jog_vinyl_mode'));
    assert(findOut(st9, 0x48).includes('cue_indicator'));
}
assert(findCtrl(0x94, 0x66).includes('PioneerDDJ400.beatFxAutoBeat'));
assert(findCtrl(0x94, 0x6B).includes('PioneerDDJ400.beatFxTapBeat'));
console.log('PASS: manufacturer pad MIDI note ranges, Rekordbox 7 parity bindings, and LED outputs');
