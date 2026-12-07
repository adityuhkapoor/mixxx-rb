// Rekordbox 7 / Pioneer DDJ-400 C++ Jog Physics Parity Gate Suite
// Build & run:
//   clang++ -std=c++17 -O2 -Isrc tools/rb_qa/test_cdj_jog.cpp src/engine/cdjjogcontroller.cpp -o /tmp/test_cdj_jog && /tmp/test_cdj_jog
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>

#include "engine/cdjjogcontroller.h"

// Independent frame-by-frame simulation of EBSL::do_scale. Endpoints are
// deliberately not replaced with an ideal continuous trapezoid.
static double ramp(double a, double b, int n) {
    double sum = 0;
    for (int i = 0; i < n; ++i)
        sum += a + (b - a) * i / n;
    return sum;
}
static double integrate(double a, double b, int n) {
    return a * b < 0 ? ramp(a, 0, n / 2) + ramp(0, b, n - n / 2) : ramp(a, b, n);
}

struct Deck {
    CDJJogController jog;
    int n;
    double sr, outputSr, pos = 100000, old = 0, release = 0, time = 1;
    Deck(int frames, double rate, double output = 0)
            : n(frames), sr(rate), outputSr(output ? output : rate) {
    }
    double tick() const {
        return sr * .0025;
    }
    void event(CDJJogController::Kind k, int ticks = 0, int flags = 0) {
        jog.enqueue(k, static_cast<int16_t>(ticks), static_cast<uint8_t>(flags),
                static_cast<int64_t>(time * 1e6));
    }
    double step(int wraps = 0, double trigger = 0, double target = 0) {
        double rate = jog.process(pos, release, n, sr / outputSr, sr, false, wraps, trigger, target);
        assert(std::isfinite(rate) && std::abs(rate) <= 100);
        assert(std::abs(integrate(old, rate, n) - CDJJogController::trajectory(old, rate, n)) < 1e-7);
        pos += integrate(old, rate, n) * sr / outputSr;
        old = rate;
        time += n / outputSr;
        return rate;
    }
    void settle(double seconds = .7) {
        for (int i = 0; i < std::ceil(seconds * outputSr / n); ++i)
            step();
    }
};

