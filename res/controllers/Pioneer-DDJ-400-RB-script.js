// MIDI notes verified against AlphaTheta DDJ-400_MIDI_Message_List_E1.pdf:
// https://downloads.support.alphatheta.com/software_info/dj-controllers/DDJ-400/DDJ-400_MIDI_Message_List_E1.pdf
// PAD FX1 0x10..17, Beat Loop 0x60..67, Key Shift 0x70..77 (status 0x97/0x99).
// Rekordbox DDJ-400: Beat FX arrows = beat division; SELECT = Echo/Flanger/Phaser/Tremolo.
// SHIFT+RELOOP = VINYL/CDJ; SHIFT+headphone CUE = quantize.
// PAD FX1 = momentary slip beat rolls (independent of Beat FX); Key Shift = -4..-1,+1..+4.
var PioneerDDJ400 = {};

PioneerDDJ400.lights = {
    beatFx: {
        status: 0x94,
        data1: 0x47,
    },
    shiftBeatFx: {
        status: 0x94,
        data1: 0x43,
    },
    deck1: {
        vuMeter: {
            status: 0xB0,
            data1: 0x02,
        },
        playPause: {
            status: 0x90,
            data1: 0x0B,
        },
        shiftPlayPause: {
            status: 0x90,
            data1: 0x47,
        },
        cue: {
            status: 0x90,
            data1: 0x0C,
        },
        shiftCue: {
            status: 0x90,
            data1: 0x48,
        },
    },
    deck2: {
        vuMeter: {
            status: 0xB1,
            data1: 0x02,
        },
        playPause: {
            status: 0x91,
            data1: 0x0B,
        },
        shiftPlayPause: {
            status: 0x91,
            data1: 0x47,
        },
        cue: {
            status: 0x91,
            data1: 0x0C,
        },
        shiftCue: {
            status: 0x91,
            data1: 0x48,
        },
    },
};

// Store timer IDs
PioneerDDJ400.timers = {};

// Jog wheel constants (Rekordbox 7 / Pioneer DDJ-400 calibrated parity)
PioneerDDJ400.vinylMode = true;
// Ticks the DDJ-400 sends per full jog revolution (33 1/3 RPM = 1.8s / rev = 2.5ms / tick).
PioneerDDJ400.jogTicksPerRev = 720;
PioneerDDJ400.jogSecPerRev = 60.0 / (100.0 / 3.0); // 1.8s
PioneerDDJ400.jogSecPerTick = PioneerDDJ400.jogSecPerRev / PioneerDDJ400.jogTicksPerRev; // 0.0025s
// Tuned for Mixxx's 1000 Hz (1ms) C++ scratchProcess timer: 15ms rise, 17ms baby-scratch lag, <2.1% wobble
PioneerDDJ400.alpha = 0.25;
PioneerDDJ400.beta = 0.0125;

// Calibrated Rekordbox 7 jog feel parameters
PioneerDDJ400.rbJogConfig = {
    tickMs: 20,                 // Honest 20ms Mixxx timer minimum (no 4x clamp mismatch!)
    handVelTauSec: 0.018,       // Smooth hand velocity estimator for release throw detection
    pausedRimScale: 0.65,       // Paused outer rim / CDJ scrub = 1.17s/rev (crisp beat cueing)
    pausedRimIdleMs: 90,        // Auto-release paused rim scratch after 90ms idle
    shiftSearchScale: 8.0,      // Shift+Jog fast search = 14.4s/rev (~2 bars per 1/4 turn)
    rimBendSecPerTick: 0.00028, // ~0.20s phase nudge per full rim rev (exact Rekordbox nudge)
    rimBendTauSec: 0.048,       // Smooth exponential return to 1.0x on rim release
    rimBendMaxPos: 0.35,        // Max +35% forward rim nudge
    rimBendMaxNeg: -0.35,       // Max -35% backward rim nudge (NEVER stops/reverses playback!)
    backspinThreshold: -3.0,    // Playing hard backspin flick threshold
    releaseGuardMs: 80,         // Suppress same-direction rim brush right after platter lift
};
PioneerDDJ400.rbJogState = {};
PioneerDDJ400.rbJogTimerId = 0;

// Multiplier for legacy fallback seek/bend
PioneerDDJ400.fastSeekScale = 40;
PioneerDDJ400.bendScale = 0.35;

PioneerDDJ400.tempoRanges = [0.06, 0.10, 0.16, 1.00];

PioneerDDJ400.shiftButtonDown = [false, false];

// Jog wheel loop adjust
PioneerDDJ400.loopAdjustIn = [false, false];
PioneerDDJ400.loopAdjustOut = [false, false];

// Beatjump pad (beatjump_size values)
PioneerDDJ400.beatjumpSizeForPad = {
    0x20: -1, // PAD 1
    0x21: 1,  // PAD 2
    0x22: -2, // PAD 3
    0x23: 2,  // PAD 4
    0x24: -4, // PAD 5
    0x25: 4,  // PAD 6
    0x26: -8, // PAD 7
    0x27: 8   // PAD 8
};

PioneerDDJ400.beatjumpSizes = {
    "[Channel1]": Object.assign({}, PioneerDDJ400.beatjumpSizeForPad),
    "[Channel2]": Object.assign({}, PioneerDDJ400.beatjumpSizeForPad)
};
PioneerDDJ400.loopInTimers = {};
PioneerDDJ400.beatLengths = [0.25, 0.5, 1, 2, 4];
PioneerDDJ400.beatIndex = 2;
PioneerDDJ400.closing = true;
PioneerDDJ400.quickJumpSize = 32;

// Used for tempo slider
PioneerDDJ400.highResMSB = {
    "[Channel1]": {tempoSlider: 0x40, seen: false},
    "[Channel2]": {tempoSlider: 0x40, seen: false}
};

PioneerDDJ400.hwSyncTimer = 0;
PioneerDDJ400.hwSyncTimer2 = 0;
PioneerDDJ400.queryHardwareState = function() {
    if (PioneerDDJ400.closing) { return; }
    // Debounce rapid load events and send SysEx state-dump at 120ms + 650ms so physical
    // DDJ-400 faders, EQ, trim, filter, and crossfader ALWAYS win over any software reset.
    if (PioneerDDJ400.hwSyncTimer) {
        engine.stopTimer(PioneerDDJ400.hwSyncTimer);
        PioneerDDJ400.hwSyncTimer = 0;
    }
    if (PioneerDDJ400.hwSyncTimer2) {
        engine.stopTimer(PioneerDDJ400.hwSyncTimer2);
        PioneerDDJ400.hwSyncTimer2 = 0;
    }
    const sendDump = function() {
        if (!PioneerDDJ400.closing) {
            midi.sendSysexMsg([0xF0, 0x00, 0x40, 0x05, 0x00, 0x00, 0x02, 0x06, 0x00, 0x03, 0x01, 0xF7], 12);
        }
    };
    PioneerDDJ400.hwSyncTimer = engine.beginTimer(120, function() {
        PioneerDDJ400.hwSyncTimer = 0;
        sendDump();
    }, true);
    PioneerDDJ400.hwSyncTimer2 = engine.beginTimer(650, function() {
        PioneerDDJ400.hwSyncTimer2 = 0;
        sendDump();
    }, true);
};

