// Standalone C++20 verification suite for Mixxx Option A Live Plan Executor.
//
// Compile & run:
//   c++ -std=c++20 -DAI_AUTOMIX_PLAN_STANDALONE -Wall -Wextra -Werror \
//       -Isrc src/engine/controls/aiautomixplancontrol.cpp \
//       tools/rb_skin/test_plan_executor.cpp -o /tmp/test_plan_executor && \
//       /tmp/test_plan_executor

#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>

#include "engine/controls/aiautomixplancontrol.h"

namespace {

using namespace mixxx::ai;

int g_testsRun = 0;
int g_testsFailed = 0;

void failImpl(const char* file, int line, const std::string& msg) {
    ++g_testsFailed;
    std::cerr << "[FAIL] " << file << ":" << line << " - " << msg << "\n";
}

#define EXPECT_TRUE(cond)                                                     \
    do {                                                                      \
        ++g_testsRun;                                                         \
        if (!(cond)) {                                                        \
            failImpl(__FILE__, __LINE__, std::string("Expected true: ") + #cond); \
        }                                                                     \
    } while (0)

#define EXPECT_FALSE(cond)                                                    \
    do {                                                                      \
        ++g_testsRun;                                                         \
        if ((cond)) {                                                         \
            failImpl(__FILE__, __LINE__, std::string("Expected false: ") + #cond); \
        }                                                                     \
    } while (0)

#define EXPECT_EQ(a, b)                                                       \
    do {                                                                      \
        ++g_testsRun;                                                         \
        const auto _va = (a);                                                 \
        const auto _vb = (b);                                                 \
        if (!(_va == _vb)) {                                                  \
            failImpl(__FILE__, __LINE__, std::string("Expected equal: ") + #a + " == " + #b); \
        }                                                                     \
    } while (0)

#define EXPECT_NEAR(a, b, eps)                                                \
    do {                                                                      \
        ++g_testsRun;                                                         \
        const double _va = static_cast<double>(a);                            \
        const double _vb = static_cast<double>(b);                            \
        if (std::abs(_va - _vb) > (eps)) {                                    \
            failImpl(                                                         \
                    __FILE__,                                                 \
                    __LINE__,                                                 \
                    std::string("Expected near: ") + #a + " (" +              \
                            std::to_string(_va) + ") ~= " + #b + " (" +       \
                            std::to_string(_vb) + ") tol=" +                  \
                            std::to_string(eps));                             \
        }                                                                     \
    } while (0)

/// Full-fidelity simulated Mixxx 4-deck engine backend for deterministic testing.
class MockDeckBackend final : public IAiDeckControlBackend {
  public:
    struct DeckState {
        bool playing = false;
        double positionSec = 0.0;
        double durationSec = 240.0;
        double rateRatio = 1.0;
        bool keylock = false;
        double beatloopSizeBeats = 4.0;
        bool loopEnabled = false;
        double loopStartSec = 0.0;
        double loopEndSec = 0.0;
        double nativeBpm = 120.0;
        int loopActivatePulseCount = 0;
        bool loopActivatePressed = false;
        bool aiLinkActive = false;
        int aiLinkLeader = 0;
        double aiLinkOffsetSec = 0.0;
        bool fxEnabled = false;
        std::array<double, static_cast<size_t>(PlanParam::Count)> params = {
                1.0, // Volume
                1.0, // EqLow
                1.0, // EqMid
                1.0, // EqHigh
                0.5, // Filter
                0.0, // FxWet
        };
    };

    std::array<DeckState, kMaxPlanDecks> decks{};
    double sharedFxMix = 0.0;

    DeckState& deck(int num) {
        return decks[static_cast<size_t>(num - 1)];
    }
    const DeckState& deck(int num) const {
        return decks[static_cast<size_t>(num - 1)];
    }

    /// Advances all playing decks by dtRealSec of wall-clock audio time,
    /// accurately simulating rate_ratio speed scaling and active beatloops.
    void advanceRealTime(double dtRealSec) {
        for (auto& d : decks) {
            if (!d.playing) {
                continue;
            }
            d.positionSec += dtRealSec * d.rateRatio;
            if (d.loopEnabled && d.loopEndSec > d.loopStartSec && d.positionSec >= d.loopEndSec) {
                const double span = d.loopEndSec - d.loopStartSec;
                while (d.positionSec >= d.loopEndSec) {
                    d.positionSec -= span;
                }
            }
        }
    }

    bool isDeckPlaying(int d) const noexcept override {
        return deck(d).playing;
    }
    double getDeckPositionSec(int d) const noexcept override {
        return deck(d).positionSec;
    }
    double getDeckDurationSec(int d) const noexcept override {
        return deck(d).durationSec;
    }
    double getDeckRateRatio(int d) const noexcept override {
        return deck(d).rateRatio;
    }
    bool isLoopEnabled(int d) const noexcept override {
        return deck(d).loopEnabled;
    }

    void setDeckPlay(int d, bool play) noexcept override {
        deck(d).playing = play;
    }
    void seekDeckExactSec(int d, double sec) noexcept override {
        deck(d).positionSec = sec;
    }
    void setDeckKeylock(int d, bool enabled) noexcept override {
        deck(d).keylock = enabled;
    }
    void setDeckRateRatio(int d, double ratio) noexcept override {
        deck(d).rateRatio = ratio;
    }
    void setBeatLoopSizeBeats(int d, double beats) noexcept override {
        deck(d).beatloopSizeBeats = beats;
    }
    void pulseBeatLoopActivate(int d, bool pressed) noexcept override {
        auto& st = deck(d);
        st.loopActivatePressed = pressed;
        if (pressed) {
            ++st.loopActivatePulseCount;
            if (st.loopEnabled) {
                st.loopEnabled = false;
            } else {
                st.loopEnabled = true;
                st.loopStartSec = st.positionSec;
                const double beatSec = 60.0 / st.nativeBpm;
                st.loopEndSec = st.positionSec + st.beatloopSizeBeats * beatSec;
            }
        }
    }
    void setAiDeckLink(
            int followerDeck,
            bool active,
            int leaderDeck,
            double offsetSec) noexcept override {
        auto& st = deck(followerDeck);
        st.aiLinkActive = active;
        st.aiLinkLeader = leaderDeck;
        st.aiLinkOffsetSec = offsetSec;
    }
    double getParam(int d, PlanParam param) const noexcept override {
        if (param == PlanParam::FxWet) {
            return sharedFxMix;
        }
        return deck(d).params[static_cast<size_t>(param)];
    }
    void setParam(int d, PlanParam param, double value) noexcept override {
        if (param == PlanParam::FxWet) {
            sharedFxMix = value;
            return;
        }
        deck(d).params[static_cast<size_t>(param)] = value;
    }
    void setFxDeckEnable(int d, bool enabled) noexcept override {
        deck(d).fxEnabled = enabled;
    }
};

const char* kBassSwapWithRideBackJson = R"JSON({
  "schema_version": 1,
  "plan_id": "a1b2c3d4e5f60718",
  "technique": "bass_swap_live",
  "src_deck": 1,
  "dst_deck": 2,
  "a_path": "/music/track_a.flac",
  "b_path": "/music/track_b.flac",
  "a_bpm": 125.0,
  "b_bpm": 120.0,
  "sync_bpm": 125.0,
  "a_exit_start_sec": 137.30,
  "a_exit_end_sec": 152.66,
  "b_entry_start_sec": 16.00,
  "b_drop_sec": 31.36,
  "total_bars": 8,
  "loop_extend": {
    "enabled": false,
    "deck": 1,
    "loop_start_sec": 0.0,
    "loop_bars": 4
  },
  "tempo_ride_back": {
    "enabled": true,
    "deck": 2,
    "start_bar": 8.0,
    "duration_bars": 32.0,
    "from_bpm": 125.0,
    "to_bpm": 120.0
  },
  "curves": [
    {
      "deck": 1,
      "param": "volume",
      "points": [
        {"bar": 0.0, "value": 1.0, "interp": "linear"},
        {"bar": 4.0, "value": 1.0, "interp": "linear"},
        {"bar": 8.0, "value": 0.0, "interp": "cos"}
      ]
    },
    {
      "deck": 2,
      "param": "volume",
      "points": [
        {"bar": 0.0, "value": 0.0, "interp": "linear"},
        {"bar": 4.0, "value": 1.0, "interp": "linear"},
        {"bar": 8.0, "value": 1.0, "interp": "linear"}
      ]
    },
    {
      "deck": 1,
      "param": "eq_low",
      "points": [
        {"bar": 0.0, "value": 1.0, "interp": "step"},
        {"bar": 4.0, "value": 0.0, "interp": "step"}
      ]
    },
    {
      "deck": 2,
      "param": "eq_low",
      "points": [
        {"bar": 0.0, "value": 0.0, "interp": "step"},
        {"bar": 4.0, "value": 1.0, "interp": "step"}
      ]
    },
    {
      "deck": 1,
      "param": "filter",
      "points": [
        {"bar": 0.0, "value": 0.5, "interp": "linear"},
        {"bar": 8.0, "value": 0.78, "interp": "cos"}
      ]
    },
    {
      "deck": 1,
      "param": "fx_wet",
      "points": [
        {"bar": 0.0, "value": 0.0, "interp": "linear"},
        {"bar": 6.0, "value": 0.5, "interp": "linear"},
        {"bar": 8.0, "value": 0.0, "interp": "linear"}
      ]
    }
  ],
  "extra_future_field": {"nested": [1, 2, true, null, "ok"]}
})JSON";

void testJsonParsingAndValidation() {
    CompiledPlan plan{};
    std::string err;
    EXPECT_TRUE(parseTransitionPlanJson(kBassSwapWithRideBackJson, &plan, &err));
    EXPECT_TRUE(plan.valid);
    EXPECT_EQ(plan.schemaVersion, 1);
    EXPECT_EQ(std::string(plan.planId), "a1b2c3d4e5f60718");
    EXPECT_EQ(plan.technique, PlanTechnique::BassSwapLive);
    EXPECT_EQ(plan.srcDeck, 1);
    EXPECT_EQ(plan.dstDeck, 2);
    EXPECT_EQ(std::string(plan.aPath), "/music/track_a.flac");
    EXPECT_EQ(std::string(plan.bPath), "/music/track_b.flac");
    EXPECT_NEAR(plan.aBpm, 125.0, 1e-9);
    EXPECT_NEAR(plan.bBpm, 120.0, 1e-9);
    EXPECT_NEAR(plan.syncBpm, 125.0, 1e-9);
    EXPECT_NEAR(plan.aExitStartSec, 137.30, 1e-9);
    EXPECT_NEAR(plan.aExitEndSec, 152.66, 1e-9);
    EXPECT_NEAR(plan.bEntryStartSec, 16.00, 1e-9);
    EXPECT_NEAR(plan.totalBars, 8.0, 1e-9);
    EXPECT_NEAR(plan.endBar, 40.0, 1e-9); // 8 + 32 ride-back bars
    EXPECT_FALSE(plan.loopExtend.enabled);
    EXPECT_TRUE(plan.tempoRideBack.enabled);
    EXPECT_EQ(plan.tempoRideBack.deck, 2);
    EXPECT_NEAR(plan.tempoRideBack.startBar, 8.0, 1e-9);
    EXPECT_NEAR(plan.tempoRideBack.durationBars, 32.0, 1e-9);
    EXPECT_EQ(plan.curveCount, 6);

    // Reject unsupported schema_version
    CompiledPlan bad{};
    EXPECT_FALSE(parseTransitionPlanJson(
            R"({"schema_version": 2, "src_deck": 1, "dst_deck": 2, "a_bpm": 120, "b_bpm": 120, "total_bars": 8})",
            &bad,
            &err));
    EXPECT_FALSE(err.empty());

    // Reject src_deck == dst_deck
    EXPECT_FALSE(parseTransitionPlanJson(
            R"({"schema_version": 1, "src_deck": 1, "dst_deck": 1, "a_bpm": 120, "b_bpm": 120, "total_bars": 8})",
            &bad,
            &err));

    // Reject malformed JSON
    EXPECT_FALSE(parseTransitionPlanJson("{broken json", &bad, &err));
}

void testCurveInterpolationModes() {
    // 1. Linear curve
    CompiledCurve lin{};
    lin.deck = 1;
    lin.param = PlanParam::Volume;
    lin.pointCount = 2;
    lin.points[0] = {0.0, 0.0, CurveInterp::Linear, true};
    lin.points[1] = {4.0, 1.0, CurveInterp::Linear, true};
    EXPECT_NEAR(evaluateCurve(lin, -1.0), 0.0, 1e-9);
    EXPECT_NEAR(evaluateCurve(lin, 0.0), 0.0, 1e-9);
    EXPECT_NEAR(evaluateCurve(lin, 1.0), 0.25, 1e-9);
    EXPECT_NEAR(evaluateCurve(lin, 2.0), 0.50, 1e-9);
    EXPECT_NEAR(evaluateCurve(lin, 3.0), 0.75, 1e-9);
    EXPECT_NEAR(evaluateCurve(lin, 4.0), 1.0, 1e-9);
    EXPECT_NEAR(evaluateCurve(lin, 10.0), 1.0, 1e-9);

    // 2. Raised-cosine ("cos") curve: w = 0.5 * (1 - cos(pi * t))
    CompiledCurve cosCurve{};
    cosCurve.deck = 1;
    cosCurve.param = PlanParam::Volume;
    cosCurve.pointCount = 2;
    cosCurve.points[0] = {0.0, 1.0, CurveInterp::Linear, true};
    cosCurve.points[1] = {4.0, 0.0, CurveInterp::Cos, true};
    EXPECT_NEAR(evaluateCurve(cosCurve, 0.0), 1.0, 1e-9);
    // At t = 0.25: w = 0.5*(1 - cos(pi/4)) = 0.1464466 -> value = 1 - 0.1464466 = 0.8535534
    EXPECT_NEAR(evaluateCurve(cosCurve, 1.0), 0.8535533906, 1e-6);
    // At t = 0.5: w = 0.5 -> value = 0.5
    EXPECT_NEAR(evaluateCurve(cosCurve, 2.0), 0.5, 1e-9);
    // At t = 0.75: w = 0.8535534 -> value = 0.1464466
    EXPECT_NEAR(evaluateCurve(cosCurve, 3.0), 0.1464466094, 1e-6);
    EXPECT_NEAR(evaluateCurve(cosCurve, 4.0), 0.0, 1e-9);

    // 3. Step curve (bass swap at bar 4.0)
    CompiledCurve stepCurve{};
    stepCurve.deck = 1;
    stepCurve.param = PlanParam::EqLow;
    stepCurve.pointCount = 2;
    stepCurve.points[0] = {0.0, 1.0, CurveInterp::Step, true};
    stepCurve.points[1] = {4.0, 0.0, CurveInterp::Step, true};
    EXPECT_NEAR(evaluateCurve(stepCurve, 0.0), 1.0, 1e-9);
    EXPECT_NEAR(evaluateCurve(stepCurve, 3.999), 1.0, 1e-9);
    EXPECT_NEAR(evaluateCurve(stepCurve, 4.0), 0.0, 1e-9);
    EXPECT_NEAR(evaluateCurve(stepCurve, 8.0), 0.0, 1e-9);

    // 4. Native EQ range supports boost up to 4.0 while volume clamps to 1.0
    CompiledCurve eqBoost{};
    eqBoost.deck = 2;
    eqBoost.param = PlanParam::EqHigh;
    eqBoost.pointCount = 2;
    eqBoost.points[0] = {0.0, 1.0, CurveInterp::Linear, true};
    eqBoost.points[1] = {2.0, 2.5, CurveInterp::Linear, true};
    EXPECT_NEAR(evaluateCurve(eqBoost, 2.0), 2.5, 1e-9);
}

void testTempoRideBackMath() {
    CompiledTempoRideBack rb{};
    rb.enabled = true;
    rb.deck = 2;
    rb.startBar = 8.0;
    rb.durationBars = 32.0;
    rb.fromBpm = 125.0;
    rb.toBpm = 120.0;

    EXPECT_NEAR(computeRideBackBpm(rb, 4.0), 125.0, 1e-9);
    EXPECT_NEAR(computeRideBackBpm(rb, 8.0), 125.0, 1e-9);
    EXPECT_NEAR(computeRideBackBpm(rb, 24.0), 122.5, 1e-9); // midpoint
    EXPECT_NEAR(computeRideBackBpm(rb, 40.0), 120.0, 1e-9);
    EXPECT_NEAR(computeRideBackBpm(rb, 50.0), 120.0, 1e-9);

    // Rate ratios relative to Track B's native 120.0 BPM
    EXPECT_NEAR(computeRideBackRateRatio(rb, 120.0, 8.0), 125.0 / 120.0, 1e-9);
    EXPECT_NEAR(computeRideBackRateRatio(rb, 120.0, 24.0), 122.5 / 120.0, 1e-9);
    EXPECT_NEAR(computeRideBackRateRatio(rb, 120.0, 40.0), 1.0, 1e-9);
}

void testLiveSyncStartBassSwapAndRideBackHandover() {
    MockDeckBackend backend;
    backend.deck(1).nativeBpm = 125.0;
    backend.deck(1).playing = true;
    backend.deck(1).positionSec = 135.0; // ~1.2 bars before 137.30
    backend.deck(1).durationSec = 240.0;

    backend.deck(2).nativeBpm = 120.0;
    backend.deck(2).playing = false;
    backend.deck(2).positionSec = 0.0;
    backend.deck(2).durationSec = 240.0;

    CompiledPlan plan{};
    EXPECT_TRUE(parseTransitionPlanJson(kBassSwapWithRideBackJson, &plan));

    AiAutomixPlanCore core(&backend);
    core.publishPlan(plan);
    core.processTick();

    // Armed: Deck 2 pre-cued to 16.0s, keylock=1, rate_ratio=125/120, bar-0 dst curves applied
    EXPECT_EQ(core.state(), PlanState::Armed);
    EXPECT_FALSE(backend.deck(2).playing);
    EXPECT_NEAR(backend.deck(2).positionSec, 16.0, 1e-9);
    EXPECT_TRUE(backend.deck(2).keylock);
    EXPECT_NEAR(backend.deck(2).rateRatio, 125.0 / 120.0, 1e-9);
    EXPECT_NEAR(backend.getParam(2, PlanParam::Volume), 0.0, 1e-9);
    EXPECT_NEAR(backend.getParam(2, PlanParam::EqLow), 0.0, 1e-9);
    // Deck 1 untouched while armed
    EXPECT_NEAR(backend.getParam(1, PlanParam::Volume), 1.0, 1e-9);
    EXPECT_NEAR(backend.getParam(1, PlanParam::EqLow), 1.0, 1e-9);

    // Advance in realistic ~5ms audio callbacks until past a_exit_start_sec (137.30s)
    const double dt = 0.005;
    while (core.state() == PlanState::Armed) {
        backend.advanceRealTime(dt);
        core.processTick();
    }

    // Zero-dropout sync start triggered right at 137.30s!
    EXPECT_EQ(core.state(), PlanState::Active);
    EXPECT_TRUE(backend.deck(2).playing);
    // Verify sub-buffer overshoot compensation kept Deck 2 aligned to the beat
    const double overshootA = backend.deck(1).positionSec - 137.30;
    const double expectedB = 16.0 + overshootA * (125.0 / 120.0);
    EXPECT_NEAR(backend.deck(2).positionSec, expectedB, 1e-6);

    // Run through bar 2.0 (Deck 2 volume should be ~0.5, bass NOT yet swapped)
    while (core.currentBar() < 2.0) {
        backend.advanceRealTime(dt);
        core.processTick();
    }
    EXPECT_NEAR(backend.getParam(2, PlanParam::Volume), 0.5, 0.01);
    EXPECT_NEAR(backend.getParam(1, PlanParam::EqLow), 1.0, 1e-9);
    EXPECT_NEAR(backend.getParam(2, PlanParam::EqLow), 0.0, 1e-9);

    // Run through bar 4.05 (instant bass swap via step curve!)
    while (core.currentBar() < 4.05) {
        backend.advanceRealTime(dt);
        core.processTick();
    }
    EXPECT_NEAR(backend.getParam(1, PlanParam::EqLow), 0.0, 1e-9);
    EXPECT_NEAR(backend.getParam(2, PlanParam::EqLow), 1.0, 1e-9);
    EXPECT_NEAR(backend.getParam(2, PlanParam::Volume), 1.0, 0.01);

    // Run through bar 6.0 (fx_wet peaked at 0.5 and enabled on Deck 1)
    while (core.currentBar() < 6.0) {
        backend.advanceRealTime(dt);
        core.processTick();
    }
    EXPECT_NEAR(backend.getParam(1, PlanParam::FxWet), 0.5, 0.01);
    EXPECT_TRUE(backend.deck(1).fxEnabled);

    // Run to handover into RideBack at bar 8.0
    while (core.state() == PlanState::Active) {
        backend.advanceRealTime(dt);
        core.processTick();
    }
    EXPECT_EQ(core.state(), PlanState::RideBack);
    EXPECT_NEAR(backend.getParam(1, PlanParam::Volume), 0.0, 1e-6);
    EXPECT_NEAR(backend.getParam(1, PlanParam::Filter), 0.78, 1e-6);
    EXPECT_FALSE(backend.deck(1).fxEnabled);

    // Pause Deck 1 completely after bar 8 — Deck 2 MUST seamlessly lead the clock for 32 bars!
    backend.deck(1).playing = false;

    // Advance to midpoint of ride-back (bar 24.0)
    while (core.currentBar() < 24.0) {
        backend.advanceRealTime(dt);
        core.processTick();
    }
    EXPECT_EQ(core.state(), PlanState::RideBack);
    EXPECT_NEAR(backend.deck(2).rateRatio, 122.5 / 120.0, 0.002);

    // Advance to completion (bar 40.0)
    int safetySteps = 0;
    while (core.state() == PlanState::RideBack && safetySteps++ < 50000) {
        backend.advanceRealTime(dt);
        core.processTick();
    }
    EXPECT_EQ(core.state(), PlanState::Completed);
    EXPECT_NEAR(backend.deck(2).rateRatio, 1.0, 1e-6);
    EXPECT_TRUE(backend.deck(2).playing);
}

void testOutroLoopExtendAndClockHandover() {
    const char* loopJson = R"JSON({
      "schema_version": 1,
      "plan_id": "loop0001",
      "technique": "outro_loop_extend",
      "src_deck": 1,
      "dst_deck": 2,
      "a_bpm": 120.0,
      "b_bpm": 120.0,
      "sync_bpm": 120.0,
      "a_exit_start_sec": 180.0,
      "a_exit_end_sec": 204.0,
      "b_entry_start_sec": 0.0,
      "b_drop_sec": 24.0,
      "total_bars": 12,
      "loop_extend": {
        "enabled": true,
        "deck": 1,
        "loop_start_sec": 184.0,
        "loop_bars": 4
      },
      "tempo_ride_back": { "enabled": false },
      "curves": [
        {
          "deck": 1,
          "param": "volume",
          "points": [
            {"bar": 0.0, "value": 1.0, "interp": "linear"},
            {"bar": 12.0, "value": 0.0, "interp": "linear"}
          ]
        },
        {
          "deck": 2,
          "param": "volume",
          "points": [
            {"bar": 0.0, "value": 0.0, "interp": "linear"},
            {"bar": 8.0, "value": 1.0, "interp": "linear"}
          ]
        }
      ]
    })JSON";