int main() {
    // 1. 10x baby scratch drift < 1 tick across 44.1/48 kHz and 128/256 buffers
    for (double sr : {44100., 48000.}) {
        for (int n : {128, 256}) {
            Deck d(n, sr);
            d.step();
            d.event(CDJJogController::TouchDown);
            d.step();
            const double origin = d.pos;
            double maxError = 0;
            for (int cycle = 0; cycle < 10; ++cycle) {
                for (int direction : {1, -1}) {
                    // 200 ticks in 100 ms, representative baby scratch gesture.
                    for (int i = 0; i < 20; ++i) {
                        d.event(CDJJogController::PlatterTurn, 10 * direction);
                        d.settle(.005);
                        maxError = std::max(maxError, std::abs(d.jog.trackingError()));
                    }
                }
            }
            d.settle();
            const double drift = std::abs(d.pos - origin);
            assert(drift < d.tick());
            assert(maxError < 50 * d.tick());
            assert(d.old == 0.0);
            printf("[GATE 1] baby sr=%.0f buf=%d max_err=%.2f frames drift=%.6f frames frozen_rate=%.6f PASS\n",
                    sr, n, maxError, drift, d.old);
            d.event(CDJJogController::TouchUp);
            d.step();
            assert(!d.jog.touch.load());
        }
    }

    // 2. Zero rubber-band overshoot bounce on scratch stop (all buffer sizes)
    for (int n : {128, 256}) {
        Deck d(n, 48000);
        d.step();
        d.event(CDJJogController::TouchDown);
        d.step();
        const double origin = d.pos;
        const int totalTicks = 200; // fast forward scratch (+200 ticks = 0.5s)
        for (int i = 0; i < 20; ++i) {
            d.event(CDJJogController::PlatterTurn, 10);
            d.settle(.005);
        }
        const double expected = origin + totalTicks * d.tick();
        double maxOvershoot = 0;
        double minRateAfterStop = 1e9;
        for (int i = 0; i < std::ceil(.5 * d.sr / d.n); ++i) {
            double r = d.step();
            maxOvershoot = std::max(maxOvershoot, d.pos - expected);
            minRateAfterStop = std::min(minRateAfterStop, r);
        }
        assert(maxOvershoot <= 1e-6);
        assert(minRateAfterStop >= 0.0);
        assert(std::abs(d.pos - expected) < 0.02);
        assert(d.old == 0.0);
        printf("[GATE 2] zero_overshoot buf=%d overshoot=%.9f min_rate=%.9f final_err=%.6f PASS\n",
                n, maxOvershoot, minRateAfterStop, std::abs(d.pos - expected));
    }

    // 3. Playing touch-hold arrest to 0.000 + stray RimTurn guard while touched
    {
        Deck d(128, 48000);
        d.release = d.old = 1.0;
        d.step();
        d.event(CDJJogController::TouchDown);
        const double anchor = d.pos;
        d.step();
        assert(d.jog.scratching());
        assert(d.jog.state() == CDJJogController::State::TouchScratch);
        // Stray RimTurn while vinyl platter is touched must NOT clobber TouchScratch!
        d.event(CDJJogController::RimTurn, 12);
        d.step();
        assert(d.jog.state() == CDJJogController::State::TouchScratch);
        assert(!d.jog.isBending());
        d.settle();
        assert(std::abs(d.pos - anchor) < 0.02);
        assert(d.old == 0.0);
        // Hold still for another 0.2s — must stay dead-frozen at 0.000
        for (int i = 0; i < 75; ++i) {
            assert(d.step() == 0.0);
        }
        printf("[GATE 3] playing_touch_arrest pos_err=%.6f held_rate=%.6f rim_guard=OK PASS\n",
                std::abs(d.pos - anchor), d.old);
        // Soft release snaps straight back to 1.0x
        d.event(CDJJogController::TouchUp);
        assert(std::abs(d.step() - 1.0) < 1e-10);
        assert(!d.jog.scratching());
        assert(d.jog.state() == CDJJogController::State::Idle);
    }

    // 4. Outer-rim pitch bend: never reverses, clamped <= +35%, 1-rev integral in 0.15..0.30s,
    //    buffer-size invariant, and sync-bend telemetry exposed cleanly
    {
        // 4a. Buffer-size invariance (128 vs 256)
        double peaks[2], tails[2];
        for (int i = 0; i < 2; ++i) {
            Deck d(i ? 256 : 128, 48000);
            d.release = d.old = 1.0;
            d.step();
            d.event(CDJJogController::RimTurn, 4);
            peaks[i] = d.step() - 1.0;
            assert(d.jog.isBending());
            assert(std::abs(d.jog.currentBend() - peaks[i]) < 1e-12);
            const int blocks = 1536 / d.n; // 32ms physical time
            double rate = 0;
            for (int j = 1; j < blocks; ++j)
                rate = d.step();
            tails[i] = rate - 1.0;
        }
        assert(std::abs(peaks[0] / peaks[1] - 1.0) < 0.05);
        assert(std::abs(tails[0] / tails[1] - 1.0) < 0.05);

        // 4b. 1 full revolution (720 ticks over ~1.0s) integral in 0.15..0.30s & <= +35%
        Deck dRev(128, 48000);
        dRev.release = dRev.old = 1.0;
        dRev.step();
        const double startPos = dRev.pos;
        const double startTime = dRev.time;
        double maxPosRate = 1.0;
        for (int i = 0; i < 180; ++i) {
            dRev.event(CDJJogController::RimTurn, 4); // 720 ticks total
            // ~5.33ms per 4 ticks = ~0.96s per revolution
            maxPosRate = std::max(maxPosRate, dRev.step());
            maxPosRate = std::max(maxPosRate, dRev.step());
        }
        dRev.settle(0.4);
        const double elapsedSec = dRev.time - startTime;
        const double bendIntegralSec = (dRev.pos - startPos) / dRev.sr - elapsedSec;
        assert(bendIntegralSec >= 0.15 && bendIntegralSec <= 0.30);
        assert(maxPosRate <= 1.35 + 1e-9);
        assert(!dRev.jog.isBending());
        assert(dRev.jog.currentBend() == 0.0);

        // 4c. Violent positive rim spin stays strictly <= +35% (rate <= 1.35)
        Deck dViolentPos(128, 48000);
        dViolentPos.release = dViolentPos.old = 1.0;
        dViolentPos.step();
        double maxViolentRate = 1.0;
        for (int i = 0; i < 60; ++i) {
            dViolentPos.event(CDJJogController::RimTurn, 30);
            maxViolentRate = std::max(maxViolentRate, dViolentPos.step());
        }
        assert(maxViolentRate <= 1.35 + 1e-9);

        // 4d. Violent negative rim spin NEVER stops or reverses playing track (normal 1.0x & slow 0.30x)
        double minNormalRate = 1.0;
        {
            Deck dNeg(128, 48000);
            dNeg.release = dNeg.old = 1.0;
            dNeg.step();
            for (int i = 0; i < 60; ++i) {
                dNeg.event(CDJJogController::RimTurn, -30);
                minNormalRate = std::min(minNormalRate, dNeg.step());
            }
            assert(minNormalRate >= 0.65 - 1e-9);
            assert(minNormalRate > 0.0);
        }
        double minSlowRate = 0.30;
        {
            Deck dSlow(128, 48000);
            dSlow.release = dSlow.old = 0.30;
            dSlow.step();
            for (int i = 0; i < 60; ++i) {
                dSlow.event(CDJJogController::RimTurn, -30);
                minSlowRate = std::min(minSlowRate, dSlow.step());
            }
            // Floor >= max(0.20 * 0.30, 0.05) = 0.06
            assert(minSlowRate >= std::max(0.20 * 0.30, 0.05) - 1e-9);
            assert(minSlowRate > 0.0);
        }
        printf("[GATE 4] rim_bend peak128=%.4f peak256=%.4f 1rev_int=%.4fs max_violent=+%.1f%% min_1x=%.3f min_0.3x=%.3f PASS\n",
                peaks[0], peaks[1], bendIntegralSec, (maxViolentRate - 1.0) * 100.0, minNormalRate, minSlowRate);
    }

    // 5. Paused cue release stops DEAD with zero coast; massive flick (>= 5.5x) uses tau=0.14s
    {
        // 5a. Normal/brisk cue pull backwards (-3.5x) while paused -> MUST stop dead on TouchUp!
        Deck d(128, 44100);
        d.release = 0;
        d.step();
        d.event(CDJJogController::TouchDown);
        d.step();
        // -4 ticks per 2.9ms ≈ -3.45x (well above old -0.8x threshold, below 5.5x flick threshold)
        for (int i = 0; i < 30; ++i) {
            d.event(CDJJogController::PlatterTurn, -4);
            d.step();
        }
        d.event(CDJJogController::TouchUp);
        const double releaseRate = d.step();
        assert(d.jog.state() == CDJJogController::State::Idle);
        assert(releaseRate == 0.0);
        assert(!d.jog.scratching());

        // 5b. Massive deliberate paused flick (-7.0x >= 5.5x) -> short tau=0.14s inertia
        Deck dFlick(128, 44100);
        dFlick.release = 0;
        dFlick.step();
        dFlick.event(CDJJogController::TouchDown);
        dFlick.step();
        for (int i = 0; i < 30; ++i) {
            dFlick.event(CDJJogController::PlatterTurn, -9); // ~-7.75x
            dFlick.step();
        }
        dFlick.event(CDJJogController::TouchUp);
        dFlick.step();
        assert(dFlick.jog.state() == CDJJogController::State::ThrowInertia);
        const double r0 = dFlick.old;
        const double r1 = dFlick.step();
        const double expectedDecay = r0 * std::exp(-(dFlick.n / dFlick.sr) / 0.14);
        assert(std::abs(r1 - expectedDecay) < 1e-8);
        printf("[GATE 5] paused_release cue_stop=%.6f flick_r0=%.3f flick_decay_err=%.2e (tau=0.14s) PASS\n",
                releaseRate, r0, std::abs(r1 - expectedDecay));
    }

    // 6. Playing normal release snaps straight to 1.0x; hard backspin (-4.5x) & whip (+5.5x) use tau=0.24s
    {
        // 6a. Normal scratch releases while playing (-2.0x and +3.0x) snap straight to 1.0x
        for (int ticksPerStep : {-2, 3}) {
            Deck d(128, 48000);
            d.release = d.old = 1.0;
            d.step();
            d.event(CDJJogController::TouchDown);
            d.step();
            for (int i = 0; i < 30; ++i) {
                d.event(CDJJogController::PlatterTurn, ticksPerStep);
                d.step();
            }
            d.event(CDJJogController::TouchUp);
            const double rate = d.step();
            assert(d.jog.state() == CDJJogController::State::Idle);
            assert(std::abs(rate - 1.0) < 1e-10);
        }

        // 6b. Playing hard backspin (-4.5x <= -3.0x) -> ThrowInertia tau=0.24s, coast guard, opposite nudge, retouch
        Deck d(128, 48000);
        d.release = d.old = 1.0;
        d.step();
        d.event(CDJJogController::TouchDown);
        d.step();
        // -5 ticks per 2.667ms = -1875 ticks/s = -4.6875x
        for (int i = 0; i < 30; ++i) {
            d.event(CDJJogController::PlatterTurn, -5);
            d.step();
        }
        d.event(CDJJogController::TouchUp);
        d.step();
        assert(d.jog.state() == CDJJogController::State::ThrowInertia);
        const double a = d.old;
        assert(a <= -3.0);
        // Same-direction RimTurn during backspin must be suppressed
        d.event(CDJJogController::RimTurn, -20);
        d.step();
        const double expectedA = 1.0 + (a - 1.0) * std::exp(-(d.n / d.sr) / 0.24);
        const double backspinDecayErr = std::abs(d.old - expectedA);
        assert(backspinDecayErr < 1e-8);
        // Opposite-direction RimTurn nudges forward without teleporting
        const double expectedB = 1.0 + (d.old - 1.0) * std::exp(-(d.n / d.sr) / 0.24);
        d.event(CDJJogController::RimTurn, 2);
        d.step();
        assert(d.old > expectedB && d.old < 0.0);
        // Retouch arrests immediately
        d.event(CDJJogController::TouchDown);
        d.step();
        assert(d.jog.state() == CDJJogController::State::TouchScratch);
        d.settle();
        assert(d.old == 0.0);

        // 6c. Playing hard forward whip (+5.5x >= 4.5x) -> ThrowInertia tau=0.24s
        Deck dWhip(128, 48000);
        dWhip.release = dWhip.old = 1.0;
        dWhip.step();
        dWhip.event(CDJJogController::TouchDown);
        dWhip.step();
        for (int i = 0; i < 30; ++i) {
            dWhip.event(CDJJogController::PlatterTurn, 6); // +5.625x
            dWhip.step();
        }
        dWhip.event(CDJJogController::TouchUp);
        dWhip.step();
        assert(dWhip.jog.state() == CDJJogController::State::ThrowInertia);
        const double w0 = dWhip.old;
        const double w1 = dWhip.step();
        const double expectedW1 = 1.0 + (w0 - 1.0) * std::exp(-(dWhip.n / dWhip.sr) / 0.24);
        assert(std::abs(w1 - expectedW1) < 1e-8);

        printf("[GATE 6] playing_throw backspin_a=%.3f decay_err=%.2e whip_w0=%.3f (tau=0.24s) PASS\n",
                a, backspinDecayErr, w0);
    }

    // 7. Paused rim scrub = 0.65x (1.17s/rev) and Shift search = 8.0x (14.4s/rev), zero overshoot
    for (auto k : {CDJJogController::RimTurn, CDJJogController::ShiftSearch}) {
        Deck d(256, 48000);
        d.step();
        const double origin = d.pos;
        d.event(k, 4);
        const double mult = (k == CDJJogController::RimTurn) ? 0.65 : 8.0;
        const double expected = 4 * d.tick() * mult;
        double overshoot = 0;
        for (int i = 0; i < std::ceil(.7 * d.sr / d.n); ++i) {
            d.step();
            overshoot = std::max(overshoot, d.pos - origin - expected);
        }
        assert(overshoot <= 1e-6);
        const double error = std::abs(d.pos - origin - expected);
        assert(error < 0.02);
        const double end = d.pos;
        d.settle();
        assert(std::abs(d.pos - end) < 0.001);
        printf("[GATE 7] %s mult=%.2fx overshoot=%.9f err=%.6f stopped_rate=%.6f PASS\n",
                k == CDJJogController::RimTurn ? "paused_rim" : "shift_seek",
                mult, overshoot, error, d.old);
    }
    // Also exercise source/output sample-rate conversion (48000 -> 44100) at 0.65x paused rim
    {
        Deck d(128, 48000, 44100);
        d.step();
        const double origin = d.pos;
        d.event(CDJJogController::RimTurn, 8);
        d.settle();
        assert(std::abs(d.pos - origin - 8 * 0.65 * d.tick()) < 0.02);
    }
    // Shift + TouchDown (flags=1) must NOT enter TouchScratch or arrest playback
    {
        Deck d(128, 48000);
        d.release = d.old = 1.0;
        d.step();
        d.event(CDJJogController::TouchDown, 0, 1);
        const double r = d.step();
        assert(d.jog.state() == CDJJogController::State::Idle);
        assert(!d.jog.scratching());
        assert(std::abs(r - 1.0) < 1e-10);
    }

    // 8. CDJ mode (vinyl=false): platter touch does not arrest, platter turn bends when playing & scrubs 0.65x when paused
    {
        Deck d(128, 48000);
        d.release = d.old = 1.0;
        d.step();
        d.event(CDJJogController::SetVinylMode, 0, 0);
        d.event(CDJJogController::TouchDown);
        assert(std::abs(d.step() - 1.0) < 1e-10);
        assert(!d.jog.scratching());
        d.event(CDJJogController::PlatterTurn, 4);
        const double bendRate = d.step();
        assert(bendRate > 1.0 && bendRate <= 1.35);
        assert(d.jog.isBending());
        // Paused CDJ platter turn scrubs at 0.65x
        Deck dPaused(128, 48000);
        dPaused.release = 0;
        dPaused.step();
        dPaused.event(CDJJogController::SetVinylMode, 0, 0);
        const double origin = dPaused.pos;
        dPaused.event(CDJJogController::PlatterTurn, 10);
        dPaused.settle();
        assert(std::abs(dPaused.pos - origin - 10 * 0.65 * dPaused.tick()) < 0.02);
        printf("[GATE 8] cdj_mode playing_bend=%.4f paused_0.65x_err=%.6f PASS\n",
                bendRate, std::abs(dPaused.pos - origin - 10 * 0.65 * dPaused.tick()));
    }

    // 9. Seek, forward/reverse loop wrap, load reset, queue overflow fail-closed, generation invalidation, bypass
    {
        Deck d(128, 44100);
        d.step();
        d.event(CDJJogController::TouchDown);
        d.step();
        d.settle();
        d.jog.notifySeek(d.pos + 10000);
        d.pos += 10000;
        d.step();
        assert(std::abs(d.old) < 0.001);
        d.pos -= 1000;
        d.step(1, 2000, 1000);
        assert(std::abs(d.old) < 0.001);
        d.pos += 1000;
        d.step(1, 1000, 2000);
        assert(std::abs(d.old) < 0.001);
        d.event(CDJJogController::PlatterTurn, 100);
        d.jog.reset();
        d.step();
        assert(!d.jog.active.load());
        d.event(CDJJogController::TouchDown);
        d.step();
        for (unsigned i = 0; i < CDJJogController::kCapacity; ++i)
            d.event(CDJJogController::PlatterTurn, 1);
        assert(!d.jog.enqueue(CDJJogController::TouchUp, 0, 0, 0));
        d.step();
        assert(!d.jog.touch.load());
        d.event(CDJJogController::TouchDown);
        d.event(CDJJogController::PlatterTurn, 100);
        d.event(CDJJogController::SessionReset);
        const double pos = d.pos;
        d.settle();
        assert(!d.jog.active.load());
        assert(std::abs(d.pos - pos) < 0.01);
        // Bypass mode
        d.event(CDJJogController::TouchDown);
        const double bypassRate = d.jog.process(d.pos, 1.0, d.n, 1.0, d.sr, true);
        assert(bypassRate == 1.0 && !d.jog.active.load() && !d.jog.isBending());
        puts("[GATE 9] seek, forward/reverse wrap, load reset, overflow release, generation invalidation, bypass PASS");
    }

    puts("ALL REKORDBOX 7 PARITY GATES PASSED");
    return 0;
}