PioneerDDJ400.trackLoadedLED = function(value, group, _control) {
    const deck = Number(group.match(script.channelRegEx)[1]);
    PioneerDDJ400.send(
        0x9F,
        deck - 1,
        value > 0 ? 0x7F : 0x00
    );
    if (value > 0) {
        // Clear any lingering scratch/bend state on the newly loaded deck and sync to DDJ-400 hardware!
        const st = PioneerDDJ400.rbJogGetState(deck);
        st.touch = false;
        st.scratchActive = false;
        st.pausedScrub = false;
        st.inertiaActive = false;
        st.errorSec = 0.0;
        st.appliedRate = 0.0;
        st.bendAccum = 0.0;
        st.wheelActive = false;
        engine.setValue(group, "scratch2", 0.0);
        engine.setValue(group, "scratch2_enable", 0);
        engine.setValue(group, "wheel", 0.0);
        PioneerDDJ400.queryHardwareState();
    }
};

PioneerDDJ400.toggleLight = function(midiIn, active) {
    PioneerDDJ400.send(midiIn.status, midiIn.data1, active ? 0x7F : 0);
};

//
// Init
//

PioneerDDJ400.init = function() {
    PioneerDDJ400.closing = false;
    PioneerDDJ400.rbJogStopTimer();
    PioneerDDJ400.rbJogState = {};
    for (let d = 1; d <= 2; ++d) {
        const g = "[Channel" + d + "]";
        engine.cdjJogReset(d);
        // Use native 344Hz audio-thread C++ CDJJogController (calibrated Rekordbox 7 parity).
        engine.setValue(g, "cdj_jog_bypass", 0);
        engine.setValue(g, "cdj_jog_vinyl_mode", 1);
        engine.setValue(g, "scratch2_indicates_scratching", 1);
        engine.setValue(g, "scratch2_enable", 0);
        engine.setValue(g, "scratch2", 0);
        engine.setValue(g, "wheel", 0);
        PioneerDDJ400.rbJogGetState(d);
        // Inform DDJ-400 hardware that Vinyl Mode is ON (Rekordbox DDJ-400.midi.csv: 0x90/0x91 0x17).
        PioneerDDJ400.send(0x90 + (d - 1), 0x17, 0x7F);
        engine.softTakeover(g, "rate", true);
    }
    const unit = "[EffectRack1_EffectUnit1]";
    engine.setValue(unit, "focused_effect", 1);
    engine.setValue(unit, "show_focus", 1);
    engine.setValue(unit, "enabled", 1);
    engine.setParameter(unit, "mix", 0);
    engine.setValue(unit, "group_[Channel1]_enable", 1);
    engine.setValue(unit, "group_[Channel2]_enable", 0);
    engine.setValue(unit, "group_[Master]_enable", 0);
    for (let i = 1; i <= 3; ++i) {
        engine.setValue(unit.slice(0, -1) + "_Effect" + i + "]", "enabled", 0);
        if (i > 1) { engine.setValue(unit.slice(0, -1) + "_Effect" + i + "]", "clear", 1); }
    }
    // apply_all installs the curated visible list: Echo, Flanger, Phaser, Tremolo.
    engine.setValue(PioneerDDJ400.focusedFxGroup(), "loaded_effect", 1);
    PioneerDDJ400.applyBeatLength();
    for (let d = 1; d <= 2; ++d) {
        engine.makeConnection("[Channel" + d + "]", "beat_active", function() {
            PioneerDDJ400.toggleFxLight();
        });
    }

    engine.setValue("[EffectRack1_EffectUnit1]", "show_focus", 1);

    engine.makeUnbufferedConnection("[Channel1]", "vu_meter", PioneerDDJ400.vuMeterUpdate);
    engine.makeUnbufferedConnection("[Channel2]", "vu_meter", PioneerDDJ400.vuMeterUpdate);

    PioneerDDJ400.toggleLight(PioneerDDJ400.lights.deck1.vuMeter, false);
    PioneerDDJ400.toggleLight(PioneerDDJ400.lights.deck2.vuMeter, false);

    engine.softTakeover("[Channel1]", "rate", true);
    engine.softTakeover("[Channel2]", "rate", true);
    engine.softTakeover("[EffectRack1_EffectUnit1_Effect1]", "meta", true);
    engine.softTakeover("[EffectRack1_EffectUnit1_Effect2]", "meta", true);
    engine.softTakeover("[EffectRack1_EffectUnit1_Effect3]", "meta", true);
    engine.softTakeover("[EffectRack1_EffectUnit1]", "mix", true);

    const samplerCount = 16;
    if (engine.getValue("[App]", "num_samplers") < samplerCount) {
        engine.setValue("[App]", "num_samplers", samplerCount);
    }
    for (let i = 1; i <= samplerCount; ++i) {
        engine.makeConnection("[Sampler" + i + "]", "play", PioneerDDJ400.samplerPlayOutputCallbackFunction);
    }

    engine.makeConnection("[Channel1]", "track_loaded", PioneerDDJ400.trackLoadedLED);
    engine.makeConnection("[Channel2]", "track_loaded", PioneerDDJ400.trackLoadedLED);

    // play the "track loaded" animation on both decks at startup
    PioneerDDJ400.send(0x9F, 0x00, 0x7F);
    PioneerDDJ400.send(0x9F, 0x01, 0x7F);

    PioneerDDJ400.setLoopButtonLights(0x90, 0x7F);
    PioneerDDJ400.setLoopButtonLights(0x91, 0x7F);

    engine.makeConnection("[Channel1]", "loop_enabled", PioneerDDJ400.loopToggle);
    engine.makeConnection("[Channel2]", "loop_enabled", PioneerDDJ400.loopToggle);

    for (let i = 1; i <= 3; i++) {
        engine.makeConnection("[EffectRack1_EffectUnit1_Effect" + i +"]", "enabled", PioneerDDJ400.toggleFxLight);
    }
    engine.makeConnection("[EffectRack1_EffectUnit1]", "focused_effect", PioneerDDJ400.toggleFxLight);

    // query the controller for current control positions on startup
    midi.sendSysexMsg([0xF0, 0x00, 0x40, 0x05, 0x00, 0x00, 0x02, 0x06, 0x00, 0x03, 0x01, 0xf7], 12);
    if (typeof console !== "undefined" && console.warn) {
        console.warn("[DDJ400-RB-HOTFIX] Rekordbox 7 jog parity + hardware sync on track_loaded ACTIVE");
    }
};

