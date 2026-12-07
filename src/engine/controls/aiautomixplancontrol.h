#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>

#ifndef AI_AUTOMIX_PLAN_STANDALONE
#include <QObject>
#include <QString>
#include <memory>

#include "audio/types.h"

class ControlProxy;
class EngineBuffer;
class EngineMixer;
#endif

namespace mixxx::ai {

/// Automation parameter targets (Mixxx native ranges):
/// - Volume:  0.0..1.0   ([ChannelN],volume)
/// - EqLow:   0.0..4.0   ([EqualizerRack1_[ChannelN]_Effect1],parameter1; unity = 1.0)
/// - EqMid:   0.0..4.0   ([EqualizerRack1_[ChannelN]_Effect1],parameter2; unity = 1.0)
/// - EqHigh:  0.0..4.0   ([EqualizerRack1_[ChannelN]_Effect1],parameter3; unity = 1.0)
/// - Filter:  0.0..1.0   ([QuickEffectRack1_[ChannelN]],super1; bypass = 0.5)
/// - FxWet:   0.0..1.0   ([EffectRack1_EffectUnit1],mix + group_[ChannelN]_enable)
enum class PlanParam : uint8_t {
    Volume = 0,
    EqLow = 1,
    EqMid = 2,
    EqHigh = 3,
    Filter = 4,
    FxWet = 5,
    Count = 6,
};

enum class CurveInterp : uint8_t {
    Linear = 0,
    Cos = 1,
    Step = 2,
};

enum class PlanTechnique : uint8_t {
    BassSwapLive = 0,
    IntroOverOutro = 1,
    OutroLoopExtend = 2,
    PhraseFilterEchoExit = 3,
    Unknown = 4,
};

enum class PlanState : uint8_t {
    Idle = 0,
    Armed = 1,
    Active = 2,
    RideBack = 3,
    Completed = 4,
    Cancelled = 5,
};

inline constexpr int kPlanSchemaVersion = 1;
inline constexpr int kMaxPlanDecks = 4;
inline constexpr int kMaxPlanCurves = 24;
inline constexpr int kMaxCurvePoints = 64;
inline constexpr double kHumanOverrideThreshold = 0.035;
inline constexpr double kRateRatioOverrideThreshold = 0.004;

struct CurvePoint {
    double bar = 0.0;
    double value = 0.0;
    CurveInterp interp = CurveInterp::Linear;
    bool hasExplicitInterp = false;
};

struct CompiledCurve {
    int deck = 1; // 1-indexed (1..4)
    PlanParam param = PlanParam::Volume;
    int pointCount = 0;
    std::array<CurvePoint, kMaxCurvePoints> points{};
};

struct CompiledLoopExtend {
    bool enabled = false;
    int deck = 1; // 1-indexed (1..4)
    double loopStartSec = 0.0;
    double loopBars = 4.0;
};

struct CompiledTempoRideBack {
    bool enabled = false;
    int deck = 2; // 1-indexed (1..4)
    double startBar = 8.0;
    double durationBars = 32.0;
    double fromBpm = 120.0;
    double toBpm = 120.0;
};

/// Flat POD representation of TransitionPlan v1.
/// Safely passed from GUI/control thread to audio thread via wait-free triple buffer
/// with zero heap allocations or locks on the real-time audio path.
struct CompiledPlan {
    uint64_t generation = 0;
    int schemaVersion = 0;
    char planId[64] = {};
    char aPath[512] = {};
    char bPath[512] = {};
    PlanTechnique technique = PlanTechnique::Unknown;
    int srcDeck = 1; // 1-indexed (1..4)
    int dstDeck = 2; // 1-indexed (1..4)
    double aBpm = 120.0;
    double bBpm = 120.0;
    double syncBpm = 120.0;
    double aExitStartSec = 0.0;
    double aExitEndSec = 0.0;
    double bEntryStartSec = 0.0;
    double bDropSec = 0.0;
    double totalBars = 8.0;
    double endBar = 8.0;
    CompiledLoopExtend loopExtend{};
    CompiledTempoRideBack tempoRideBack{};
    int curveCount = 0;
    std::array<CompiledCurve, kMaxPlanCurves> curves{};
    bool valid = false;
};

/// Pure helper functions (real-time safe, zero allocations).
const char* planStateToString(PlanState state) noexcept;
const char* planParamToString(PlanParam param) noexcept;
double clampParamValue(PlanParam param, double value) noexcept;
double evaluateCurve(const CompiledCurve& curve, double bar) noexcept;
double computeRideBackBpm(const CompiledTempoRideBack& rb, double bar) noexcept;
double computeRideBackRateRatio(
        const CompiledTempoRideBack& rb,
        double nativeBpm,
        double bar) noexcept;

/// Parses TransitionPlan v1 JSON on the GUI/control thread into a flat POD CompiledPlan.
/// Returns true on success; on failure populates outError (if non-null).
bool parseTransitionPlanJson(
        std::string_view jsonText,
        CompiledPlan* outPlan,
        std::string* outError = nullptr);

/// Abstract deck I/O interface used by AiAutomixPlanCore.
/// Implemented both by real Mixxx ControlProxy/EngineBuffer bindings and by unit tests.
class IAiDeckControlBackend {
  public:
    virtual ~IAiDeckControlBackend() = default;

