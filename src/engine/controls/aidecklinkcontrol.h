#pragma once

#include <array>
#include <memory>

#include "audio/frame.h"
#include "audio/types.h"
#include "engine/controls/enginecontrol.h"

class ControlObject;
class EngineBuffer;
class EngineMixer;

/// Audio-thread sample-locked deck follower for seamless AI Co-Pilot splices.
/// While `ai_link_active` > 0.5 on this deck, aligns this deck's playposition
/// sample-accurately (`seekExact`) to `leader_callback_start_sec + ai_link_offset_sec`
/// before `EngineBuffer::processSeek()` runs on every audio callback.
class AiDeckLinkControl : public EngineControl {
    Q_OBJECT
  public:
    AiDeckLinkControl(const QString& group, UserSettingsPointer pConfig);
    ~AiDeckLinkControl() override;

    void setEngineMixer(EngineMixer* pEngineMixer) override;

    /// Called from EngineBuffer::processTrackLocked() right before processSeek().
    /// Real-time safe: zero allocations, lock-free ControlObject reads.
    void applyBeforeSeek(
            EngineBuffer* pFollower,
            mixxx::audio::FramePos currentPos,
            mixxx::audio::SampleRate followerSampleRate);

    /// True if this deck currently follows a leader deck (1..3).
    bool isLinkActive() const;

    /// 1-indexed deck number (1, 2, or 3) of the current leader, or 0 if inactive.
    int leaderDeckNumber() const;

  private:
    EngineBuffer* resolveLeaderBuffer(int leaderDeckNum);

    std::unique_ptr<ControlObject> m_pActive;
    std::unique_ptr<ControlObject> m_pLeaderDeck;
    std::unique_ptr<ControlObject> m_pOffsetSec;
    std::unique_ptr<ControlObject> m_pLocked;
    std::unique_ptr<ControlObject> m_pPreviewStart;
    std::unique_ptr<ControlObject> m_pPreviewEnd;
    std::unique_ptr<ControlObject> m_pPreviewEnabled;

    EngineMixer* m_pMixer = nullptr;
    std::array<EngineBuffer*, 4> m_cachedDecks = {nullptr, nullptr, nullptr, nullptr};
};