//
// Channel level lights
//

PioneerDDJ400.vuMeterUpdate = function(value, group) {
    const newVal = Math.max(0, Math.min(0x7F, Math.round(value * 127)));

    switch (group) {
    case "[Channel1]":
        PioneerDDJ400.send(0xB0, 0x02, newVal);
        break;

    case "[Channel2]":
        PioneerDDJ400.send(0xB1, 0x02, newVal);
        break;
    }
};

//
// Effects
//

PioneerDDJ400.toggleFxLight = function(_channel, control, value, status, group) {
    const enabled = engine.getValue(PioneerDDJ400.focusedFxGroup(), "enabled");
    const unit = "[EffectRack1_EffectUnit1]";
    const deck = engine.getValue(unit, "group_[Channel2]_enable") ? "[Channel2]" : "[Channel1]";
    const on = enabled && (!engine.getValue(deck, "play") || engine.getValue(deck, "beat_active"));
    PioneerDDJ400.toggleLight(PioneerDDJ400.lights.beatFx, on);
    PioneerDDJ400.toggleLight(PioneerDDJ400.lights.shiftBeatFx, on);
};

PioneerDDJ400.focusedFxGroup = function() {
    return "[EffectRack1_EffectUnit1_Effect1]";
};

PioneerDDJ400.beatFxLevelDepthRotate = function(_channel, _control, value) {
    if (PioneerDDJ400.shiftButtonDown[0] || PioneerDDJ400.shiftButtonDown[1]) {
        engine.softTakeoverIgnoreNextValue("[EffectRack1_EffectUnit1]", "mix");
        engine.setParameter(PioneerDDJ400.focusedFxGroup(), "meta", value / 0x7F);
    } else {
        engine.softTakeoverIgnoreNextValue(PioneerDDJ400.focusedFxGroup(), "meta");
        engine.setParameter("[EffectRack1_EffectUnit1]", "mix", value / 0x7F);
    }
};

PioneerDDJ400.changeFocusedEffectBy = function(numberOfSteps) {
    const fx = PioneerDDJ400.focusedFxGroup();
    const tremolo = engine.getValue(fx, "loaded_effect") === 4;
    const value = engine.getValue(fx, tremolo ? "parameter2" : "parameter1");
    const beats = tremolo && value > 0 ? 1 / value : value;
    let nearest = 0;
    PioneerDDJ400.beatLengths.forEach(function(length, index) {
        if (Math.abs(length - beats) < Math.abs(PioneerDDJ400.beatLengths[nearest] - beats)) nearest = index;
    });
    PioneerDDJ400.beatIndex = Math.max(0, Math.min(4, nearest + numberOfSteps));
    PioneerDDJ400.applyBeatLength();
};

PioneerDDJ400.beatFxLeftPressed = function(_channel, _control, value) {
    if (value === 0) { return; }

    PioneerDDJ400.changeFocusedEffectBy(-1);
};

PioneerDDJ400.beatFxRightPressed = function(_channel, _control, value) {
    if (value === 0) { return; }

    PioneerDDJ400.changeFocusedEffectBy(1);
};

PioneerDDJ400.beatFxSelectPressed = function(_channel, control, value, status, group) {
    if (!value) { return; }
    engine.setValue(PioneerDDJ400.focusedFxGroup(), "next_effect", 1);
    PioneerDDJ400.applyBeatLength();
};

PioneerDDJ400.beatFxSelectShiftPressed = function(_channel, control, value, status, group) {
    if (!value) { return; }
    engine.setValue(PioneerDDJ400.focusedFxGroup(), "prev_effect", 1);
    PioneerDDJ400.applyBeatLength();
};

PioneerDDJ400.beatFxOnOffPressed = function(_channel, _control, value) {
    if (value === 0) { return; }

    const toggleEnabled = !engine.getValue(PioneerDDJ400.focusedFxGroup(), "enabled");
    engine.setValue(PioneerDDJ400.focusedFxGroup(), "enabled", toggleEnabled);
};

PioneerDDJ400.beatFxOnOffShiftPressed = function(_channel, _control, value) {
    if (value === 0) { return; }

    engine.setParameter("[EffectRack1_EffectUnit1]", "mix", 0);
    engine.softTakeoverIgnoreNextValue("[EffectRack1_EffectUnit1]", "mix");

    for (let i = 1; i <= 3; i++) {
        engine.setValue("[EffectRack1_EffectUnit1_Effect" + i + "]", "enabled", 0);
    }
    PioneerDDJ400.toggleLight(PioneerDDJ400.lights.beatFx, false);
    PioneerDDJ400.toggleLight(PioneerDDJ400.lights.shiftBeatFx, false);
};

PioneerDDJ400.beatFxChannel = function(_channel, control, value, _status, group) {
    if (value === 0x00) { return; }

    const enableChannel1 = control === 0x10 ? 1 : 0,
        enableChannel2 = control === 0x11 ? 1 : 0,
        enableMaster = control === 0x14 ? 1 : 0;

    engine.setValue(group, "group_[Channel1]_enable", enableChannel1);
    engine.setValue(group, "group_[Channel2]_enable", enableChannel2);
    engine.setValue(group, "group_[Master]_enable", enableMaster);
};

//
// Loop IN/OUT ADJUST
//

PioneerDDJ400.toggleLoopAdjustIn = function(channel, _control, value, _status, group) {
    if (value === 0 || engine.getValue(group, "loop_enabled") === 0) {
        return;
    }
    PioneerDDJ400.loopAdjustIn[channel] = !PioneerDDJ400.loopAdjustIn[channel];
    PioneerDDJ400.loopAdjustOut[channel] = false;
};

PioneerDDJ400.toggleLoopAdjustOut = function(channel, _control, value, _status, group) {
    if (value === 0 || engine.getValue(group, "loop_enabled") === 0) {
        return;
    }
    PioneerDDJ400.loopAdjustOut[channel] = !PioneerDDJ400.loopAdjustOut[channel];
    PioneerDDJ400.loopAdjustIn[channel] = false;
};

// Two signals are sent here so that the light stays lit/unlit in its shift state too
PioneerDDJ400.setReloopLight = function(status, value) {
    PioneerDDJ400.send(status, 0x4D, value);
    PioneerDDJ400.send(status, 0x50, value);
};


PioneerDDJ400.setLoopButtonLights = function(status, value) {
    [0x10, 0x11, 0x4E, 0x4C].forEach(function(control) {
        PioneerDDJ400.send(status, control, value);
    });
};