    // Transport & timing queries (real-time safe in Mixxx implementation)
    virtual bool isDeckPlaying(int deck) const noexcept = 0;
    virtual double getDeckPositionSec(int deck) const noexcept = 0;
    virtual double getDeckDurationSec(int deck) const noexcept = 0;
    virtual double getDeckRateRatio(int deck) const noexcept = 0;
    virtual bool isLoopEnabled(int deck) const noexcept = 0;

    // Transport & sync writes (real-time safe in Mixxx implementation)
    virtual void setDeckPlay(int deck, bool play) noexcept = 0;
    virtual void seekDeckExactSec(int deck, double sec) noexcept = 0;
    virtual void setDeckKeylock(int deck, bool enabled) noexcept = 0;
    virtual void setDeckRateRatio(int deck, double ratio) noexcept = 0;
    virtual void setBeatLoopSizeBeats(int deck, double beats) noexcept = 0;
    virtual void pulseBeatLoopActivate(int deck, bool pressed) noexcept = 0;
    virtual void setAiDeckLink(
            int followerDeck,
            bool active,
            int leaderDeck,
            double offsetSec) noexcept = 0;

    // Parameter reads/writes (volume, eq_low/mid/high, filter, fx_wet)
    virtual double getParam(int deck, PlanParam param) const noexcept = 0;
    virtual void setParam(int deck, PlanParam param, double value) noexcept = 0;
    virtual void setFxDeckEnable(int deck, bool enabled) noexcept = 0;
};

/// Lock-free real-time-safe live transition executor core.
/// - GUI/control thread calls publishPlan(), requestCancel(), requestTriggerNow().
/// - Audio thread calls processTick() on every callback (zero allocations, zero locks).
class AiAutomixPlanCore {
  public:
    explicit AiAutomixPlanCore(IAiDeckControlBackend* pBackend = nullptr) noexcept;

    void setBackend(IAiDeckControlBackend* pBackend) noexcept {
        m_pBackend = pBackend;
    }

    /// Publishes a compiled plan into the wait-free triple buffer (GUI/control thread).
    void publishPlan(const CompiledPlan& plan) noexcept;

    /// Requests immediate cancellation without muting or pausing a live playing deck.
    void requestCancel() noexcept;

    /// Requests jumping src_deck 1 bar before a_exit_start_sec (or immediately if requested).
    /// Returns true if a plan is currently Armed.
    bool requestTriggerNow(bool immediate = false) noexcept;

    /// Runs one real-time step (audio thread). Zero allocations, zero locks.
    void processTick() noexcept;

    /// Thread-safe telemetry queries (lock-free atomics).
    PlanState state() const noexcept {
        return static_cast<PlanState>(m_publishedState.load(std::memory_order_acquire));
    }
    double currentBar() const noexcept {
        return m_publishedBar.load(std::memory_order_acquire);
    }
    bool isParamOverridden(int deck, PlanParam param) const noexcept;
    bool isRateOverridden(int deck) const noexcept;
    uint32_t overriddenMask(int deck) const noexcept;
    bool hasLoopTriggered() const noexcept {
        return m_publishedLoopTriggered.load(std::memory_order_acquire);
    }

    /// Direct read-only access to the active plan (safe from audio thread or tests).
    const CompiledPlan& activePlan() const noexcept {
        return m_slots[m_readerIdx];
    }

  private:
    enum class ClockLeader : uint8_t {
        SrcDeck = 0,
        DstDeck = 1,
    };

    static constexpr int kDirtyBit = 0x10;
    static constexpr int kSlotMask = 0x0F;

    void consumePendingPlan() noexcept;
    void handleCancelInAudioThread() noexcept;
    void handleTriggerNowInAudioThread(const CompiledPlan& plan) noexcept;
    void preCueDestinationDeck(const CompiledPlan& plan) noexcept;
    void triggerTransitionStart(const CompiledPlan& plan, double srcPosSec) noexcept;
    void maybeTriggerOutroLoop(const CompiledPlan& plan) noexcept;
    void evaluateAndApplyCurves(const CompiledPlan& plan, double bar, bool dstOnly) noexcept;
    void evaluateAndApplyRideBack(const CompiledPlan& plan, double bar) noexcept;
    void handClockToDstDeck(const CompiledPlan& plan, double currentBar) noexcept;
    void releaseLoopButtonIfPulsed() noexcept;
    void resetTrackingState() noexcept;
    void publishTelemetry() noexcept;