    MockDeckBackend backend;
    backend.deck(1).nativeBpm = 120.0;
    backend.deck(1).playing = true;
    backend.deck(1).positionSec = 179.5;
    backend.deck(2).nativeBpm = 120.0;
    backend.deck(2).playing = false;

    CompiledPlan plan{};
    EXPECT_TRUE(parseTransitionPlanJson(loopJson, &plan));

    AiAutomixPlanCore core(&backend);
    core.publishPlan(plan);
    core.processTick();

    double maxBarSeen = -10.0;
    bool sawLoopWrap = false;
    double prevPos1 = backend.deck(1).positionSec;

    const double dt = 0.01;
    int steps = 0;
    while (core.state() != PlanState::Completed && steps++ < 10000) {
        backend.advanceRealTime(dt);
        if (backend.deck(1).positionSec < prevPos1 - 1.0) {
            sawLoopWrap = true;
        }
        prevPos1 = backend.deck(1).positionSec;
        core.processTick();

        if (core.state() == PlanState::Active) {
            // Monotonicity check: loop wraps on Deck 1 MUST NEVER rewind currentBar!
            EXPECT_TRUE(core.currentBar() + 1e-6 >= maxBarSeen);
            if (core.currentBar() > maxBarSeen) {
                maxBarSeen = core.currentBar();
            }
        }
    }