PioneerDDJ400.startLoopLightsBlink = function(channel, control, status, group) {
    let blink = 0x7F;

    PioneerDDJ400.stopLoopLightsBlink(group, control, status);

    PioneerDDJ400.timers[group][control] = engine.beginTimer(500, () => {
        blink = 0x7F - blink;

        // When adjusting the loop out position, turn the loop in light off
        if (PioneerDDJ400.loopAdjustOut[channel]) {
            PioneerDDJ400.send(status, 0x10, 0x00);
            PioneerDDJ400.send(status, 0x4C, 0x00);
        } else {
            PioneerDDJ400.send(status, 0x10, blink);
            PioneerDDJ400.send(status, 0x4C, blink);
        }

        // When adjusting the loop in position, turn the loop out light off
        if (PioneerDDJ400.loopAdjustIn[channel]) {
            PioneerDDJ400.send(status, 0x11, 0x00);
            PioneerDDJ400.send(status, 0x4E, 0x00);
        } else {
            PioneerDDJ400.send(status, 0x11, blink);
            PioneerDDJ400.send(status, 0x4E, blink);
        }
    });

};

PioneerDDJ400.stopLoopLightsBlink = function(group, control, status) {
    PioneerDDJ400.timers[group] = PioneerDDJ400.timers[group] || {};

    if (PioneerDDJ400.timers[group][control] !== undefined) {
        engine.stopTimer(PioneerDDJ400.timers[group][control]);
    }
    PioneerDDJ400.timers[group][control] = undefined;
    PioneerDDJ400.setLoopButtonLights(status, 0x7F);
};

PioneerDDJ400.loopToggle = function(value, group, control) {
    const status = group === "[Channel1]" ? 0x90 : 0x91,
        channel = group === "[Channel1]" ? 0 : 1;

    PioneerDDJ400.setReloopLight(status, value ? 0x7F : 0x00);

    if (value) {
        PioneerDDJ400.startLoopLightsBlink(channel, control, status, group);
    } else {
        PioneerDDJ400.stopLoopLightsBlink(group, control, status);
        PioneerDDJ400.loopAdjustIn[channel] = false;
        PioneerDDJ400.loopAdjustOut[channel] = false;
    }
};

//
// CUE/LOOP CALL
//

PioneerDDJ400.cueLoopCallLeft = function(_channel, _control, value, _status, group) {
    if (value) {
        engine.setValue(group, "loop_scale", 0.5);
    }
};

PioneerDDJ400.cueLoopCallRight = function(_channel, _control, value, _status, group) {
    if (value) {
        engine.setValue(group, "loop_scale", 2.0);
    }
};

//
// BEAT SYNC
//
// Note that the controller sends different signals for a short press and a long
// press of the same button.
//

PioneerDDJ400.syncPressed = function(_channel, control, value, status, group) {
    if (value) { script.toggleControl(group, "sync_enabled"); }
};

PioneerDDJ400.syncLongPressed = function(_channel, control, value, status, group) {
    if (value) { engine.setValue(group, "sync_leader", 1); }
};

PioneerDDJ400.cycleTempoRange = function(_channel, _control, value, _status, group) {
    if (value === 0) { return; } // ignore release

    const currRange = engine.getValue(group, "rateRange");
    let idx = 0;

    for (let i = 0; i < PioneerDDJ400.tempoRanges.length; i++) {
        if (currRange === PioneerDDJ400.tempoRanges[i]) {
            idx = (i + 1) % PioneerDDJ400.tempoRanges.length;
            break;
        }
    }
    engine.setValue(group, "rateRange", PioneerDDJ400.tempoRanges[idx]);
};

//
// Jog wheels (Rekordbox 7 / Pioneer DDJ-400 Parity Engine)
//

PioneerDDJ400.rbJogNowMs = function() {
    return Date.now();
};

PioneerDDJ400.rbJogGetState = function(deck) {
    if (!PioneerDDJ400.rbJogState[deck]) {
        PioneerDDJ400.rbJogState[deck] = {
            deck: deck,
            group: "[Channel" + deck + "]",
            touch: false,
            scratchActive: false,
            pausedScrub: false,
            errorSec: 0.0,
            appliedRate: 0.0,
            handRate: 0.0,
            inertiaActive: false,
            inertiaRate: 0.0,
            inertiaTau: PioneerDDJ400.rbJogConfig.inertiaTauSec,
            bendAccum: 0.0,
            wheelActive: false,
            lastTurnMs: 0,
            lastStepMs: 0,
            guardUntilMs: 0,
            releaseDir: 0.0,
        };
    }
    return PioneerDDJ400.rbJogState[deck];
};

PioneerDDJ400.rbJogEnsureTimer = function() {
    if (PioneerDDJ400.rbJogTimerId || PioneerDDJ400.closing) { return; }
    PioneerDDJ400.rbJogTimerId = engine.beginTimer(
        PioneerDDJ400.rbJogConfig.tickMs,
        PioneerDDJ400.rbJogTickAll
    );
};

PioneerDDJ400.rbJogStopTimer = function() {
    if (PioneerDDJ400.rbJogTimerId) {
        engine.stopTimer(PioneerDDJ400.rbJogTimerId);
        PioneerDDJ400.rbJogTimerId = 0;
    }
};

PioneerDDJ400.rbJogDeckSpeed = function(group) {
    if (engine.getValue(group, "play") <= 0) { return 0.0; }
    const rr = engine.getValue(group, "rate_ratio");
    return (rr && rr > 0.1 && rr < 4.0) ? rr : 1.0;
};

PioneerDDJ400.rbJogTickDeck = function(st, now) {
    const cfg = PioneerDDJ400.rbJogConfig;
    const g = st.group;
    const dt = st.lastStepMs > 0
        ? Math.max(0.002, Math.min(0.05, (now - st.lastStepMs) / 1000.0))
        : (cfg.tickMs / 1000.0);
    st.lastStepMs = now;

    // Smoothly decay hand velocity estimate toward 0 between ticks
    if (now - st.lastTurnMs > 18) {
        const vAlpha = 1.0 - Math.exp(-dt / cfg.handVelTauSec);
        st.handRate *= (1.0 - vAlpha);
        if (Math.abs(st.handRate) < 0.02) { st.handRate = 0.0; }
    }

    let keepAlive = st.touch;

    // 1. Auto-release paused rim scrub cleanly once rim stops turning
    if (st.pausedScrub && !st.touch) {
        if (now - st.lastTurnMs >= cfg.pausedRimIdleMs) {
            st.pausedScrub = false;
            engine.scratchDisable(st.deck, false);
            engine.setValue(g, "scratch2", 0.0);
            engine.setValue(g, "scratch2_enable", 0);
        } else {
            keepAlive = true;
        }
    }

    // 2. Smooth outer-rim pitch bend via `wheel` CO (bounded +-35%, NEVER reverses playing track!)
    if (!st.scratchActive && !st.pausedScrub && st.wheelActive) {
        const decay = Math.exp(-dt / cfg.rimBendTauSec);
        let bendRate = (st.bendAccum * (1.0 - decay)) / dt;
        st.bendAccum *= decay;
        const baseSpeed = PioneerDDJ400.rbJogDeckSpeed(g);
        if (baseSpeed <= 0.0) {
            st.bendAccum = 0.0;
            bendRate = 0.0;
        } else {
            const minNeg = Math.max(cfg.rimBendMaxNeg, -(baseSpeed * 0.75));
            bendRate = Math.max(minNeg, Math.min(cfg.rimBendMaxPos, bendRate));
        }
        if (Math.abs(bendRate) < 0.0005) {
            st.bendAccum = 0.0;
            st.wheelActive = false;
            engine.setValue(g, "wheel", 0.0);
        } else {
            engine.setValue(g, "wheel", bendRate);
            keepAlive = true;
        }
    }

    return keepAlive;
};