    IAiDeckControlBackend* m_pBackend = nullptr;

    // Wait-free triple buffer for CompiledPlan (writer: GUI thread, reader: audio thread)
    std::array<CompiledPlan, 3> m_slots{};
    int m_writerIdx = 0;
    int m_readerIdx = 1;
    std::atomic<int> m_middleIdx{2};
    uint64_t m_nextGeneration = 1;

    // Lock-free command flags (GUI -> audio thread)
    std::atomic<bool> m_pendingCancel{false};
    std::atomic<bool> m_pendingTrigger{false};
    std::atomic<bool> m_triggerImmediate{false};
    std::atomic<bool> m_pendingValidPlan{false};

    // Audio-thread execution state
    PlanState m_state = PlanState::Idle;
    ClockLeader m_clockLeader = ClockLeader::SrcDeck;
    double m_currentBar = 0.0;
    double m_handoverBar = 0.0;
    double m_handoverDstSec = 0.0;
    bool m_dstPreCued = false;
    bool m_loopTriggered = false;
    bool m_loopPulsePendingRelease = false;
    int m_loopPulseDeck = 0;
    bool m_fxEnabledByUs[kMaxPlanDecks] = {};

    // Per-(deck, param) tracking for Human Override Detection
    bool m_hasWritten[kMaxPlanDecks][static_cast<int>(PlanParam::Count)] = {};
    double m_lastWritten[kMaxPlanDecks][static_cast<int>(PlanParam::Count)] = {};
    bool m_overridden[kMaxPlanDecks][static_cast<int>(PlanParam::Count)] = {};

    // Per-deck rate_ratio tracking for Human Override Detection on pitch fader
    bool m_hasWrittenRate[kMaxPlanDecks] = {};
    double m_lastWrittenRate[kMaxPlanDecks] = {};
    bool m_overriddenRate[kMaxPlanDecks] = {};

    // Lock-free telemetry (audio thread -> GUI/HTTP bridge)
    std::atomic<uint8_t> m_publishedState{static_cast<uint8_t>(PlanState::Idle)};
    std::atomic<double> m_publishedBar{0.0};
    std::atomic<bool> m_publishedLoopTriggered{false};
    std::array<std::atomic<uint32_t>, kMaxPlanDecks> m_publishedOverrideMask{};
};

} // namespace mixxx::ai

#ifndef AI_AUTOMIX_PLAN_STANDALONE

/// Mixxx-integrated Live Transition Plan Executor.
/// Owned by EngineMixer (or MixxxMainWindow), runs lock-free inside EngineMixer::process().
class AiAutomixPlanControl : public QObject {
    Q_OBJECT
  public:
    explicit AiAutomixPlanControl(
            EngineMixer* pEngineMixer,
            QObject* pParent = nullptr);
    ~AiAutomixPlanControl() override;

    /// Resolves and caches all Mixxx ControlProxy objects on the main thread
    /// once PlayerManager has created all configured decks and effect racks.
    void bindControls();

    /// Parses TransitionPlan v1 JSON on the GUI/control thread and arms the live executor.
    /// Populates outCompiled (optional) and outError (optional).
    bool loadPlanJson(
            const QByteArray& jsonUtf8,
            mixxx::ai::CompiledPlan* outCompiled = nullptr,
            QString* outError = nullptr);

    /// Jumps src_deck 1 bar before a_exit_start_sec (or starts immediately if immediate=true).
    bool triggerNow(bool immediate = false, QString* outError = nullptr);

    /// Cleanly cancels automation without muting or pausing any live playing deck.
    void cancel();

    /// Real-time audio-thread callback invoked from EngineMixer::process().
    /// Zero allocations, zero locks.
    void processAudioCallback(
            unsigned int numFrames,
            mixxx::audio::SampleRate sampleRate) noexcept;

    /// Thread-safe getters for HTTP Control Bridge and UI.
    mixxx::ai::PlanState state() const noexcept {
        return m_core.state();
    }
    double currentBar() const noexcept {
        return m_core.currentBar();
    }
    uint32_t overriddenMask(int deck) const noexcept {
        return m_core.overriddenMask(deck);
    }
    QString currentPlanId() const {
        return m_currentPlanId;
    }
    int currentSrcDeck() const noexcept {
        return m_currentSrcDeck;
    }
    int currentDstDeck() const noexcept {
        return m_currentDstDeck;
    }

  private:
    class MixxxDeckBackend;

    std::unique_ptr<MixxxDeckBackend> m_pBackend;
    mixxx::ai::AiAutomixPlanCore m_core;
    std::atomic<bool> m_controlsBound{false};

    // Cached GUI-thread metadata from last loaded plan
    QString m_currentPlanId;
    int m_currentSrcDeck = 1;
    int m_currentDstDeck = 2;
};

#endif // !AI_AUTOMIX_PLAN_STANDALONE