    EXPECT_EQ(core.state(), PlanState::Completed);
    EXPECT_TRUE(core.hasLoopTriggered());
    EXPECT_TRUE(sawLoopWrap);
    EXPECT_NEAR(backend.deck(1).beatloopSizeBeats, 16.0, 1e-9); // 4 bars * 4 beats
    // Loop activated once at loop_start_sec, deactivated cleanly at completion
    EXPECT_FALSE(backend.deck(1).loopEnabled);
    EXPECT_FALSE(backend.deck(1).playing);
    EXPECT_TRUE(backend.deck(2).playing);
    EXPECT_NEAR(backend.getParam(2, PlanParam::Volume), 1.0, 1e-6);
}

void testHumanKnobGrabOverride() {
    MockDeckBackend backend;
    backend.deck(1).nativeBpm = 125.0;
    backend.deck(1).playing = true;
    backend.deck(1).positionSec = 137.30;
    backend.deck(2).nativeBpm = 120.0;
    backend.deck(2).playing = false;

    CompiledPlan plan{};
    EXPECT_TRUE(parseTransitionPlanJson(kBassSwapWithRideBackJson, &plan));

    AiAutomixPlanCore core(&backend);
    core.publishPlan(plan);
    core.processTick(); // Arms + triggers immediately at 137.30
    EXPECT_EQ(core.state(), PlanState::Active);

    // Advance to bar 1.0
    const double dt = 0.01;
    while (core.currentBar() < 1.0) {
        backend.advanceRealTime(dt);
        core.processTick();
    }

    // Small jitter (0.02 <= 0.035) MUST NOT trigger human override
    const double autoVol2 = backend.getParam(2, PlanParam::Volume);
    backend.setParam(2, PlanParam::Volume, autoVol2 + 0.02);
    backend.advanceRealTime(dt);
    core.processTick();
    EXPECT_FALSE(core.isParamOverridden(2, PlanParam::Volume));

    // Human DJ grabs Deck 2 volume fader and pulls it to 0.90 (delta >> 0.035)!
    backend.setParam(2, PlanParam::Volume, 0.90);
    backend.advanceRealTime(dt);
    core.processTick();
    EXPECT_TRUE(core.isParamOverridden(2, PlanParam::Volume));
    // DJ's value MUST NOT be overwritten
    EXPECT_NEAR(backend.getParam(2, PlanParam::Volume), 0.90, 1e-9);

    // Other parameters on Deck 2 (e.g. eq_low) and Deck 1 (volume, filter) MUST still automate!
    while (core.currentBar() < 4.1) {
        backend.advanceRealTime(dt);
        core.processTick();
    }
    EXPECT_TRUE(core.isParamOverridden(2, PlanParam::Volume));
    EXPECT_FALSE(core.isParamOverridden(2, PlanParam::EqLow));
    EXPECT_FALSE(core.isParamOverridden(1, PlanParam::Volume));
    EXPECT_NEAR(backend.getParam(2, PlanParam::Volume), 0.90, 1e-9);
    EXPECT_NEAR(backend.getParam(2, PlanParam::EqLow), 1.0, 1e-9);

    // Advance into RideBack and simulate DJ grabbing pitch fader on Deck 2
    while (core.state() == PlanState::Active) {
        backend.advanceRealTime(dt);
        core.processTick();
    }
    EXPECT_EQ(core.state(), PlanState::RideBack);
    backend.advanceRealTime(1.0);
    core.processTick();
    EXPECT_FALSE(core.isRateOverridden(2));

    // DJ manually moves Deck 2 pitch to 1.06 (delta > 0.004)
    backend.setDeckRateRatio(2, 1.06);
    backend.advanceRealTime(1.0);
    core.processTick();
    EXPECT_TRUE(core.isRateOverridden(2));
    EXPECT_NEAR(backend.deck(2).rateRatio, 1.06, 1e-9);
}