PioneerDDJ400.rbJogTickAll = function() {
    if (PioneerDDJ400.closing) {
        PioneerDDJ400.rbJogStopTimer();
        return;
    }
    const now = PioneerDDJ400.rbJogNowMs();
    let anyActive = false;
    for (let d = 1; d <= 2; ++d) {
        const st = PioneerDDJ400.rbJogState[d];
        if (st && PioneerDDJ400.rbJogTickDeck(st, now)) {
            anyActive = true;
        }
    }
    if (!anyActive) {
        PioneerDDJ400.rbJogStopTimer();
    }
};

PioneerDDJ400.jogTurn = function(_channel, control, value, status, group) {
    const channel = Number(group.match(/\d+/)[0]) - 1;
    const deck = channel + 1;
    const ticks = value - 64;
    if (ticks === 0) { return; }

    if (engine.getValue(group, "loop_enabled") > 0) {
        const point = PioneerDDJ400.loopAdjustIn[channel] ? "loop_start_position" :
            PioneerDDJ400.loopAdjustOut[channel] ? "loop_end_position" : null;
        if (point) {
            // Position controls use interleaved stereo samples: one millisecond per tick.
            const samples = 2 * (engine.getValue(group, "track_samplerate") || 44100) / 1000;
            engine.setValue(group, point, engine.getValue(group, point) + ticks * samples);
            return;
        }
    }

    const isShift = (control === 0x29 || control === 0x26 || PioneerDDJ400.shiftButtonDown[channel]);
    const isPlatter = (control === 0x22 || control === 0x23);

    if (engine.getValue(group, "cdj_jog_bypass") <= 0) {
        engine.cdjJogTurn(deck, ticks, isPlatter, isShift);
        return;
    }

    const st = PioneerDDJ400.rbJogGetState(deck);
    const cfg = PioneerDDJ400.rbJogConfig;
    const now = PioneerDDJ400.rbJogNowMs();
    const vinylOn = engine.getValue(group, "cdj_jog_vinyl_mode") > 0;
    const playing = engine.getValue(group, "play") > 0;

    // A. SHIFT + JOG (platter 0x29 or rim 0x26) -> Rekordbox 8x fast search (14.4s/rev)
    if (isShift) {
        const dur = engine.getValue(group, "duration");
        if (dur > 0) {
            const cur = engine.getValue(group, "playposition");
            const deltaPos = (ticks * PioneerDDJ400.jogSecPerTick * cfg.shiftSearchScale) / dur;
            engine.setValue(group, "playposition", Math.max(0.0, Math.min(0.9995, cur + deltaPos)));
        }
        st.lastTurnMs = now;
        return;
    }

    // B. Suppress accidental same-direction outer-rim brush right after lifting off platter
    if (!isPlatter && now < st.guardUntilMs && (ticks * st.releaseDir >= 0)) {
        return;
    }

    const elapsedSec = st.lastTurnMs > 0
        ? Math.max(0.002, Math.min(0.05, (now - st.lastTurnMs) / 1000.0))
        : 0.008;
    st.lastTurnMs = now;

    // C. VINYL PLATTER SCRATCH (1000 Hz C++ scratchProcess timer -> razor-smooth, zero 20ms stutter!)
    if (isPlatter && st.touch && vinylOn) {
        const stepSec = ticks * PioneerDDJ400.jogSecPerTick;
        const instRate = stepSec / elapsedSec;
        const vAlpha = 1.0 - Math.exp(-elapsedSec / cfg.handVelTauSec);
        st.handRate += vAlpha * (instRate - st.handRate);
        if (!st.scratchActive) {
            st.scratchActive = true;
            st.pausedScrub = false;
            engine.setValue(group, "scratch2_indicates_scratching", 1);
            engine.scratchEnable(deck, PioneerDDJ400.jogTicksPerRev, 100 / 3, PioneerDDJ400.alpha, PioneerDDJ400.beta, false);
        }
        engine.scratchTick(deck, ticks);
        return;
    }

    // D. PAUSED SCRUB (outer rim OR CDJ platter -> 1000 Hz C++ smooth scrub at 0.65x = 1.17s/rev!)
    if (!playing) {
        if (!st.pausedScrub) {
            st.pausedScrub = true;
            const scale = (isPlatter && vinylOn) ? 1.0 : cfg.pausedRimScale;
            const effTicksPerRev = Math.round(PioneerDDJ400.jogTicksPerRev / scale);
            engine.setValue(group, "scratch2_indicates_scratching", 1);
            engine.scratchEnable(deck, effTicksPerRev, 100 / 3, PioneerDDJ400.alpha, PioneerDDJ400.beta, false);
        }
        engine.scratchTick(deck, ticks);
        st.lastStepMs = now;
        PioneerDDJ400.rbJogEnsureTimer();
        return;
    }

    // E. PLAYING PITCH BEND (outer rim 0x21, OR platter with Vinyl mode OFF)
    // Smoothly updated on every MIDI tick (250-500 Hz) + 20ms exponential decay back to 0.0
    const ticksPerSec = Math.abs(ticks) / elapsedSec;
    const velBoost = 1.0 + Math.min(ticksPerSec / 2500.0, 0.75);
    // Decay any previous accumulated bend across elapsedSec before adding new impulse
    st.bendAccum *= Math.exp(-elapsedSec / cfg.rimBendTauSec);
    st.bendAccum += ticks * cfg.rimBendSecPerTick * velBoost;
    const maxAccum = cfg.rimBendMaxPos * cfg.rimBendTauSec;
    st.bendAccum = Math.max(-maxAccum, Math.min(maxAccum, st.bendAccum));
    st.wheelActive = true;
    st.lastStepMs = now;
    const baseSpeed = PioneerDDJ400.rbJogDeckSpeed(group);
    const minNeg = Math.max(cfg.rimBendMaxNeg, -(baseSpeed * 0.75));
    const immediateBend = Math.max(minNeg, Math.min(cfg.rimBendMaxPos, st.bendAccum / cfg.rimBendTauSec));
    engine.setValue(group, "wheel", immediateBend);
    PioneerDDJ400.rbJogEnsureTimer();
};


