#include "engine/controls/aidecklinkcontrol.h"

#include <cmath>

#include "control/controlobject.h"
#include "engine/channels/enginechannel.h"
#include "engine/enginebuffer.h"
#include "engine/enginemixer.h"
#include "moc_aidecklinkcontrol.cpp"

namespace {
constexpr double kMaxAllowedDriftFrames = 1.5;
} // namespace

AiDeckLinkControl::AiDeckLinkControl(
        const QString& group,
        UserSettingsPointer pConfig)
        : EngineControl(group, pConfig),
          m_pActive(std::make_unique<ControlObject>(ConfigKey(group, "ai_link_active"))),
          m_pLeaderDeck(std::make_unique<ControlObject>(ConfigKey(group, "ai_link_leader"))),
          m_pOffsetSec(std::make_unique<ControlObject>(ConfigKey(group, "ai_link_offset_sec"))),
          m_pLocked(std::make_unique<ControlObject>(ConfigKey(group, "ai_link_locked"))),
          m_pPreviewStart(std::make_unique<ControlObject>(ConfigKey(group, "automix_preview_start"))),
          m_pPreviewEnd(std::make_unique<ControlObject>(ConfigKey(group, "automix_preview_end"))),
          m_pPreviewEnabled(std::make_unique<ControlObject>(ConfigKey(group, "automix_preview_enabled"))) {
    m_pActive->set(0.0);
    m_pLeaderDeck->set(0.0);
    m_pOffsetSec->set(0.0);
    m_pLocked->setReadOnly();
    m_pLocked->forceSet(0.0);
    m_pPreviewStart->set(-1.0);
    m_pPreviewEnd->set(-1.0);
    m_pPreviewEnabled->set(0.0);
}

AiDeckLinkControl::~AiDeckLinkControl() = default;

void AiDeckLinkControl::setEngineMixer(EngineMixer* pEngineMixer) {
    EngineControl::setEngineMixer(pEngineMixer);
    m_pMixer = pEngineMixer;
    m_cachedDecks.fill(nullptr);
}

bool AiDeckLinkControl::isLinkActive() const {
    return m_pActive && m_pActive->get() > 0.5;
}

int AiDeckLinkControl::leaderDeckNumber() const {
    if (!isLinkActive() || !m_pLeaderDeck) {
        return 0;
    }
    int n = static_cast<int>(std::lround(m_pLeaderDeck->get()));
    return (n >= 1 && n <= 3) ? n : 0;
}

EngineBuffer* AiDeckLinkControl::resolveLeaderBuffer(int leaderDeckNum) {
    if (leaderDeckNum < 1 || leaderDeckNum > 3 || !m_pMixer) {
        return nullptr;
    }
    if (m_cachedDecks[leaderDeckNum] != nullptr) {
        return m_cachedDecks[leaderDeckNum];
    }
    // Resolve once per deck index using static string literals (never allocates in steady state)
    static const QString kDeckGroups[4] = {
            QString(),
            QStringLiteral("[Channel1]"),
            QStringLiteral("[Channel2]"),
            QStringLiteral("[Channel3]"),
    };
    EngineChannel* pChan = m_pMixer->getChannel(kDeckGroups[leaderDeckNum]);
    EngineBuffer* pBuf = pChan ? pChan->getEngineBuffer() : nullptr;
    m_cachedDecks[leaderDeckNum] = pBuf;
    return pBuf;
}

void AiDeckLinkControl::applyBeforeSeek(
        EngineBuffer* pFollower,
        mixxx::audio::FramePos currentPos,
        mixxx::audio::SampleRate followerSampleRate) {
    if (!isLinkActive() || !pFollower || !followerSampleRate.isValid()) {
        if (m_pLocked && m_pLocked->get() != 0.0) {
            m_pLocked->forceSet(0.0);
        }
        return;
    }

    const int leaderNum = leaderDeckNumber();
    EngineBuffer* pLeader = resolveLeaderBuffer(leaderNum);
    if (!pLeader || pLeader == pFollower) {
        m_pLocked->forceSet(0.0);
        return;
    }

    const mixxx::audio::SampleRate leaderSr = pLeader->getTrackSampleRate();
    const mixxx::audio::FramePos leaderStartPos = pLeader->getCallbackStartPlayPos();
    const mixxx::audio::FramePos trackEnd = pFollower->getTrackEndPosition();
    if (!leaderSr.isValid() || !leaderStartPos.isValid() || !trackEnd.isValid()) {
        m_pLocked->forceSet(0.0);
        return;
    }

    const double leaderSec = leaderStartPos.value() / leaderSr.toDouble();
    const double offsetSec = m_pOffsetSec->get();
    const double targetSec = leaderSec + offsetSec;
    if (!std::isfinite(targetSec) || targetSec < 0.0) {
        m_pLocked->forceSet(0.0);
        return;
    }

    const double targetFrame = targetSec * followerSampleRate.toDouble();
    if (targetFrame < 0.0 || targetFrame >= trackEnd.value() - 64.0) {
        m_pLocked->forceSet(0.0);
        return;
    }

    const double errFrames = currentPos.isValid()
            ? std::abs(currentPos.value() - targetFrame)
            : 1e9;
    if (errFrames > kMaxAllowedDriftFrames) {
        pFollower->seekExact(mixxx::audio::FramePos(targetFrame));
    }
    m_pLocked->forceSet(1.0);
}