void testTriggerNowAndSafeCancel() {
    MockDeckBackend backend;
    backend.deck(1).nativeBpm = 125.0;
    backend.deck(1).playing = true;
    backend.deck(1).positionSec = 30.0; // Far before a_exit_start_sec (137.30)
    backend.deck(2).nativeBpm = 120.0;
    backend.deck(2).playing = false;

    CompiledPlan plan{};
    EXPECT_TRUE(parseTransitionPlanJson(kBassSwapWithRideBackJson, &plan));

    AiAutomixPlanCore core(&backend);
    core.publishPlan(plan);
    // Request trigger_now IMMEDIATELY after publishPlan (even before first audio callback!)
    EXPECT_TRUE(core.requestTriggerNow(false));
    core.processTick();

    // Should have jumped Deck 1 to 1 bar before 137.30 (= 137.30 - 1.92 = 135.38s)
    EXPECT_EQ(core.state(), PlanState::Armed);
    EXPECT_NEAR(backend.deck(1).positionSec, 137.30 - (240.0 / 125.0), 1e-6);
    EXPECT_TRUE(backend.deck(1).playing);

    // Advance ~2.0s so transition starts and reaches bar 6.0 (fx enabled)
    const double dt = 0.01;
    while (core.state() != PlanState::Active || core.currentBar() < 6.0) {
        backend.advanceRealTime(dt);
        core.processTick();
    }
    EXPECT_TRUE(backend.deck(1).fxEnabled);

    // Now simulate stopping Deck 2 and ducking Deck 1 low before cancelling —
    // cancel() MUST NEVER leave the live playing deck muted/paused or FX stuck on!
    backend.deck(2).playing = false;
    while (core.currentBar() < 7.8) {
        backend.advanceRealTime(dt);
        core.processTick();
    }
    core.requestCancel();
    core.processTick();

    EXPECT_EQ(core.state(), PlanState::Cancelled);
    EXPECT_TRUE(backend.deck(1).playing);
    EXPECT_NEAR(backend.getParam(1, PlanParam::Volume), 1.0, 1e-9); // Restored!
    EXPECT_FALSE(backend.deck(1).fxEnabled);                       // Cleaned up!
    EXPECT_FALSE(backend.deck(2).aiLinkActive);
}

} // namespace

int main() {
    testJsonParsingAndValidation();
    testCurveInterpolationModes();
    testTempoRideBackMath();
    testLiveSyncStartBassSwapAndRideBackHandover();
    testOutroLoopExtendAndClockHandover();
    testHumanKnobGrabOverride();
    testTriggerNowAndSafeCancel();

    std::cout << "=== Option A Live Plan Executor Tests: "
              << (g_testsRun - g_testsFailed) << "/" << g_testsRun
              << " assertions passed ===\n";
    if (g_testsFailed > 0) {
        std::cerr << g_testsFailed << " assertion(s) FAILED!\n";
        return 1;
    }
    return 0;
}