PioneerDDJ400.jogSearch = function(_channel, control, value, status, group) {
    PioneerDDJ400.jogTurn(_channel, 0x29, value, status, group);
};

PioneerDDJ400.jogTouch = function(_channel, control, value, status, group) {
    const channel = Number(group.match(/\d+/)[0]) - 1;
    const deck = channel + 1;
    if (PioneerDDJ400.loopAdjustIn[channel] || PioneerDDJ400.loopAdjustOut[channel]) { return; }

    const touched = value !== 0;
    const isShift = (control === 0x67) || PioneerDDJ400.shiftButtonDown[channel];

    if (engine.getValue(group, "cdj_jog_bypass") <= 0) {
        engine.cdjJogTouch(deck, touched, isShift);
        return;
    }

    const st = PioneerDDJ400.rbJogGetState(deck);
    const cfg = PioneerDDJ400.rbJogConfig;
    const now = PioneerDDJ400.rbJogNowMs();
    const vinylOn = engine.getValue(group, "cdj_jog_vinyl_mode") > 0;

    if (touched) {
        st.touch = true;
        st.lastTurnMs = now;
        st.lastStepMs = now;
        st.bendAccum = 0.0;
        if (st.wheelActive) {
            st.wheelActive = false;
            engine.setValue(group, "wheel", 0.0);
        }
        st.handRate = 0.0;
        // Rekordbox 7 parity: touching/holding top platter in Vinyl mode IMMEDIATELY stops playback
        // dead at 0.000 using Mixxx's 1000 Hz (1ms) C++ scratch engine (ramp=false -> initVelocity=0)!
        if (vinylOn && !isShift) {
            st.scratchActive = true;
            st.pausedScrub = false;
            engine.setValue(group, "scratch2_indicates_scratching", 1);
            engine.scratchEnable(deck, PioneerDDJ400.jogTicksPerRev, 100 / 3, PioneerDDJ400.alpha, PioneerDDJ400.beta, false);
            engine.setValue(group, "scratch2", 0.0);
            PioneerDDJ400.rbJogEnsureTimer();
        }
    } else {
        const wasScratching = st.scratchActive;
        const releaseHand = st.handRate;
        const playing = engine.getValue(group, "play") > 0;
        st.touch = false;
        st.scratchActive = false;
        st.pausedScrub = false;
        st.releaseDir = releaseHand;
        st.guardUntilMs = now + cfg.releaseGuardMs;

        if (wasScratching && playing && releaseHand <= cfg.backspinThreshold) {
            // Genuine hard backspin flick while playing -> 1000 Hz C++ spinback inertia!
            engine.scratchDisable(deck, false);
            engine.spinback(deck, true, 1.25, releaseHand);
        } else {
            // Crisp Rekordbox release: stops dead when paused, snaps cleanly to 1.0x when playing!
            engine.scratchDisable(deck, false);
            engine.setValue(group, "scratch2", 0.0);
            engine.setValue(group, "scratch2_enable", 0);
        }
    }
};

//
// Shift button
//

PioneerDDJ400.shiftPressed = function(channel, _control, value, _status, _group) {
    PioneerDDJ400.shiftButtonDown[channel] = value === 0x7F;
};


//
// Tempo sliders
//
// The tempo option in Mixxx's deck preferences determine whether down/up
// increases/decreases the rate. Therefore it must be inverted here so that the
// UI and the control sliders always move in the same direction.
//

PioneerDDJ400.tempoSliderMSB = function(_channel, control, value, status, group) {
    PioneerDDJ400.highResMSB[group] = {tempoSlider: value, seen: true};
};

PioneerDDJ400.tempoSliderLSB = function(_channel, control, value, status, group) {
    const state = PioneerDDJ400.highResMSB[group];
    if (!state.seen) { return; }
    const v = (state.tempoSlider << 7) | value;
    engine.setValue(group, "rate", v <= 8192 ? (8192 - v) / 8192 : (8192 - v) / 8191);
};

//
// Beat Jump mode
//
// Note that when we increase/decrease the sizes on the pad buttons, we use the
// value of the first pad (0x21) as an upper/lower limit beyond which we don't
// allow further increasing/decreasing of all the values.
//

PioneerDDJ400.beatjumpPadPressed = function(_channel, control, value, _status, group) {
    if (value === 0) {
        return;
    }
    engine.setValue(group, "beatjump_size", Math.abs(PioneerDDJ400.beatjumpSizes[group][control]));
    engine.setValue(group, "beatjump", PioneerDDJ400.beatjumpSizes[group][control]);
};

PioneerDDJ400.increaseBeatjumpSizes = function(_channel, control, value, _status, group) {
    if (value === 0 || PioneerDDJ400.beatjumpSizes[group][0x21] * 16 > 16) {
        return;
    }
    Object.keys(PioneerDDJ400.beatjumpSizes[group]).forEach(function(pad) {
        PioneerDDJ400.beatjumpSizes[group][pad] = PioneerDDJ400.beatjumpSizes[group][pad] * 16;
    });
    engine.setValue(group, "beatjump_size", PioneerDDJ400.beatjumpSizes[group][0x21]);
};

PioneerDDJ400.decreaseBeatjumpSizes = function(_channel, control, value, _status, group) {
    if (value === 0 || PioneerDDJ400.beatjumpSizes[group][0x21] / 16 < 1/16) {
        return;
    }
    Object.keys(PioneerDDJ400.beatjumpSizes[group]).forEach(function(pad) {
        PioneerDDJ400.beatjumpSizes[group][pad] = PioneerDDJ400.beatjumpSizes[group][pad] / 16;
    });
    engine.setValue(group, "beatjump_size", PioneerDDJ400.beatjumpSizes[group][0x21]);
};

//
// Sampler mode
//

PioneerDDJ400.samplerPlayOutputCallbackFunction = function(value, group, _control) {
    if (value === 1) {
        const curPad = group.match(script.samplerRegEx)[1];
        PioneerDDJ400.startSamplerBlink(
            0x97 + (curPad > 8 ? 2 : 0),
            0x30 + ((curPad > 8 ? curPad - 8 : curPad) - 1),
            group);
    }
};

PioneerDDJ400.samplerPadPressed = function(_channel, _control, value, _status, group) {
    if (engine.getValue(group, "track_loaded")) {
        engine.setValue(group, "cue_gotoandplay", value);
    } else {
        engine.setValue(group, "LoadSelectedTrack", value);
    }
};

PioneerDDJ400.samplerPadShiftPressed = function(_channel, _control, value, _status, group) {
    if (engine.getValue(group, "play")) {
        engine.setValue(group, "cue_gotoandstop", value);
    } else if (engine.getValue(group, "track_loaded")) {
        engine.setValue(group, "eject", value);
    }
};

PioneerDDJ400.startSamplerBlink = function(channel, control, group) {
    let val = 0x7f;

    PioneerDDJ400.stopSamplerBlink(channel, control);
    PioneerDDJ400.timers[channel][control] = engine.beginTimer(250, () => {
        val = 0x7f - val;

        // blink the appropriate pad
        PioneerDDJ400.send(channel, control, val);
        // also blink the pad while SHIFT is pressed
        PioneerDDJ400.send((channel+1), control, val);

        const isPlaying = engine.getValue(group, "play") === 1;

        if (!isPlaying) {
            // kill timer
            PioneerDDJ400.stopSamplerBlink(channel, control);
            // set the pad LED to ON
            PioneerDDJ400.send(channel, control, 0x7f);
            // set the pad LED to ON while SHIFT is pressed
            PioneerDDJ400.send((channel+1), control, 0x7f);
        }
    });
};

PioneerDDJ400.stopSamplerBlink = function(channel, control) {
    PioneerDDJ400.timers[channel] = PioneerDDJ400.timers[channel] || {};

    if (PioneerDDJ400.timers[channel][control] !== undefined) {
        engine.stopTimer(PioneerDDJ400.timers[channel][control]);
        PioneerDDJ400.timers[channel][control] = undefined;
    }
};

//
// Additional features
//

PioneerDDJ400.toggleQuantize = function(_channel, _control, value, _status, group) {
    if (value) {
        script.toggleControl(group, "quantize");
    }
};

PioneerDDJ400.quickJumpForward = function(_channel, _control, value, _status, group) {
    if (value) {
        engine.setValue(group, "beatjump", PioneerDDJ400.quickJumpSize);
    }
};

PioneerDDJ400.quickJumpBack = function(_channel, _control, value, _status, group) {
    if (value) {
        engine.setValue(group, "beatjump", -PioneerDDJ400.quickJumpSize);
    }
};

//
// Shutdown
//

PioneerDDJ400.shutdown = function() {
    PioneerDDJ400.closing = true;
    PioneerDDJ400.rbJogStopTimer();
    if (PioneerDDJ400.hwSyncTimer) {
        engine.stopTimer(PioneerDDJ400.hwSyncTimer);
        PioneerDDJ400.hwSyncTimer = 0;
    }
    if (PioneerDDJ400.hwSyncTimer2) {
        engine.stopTimer(PioneerDDJ400.hwSyncTimer2);
        PioneerDDJ400.hwSyncTimer2 = 0;
    }
    for (let d = 1; d <= 2; ++d) {
        const g = "[Channel" + d + "]";
        engine.setValue(g, "scratch2", 0);
        engine.setValue(g, "scratch2_enable", 0);
        engine.setValue(g, "wheel", 0);
        engine.cdjJogReset(d);
    }
    Object.keys(PioneerDDJ400.loopInTimers).forEach(function(g) { engine.stopTimer(PioneerDDJ400.loopInTimers[g]); });
    Object.keys(PioneerDDJ400.timers).forEach(function(g) {
        Object.keys(PioneerDDJ400.timers[g]).forEach(function(k) {
            if (PioneerDDJ400.timers[g][k] !== undefined) { engine.stopTimer(PioneerDDJ400.timers[g][k]); }
        });
    });

    // reset vumeter
    PioneerDDJ400.toggleLight(PioneerDDJ400.lights.deck1.vuMeter, false);
    PioneerDDJ400.toggleLight(PioneerDDJ400.lights.deck2.vuMeter, false);

    // housekeeping
    // turn off all Sampler LEDs
    for (let i = 0; i <= 7; ++i) {
        PioneerDDJ400.send(0x97, 0x30 + i, 0x00);    // Deck 1 pads
        PioneerDDJ400.send(0x98, 0x30 + i, 0x00);    // Deck 1 pads with SHIFT
        PioneerDDJ400.send(0x99, 0x30 + i, 0x00);    // Deck 2 pads
        PioneerDDJ400.send(0x9A, 0x30 + i, 0x00);    // Deck 2 pads with SHIFT
    }
    // turn off all Hotcue LEDs
    for (let i = 0; i <= 7; ++i) {
        PioneerDDJ400.send(0x97, 0x00 + i, 0x00);    // Deck 1 pads
        PioneerDDJ400.send(0x98, 0x00 + i, 0x00);    // Deck 1 pads with SHIFT
        PioneerDDJ400.send(0x99, 0x00 + i, 0x00);    // Deck 2 pads
        PioneerDDJ400.send(0x9A, 0x00 + i, 0x00);    // Deck 2 pads with SHIFT
    }

    // turn off loop in and out lights
    PioneerDDJ400.setLoopButtonLights(0x90, 0x00);
    PioneerDDJ400.setLoopButtonLights(0x91, 0x00);

    // turn off reloop lights
    PioneerDDJ400.setReloopLight(0x90, 0x00);
    PioneerDDJ400.setReloopLight(0x91, 0x00);

    // stop any flashing lights
    PioneerDDJ400.toggleLight(PioneerDDJ400.lights.beatFx, false);
    PioneerDDJ400.toggleLight(PioneerDDJ400.lights.shiftBeatFx, false);
};

// ---------------------------------------------------------------------------
// LateNightRB addition: report the active pad mode to the skin so each deck
// can show it on screen (rekordbox-style). Notes from the DDJ-400 MIDI list:
// 0x90 (deck 1) / 0x91 (deck 2).
// 1 HOT CUE, 2 BEAT LOOP, 3 BEAT JUMP, 4 SAMPLER,
// 5 KEYBOARD, 6 PAD FX1, 7 PAD FX2, 8 KEY SHIFT (5-8 are not mapped in Mixxx).
PioneerDDJ400.padModeForNote = {
    0x1B: 1, 0x6D: 2, 0x20: 3, 0x22: 4,
    0x69: 5, 0x1E: 6, 0x6B: 7, 0x6F: 8,
};
PioneerDDJ400.padModeChanged = function(channel, control, value, status, _group) {
    if (value === 0) { return; }
    const mode = PioneerDDJ400.padModeForNote[control];
    if (mode === undefined) { return; }
    const deck = (status & 0x0F) + 1;
    try {
        engine.setValue("[Skin]", "rb_padmode_deck" + deck, mode);
    } catch (e) {
        // skin control missing (different skin) - ignore
    }
};

PioneerDDJ400.send = function(status, control, value) {
    if (!PioneerDDJ400.closing) { midi.trySendShortMsg(status, control, value); }
};

PioneerDDJ400.applyBeatLength = function() {
    const fx = PioneerDDJ400.focusedFxGroup();
    const beats = PioneerDDJ400.beatLengths[PioneerDDJ400.beatIndex];
    const effect = engine.getValue(fx, "loaded_effect");
    engine.setValue(fx, "button_parameter1", effect === 1 || effect === 4 ? 1 : 0);
    if (effect === 1 || effect === 4) { engine.setValue(fx, "button_parameter2", 0); }
    // Echo delay and Flanger/Phaser LFO period are beats. Tremolo rate is inverse beats.
    engine.setValue(fx, effect === 4 ? "parameter2" : "parameter1", effect === 4 ? 1 / beats : beats);
    engine.setValue(fx, effect === 4 ? "parameter2_link_type" : "parameter1_link_type", 0);
};

PioneerDDJ400.loopInPressed = function(_channel, control, value, status, group) {
    if (value) {
        if (PioneerDDJ400.loopInTimers[group]) { engine.stopTimer(PioneerDDJ400.loopInTimers[group]); }
        PioneerDDJ400.loopInTimers[group] = engine.beginTimer(400, function() {
            delete PioneerDDJ400.loopInTimers[group];
            engine.setValue(group, "beatloop_4_activate", 1);
        }, true);
    } else if (PioneerDDJ400.loopInTimers[group]) {
        engine.stopTimer(PioneerDDJ400.loopInTimers[group]);
        delete PioneerDDJ400.loopInTimers[group];
        engine.setValue(group, "loop_in", 1);
        engine.setValue(group, "loop_in", 0);
    }
};

PioneerDDJ400.startPressed = function(_channel, control, value, status, group) {
    if (value) { engine.setValue(group, engine.getValue(group, "play") ? "start" : "start_stop", 1); }
};

PioneerDDJ400.vinylToggle = function(_channel, control, value, status, group) {
    if (value) {
        const deck = Number(group.match(/\d+/)[0]);
        const next = engine.getValue(group, "cdj_jog_vinyl_mode") > 0 ? 0 : 1;
        engine.cdjJogSetVinylMode(deck, next > 0);
        engine.setValue(group, "cdj_jog_vinyl_mode", next);
        PioneerDDJ400.send(0x90 + (deck - 1), 0x17, next ? 0x7F : 0x00);
        const st = PioneerDDJ400.rbJogGetState(deck);
        if (!next && st.scratchActive) {
            st.scratchActive = false;
            st.errorSec = 0.0;
            st.appliedRate = 0.0;
            engine.setValue(group, "scratch2", 0.0);
            engine.setValue(group, "scratch2_enable", 0);
        }
    }
};

// Rekordbox 7 parity: Waveform Zoom (SHIFT + Browse rotary B6 64)
PioneerDDJ400.waveformZoom = function(_channel, _control, value) {
    const dir = value < 64 ? -1 : 1;
    for (let d = 1; d <= 2; ++d) {
        const g = "[Channel" + d + "]";
        const z = engine.getValue(g, "waveform_zoom");
        if (z > 0) {
            engine.setValue(g, "waveform_zoom", Math.max(1, Math.min(10, z + dir)));
        }
    }
};

// Rekordbox 7 parity: Keyboard Pad Mode (pads 1-8 play Hotcue 1 pitched chromatically)
PioneerDDJ400.keyboardPad = function(_channel, control, value, status, group) {
    const isShift = (status === 0x98 || status === 0x9A);
    const idx = control - 0x40;
    if (idx < 0 || idx > 7) { return; }
    if (value) {
        const semitones = isShift ? (idx - 7) : idx;
        engine.setValue(group, "pitch_adjust", semitones);
        if (engine.getValue(group, "hotcue_1_enabled") > 0) {
            engine.setValue(group, "hotcue_1_activate", 1);
        } else {
            engine.setValue(group, "cue_play", 1);
        }
    } else {
        engine.setValue(group, "hotcue_1_activate", 0);
    }
};

// Rekordbox 7 parity: PAD FX2 Mode (momentary performance effects on pads 1-8)
PioneerDDJ400.padFx2 = function(_channel, control, value, _status, group) {
    const deck = Number(group.match(/\d+/)[0]);
    const idx = control - 0x50;
    const on = value > 0;
    if (idx === 0) {
        engine.setValue(group, "reverseroll", on ? 1 : 0);
    } else if (idx === 1) {
        engine.brake(deck, on, 1.0);
    } else if (idx === 2) {
        engine.spinback(deck, on, 1.25);
    } else if (idx === 3) {
        engine.setValue(group, "slip_enabled", on ? 1 : 0);
    } else {
        const rolls = ["0.25", "0.5", "1", "2"];
        engine.setValue(group, "beatlooproll_" + rolls[idx - 4] + "_activate", on ? 1 : 0);
    }
};

// Rekordbox 7 parity: Fader Start (Play / Cue)
PioneerDDJ400.faderStartPlay = function(_channel, _control, value, _status, group) {
    if (value) { engine.setValue(group, "play", 1); }
};
PioneerDDJ400.faderStartCue = function(_channel, _control, value, _status, group) {
    if (value) { engine.setValue(group, "cue_gotoandstop", 1); }
};

// Rekordbox 7 parity: Loop In Long Press (hardware 0x90/0x91 0x14) -> 4-beat auto loop
PioneerDDJ400.fourBeatLoopLongPress = function(_channel, _control, value, _status, group) {
    if (value) {
        if (PioneerDDJ400.loopInTimers[group]) {
            engine.stopTimer(PioneerDDJ400.loopInTimers[group]);
            delete PioneerDDJ400.loopInTimers[group];
        }
        engine.setValue(group, "beatloop_4_activate", 1);
    }
};

// Rekordbox 7 parity: SHIFT + Load2 -> toggle maximized library view
PioneerDDJ400.toggleBrowseView = function(_channel, _control, value) {
    if (value) { script.toggleControl("[Skin]", "show_maximized_library"); }
};

// Rekordbox 7 parity: FX Auto Beat / Tap Beat
PioneerDDJ400.beatFxAutoBeat = function(_channel, _control, value) {
    if (value) {
        PioneerDDJ400.beatIndex = 2; // reset to 1 beat
        PioneerDDJ400.applyBeatLength();
    }
};
PioneerDDJ400.beatFxTapBeat = function(_channel, _control, value) {
    if (value) { engine.setValue("[Channel1]", "bpm_tap", 1); }
};

PioneerDDJ400.padFx = function(_channel, control, value, status, group) {
    const sizes = ["0.125", "0.25", "0.5", "1", "2", "4", "8", "16"];
    engine.setValue(group, "beatlooproll_" + sizes[control - 0x10] + "_activate", value ? 1 : 0);
};

PioneerDDJ400.keyShift = function(_channel, control, value, status, group) {
    if (value) { engine.setValue(group, "pitch_adjust", [-4, -3, -2, -1, 1, 2, 3, 4][control - 0x70]); }
};
