#include "widget/aicopilotwidget.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QEvent>
#include <QFile>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

#include "control/controlobject.h"
#include "control/controlproxy.h"
#include "engine/controls/aiautomixplancontrol.h"
#include "mixer/basetrackplayer.h"
#include "mixer/playermanager.h"
#include "track/track.h"

namespace {
constexpr const char* kDaemonBaseUrl = "http://127.0.0.1:8790";
constexpr int kTickMs = 10;
constexpr int kMinEntryLockTicks = 14; // 140ms warm-up inside >=1.6s bit-identical lead-in
constexpr int kMaxEntryLockTicks = 55; // 550ms upper bound for Deck 3 entry lock
constexpr int kMinExitLockTicks = 18;  // 180ms warm-up inside >=2.0s bit-identical tail
constexpr int kMaxExitLockTicks = 95;  // 950ms upper bound for Deck B CachingReader warm-up

void logSpliceEvent(const QString& line) {
    QFile f(QStringLiteral("/tmp/mixxx_splice_e2e.log"));
    if (f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        f.write((line + QStringLiteral("\n")).toUtf8());
    }
}

QString formatMmSs(double sec) {
    if (sec < 0.0 || !std::isfinite(sec)) {
        sec = 0.0;
    }
    int total = static_cast<int>(std::round(sec));
    int m = total / 60;
    int s = total % 60;
    return QString("%1:%2").arg(m).arg(s, 2, 10, QChar('0'));
}
} // namespace

AiCopilotWidget::AiCopilotWidget(
        std::shared_ptr<PlayerManager> pPlayerManager,
        QWidget* parent)
        : QWidget(parent),
          m_pPlayerManager(std::move(pPlayerManager)),
          m_pNet(new QNetworkAccessManager(this)),
          m_pTimer(new QTimer(this)) {
    setObjectName(QStringLiteral("AiCopilotWidget"));
    initDeckControls();
    setupUi();

    m_pTimer->setTimerType(Qt::PreciseTimer);
    connect(m_pTimer, &QTimer::timeout, this, &AiCopilotWidget::onTick);
    m_pTimer->start(kTickMs);
}

AiCopilotWidget::~AiCopilotWidget() {
    clearAllDeckLinks();
}

void AiCopilotWidget::initDeckControls() {
    for (int i = 0; i < 3; ++i) {
        const QString grp = PlayerManager::groupForDeck(i);
        m_decks[i].play = std::make_unique<ControlProxy>(grp, QStringLiteral("play"));
        m_decks[i].playposition = std::make_unique<ControlProxy>(grp, QStringLiteral("playposition"));
        m_decks[i].duration = std::make_unique<ControlProxy>(grp, QStringLiteral("duration"));
        m_decks[i].trackSamples = std::make_unique<ControlProxy>(grp, QStringLiteral("track_samples"));
        m_decks[i].volume = std::make_unique<ControlProxy>(grp, QStringLiteral("volume"));
        m_decks[i].pregain = std::make_unique<ControlProxy>(grp, QStringLiteral("pregain"));
        m_decks[i].totalGain = std::make_unique<ControlProxy>(grp, QStringLiteral("total_gain"));
        m_decks[i].vuMeter = std::make_unique<ControlProxy>(grp, QStringLiteral("vu_meter"));
        m_decks[i].mute = std::make_unique<ControlProxy>(grp, QStringLiteral("mute"));
        m_decks[i].pfl = std::make_unique<ControlProxy>(grp, QStringLiteral("pfl"));
        m_decks[i].rate = std::make_unique<ControlProxy>(grp, QStringLiteral("rate"));
        m_decks[i].orientation = std::make_unique<ControlProxy>(grp, QStringLiteral("orientation"));
        m_decks[i].syncMode = std::make_unique<ControlProxy>(grp, QStringLiteral("sync_mode"));
        m_decks[i].quantize = std::make_unique<ControlProxy>(grp, QStringLiteral("quantize"));
        m_decks[i].aiLinkActive = std::make_unique<ControlProxy>(grp, QStringLiteral("ai_link_active"));
        m_decks[i].aiLinkLeader = std::make_unique<ControlProxy>(grp, QStringLiteral("ai_link_leader"));
        m_decks[i].aiLinkOffsetSec = std::make_unique<ControlProxy>(grp, QStringLiteral("ai_link_offset_sec"));
        m_decks[i].aiLinkLocked = std::make_unique<ControlProxy>(grp, QStringLiteral("ai_link_locked"));
        m_decks[i].previewStart = std::make_unique<ControlProxy>(grp, QStringLiteral("automix_preview_start"));
        m_decks[i].previewEnd = std::make_unique<ControlProxy>(grp, QStringLiteral("automix_preview_end"));
        m_decks[i].previewEnabled = std::make_unique<ControlProxy>(grp, QStringLiteral("automix_preview_enabled"));
    }
    m_pCrossfader = std::make_unique<ControlProxy>(QStringLiteral("[Master]"), QStringLiteral("crossfader"));
    m_pHeadMix = std::make_unique<ControlProxy>(QStringLiteral("[Master]"), QStringLiteral("headMix"));
    const QString prevGrp = PlayerManager::groupForPreviewDeck(0);
    m_pPreviewPlay = std::make_unique<ControlProxy>(prevGrp, QStringLiteral("play"));
    m_pPreviewPos = std::make_unique<ControlProxy>(prevGrp, QStringLiteral("playposition"));
    m_pPreviewDur = std::make_unique<ControlProxy>(prevGrp, QStringLiteral("duration"));
    m_pPreviewPfl = std::make_unique<ControlProxy>(prevGrp, QStringLiteral("pfl"));
    m_pPreviewVol = std::make_unique<ControlProxy>(prevGrp, QStringLiteral("volume"));
    m_pPreviewMute = std::make_unique<ControlProxy>(prevGrp, QStringLiteral("mute"));

    clearAllDeckLinks();
    clearPreviewRanges();
    if (m_decks[2].orientation) {
        m_decks[2].orientation->set(1.0);
    }
    if (m_decks[2].volume) {
        m_decks[2].volume->set(0.0);
    }
}

void AiCopilotWidget::clearAllDeckLinks() {
    for (int i = 0; i < 3; ++i) {
        if (m_decks[i].aiLinkActive) {
            m_decks[i].aiLinkActive->set(0.0);
        }
        if (m_decks[i].aiLinkLeader) {
            m_decks[i].aiLinkLeader->set(0.0);
        }
        if (m_decks[i].aiLinkOffsetSec) {
            m_decks[i].aiLinkOffsetSec->set(0.0);
        }
    }
}

void AiCopilotWidget::setDeckPreviewRangeSec(int deckIdx, double startSec, double endSec) {
    if (deckIdx < 0 || deckIdx > 1) {
        return;
    }
    double dur = deckDurSec(deckIdx);
    double totalSamples = m_decks[deckIdx].trackSamples ? m_decks[deckIdx].trackSamples->get() : 0.0;
    if (dur <= 1.0 || totalSamples <= 100.0 || startSec < 0.0 || endSec <= startSec) {
        if (m_decks[deckIdx].previewEnabled) {
            m_decks[deckIdx].previewEnabled->set(0.0);
        }
        return;
    }
    double s0 = std::clamp(startSec / dur, 0.0, 1.0) * totalSamples;
    double s1 = std::clamp(endSec / dur, 0.0, 1.0) * totalSamples;
    if (m_decks[deckIdx].previewStart) {
        m_decks[deckIdx].previewStart->set(s0);
    }
    if (m_decks[deckIdx].previewEnd) {
        m_decks[deckIdx].previewEnd->set(s1);
    }
    if (m_decks[deckIdx].previewEnabled) {
        m_decks[deckIdx].previewEnabled->set(1.0);
    }
}

void AiCopilotWidget::clearPreviewRanges() {
    for (int i = 0; i < 2; ++i) {
        if (m_decks[i].previewEnabled) {
            m_decks[i].previewEnabled->set(0.0);
        }
        if (m_decks[i].previewStart) {
            m_decks[i].previewStart->set(-1.0);
        }
        if (m_decks[i].previewEnd) {
            m_decks[i].previewEnd->set(-1.0);
        }
    }
}

void AiCopilotWidget::updateBarHeight() {
    if (m_collapsed) {
        setFixedHeight(28);
    } else if (m_pPreviewStrip && m_pPreviewStrip->isVisible()) {
        setFixedHeight(106);
    } else {
        setFixedHeight(78);
    }
}

void AiCopilotWidget::startPreviewPlayback(const QString& bridgePath) {
    if (bridgePath.isEmpty() || !m_pPlayerManager) {
        stopCuePreview();
        return;
    }
    m_activePreviewBridgePath = bridgePath;
    // Solo transition preview cleanly in headphones (save & restore Deck 1/2 PFL + headMix on stop)
    if (!m_savedHeadStateValid) {
        m_savedHeadMix = m_pHeadMix ? m_pHeadMix->get() : 0.0;
        for (int i = 0; i < 2; ++i) {
            m_savedDeckPfl[i] = m_decks[i].pfl ? m_decks[i].pfl->get() : 0.0;
            if (m_decks[i].pfl) {
                m_decks[i].pfl->set(0.0);
            }
        }
        if (m_pHeadMix) {
            m_pHeadMix->set(-1.0); // 100% Cue/PFL in headphones while auditioning
        }
        m_savedHeadStateValid = true;
    }
    if (m_pPreviewPfl) {
        m_pPreviewPfl->set(1.0);
    }
    if (m_pPreviewMute) {
        m_pPreviewMute->set(0.0);
    }
    if (m_pPreviewVol) {
        m_pPreviewVol->set(1.0);
    }
    // Use play=true so async track load starts playback immediately on [PreviewDeck1]
    m_pPlayerManager->slotLoadLocationToPlayer(
            bridgePath, PlayerManager::groupForPreviewDeck(0), true);
    m_cuePreviewActive = true;
    m_cuePreviewHasStarted = false;
    m_cuePreviewStartTicks = 0;
    if (m_pPreviewStrip) {
        m_pPreviewStrip->show();
        m_pPreviewLoadBar->hide();
        m_pPreviewScrub->setValue(0);
        m_pPreviewScrub->show();
        m_pPreviewTime->setText(QStringLiteral("0:00 / --:--"));
        m_pPreviewTime->show();
        m_pPreviewReplayBtn->show();
        m_pPreviewQueueBtn->setVisible(
                m_state == State::Idle
                && (m_activePreviewCardIdx >= 0 || !m_activePreviewMeta.isEmpty()));
        updateBarHeight();
    }
}

void AiCopilotWidget::stopCuePreview() {
    if (m_activePreviewReply) {
        m_activePreviewReply->abort();
        m_activePreviewReply = nullptr;
    }
    if (m_pPreviewPlay) {
        m_pPreviewPlay->set(0.0);
    }
    if (m_savedHeadStateValid) {
        if (m_pHeadMix) {
            m_pHeadMix->set(m_savedHeadMix);
        }
        for (int i = 0; i < 2; ++i) {
            if (m_decks[i].pfl) {
                m_decks[i].pfl->set(m_savedDeckPfl[i]);
            }
        }
        m_savedHeadStateValid = false;
    }
    m_cuePreviewActive = false;
    m_cuePreviewHasStarted = false;
    m_previewScrubDragging = false;
    m_cuePreviewStartTicks = 0;
    m_activePreviewCardIdx = -1;
    m_activePreviewAPath.clear();
    m_activePreviewBPath.clear();
    m_activePreviewDisplayName.clear();
    m_activePreviewBridgePath.clear();
    m_activePreviewMeta = QJsonObject();
    if (m_pPreviewStrip) {
        m_pPreviewStrip->hide();
        updateBarHeight();
    }
    if (m_pCueDecksBtn) {
        m_pCueDecksBtn->setChecked(false);
    }
    if (m_pCuePreviewBtn) {
        m_pCuePreviewBtn->setChecked(false);
        m_pCuePreviewBtn->setText(QStringLiteral("CUE"));
    }
    for (auto* cbtn : m_cardCueButtons) {
        cbtn->setChecked(false);
        cbtn->setText(QStringLiteral("CUE"));
    }
}

bool AiCopilotWidget::eventFilter(QObject* watched, QEvent* event) {
    if (m_state == State::Idle && (event->type() == QEvent::Enter || event->type() == QEvent::Leave)) {
        for (int i = 0; i < m_cardButtons.size(); ++i) {
            if (watched == m_cardButtons[i]) {
                if (event->type() == QEvent::Enter && i < m_suggestions.size()) {
                    const auto& s = m_suggestions[i];
                    int src = detectActiveDeck();
                    int dst = 1 - src;
                    if (s.aT0 >= 0.0) {
                        double aEnd = s.aTEnd > s.aT0 ? s.aTEnd : (s.aT0 + 8.0);
                        setDeckPreviewRangeSec(src, s.aT0, aEnd);
                    }
                    // Highlight target deck's entry region if Track B is already loaded there
                    if (s.bT0 >= 0.0 && trackPathOnDeck(dst) == s.bPath) {
                        double bStart = (s.bTStart >= 0.0 && s.bTStart < s.bT0) ? s.bTStart : std::max(0.0, s.bT0 - 8.0);
                        setDeckPreviewRangeSec(dst, bStart, s.bT0);
                    } else if (m_decks[dst].previewEnabled) {
                        m_decks[dst].previewEnabled->set(0.0);
                    }
                } else if (event->type() == QEvent::Leave) {
                    clearPreviewRanges();
                }
                break;
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

bool AiCopilotWidget::verifyWavSha256(const QString& filePath, const QString& expectedHex) {
    if (filePath.isEmpty() || expectedHex.size() != 64) {
        return false;
    }
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly)) {
        return false;
    }
    QCryptographicHash h(QCryptographicHash::Sha256);
    if (!h.addData(&f)) {
        return false;
    }
    return QString::fromLatin1(h.result().toHex()).compare(expectedHex, Qt::CaseInsensitive) == 0;
}

void AiCopilotWidget::setupUi() {
    setStyleSheet(QStringLiteral(R"(
        #AiCopilotWidget {
            background: #141414;
            border-top: 1px solid #2A2A2A;
            font-family: Arial, -apple-system, BlinkMacSystemFont, sans-serif;
        }
        QLabel#AiBadge {
            color: #FFFFFF;
            background: #1473EB;
            border-radius: 2px;
            padding: 2px 7px;
            font-size: 10px;
            font-weight: 700;
            letter-spacing: 0.6px;
        }
        QLabel#DeckInfo {
            color: #CCCCCC;
            font-size: 11px;
            font-weight: 600;
        }
        QPushButton#AutoSetBtn {
            background: #222222;
            border: 1px solid #3A3A3A;
            color: #9A9A9A;
            border-radius: 2px;
            padding: 2px 8px;
            font-size: 10px;
            font-weight: 700;
        }
        QPushButton#AutoSetBtn:checked {
            background: #1473EB;
            border: 1px solid #3898FF;
            color: #FFFFFF;
        }
        QPushButton#AutoSetBtn:hover {
            border-color: #666666;
            color: #FFFFFF;
        }
        QPushButton#ActionBtn {
            background: #222222;
            border: 1px solid #3C3C3C;
            color: #DDDDDD;
            border-radius: 2px;
            padding: 2px 9px;
            font-size: 10px;
            font-weight: 700;
        }
        QPushButton#ActionBtn:hover {
            background: #2B2B2B;
            border-color: #1473EB;
            color: #FFFFFF;
        }
        QPushButton#ActionBtn:disabled {
            color: #555555;
            border-color: #2A2A2A;
        }
        QPushButton#GhostBtn {
            background: #1E1E1E;
            border: 1px solid #323232;
            color: #9A9A9A;
            border-radius: 2px;
            padding: 2px 7px;
            font-size: 10px;
            font-weight: 600;
        }
        QPushButton#GhostBtn:hover {
            background: #2A2A2A;
            color: #FFFFFF;
        }
        QPushButton#SugCard {
            text-align: left;
            background: #1B1B1B;
            border: 1px solid #2D2D2D;
            border-radius: 2px;
            padding: 5px 10px;
            color: #E2E2E2;
            font-size: 11px;
            font-weight: 600;
        }
        QPushButton#SugCard:hover {
            background: #232B35;
            border: 1px solid #1473EB;
            color: #FFFFFF;
        }
        QPushButton#SugCard:disabled {
            color: #5E5E5E;
            background: #171717;
            border-color: #242424;
        }
        QPushButton#CardCueBtn {
            background: #1F2228;
            border: 1px solid #2D3B4D;
            border-left: none;
            border-top-right-radius: 2px;
            border-bottom-right-radius: 2px;
            color: #66B2FF;
            padding: 0 6px;
            font-size: 9px;
            font-weight: 700;
            min-width: 38px;
            max-width: 44px;
        }
        QPushButton#CardCueBtn:hover {
            background: #1B3452;
            border-color: #1473EB;
            color: #FFFFFF;
        }
        QPushButton#CardCueBtn:checked {
            background: #1473EB;
            border-color: #0096FF;
            color: #FFFFFF;
        }
        QPushButton#CardCueBtn:disabled {
            background: #171717;
            border-color: #242424;
            color: #4A4A4A;
        }
        QFrame#ArmedPanel {
            background: #1A1D22;
            border: 1px solid #314B67;
            border-radius: 2px;
        }
        QLabel#ArmedTitle {
            color: #FFFFFF;
            font-size: 11px;
            font-weight: 700;
        }
        QLabel#ArmedSub {
            color: #9A9A9A;
            font-size: 10px;
            font-weight: 500;
        }
        QPushButton#CuePreviewBtn {
            background: #242424;
            border: 1px solid #1473EB;
            color: #66B2FF;
            border-radius: 2px;
            padding: 4px 10px;
            font-size: 10px;
            font-weight: 700;
        }
        QPushButton#CuePreviewBtn:hover {
            background: #1B3452;
            color: #FFFFFF;
        }
        QPushButton#CuePreviewBtn:checked {
            background: #1473EB;
            border-color: #0096FF;
            color: #FFFFFF;
        }
        QPushButton#CuePreviewBtn:disabled {
            border-color: #3A3A3A;
            color: #555555;
        }
        QPushButton#DropNowBtn {
            background: #242424;
            border: 1px solid #FFB937;
            color: #FFB937;
            border-radius: 2px;
            padding: 4px 12px;
            font-size: 10px;
            font-weight: 700;
        }
        QPushButton#DropNowBtn:hover {
            background: #FFB937;
            color: #111111;
        }
        QPushButton#DropNowBtn:disabled {
            border-color: #3A3A3A;
            color: #555555;
        }
        QPushButton#CancelBtn {
            background: #222222;
            border: 1px solid #3C3C3C;
            color: #B8B8B8;
            border-radius: 2px;
            padding: 4px 10px;
            font-size: 10px;
            font-weight: 600;
        }
        QPushButton#CancelBtn:hover {
            background: #2F2020;
            border-color: #D9302C;
            color: #FFFFFF;
        }
        QProgressBar#AiProgress {
            background: #0F0F0F;
            border: none;
            border-radius: 1px;
            height: 3px;
            text-align: center;
        }
        QProgressBar#AiProgress::chunk {
            background: #1473EB;
            border-radius: 1px;
        }
        QFrame#PreviewStrip {
            background: #141922;
            border: 1px solid #1E3A5F;
            border-radius: 2px;
        }
        QLabel#PreviewLabel {
            color: #9AC8FF;
            font-size: 10px;
            font-weight: 700;
        }
        QLabel#PreviewTime {
            color: #C8D4E3;
            font-size: 10px;
            font-weight: 600;
        }
        QSlider#PreviewScrub::groove:horizontal {
            background: #0B0E14;
            height: 6px;
            border-radius: 3px;
        }
        QSlider#PreviewScrub::sub-page:horizontal {
            background: #1473EB;
            height: 6px;
            border-radius: 3px;
        }
        QSlider#PreviewScrub::handle:horizontal {
            background: #FFFFFF;
            border: 1px solid #1473EB;
            width: 10px;
            margin: -3px 0;
            border-radius: 5px;
        }
        QPushButton#PreviewMiniBtn {
            background: #1D2532;
            border: 1px solid #304560;
            color: #D8E6F8;
            border-radius: 2px;
            padding: 2px 8px;
            font-size: 9px;
            font-weight: 700;
        }
        QPushButton#PreviewMiniBtn:hover {
            background: #1473EB;
            border-color: #3D95FF;
            color: #FFFFFF;
        }
        QPushButton#PreviewQueueBtn {
            background: #1473EB;
            border: 1px solid #3D95FF;
            color: #FFFFFF;
            border-radius: 2px;
            padding: 2px 8px;
            font-size: 9px;
            font-weight: 700;
        }
        QPushButton#PreviewQueueBtn:hover {
            background: #2585FF;
        }
    )"));

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(8, 4, 8, 6);
    root->setSpacing(4);

    auto* topRow = new QHBoxLayout();
    topRow->setSpacing(6);

    m_pStatusDot = new QLabel(QStringLiteral("●"), this);
    m_pStatusDot->setStyleSheet(QStringLiteral("color:#2DD728;font-size:9px;"));
    auto* badge = new QLabel(QStringLiteral("AUTOMIX"), this);
    badge->setObjectName(QStringLiteral("AiBadge"));

    m_pDeckLabel = new QLabel(QStringLiteral("Load a track onto Deck 1 or 2"), this);
    m_pDeckLabel->setObjectName(QStringLiteral("DeckInfo"));

    m_pAutoSetBtn = new QPushButton(QStringLiteral("AUTO"), this);
    m_pAutoSetBtn->setObjectName(QStringLiteral("AutoSetBtn"));
    m_pAutoSetBtn->setCheckable(true);
    m_pAutoSetBtn->setCursor(Qt::PointingHandCursor);
    m_pAutoSetBtn->setToolTip(QStringLiteral("Automatically queue the top matched transition after each track"));
    connect(m_pAutoSetBtn, &QPushButton::toggled, this, &AiCopilotWidget::onAutoSetToggled);

    m_pCueDecksBtn = new QPushButton(QStringLiteral("CUE 1 → 2"), this);
    m_pCueDecksBtn->setObjectName(QStringLiteral("CuePreviewBtn"));
    m_pCueDecksBtn->setCheckable(true);
    m_pCueDecksBtn->setCursor(Qt::PointingHandCursor);
    m_pCueDecksBtn->setToolTip(QStringLiteral("Preview current Deck 1 → Deck 2 transition privately in headphones without queuing"));
    connect(m_pCueDecksBtn, &QPushButton::clicked, this, &AiCopilotWidget::onCueCurrentDecksClicked);

    m_pMixDecksBtn = new QPushButton(QStringLiteral("MIX 1 → 2"), this);
    m_pMixDecksBtn->setObjectName(QStringLiteral("ActionBtn"));
    m_pMixDecksBtn->setCursor(Qt::PointingHandCursor);
    connect(m_pMixDecksBtn, &QPushButton::clicked, this, &AiCopilotWidget::onMixCurrentDecksClicked);

    m_pRefreshBtn = new QPushButton(QStringLiteral("REFRESH"), this);
    m_pRefreshBtn->setObjectName(QStringLiteral("GhostBtn"));
    m_pRefreshBtn->setCursor(Qt::PointingHandCursor);
    m_pRefreshBtn->setToolTip(QStringLiteral("Refresh Related Track Suggestions"));
    connect(m_pRefreshBtn, &QPushButton::clicked, this, &AiCopilotWidget::onRefreshClicked);

    m_pCollapseBtn = new QPushButton(QStringLiteral("HIDE"), this);
    m_pCollapseBtn->setObjectName(QStringLiteral("GhostBtn"));
    m_pCollapseBtn->setCursor(Qt::PointingHandCursor);
    connect(m_pCollapseBtn, &QPushButton::clicked, this, &AiCopilotWidget::toggleCollapsed);

    topRow->addWidget(m_pStatusDot);
    topRow->addWidget(badge);
    topRow->addWidget(m_pDeckLabel, 1);
    topRow->addWidget(m_pAutoSetBtn);
    topRow->addWidget(m_pCueDecksBtn);
    topRow->addWidget(m_pMixDecksBtn);
    topRow->addWidget(m_pRefreshBtn);
    topRow->addWidget(m_pCollapseBtn);
    root->addLayout(topRow);

    m_pBodyWrap = new QWidget(this);
    auto* bodyLay = new QVBoxLayout(m_pBodyWrap);
    bodyLay->setContentsMargins(0, 0, 0, 0);
    bodyLay->setSpacing(0);

    m_pCardsRow = new QWidget(m_pBodyWrap);
    auto* cardsLay = new QHBoxLayout(m_pCardsRow);
    cardsLay->setContentsMargins(0, 0, 0, 0);
    cardsLay->setSpacing(6);
    for (int i = 0; i < 4; ++i) {
        auto* wrap = new QWidget(m_pCardsRow);
        auto* wLay = new QHBoxLayout(wrap);
        wLay->setContentsMargins(0, 0, 0, 0);
        wLay->setSpacing(0);

        auto* btn = new QPushButton(QStringLiteral("Waiting for track..."), wrap);
        btn->setObjectName(QStringLiteral("SugCard"));
        btn->setMinimumHeight(44);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setEnabled(false);
        btn->installEventFilter(this);
        connect(btn, &QPushButton::clicked, this, [this, i]() { armSuggestion(i); });

        auto* cueBtn = new QPushButton(QStringLiteral("CUE"), wrap);
        cueBtn->setObjectName(QStringLiteral("CardCueBtn"));
        cueBtn->setMinimumHeight(44);
        cueBtn->setCheckable(true);
        cueBtn->setCursor(Qt::PointingHandCursor);
        cueBtn->setEnabled(false);
        cueBtn->setVisible(false);
        cueBtn->setToolTip(QStringLiteral("Preview this transition privately in headphones without queuing"));
        connect(cueBtn, &QPushButton::clicked, this, [this, i]() { previewSuggestion(i); });

        wLay->addWidget(btn, 1);
        wLay->addWidget(cueBtn, 0);
        cardsLay->addWidget(wrap, 1);
        m_cardContainers.append(wrap);
        m_cardButtons.append(btn);
        m_cardCueButtons.append(cueBtn);
    }
    bodyLay->addWidget(m_pCardsRow);

    // Inline Headphone Preview Strip (visible while building or playing CUE preview — keeps all cards open!)
    m_pPreviewStrip = new QFrame(m_pBodyWrap);
    m_pPreviewStrip->setObjectName(QStringLiteral("PreviewStrip"));
    m_pPreviewStrip->setFixedHeight(24);
    m_pPreviewStrip->hide();
    auto* prevLay = new QHBoxLayout(m_pPreviewStrip);
    prevLay->setContentsMargins(8, 2, 6, 2);
    prevLay->setSpacing(8);

    m_pPreviewLabel = new QLabel(QStringLiteral("HEADPHONE PREVIEW"), m_pPreviewStrip);
    m_pPreviewLabel->setObjectName(QStringLiteral("PreviewLabel"));

    m_pPreviewLoadBar = new QProgressBar(m_pPreviewStrip);
    m_pPreviewLoadBar->setObjectName(QStringLiteral("AiProgress"));
    m_pPreviewLoadBar->setRange(0, 0); // animated indeterminate bar while preparing
    m_pPreviewLoadBar->setTextVisible(false);
    m_pPreviewLoadBar->setFixedHeight(6);

    m_pPreviewScrub = new QSlider(Qt::Horizontal, m_pPreviewStrip);
    m_pPreviewScrub->setObjectName(QStringLiteral("PreviewScrub"));
    m_pPreviewScrub->setRange(0, 1000);
    m_pPreviewScrub->setCursor(Qt::PointingHandCursor);
    m_pPreviewScrub->hide();
    connect(m_pPreviewScrub, &QSlider::sliderPressed, this, [this]() {
        m_previewScrubDragging = true;
    });
    connect(m_pPreviewScrub, &QSlider::sliderReleased, this, [this]() {
        m_previewScrubDragging = false;
        if (m_pPreviewPos) {
            m_pPreviewPos->set(std::clamp(m_pPreviewScrub->value() / 1000.0, 0.0, 0.99));
        }
        if (m_pPreviewPlay) {
            m_pPreviewPlay->set(1.0);
        }
    });
    connect(m_pPreviewScrub, &QSlider::sliderMoved, this, [this](int val) {
        if (m_pPreviewPos) {
            m_pPreviewPos->set(std::clamp(val / 1000.0, 0.0, 0.99));
        }
    });

    m_pPreviewTime = new QLabel(QStringLiteral("0:00 / 0:00"), m_pPreviewStrip);
    m_pPreviewTime->setObjectName(QStringLiteral("PreviewTime"));
    m_pPreviewTime->hide();

    m_pPreviewReplayBtn = new QPushButton(QStringLiteral("REPLAY"), m_pPreviewStrip);
    m_pPreviewReplayBtn->setObjectName(QStringLiteral("PreviewMiniBtn"));
    m_pPreviewReplayBtn->setCursor(Qt::PointingHandCursor);
    m_pPreviewReplayBtn->hide();
    connect(m_pPreviewReplayBtn, &QPushButton::clicked, this, [this]() {
        if (!m_activePreviewBridgePath.isEmpty()) {
            if (m_pPreviewPos) {
                m_pPreviewPos->set(0.0);
            }
            if (m_pPreviewPlay) {
                m_pPreviewPlay->set(1.0);
            }
            m_cuePreviewHasStarted = false;
            m_cuePreviewStartTicks = 0;
        }
    });

    m_pPreviewQueueBtn = new QPushButton(QStringLiteral("QUEUE"), m_pPreviewStrip);
    m_pPreviewQueueBtn->setObjectName(QStringLiteral("PreviewQueueBtn"));
    m_pPreviewQueueBtn->setCursor(Qt::PointingHandCursor);
    m_pPreviewQueueBtn->hide();
    connect(m_pPreviewQueueBtn, &QPushButton::clicked, this, [this]() {
        if (m_state != State::Idle) {
            return;
        }
        int idx = m_activePreviewCardIdx;
        if (idx >= 0 && idx < m_suggestions.size() && !m_activePreviewMeta.isEmpty()) {
            const auto s = m_suggestions[idx];
            const QJsonObject exactMeta = m_activePreviewMeta;
            int src = detectActiveDeck();
            int dst = 1 - src;
            QString aPath = trackPathOnDeck(src);
            if (!aPath.isEmpty()) {
                QString displayName = QString("%1 — %2").arg(s.bArtist, s.bTitle);
                m_bBpm = s.bBpm > 30.0 ? s.bBpm : 128.0;
                stopCuePreview();
                // Arm the EXACT bridge clip just auditioned in headphones (zero surprise fallback!)
                armFromPreparedMeta(src, dst, aPath, s.bPath, displayName, exactMeta);
            }
        } else if (!m_activePreviewMeta.isEmpty() && !m_activePreviewAPath.isEmpty() && !m_activePreviewBPath.isEmpty()) {
            const QJsonObject exactMeta = m_activePreviewMeta;
            const int src = m_activePreviewSrcDeck;
            const int dst = m_activePreviewDstDeck;
            const QString aPath = m_activePreviewAPath;
            const QString bPath = m_activePreviewBPath;
            const QString displayName = m_activePreviewDisplayName;
            stopCuePreview();
            armFromPreparedMeta(src, dst, aPath, bPath, displayName, exactMeta);
        } else if (idx >= 0 && idx < m_suggestions.size()) {
            armSuggestion(idx);
        }
    });

    m_pPreviewStopBtn = new QPushButton(QStringLiteral("STOP"), m_pPreviewStrip);
    m_pPreviewStopBtn->setObjectName(QStringLiteral("PreviewMiniBtn"));
    m_pPreviewStopBtn->setCursor(Qt::PointingHandCursor);
    connect(m_pPreviewStopBtn, &QPushButton::clicked, this, [this]() {
        stopCuePreview();
        if (m_state == State::Idle) {
            clearPreviewRanges();
        }
    });

    prevLay->addWidget(m_pPreviewLabel, 0);
    prevLay->addWidget(m_pPreviewLoadBar, 1);
    prevLay->addWidget(m_pPreviewScrub, 1);
    prevLay->addWidget(m_pPreviewTime, 0);
    prevLay->addWidget(m_pPreviewReplayBtn, 0);
    prevLay->addWidget(m_pPreviewQueueBtn, 0);
    prevLay->addWidget(m_pPreviewStopBtn, 0);
    bodyLay->addWidget(m_pPreviewStrip);

    m_pArmedPanel = new QFrame(m_pBodyWrap);
    m_pArmedPanel->setObjectName(QStringLiteral("ArmedPanel"));
    m_pArmedPanel->setMinimumHeight(44);
    m_pArmedPanel->hide();
    auto* armLay = new QHBoxLayout(m_pArmedPanel);
    armLay->setContentsMargins(10, 4, 10, 4);
    armLay->setSpacing(10);

    auto* txtCol = new QVBoxLayout();
    txtCol->setSpacing(2);
    m_pArmedTitle = new QLabel(QStringLiteral("QUEUED"), m_pArmedPanel);
    m_pArmedTitle->setObjectName(QStringLiteral("ArmedTitle"));
    m_pArmedSub = new QLabel(QStringLiteral("Preparing transition..."), m_pArmedPanel);
    m_pArmedSub->setObjectName(QStringLiteral("ArmedSub"));
    m_pProgress = new QProgressBar(m_pArmedPanel);
    m_pProgress->setObjectName(QStringLiteral("AiProgress"));
    m_pProgress->setRange(0, 1000);
    m_pProgress->setValue(0);
    m_pProgress->setTextVisible(false);
    txtCol->addWidget(m_pArmedTitle);
    txtCol->addWidget(m_pArmedSub);
    txtCol->addWidget(m_pProgress);

    m_pCuePreviewBtn = new QPushButton(QStringLiteral("CUE"), m_pArmedPanel);
    m_pCuePreviewBtn->setObjectName(QStringLiteral("CuePreviewBtn"));
    m_pCuePreviewBtn->setCheckable(true);
    m_pCuePreviewBtn->setEnabled(false);
    m_pCuePreviewBtn->setCursor(Qt::PointingHandCursor);
    m_pCuePreviewBtn->setToolTip(QStringLiteral("Audition rendered transition in headphones (Preview Deck)"));
    connect(m_pCuePreviewBtn, &QPushButton::clicked, this, &AiCopilotWidget::onCuePreviewClicked);

    m_pDropNowBtn = new QPushButton(QStringLiteral("MIX NOW"), m_pArmedPanel);
    m_pDropNowBtn->setObjectName(QStringLiteral("DropNowBtn"));
    m_pDropNowBtn->setCursor(Qt::PointingHandCursor);
    connect(m_pDropNowBtn, &QPushButton::clicked, this, &AiCopilotWidget::onDropNowClicked);

    m_pCancelBtn = new QPushButton(QStringLiteral("CANCEL"), m_pArmedPanel);
    m_pCancelBtn->setObjectName(QStringLiteral("CancelBtn"));
    m_pCancelBtn->setCursor(Qt::PointingHandCursor);
    connect(m_pCancelBtn, &QPushButton::clicked, this, &AiCopilotWidget::onCancelClicked);

    armLay->addLayout(txtCol, 1);
    armLay->addWidget(m_pCuePreviewBtn);
    armLay->addWidget(m_pDropNowBtn);
    armLay->addWidget(m_pCancelBtn);
    bodyLay->addWidget(m_pArmedPanel);

    root->addWidget(m_pBodyWrap);
    setFixedHeight(78);
}

void AiCopilotWidget::toggleCollapsed() {
    m_collapsed = !m_collapsed;
    m_pBodyWrap->setVisible(!m_collapsed);
    m_pCollapseBtn->setText(m_collapsed ? QStringLiteral("SHOW") : QStringLiteral("HIDE"));
    updateBarHeight();
}

void AiCopilotWidget::onAutoSetToggled(bool checked) {
    m_autoSetEnabled = checked;
    m_pAutoSetBtn->setText(checked ? QStringLiteral("AUTO ON") : QStringLiteral("AUTO"));
    if (checked && m_state == State::Idle && !m_suggestions.isEmpty()) {
        m_autoSetDelayTicks = 150;
    }
}

int AiCopilotWidget::detectActiveDeck() const {
    bool p0 = m_decks[0].play && m_decks[0].play->get() > 0.5;
    bool p1 = m_decks[1].play && m_decks[1].play->get() > 0.5;
    if (p0 && !p1) {
        return 0;
    }
    if (p1 && !p0) {
        return 1;
    }
    if (p0 && p1) {
        double v0 = m_decks[0].volume ? m_decks[0].volume->get() : 0.0;
        double v1 = m_decks[1].volume ? m_decks[1].volume->get() : 0.0;
        return v1 > v0 ? 1 : 0;
    }
    if (!trackPathOnDeck(m_activeSourceDeck).isEmpty()) {
        return m_activeSourceDeck;
    }
    if (!trackPathOnDeck(0).isEmpty()) {
        return 0;
    }
    if (!trackPathOnDeck(1).isEmpty()) {
        return 1;
    }
    return 0;
}

QString AiCopilotWidget::trackPathOnDeck(int deckIdx) const {
    if (!m_pPlayerManager) {
        return {};
    }
    auto* player = m_pPlayerManager->getDeckBase(deckIdx);
    TrackPointer trk = player ? player->getLoadedTrack() : TrackPointer();
    return trk ? trk->getFileInfo().location() : QString();
}

QString AiCopilotWidget::trackLabelOnDeck(int deckIdx) const {
    if (!m_pPlayerManager) {
        return {};
    }
    auto* player = m_pPlayerManager->getDeckBase(deckIdx);
    TrackPointer trk = player ? player->getLoadedTrack() : TrackPointer();
    if (!trk) {
        return {};
    }
    QString artist = trk->getArtist();
    QString title = trk->getTitle();
    return artist.isEmpty() ? title : QString("%1 — %2").arg(artist, title);
}

double AiCopilotWidget::deckPosSec(int deckIdx) const {
    double pos = m_decks[deckIdx].playposition ? m_decks[deckIdx].playposition->get() : 0.0;
    double dur = deckDurSec(deckIdx);
    return pos * dur;
}

double AiCopilotWidget::deckDurSec(int deckIdx) const {
    return m_decks[deckIdx].duration ? m_decks[deckIdx].duration->get() : 0.0;
}

double AiCopilotWidget::deckTotalGain(int deckIdx) const {
    double tg = m_decks[deckIdx].totalGain ? m_decks[deckIdx].totalGain->get() : 1.0;
    if (!std::isfinite(tg) || tg <= 0.05) {
        double pg = m_decks[deckIdx].pregain ? m_decks[deckIdx].pregain->get() : 1.0;
        return std::clamp(pg, 0.25, 2.0);
    }
    return std::clamp(tg, 0.15, 2.5);
}

void AiCopilotWidget::matchBridgeGain(double targetTotalGain) {
    if (!m_decks[2].pregain || !m_decks[2].totalGain) {
        return;
    }
    double curPg = m_decks[2].pregain->get();
    double curTg = m_decks[2].totalGain->get();
    double rgFactor = (curPg > 0.05 && curTg > 0.05) ? (curTg / curPg) : 1.0;
    if (!std::isfinite(rgFactor) || rgFactor < 0.15) {
        rgFactor = 1.0;
    }
    m_decks[2].pregain->set(std::clamp(targetTotalGain / rgFactor, 0.25, 3.5));
}

void AiCopilotWidget::updateActiveDeckBanner() {
    // Track loaded paths per deck without overriding physical hardware faders/EQ/filter
    // (Pioneer-DDJ-400-RB-script.js re-syncs all physical fader/knob positions via SysEx on track_loaded).
    if (m_state == State::Idle) {
        for (int d = 0; d < 2; ++d) {
            QString curP = trackPathOnDeck(d);
            if (!curP.isEmpty() && curP != m_lastTrackPathOnDeck[d]) {
                m_lastTrackPathOnDeck[d] = curP;
            }
        }
    }

    int act = detectActiveDeck();
    QString path = trackPathOnDeck(act);
    int other = 1 - act;
    QString otherPath = trackPathOnDeck(other);

    if (!path.isEmpty()) {
        m_pDeckLabel->setText(QString("Deck %1: %2").arg(act + 1).arg(trackLabelOnDeck(act)));
    } else {
        m_pDeckLabel->setText(QStringLiteral("Load a track onto Deck 1 or 2"));
    }

    if (m_pCueDecksBtn) {
        m_pCueDecksBtn->setText(QString("CUE %1 → %2").arg(act + 1).arg(other + 1));
        m_pCueDecksBtn->setEnabled(!path.isEmpty() && !otherPath.isEmpty() && m_state == State::Idle);
    }
    m_pMixDecksBtn->setText(QString("MIX %1 → %2").arg(act + 1).arg(other + 1));
    m_pMixDecksBtn->setEnabled(!path.isEmpty() && !otherPath.isEmpty() && m_state == State::Idle);

    if (m_state == State::Idle && !path.isEmpty() && (path != m_lastQueriedPath || act != m_activeSourceDeck)) {
        m_activeSourceDeck = act;
        m_lastQueriedPath = path;
        fetchSuggestions(act);
    }
}

void AiCopilotWidget::onRefreshClicked() {
    m_lastQueriedPath.clear();
    updateActiveDeckBanner();
}

void AiCopilotWidget::fetchSuggestions(int sourceDeck) {
    if (!m_pPlayerManager) {
        return;
    }
    auto* player = m_pPlayerManager->getDeckBase(sourceDeck);
    TrackPointer trk = player ? player->getLoadedTrack() : TrackPointer();
    if (!trk) {
        return;
    }

    // Do NOT send Mixxx's BPM (often 4/3-hallucinated) — daemon uses Beat This! truth!
    QUrl url(QString("%1/api/suggest").arg(kDaemonBaseUrl));
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("path"), trk->getFileInfo().location());
    q.addQueryItem(QStringLiteral("artist"), trk->getArtist());
    q.addQueryItem(QStringLiteral("title"), trk->getTitle());
    url.setQuery(q);

    QNetworkReply* reply = m_pNet->get(QNetworkRequest(url));
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            m_pStatusDot->setStyleSheet(QStringLiteral("color:#D9302C;font-size:9px;"));
            if (!m_cardButtons.isEmpty()) {
                m_cardButtons[0]->setText(QStringLiteral("Automix engine offline (127.0.0.1:8790)"));
            }
            return;
        }
        m_pStatusDot->setStyleSheet(QStringLiteral("color:#2DD728;font-size:9px;"));
        const QJsonObject rootObj = QJsonDocument::fromJson(reply->readAll()).object();

        const double trueBpm = rootObj.value(QStringLiteral("a_true_bpm")).toDouble(0.0);
        if (trueBpm > 30.0) {
            m_pDeckLabel->setText(QString("Deck %1: %2  ·  %3 BPM")
                                          .arg(m_activeSourceDeck + 1)
                                          .arg(trackLabelOnDeck(m_activeSourceDeck))
                                          .arg(QString::number(trueBpm, 'f', 1)));
        }

        if (rootObj.value(QStringLiteral("analyzing")).toBool(false)) {
            m_suggestions.clear();
            for (int i = 0; i < m_cardButtons.size(); ++i) {
                m_cardButtons[i]->setText(i == 0
                                ? QStringLiteral("Analyzing beatgrid and sections...")
                                : QStringLiteral("Waiting for analysis..."));
                m_cardButtons[i]->setEnabled(false);
            }
            m_analyzingRetryTicks = 120;
            return;
        }

        const QJsonArray arr = rootObj.value(QStringLiteral("suggestions")).toArray();
        m_suggestions.clear();
        for (const QJsonValue& v : arr) {
            const QJsonObject o = v.toObject();
            Suggestion s;
            s.bPath = o.value(QStringLiteral("b_path")).toString();
            s.bTitle = o.value(QStringLiteral("b_title")).toString();
            s.bArtist = o.value(QStringLiteral("b_artist")).toString();
            s.bBpm = o.value(QStringLiteral("b_bpm")).toDouble();
            s.aT0 = o.value(QStringLiteral("a_t0")).isNull() ? -1.0 : o.value(QStringLiteral("a_t0")).toDouble(-1.0);
            s.aTEnd = o.value(QStringLiteral("a_t_end")).isNull() ? -1.0 : o.value(QStringLiteral("a_t_end")).toDouble(-1.0);
            s.bTStart = o.value(QStringLiteral("b_t_start")).isNull() ? -1.0 : o.value(QStringLiteral("b_t_start")).toDouble(-1.0);
            s.bT0 = o.value(QStringLiteral("b_t0")).isNull() ? -1.0 : o.value(QStringLiteral("b_t0")).toDouble(-1.0);
            s.shiftSt = o.value(QStringLiteral("shift_st")).toInt(0);
            s.cocola = o.value(QStringLiteral("cocola")).toDouble(0.0);
            s.rating10 = o.value(QStringLiteral("rating_10")).toDouble(
                    o.value(QStringLiteral("score")).toDouble(0.0) / 10.0);
            s.style = o.value(QStringLiteral("style")).toString();
            s.badge = o.value(QStringLiteral("badge")).toString();
            s.regime = o.value(QStringLiteral("regime")).toString();
            s.cached = o.value(QStringLiteral("cached")).toBool(false);
            m_suggestions.append(s);
        }
        renderSuggestionCards();
        if (m_autoSetEnabled && m_state == State::Idle && !m_suggestions.isEmpty()) {
            m_autoSetDelayTicks = 300;
        }
    });
}

void AiCopilotWidget::renderSuggestionCards() {
    stopCuePreview();
    for (int i = 0; i < 4; ++i) {
        m_cardCachedMeta[i] = QJsonObject();
    }
    for (int i = 0; i < m_cardButtons.size(); ++i) {
        auto* wrap = m_cardContainers[i];
        auto* btn = m_cardButtons[i];
        auto* cueBtn = m_cardCueButtons[i];
        if (i < m_suggestions.size()) {
            const auto& s = m_suggestions[i];
            QString titleShort = s.bTitle.size() > 20 ? s.bTitle.left(19) + QStringLiteral("…") : s.bTitle;
            QString artistShort = s.bArtist.size() > 16 ? s.bArtist.left(15) + QStringLiteral("…") : s.bArtist;
            QString rateStr = s.rating10 > 0.1
                    ? QString("%1/10").arg(QString::number(s.rating10, 'f', 1))
                    : QString();
            QString readyTag = s.cached ? QStringLiteral(" · RDY") : QString();
            QString label = QString("%1. %2  [%3]\n%4 · %5 BPM · %6%7")
                                    .arg(i + 1)
                                    .arg(titleShort)
                                    .arg(rateStr)
                                    .arg(artistShort)
                                    .arg(s.bBpm > 10 ? QString::number(s.bBpm, 'f', 0) : QStringLiteral("--"))
                                    .arg(s.badge)
                                    .arg(readyTag);
            wrap->setVisible(true);
            btn->setVisible(true);
            btn->setText(label);
            btn->setEnabled(true);
            btn->setToolTip(QString("Click card to queue · Click CUE on right to preview in headphones without queuing (%1 — %2)")
                                    .arg(s.bArtist, s.bTitle));
            cueBtn->setVisible(true);
            cueBtn->setEnabled(true);
            cueBtn->setChecked(false);
            cueBtn->setText(QStringLiteral("CUE"));
        } else if (i == 0 && m_suggestions.isEmpty()) {
            wrap->setVisible(true);
            btn->setVisible(true);
            btn->setText(QStringLiteral("No high-confidence matches (>= 8.2/10) — load any Deck 2 track for MIX 1 → 2"));
            btn->setEnabled(false);
            cueBtn->setVisible(false);
            cueBtn->setEnabled(false);
        } else {
            wrap->setVisible(false);
            btn->setVisible(false);
            btn->setEnabled(false);
            cueBtn->setVisible(false);
            cueBtn->setEnabled(false);
        }
    }
}

void AiCopilotWidget::previewSuggestion(int idx) {
    if (m_state != State::Idle || idx < 0 || idx >= m_suggestions.size()) {
        stopCuePreview();
        return;
    }
    // Clicking CUE on the currently previewing card stops it cleanly
    if (m_activePreviewCardIdx == idx) {
        stopCuePreview();
        clearPreviewRanges();
        return;
    }
    stopCuePreview();

    const auto& s = m_suggestions[idx];
    int src = detectActiveDeck();
    QString aPath = trackPathOnDeck(src);
    if (aPath.isEmpty()) {
        return;
    }
    m_activePreviewCardIdx = idx;
    m_cardCueButtons[idx]->setChecked(true);
    m_cardCueButtons[idx]->setText(QStringLiteral("..."));

    // Show immediate loading progress bar in the Preview Strip so it NEVER looks stuck!
    if (m_pPreviewStrip) {
        m_pPreviewLabel->setText(QString("BUILDING PREVIEW · %1 — %2").arg(s.bArtist, s.bTitle));
        m_pPreviewLoadBar->setRange(0, 0);
        m_pPreviewLoadBar->show();
        m_pPreviewScrub->hide();
        m_pPreviewTime->hide();
        m_pPreviewReplayBtn->hide();
        m_pPreviewQueueBtn->hide();
        m_pPreviewStrip->show();
        updateBarHeight();
    }

    // Highlight Deck A exit zone in yellow while auditioning
    if (s.aT0 >= 0.0) {
        double aEnd = s.aTEnd > s.aT0 ? s.aTEnd : (s.aT0 + 8.0);
        setDeckPreviewRangeSec(src, s.aT0, aEnd);
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("a_path"), aPath);
    payload.insert(QStringLiteral("b_path"), s.bPath);
    if (s.aT0 > 0.0) {
        payload.insert(QStringLiteral("a_t0"), s.aT0);
    }
    if (s.bT0 > 0.0) {
        payload.insert(QStringLiteral("b_t0"), s.bT0);
    }

    QNetworkRequest req(QUrl(QString("%1/api/prepare").arg(kDaemonBaseUrl)));
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    QNetworkReply* reply = m_pNet->post(req, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    m_activePreviewReply = reply;

    connect(reply, &QNetworkReply::finished, this, [this, reply, idx]() {
        reply->deleteLater();
        if (m_activePreviewReply != reply) {
            return;
        }
        m_activePreviewReply = nullptr;
        if (m_activePreviewCardIdx != idx || m_state != State::Idle) {
            return;
        }
        if (reply->error() != QNetworkReply::NoError) {
            stopCuePreview();
            return;
        }
        const QJsonObject obj = QJsonDocument::fromJson(reply->readAll()).object();
        const QString bridgePath = obj.value(QStringLiteral("bridge_path")).toString();
        const bool ready = obj.value(QStringLiteral("ready")).toBool(false);
        const bool gatePassed = obj.value(QStringLiteral("gate_passed")).toBool(false);
        if (!ready || !gatePassed || bridgePath.isEmpty()) {
            stopCuePreview();
            return;
        }
        const QString styleLabel = obj.value(QStringLiteral("style")).toString();
        m_activePreviewMeta = obj;
        if (idx >= 0 && idx < 4) {
            m_cardCachedMeta[idx] = obj;
        }
        if (m_pPreviewLabel && idx >= 0 && idx < m_suggestions.size()) {
            const auto& sug = m_suggestions[idx];
            m_pPreviewLabel->setText(QString("HEADPHONES · %1  [%2]")
                                             .arg(sug.bTitle, styleLabel.isEmpty() ? sug.badge : styleLabel));
        }
        startPreviewPlayback(bridgePath);
        if (idx >= 0 && idx < m_cardCueButtons.size()) {
            m_cardCueButtons[idx]->setChecked(true);
            m_cardCueButtons[idx]->setText(QStringLiteral("STOP"));
        }
    });
}

void AiCopilotWidget::ensureLiveEqAndFilterEnabled() {
    for (int d = 1; d <= 2; ++d) {
        const QString ch = QStringLiteral("[Channel%1]").arg(d);
        const QString eqUnit = QStringLiteral("[EqualizerRack1_%1]").arg(ch);
        const QString qfUnit = QStringLiteral("[QuickEffectRack1_%1]").arg(ch);
        const QString enKey = QStringLiteral("group_%1_enable").arg(ch);
        ControlObject::set(ConfigKey(eqUnit, enKey), 1.0);
        ControlObject::set(ConfigKey(eqUnit, QStringLiteral("mix")), 1.0);
        ControlObject::set(ConfigKey(qfUnit, enKey), 1.0);
        ControlObject::set(ConfigKey(qfUnit, QStringLiteral("mix")), 1.0);
    }
}

void AiCopilotWidget::resetDeckMixerNeutral(int deckIdx) {
    const QString ch = QStringLiteral("[Channel%1]").arg(deckIdx + 1);
    const QString eqEff = QStringLiteral("[EqualizerRack1_%1_Effect1]").arg(ch);
    const QString qfUnit = QStringLiteral("[QuickEffectRack1_%1]").arg(ch);
    ControlObject::set(ConfigKey(eqEff, QStringLiteral("parameter1")), 1.0);
    ControlObject::set(ConfigKey(eqEff, QStringLiteral("parameter2")), 1.0);
    ControlObject::set(ConfigKey(eqEff, QStringLiteral("parameter3")), 1.0);
    ControlObject::set(ConfigKey(qfUnit, QStringLiteral("super1")), 0.5);
}

void AiCopilotWidget::requestLivePlan(
        int sourceDeck,
        int targetDeck,
        const QString& aPath,
        const QString& bPath,
        const QString& bDisplayName) {
    if (m_activePrepareReply) {
        m_activePrepareReply->abort();
        m_activePrepareReply = nullptr;
    }
    if (m_pPlanControl) {
        m_pPlanControl->cancel();
    }
    clearAllDeckLinks();

    m_livePlanMode = true;
    m_livePlanArmed = false;
    m_livePlanSeenNonIdle = false;
    m_livePendingTrigger = false;
    m_pendingPlanJson.clear();
    m_state = State::Preparing;
    m_srcDeck = sourceDeck;
    m_dstDeck = targetDeck;
    m_aPath = aPath;
    m_bPath = bPath;
    m_bDisplayName = bDisplayName;
    m_bridgePath.clear();

    m_pCardsRow->hide();
    m_pArmedPanel->show();
    m_pDropNowBtn->setEnabled(false);
    if (m_pCuePreviewBtn) {
        m_pCuePreviewBtn->setEnabled(false);
    }
    m_pArmedTitle->setText(QString("PLANNING LIVE MIX  %1").arg(bDisplayName));
    m_pArmedSub->setText(QStringLiteral("Computing live Decks 1 & 2 transition plan..."));
    m_pProgress->setRange(0, 0);

    // Load Track B onto target deck immediately so waveform & audio pre-buffer
    if (m_pPlayerManager && trackPathOnDeck(targetDeck) != bPath) {
        m_pPlayerManager->slotLoadToDeck(bPath, targetDeck + 1);
    }
    ensureLiveEqAndFilterEnabled();
    resetDeckMixerNeutral(targetDeck);

    QJsonObject payload;
    payload.insert(QStringLiteral("a_path"), aPath);
    payload.insert(QStringLiteral("b_path"), bPath);
    payload.insert(QStringLiteral("src_deck"), sourceDeck + 1);
    payload.insert(QStringLiteral("dst_deck"), targetDeck + 1);
    payload.insert(QStringLiteral("a_current_pos_sec"), deckPosSec(sourceDeck));
    payload.insert(QStringLiteral("bridge_search"), false);

    QNetworkRequest req(QUrl(QString("%1/api/plan").arg(kDaemonBaseUrl)));
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    QNetworkReply* reply = m_pNet->post(req, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    m_activePrepareReply = reply;

    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        if (m_activePrepareReply != reply) {
            return;
        }
        m_activePrepareReply = nullptr;
        if (m_state != State::Preparing || !m_livePlanMode) {
            return;
        }
        if (reply->error() != QNetworkReply::NoError) {
            m_pArmedTitle->setText(QStringLiteral("LIVE PLAN ERROR"));
            m_pArmedSub->setText(reply->errorString());
            m_pProgress->setRange(0, 1000);
            m_pProgress->setValue(0);
            return;
        }
        const QJsonObject root = QJsonDocument::fromJson(reply->readAll()).object();
        if (!root.value(QStringLiteral("ok")).toBool(false)) {
            m_pArmedTitle->setText(QStringLiteral("LIVE PLAN REJECTED"));
            m_pArmedSub->setText(root.value(QStringLiteral("error")).toString(QStringLiteral("No valid grid")));
            m_pProgress->setRange(0, 1000);
            m_pProgress->setValue(0);
            return;
        }
        const QJsonObject planObj = root.value(QStringLiteral("plan")).toObject();
        m_pendingPlanJson = QJsonDocument(planObj).toJson(QJsonDocument::Compact);
        m_liveTechnique = planObj.value(QStringLiteral("technique")).toString();
        m_liveConf10 = planObj.value(QStringLiteral("confidence_10")).toDouble(0.0);
        m_liveAExitStart = planObj.value(QStringLiteral("a_exit_start_sec")).toDouble(0.0);
        m_liveAExitEnd = planObj.value(QStringLiteral("a_exit_end_sec")).toDouble(0.0);
        m_liveBEntryStart = planObj.value(QStringLiteral("b_entry_start_sec")).toDouble(0.0);
        m_liveBDrop = planObj.value(QStringLiteral("b_drop_sec")).toDouble(0.0);
        m_liveTotalBars = planObj.value(QStringLiteral("total_bars")).toDouble(8.0);

        QString niceTech = m_liveTechnique;
        niceTech.replace(QLatin1Char('_'), QLatin1Char(' '));
        m_styleLabel = QString("Live %1 · %2/10 · %3b")
                               .arg(niceTech)
                               .arg(QString::number(m_liveConf10, 'f', 1))
                               .arg(QString::number(m_liveTotalBars, 'f', 0));

        setDeckPreviewRangeSec(m_srcDeck, m_liveAExitStart, std::max(m_liveAExitEnd, m_liveAExitStart + 2.0));
        m_pProgress->setRange(0, 1000);
        m_pDropNowBtn->setEnabled(true);
        if (m_pCuePreviewBtn) {
            m_pCuePreviewBtn->setEnabled(false);
            m_pCuePreviewBtn->setChecked(false);
            m_pCuePreviewBtn->setText(QStringLiteral("CUE"));
        }
        m_state = State::Armed;
    });
}

void AiCopilotWidget::armFromPreparedMeta(
        int sourceDeck,
        int targetDeck,
        const QString& aPath,
        const QString& bPath,
        const QString& bDisplayName,
        const QJsonObject& obj) {
    if (m_pPlanControl) {
        m_pPlanControl->cancel();
    }
    m_livePlanMode = false;
    m_livePlanArmed = false;
    m_livePendingTrigger = false;
    clearAllDeckLinks();

    m_srcDeck = sourceDeck;
    m_dstDeck = targetDeck;
    m_aPath = aPath;
    m_bPath = bPath;
    m_bDisplayName = bDisplayName;
    m_dstPreSeeked = false;
    m_lockWaitTicks = 0;

    m_pCardsRow->hide();
    m_pArmedPanel->show();

    if (m_pPlayerManager && trackPathOnDeck(targetDeck) != bPath) {
        m_pPlayerManager->slotLoadToDeck(bPath, targetDeck + 1);
    }

    m_bridgePath = obj.value(QStringLiteral("bridge_path")).toString();
    m_aTEnter = obj.value(QStringLiteral("a_t_enter")).toDouble(0.0);
    m_bridgeHandoffSec = obj.value(QStringLiteral("bridge_handoff_sec")).toDouble(8.0);
    m_bTPost = obj.value(QStringLiteral("b_t_post")).toDouble(0.0);
    m_bridgeDur = obj.value(QStringLiteral("bridge_dur")).toDouble(12.0);
    m_styleLabel = obj.value(QStringLiteral("style")).toString(QStringLiteral("Vocal-Over"));
    const double bTrueBpm = obj.value(QStringLiteral("b_true_bpm")).toDouble(0.0);
    if (bTrueBpm > 30.0) {
        m_bBpm = bTrueBpm;
    }

    if (m_pPlayerManager) {
        m_pPlayerManager->slotLoadToDeck(m_bridgePath, 3);
    }
    m_decks[2].orientation->set(1.0);
    m_decks[2].mute->set(0.0);
    m_decks[2].volume->set(0.0);
    m_decks[2].rate->set(0.0);
    m_decks[2].syncMode->set(0.0);
    m_decks[2].quantize->set(0.0);

    m_decks[m_dstDeck].mute->set(0.0);
    m_decks[m_dstDeck].volume->set(0.0);
    m_decks[m_dstDeck].play->set(0.0);
    m_decks[m_dstDeck].rate->set(0.0);
    m_decks[m_dstDeck].syncMode->set(0.0);
    m_decks[m_dstDeck].quantize->set(0.0);

    m_pProgress->setRange(0, 1000);
    m_pDropNowBtn->setEnabled(true);
    if (m_pCuePreviewBtn) {
        m_pCuePreviewBtn->setEnabled(true);
        m_pCuePreviewBtn->setChecked(false);
        m_pCuePreviewBtn->setText(QStringLiteral("CUE"));
    }
    const double aT0Plan = obj.value(QStringLiteral("a_t0")).toDouble(m_aTEnter + 1.5);
    setDeckPreviewRangeSec(m_srcDeck, m_aTEnter, aT0Plan + std::max(2.0, m_bridgeHandoffSec - (aT0Plan - m_aTEnter)));
    m_state = State::Armed;
}

void AiCopilotWidget::tickLivePlan() {
    if (!m_pPlanControl) {
        enterIdleState();
        return;
    }
    // Wait until Track B is actually loaded onto m_dstDeck before arming audio-thread executor
    if (!m_livePlanArmed) {
        if (trackPathOnDeck(m_dstDeck) == m_bPath && deckDurSec(m_dstDeck) > 1.0) {
            QString err;
            if (m_pPlanControl->loadPlanJson(m_pendingPlanJson, nullptr, &err)) {
                m_livePlanArmed = true;
                m_livePlanSeenNonIdle = false;
                setDeckPreviewRangeSec(m_dstDeck, m_liveBEntryStart, std::max(m_liveBDrop, m_liveBEntryStart + 2.0));
                if (m_livePendingTrigger) {
                    m_livePendingTrigger = false;
                    m_pPlanControl->triggerNow(false);
                }
                return; // Wait for audio thread callback to publish Armed state!
            } else {
                m_pArmedTitle->setText(QStringLiteral("LIVE PLAN ERROR"));
                m_pArmedSub->setText(err);
                return;
            }
        } else {
            m_pArmedTitle->setText(QString("LOADING DECK %1  %2").arg(m_dstDeck + 1).arg(m_bDisplayName));
            m_pArmedSub->setText(QStringLiteral("Pre-cueing target deck..."));
            return;
        }
    }

    const auto st = m_pPlanControl->state();
    const double bar = m_pPlanControl->currentBar();
    const double posA = deckPosSec(m_srcDeck);

    // Audio thread consumes the lock-free triple buffer on its next callback (~5-15ms):
    // do NOT mistake initial Idle/Completed telemetry from the previous run as completion!
    if (!m_livePlanSeenNonIdle) {
        if (st == mixxx::ai::PlanState::Armed
                || st == mixxx::ai::PlanState::Active
                || st == mixxx::ai::PlanState::RideBack) {
            m_livePlanSeenNonIdle = true;
        } else {
            return;
        }
    }

    if (st == mixxx::ai::PlanState::Armed) {
        const bool playingA = m_decks[m_srcDeck].play && m_decks[m_srcDeck].play->get() > 0.5;
        const double rem = m_liveAExitStart - posA;
        m_pArmedTitle->setText(QString("LIVE ARMED  %1  [%2]").arg(m_bDisplayName, m_styleLabel));
        if (!playingA) {
            m_pArmedSub->setText(QString("Play Deck %1 (auto-mix at %2) or click MIX NOW")
                                         .arg(m_srcDeck + 1)
                                         .arg(formatMmSs(m_liveAExitStart)));
            m_pProgress->setValue(0);
        } else {
            m_pArmedSub->setText(QString("Live Decks 1 & 2 auto-mix at %1 (%2s remaining) · Grab any knob to take over")
                                         .arg(formatMmSs(m_liveAExitStart))
                                         .arg(QString::number(std::max(0.0, rem), 'f', 1)));
            double frac = std::clamp(posA / std::max(1.0, m_liveAExitStart), 0.0, 1.0);
            m_pProgress->setValue(static_cast<int>(frac * 1000.0));
        }
        return;
    }

    if (st == mixxx::ai::PlanState::Active) {
        m_pDropNowBtn->setEnabled(false);
        const double frac = std::clamp(bar / std::max(1.0, m_liveTotalBars), 0.0, 1.0);
        m_pArmedTitle->setText(QString("LIVE MIXING  %1  [%2]").arg(m_bDisplayName, m_styleLabel));
        m_pArmedSub->setText(QString("Bar %1 / %2 — Live faders, EQ & filter active (grab any knob to override)")
                                     .arg(QString::number(std::max(0.0, bar), 'f', 1))
                                     .arg(QString::number(m_liveTotalBars, 'f', 0)));
        m_pProgress->setValue(static_cast<int>(frac * 1000.0));
        return;
    }

    if (st == mixxx::ai::PlanState::RideBack) {
        m_pDropNowBtn->setEnabled(false);
        m_pArmedTitle->setText(QString("TEMPO RIDE-BACK  %1").arg(m_bDisplayName));
        m_pArmedSub->setText(QString("Deck %1 easing smoothly back to native BPM (Bar %2)")
                                     .arg(m_dstDeck + 1)
                                     .arg(QString::number(bar, 'f', 1)));
        m_pProgress->setValue(1000);
        return;
    }

    if (st == mixxx::ai::PlanState::Completed || st == mixxx::ai::PlanState::Cancelled
            || st == mixxx::ai::PlanState::Idle) {
        // Restore outgoing deck mixer to neutral once it is faded out
        if (m_decks[m_srcDeck].play && m_decks[m_srcDeck].play->get() < 0.5) {
            resetDeckMixerNeutral(m_srcDeck);
        }
        m_livePlanMode = false;
        m_livePlanArmed = false;
        enterIdleState();
        if (st == mixxx::ai::PlanState::Completed && m_autoSetEnabled) {
            m_autoSetDelayTicks = 300;
        }
    }
}

void AiCopilotWidget::armSuggestion(int idx) {
    if (m_state != State::Idle || idx < 0 || idx >= m_suggestions.size()) {
        return;
    }
    const auto s = m_suggestions[idx];
    const QJsonObject cachedMeta = (idx >= 0 && idx < 4) ? m_cardCachedMeta[idx] : QJsonObject();
    stopCuePreview();
    int src = detectActiveDeck();
    int dst = 1 - src;
    QString aPath = trackPathOnDeck(src);
    if (aPath.isEmpty()) {
        return;
    }
    QString displayName = QString("%1 — %2").arg(s.bArtist, s.bTitle);
    m_bBpm = s.bBpm > 30.0 ? s.bBpm : 128.0;

    // 100% CUE <-> LIVE PARITY:
    // 1) If user already previewed this card via CUE, arm that EXACT bit-identical bridge verbatim (0ms)!
    if (!cachedMeta.isEmpty()
            && cachedMeta.value(QStringLiteral("a_path")).toString() == aPath
            && cachedMeta.value(QStringLiteral("b_path")).toString() == s.bPath) {
        armFromPreparedMeta(src, dst, aPath, s.bPath, displayName, cachedMeta);
        return;
    }
    // 2) Otherwise send the EXACT SAME /api/prepare payload (a_t0, b_t0) that CUE preview sends
    //    so clicking a card ALWAYS produces the bit-identical transition as clicking CUE!
    requestPrepare(src, dst, aPath, s.bPath, displayName, s.aT0, s.bT0);
}

void AiCopilotWidget::onCueCurrentDecksClicked() {
    if (m_state != State::Idle) {
        stopCuePreview();
        return;
    }
    // Toggle off if already previewing current decks
    if ((m_cuePreviewActive || m_activePreviewReply) && m_activePreviewCardIdx == -2) {
        stopCuePreview();
        clearPreviewRanges();
        return;
    }
    stopCuePreview();

    int src = detectActiveDeck();
    int dst = 1 - src;
    QString aPath = trackPathOnDeck(src);
    QString bPath = trackPathOnDeck(dst);
    if (aPath.isEmpty() || bPath.isEmpty()) {
        if (m_pCueDecksBtn) {
            m_pCueDecksBtn->setChecked(false);
        }
        return;
    }
    QString bLabel = trackLabelOnDeck(dst);
    m_activePreviewCardIdx = -2; // sentinel for Deck-to-Deck CUE preview
    m_activePreviewSrcDeck = src;
    m_activePreviewDstDeck = dst;
    m_activePreviewAPath = aPath;
    m_activePreviewBPath = bPath;
    m_activePreviewDisplayName = bLabel;
    if (m_pCueDecksBtn) {
        m_pCueDecksBtn->setChecked(true);
    }

    if (m_pPreviewStrip) {
        m_pPreviewLabel->setText(QString("BUILDING PREVIEW · Deck %1 → %2 (%3)")
                                         .arg(src + 1)
                                         .arg(dst + 1)
                                         .arg(bLabel));
        m_pPreviewLoadBar->setRange(0, 0);
        m_pPreviewLoadBar->show();
        m_pPreviewScrub->hide();
        m_pPreviewTime->hide();
        m_pPreviewReplayBtn->hide();
        m_pPreviewQueueBtn->hide();
        m_pPreviewStrip->show();
        updateBarHeight();
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("a_path"), aPath);
    payload.insert(QStringLiteral("b_path"), bPath);
    payload.insert(QStringLiteral("current_pos_sec"), deckPosSec(src));

    QNetworkRequest req(QUrl(QString("%1/api/prepare").arg(kDaemonBaseUrl)));
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    QNetworkReply* reply = m_pNet->post(req, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    m_activePreviewReply = reply;

    connect(reply, &QNetworkReply::finished, this, [this, reply, src, dst, bLabel]() {
        reply->deleteLater();
        if (m_activePreviewReply != reply) {
            return;
        }
        m_activePreviewReply = nullptr;
        if (m_activePreviewCardIdx != -2 || m_state != State::Idle) {
            return;
        }
        if (reply->error() != QNetworkReply::NoError) {
            stopCuePreview();
            return;
        }
        const QJsonObject obj = QJsonDocument::fromJson(reply->readAll()).object();
        const QString bridgePath = obj.value(QStringLiteral("bridge_path")).toString();
        const bool ready = obj.value(QStringLiteral("ready")).toBool(false);
        const bool gatePassed = obj.value(QStringLiteral("gate_passed")).toBool(false);
        if (!ready || !gatePassed || bridgePath.isEmpty()) {
            stopCuePreview();
            return;
        }
        m_activePreviewMeta = obj;
        const QString styleLabel = obj.value(QStringLiteral("style")).toString();
        const double aTEnter = obj.value(QStringLiteral("a_t_enter")).toDouble(0.0);
        const double aT0Plan = obj.value(QStringLiteral("a_t0")).toDouble(aTEnter + 1.5);
        const double handoff = obj.value(QStringLiteral("bridge_handoff_sec")).toDouble(8.0);
        const double bTPost = obj.value(QStringLiteral("b_t_post")).toDouble(0.0);
        setDeckPreviewRangeSec(src, aTEnter, aT0Plan + std::max(2.0, handoff - (aT0Plan - aTEnter)));
        if (bTPost > 0.0) {
            setDeckPreviewRangeSec(dst, std::max(0.0, bTPost - std::max(3.0, handoff)), bTPost);
        }
        if (m_pPreviewLabel) {
            m_pPreviewLabel->setText(QString("HEADPHONES · %1 → %2: %3  [%4]")
                                             .arg(src + 1)
                                             .arg(dst + 1)
                                             .arg(bLabel, styleLabel));
        }
        startPreviewPlayback(bridgePath);
    });
}

void AiCopilotWidget::onMixCurrentDecksClicked() {
    if (m_state != State::Idle) {
        return;
    }
    int src = detectActiveDeck();
    int dst = 1 - src;
    QString aPath = trackPathOnDeck(src);
    QString bPath = trackPathOnDeck(dst);
    if (aPath.isEmpty() || bPath.isEmpty()) {
        return;
    }
    // 100% CUE <-> LIVE parity: if user just previewed this exact Deck A -> Deck B pair via CUE 1->2, arm it verbatim!
    if (!m_activePreviewMeta.isEmpty()
            && m_activePreviewAPath == aPath
            && m_activePreviewBPath == bPath) {
        const QJsonObject exactMeta = m_activePreviewMeta;
        const QString label = trackLabelOnDeck(dst);
        stopCuePreview();
        armFromPreparedMeta(src, dst, aPath, bPath, label, exactMeta);
        return;
    }
    stopCuePreview();
    m_bBpm = 128.0;
    requestPrepare(src, dst, aPath, bPath, trackLabelOnDeck(dst), -1.0, -1.0);
}

void AiCopilotWidget::sendCancelToDaemon() {
    if (m_activePrepareReply) {
        m_activePrepareReply->abort();
        m_activePrepareReply = nullptr;
    }
    QNetworkRequest req(QUrl(QString("%1/api/cancel").arg(kDaemonBaseUrl)));
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    QNetworkReply* r = m_pNet->post(req, QByteArray("{}"));
    connect(r, &QNetworkReply::finished, r, &QObject::deleteLater);
}

void AiCopilotWidget::requestPrepare(
        int sourceDeck,
        int targetDeck,
        const QString& aPath,
        const QString& bPath,
        const QString& bDisplayName,
        double aT0,
        double bT0) {
    if (m_activePrepareReply) {
        m_activePrepareReply->abort();
        m_activePrepareReply = nullptr;
    }
    clearAllDeckLinks();

    m_state = State::Preparing;
    m_srcDeck = sourceDeck;
    m_dstDeck = targetDeck;
    m_aPath = aPath;
    m_bPath = bPath;
    m_bDisplayName = bDisplayName;
    m_dstPreSeeked = false;
    m_lockWaitTicks = 0;

    m_pCardsRow->hide();
    m_pArmedPanel->show();
    m_pDropNowBtn->setEnabled(false);
    m_pArmedTitle->setText(QString("PREPARING  %1").arg(bDisplayName));
    m_pArmedSub->setText(QStringLiteral("Building beat-locked transition..."));
    m_pProgress->setRange(0, 0);

    // Load Track B onto target deck immediately so user sees its waveform
    if (m_pPlayerManager && trackPathOnDeck(targetDeck) != bPath) {
        m_pPlayerManager->slotLoadToDeck(bPath, targetDeck + 1);
    }

    // Never send Mixxx's BPM or force_style — daemon enforces Beat This! truth & gate cascade!
    // Match previewSuggestion() payload 1:1 when explicit a_t0/b_t0 are provided so CUE == LIVE!
    QJsonObject payload;
    payload.insert(QStringLiteral("a_path"), aPath);
    payload.insert(QStringLiteral("b_path"), bPath);
    if (aT0 >= 0.0) {
        payload.insert(QStringLiteral("a_t0"), aT0);
    } else {
        payload.insert(QStringLiteral("current_pos_sec"), deckPosSec(sourceDeck));
    }
    if (bT0 >= 0.0) {
        payload.insert(QStringLiteral("b_t0"), bT0);
    }

    QNetworkRequest req(QUrl(QString("%1/api/prepare").arg(kDaemonBaseUrl)));
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    QNetworkReply* reply = m_pNet->post(req, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    m_activePrepareReply = reply;

    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        if (m_activePrepareReply == reply) {
            m_activePrepareReply = nullptr;
        }
        reply->deleteLater();
        if (m_state != State::Preparing) {
            return;
        }
        if (reply->error() != QNetworkReply::NoError) {
            m_pArmedTitle->setText(QStringLiteral("TRANSITION ERROR"));
            m_pArmedSub->setText(reply->errorString());
            m_pProgress->setRange(0, 1000);
            m_pProgress->setValue(0);
            return;
        }
        const QJsonObject obj = QJsonDocument::fromJson(reply->readAll()).object();
        const bool ready = obj.value(QStringLiteral("ready")).toBool(false);
        const bool gatePassed = obj.value(QStringLiteral("gate_passed")).toBool(false);
        const QString wavPath = obj.value(QStringLiteral("bridge_path")).toString();
        const QString wavSha = obj.value(QStringLiteral("wav_sha256")).toString();

        // Hard Gate Enforcement: refuse to load Deck 3 unless quality gate PASSED and SHA-256 matches
        if (!ready || !gatePassed || !verifyWavSha256(wavPath, wavSha)) {
            m_pArmedTitle->setText(QStringLiteral("TRANSITION BLOCKED"));
            QString err = obj.value(QStringLiteral("error")).toString();
            if (err.isEmpty()) {
                err = QStringLiteral("Transition failed quality check");
            }
            m_pArmedSub->setText(err);
            m_pProgress->setRange(0, 1000);
            m_pProgress->setValue(0);
            return;
        }

        m_bridgePath = wavPath;
        m_aTEnter = obj.value(QStringLiteral("a_t_enter")).toDouble();
        m_bridgeHandoffSec = obj.value(QStringLiteral("bridge_handoff_sec")).toDouble();
        m_bTPost = obj.value(QStringLiteral("b_t_post")).toDouble();
        m_bridgeDur = obj.value(QStringLiteral("bridge_dur")).toDouble();
        m_styleLabel = obj.value(QStringLiteral("style")).toString();
        const double bTrueBpm = obj.value(QStringLiteral("b_true_bpm")).toDouble(0.0);
        if (bTrueBpm > 30.0) {
            m_bBpm = bTrueBpm;
        }

        if (m_pPlayerManager) {
            m_pPlayerManager->slotLoadToDeck(m_bridgePath, 3);
        }
        m_decks[2].orientation->set(1.0);
        m_decks[2].mute->set(0.0);
        m_decks[2].volume->set(0.0);
        m_decks[2].rate->set(0.0);
        m_decks[2].syncMode->set(0.0);
        m_decks[2].quantize->set(0.0);

        m_decks[m_dstDeck].mute->set(0.0);
        m_decks[m_dstDeck].volume->set(0.0);
        m_decks[m_dstDeck].play->set(0.0);
        m_decks[m_dstDeck].rate->set(0.0);
        m_decks[m_dstDeck].syncMode->set(0.0);
        m_decks[m_dstDeck].quantize->set(0.0);

        m_pProgress->setRange(0, 1000);
        m_pDropNowBtn->setEnabled(true);
        if (m_pCuePreviewBtn) {
            m_pCuePreviewBtn->setEnabled(true);
            m_pCuePreviewBtn->setChecked(false);
            m_pCuePreviewBtn->setText(QStringLiteral("CUE"));
        }
        // Highlight exact transition regions in yellow on both Deck A & Deck B overviews!
        const double aT0Plan = obj.value(QStringLiteral("a_t0")).toDouble(m_aTEnter + 1.5);
        setDeckPreviewRangeSec(m_srcDeck, m_aTEnter, aT0Plan + std::max(2.0, m_bridgeHandoffSec - (aT0Plan - m_aTEnter)));
        m_state = State::Armed;
    });
}

void AiCopilotWidget::onCuePreviewClicked() {
    if (m_bridgePath.isEmpty() || !m_pPlayerManager) {
        stopCuePreview();
        return;
    }
    if (m_cuePreviewActive) {
        stopCuePreview();
        return;
    }
    if (m_pPreviewLabel) {
        m_pPreviewLabel->setText(QString("HEADPHONES · %1  [%2]").arg(m_bDisplayName, m_styleLabel));
    }
    startPreviewPlayback(m_bridgePath);
    if (m_pCuePreviewBtn) {
        m_pCuePreviewBtn->setChecked(true);
        m_pCuePreviewBtn->setText(QStringLiteral("STOP CUE"));
    }
}

void AiCopilotWidget::onDropNowClicked() {
    if (m_state != State::Armed) {
        return;
    }
    stopCuePreview();
    if (m_livePlanMode && m_pPlanControl) {
        if (m_livePlanArmed) {
            m_pPlanControl->triggerNow(false);
        } else {
            m_livePendingTrigger = true;
        }
        return;
    }
    double durA = deckDurSec(m_srcDeck);
    if (durA > 1.0) {
        // Jump cleanly 1.2s before the bit-identical 1-bar lead-in
        double jumpSec = std::max(0.0, m_aTEnter - 1.2);
        m_decks[m_srcDeck].playposition->set(jumpSec / durA);
        m_decks[m_srcDeck].volume->set(1.0);
        m_decks[m_srcDeck].rate->set(0.0);
        m_decks[m_srcDeck].play->set(1.0);
    }
}

void AiCopilotWidget::onCancelClicked() {
    stopCuePreview();
    clearPreviewRanges();
    sendCancelToDaemon();
    if (m_livePlanMode && m_pPlanControl) {
        m_pPlanControl->cancel();
        m_livePlanMode = false;
        m_livePlanArmed = false;
        m_livePendingTrigger = false;
        resetDeckMixerNeutral(m_srcDeck);
    }
    clearAllDeckLinks();
    if (m_state == State::LockingEntry || m_state == State::Bridging || m_state == State::LockingExit) {
        m_decks[2].play->set(0.0);
        m_decks[2].volume->set(0.0);
        m_decks[m_srcDeck].volume->set(1.0);
        m_decks[m_srcDeck].play->set(1.0);
    }
    m_autoSetDelayTicks = 0;
    enterIdleState();
}

void AiCopilotWidget::enterIdleState() {
    stopCuePreview();
    clearPreviewRanges();
    clearAllDeckLinks();
    m_state = State::Idle;
    m_lockWaitTicks = 0;
    m_pArmedPanel->hide();
    m_pCardsRow->show();
    if (m_pCuePreviewBtn) {
        m_pCuePreviewBtn->setEnabled(false);
    }
    m_lastQueriedPath.clear();
    updateActiveDeckBanner();
}

void AiCopilotWidget::onTick() {
    ++m_tickCount;

    // Live headphone CUE preview tracker: live scrub bar + countdown + auto-restore when clip ends
    if (m_cuePreviewActive && m_pPreviewPlay && m_pPreviewPos) {
        ++m_cuePreviewStartTicks;
        const bool isPlaying = m_pPreviewPlay->get() > 0.5;
        const double pos = std::clamp(m_pPreviewPos->get(), 0.0, 1.0);
        const double dur = m_pPreviewDur ? m_pPreviewDur->get() : 0.0;
        if (isPlaying) {
            m_cuePreviewHasStarted = true;
            if (m_pPreviewScrub && !m_previewScrubDragging) {
                m_pPreviewScrub->setValue(static_cast<int>(std::round(pos * 1000.0)));
            }
            if (dur > 0.5 && m_tickCount % 5 == 0) {
                const int curSec = static_cast<int>(std::floor(pos * dur));
                const int totSec = static_cast<int>(std::round(dur));
                const int remSec = std::max(0, static_cast<int>(std::ceil((1.0 - pos) * dur)));
                if (m_pPreviewTime) {
                    m_pPreviewTime->setText(QString("%1:%2 / %3:%4")
                                                    .arg(curSec / 60)
                                                    .arg(curSec % 60, 2, 10, QLatin1Char('0'))
                                                    .arg(totSec / 60)
                                                    .arg(totSec % 60, 2, 10, QLatin1Char('0')));
                }
                const QString lbl = QString("%1s").arg(remSec);
                if (m_activePreviewCardIdx >= 0 && m_activePreviewCardIdx < m_cardCueButtons.size()) {
                    m_cardCueButtons[m_activePreviewCardIdx]->setText(lbl);
                } else if (m_pCuePreviewBtn) {
                    m_pCuePreviewBtn->setText(QString("STOP %1").arg(lbl));
                }
            }
        } else if ((m_cuePreviewHasStarted && (pos >= 0.98 || !isPlaying))
                || m_cuePreviewStartTicks > 200) {
            stopCuePreview();
            if (m_state == State::Idle) {
                clearPreviewRanges();
            }
        }
    }

    // ------------------------------------------------------------------
    // STATE: IDLE
    // ------------------------------------------------------------------
    if (m_state == State::Idle) {
        if (m_analyzingRetryTicks > 0 && --m_analyzingRetryTicks == 0) {
            fetchSuggestions(m_activeSourceDeck);
        }
        if (m_tickCount % 25 == 0) {
            updateActiveDeckBanner();
        }
        if (m_autoSetEnabled && m_autoSetDelayTicks > 0) {
            if (--m_autoSetDelayTicks == 0 && !m_suggestions.isEmpty()) {
                bool playing = m_decks[detectActiveDeck()].play && m_decks[detectActiveDeck()].play->get() > 0.5;
                if (playing) {
                    armSuggestion(0);
                }
            }
        }
        return;
    }

    // ------------------------------------------------------------------
    // OPTION A LIVE DECKS 1 & 2 PLAN EXECUTION
    // ------------------------------------------------------------------
    if (m_livePlanMode && m_state == State::Armed) {
        tickLivePlan();
        return;
    }

    // ------------------------------------------------------------------
    // STATE: ARMED (Full Unadulterated Song 1 playing on m_srcDeck)
    // ------------------------------------------------------------------
    if (m_state == State::Armed) {
        // Warm Deck B's CachingReader at m_bTPost as soon as Track B finishes decoding (prevents cold-seek cutout!)
        if (!m_dstPreSeeked) {
            double durB = deckDurSec(m_dstDeck);
            if (durB > 5.0 && m_bTPost > 0.0 && m_bTPost < durB - 1.0) {
                m_decks[m_dstDeck].volume->set(0.0);
                m_decks[m_dstDeck].play->set(0.0);
                m_decks[m_dstDeck].playposition->set(std::clamp(m_bTPost / durB, 0.0, 0.98));
                m_dstPreSeeked = true;
                // Light up Deck B's yellow overview entry bracket once Deck B duration is known!
                double bEntryStart = std::max(0.0, m_bTPost - std::max(3.0, m_bridgeHandoffSec));
                setDeckPreviewRangeSec(m_dstDeck, bEntryStart, m_bTPost);
                logSpliceEvent(QString("PRE_SEEK_B deck=%1 b_t_post=%2 durB=%3")
                                       .arg(m_dstDeck + 1)
                                       .arg(m_bTPost, 0, 'f', 3)
                                       .arg(durB, 0, 'f', 2));
            }
        }

        double posA = deckPosSec(m_srcDeck);
        double rem = m_aTEnter - posA;
        bool playingA = m_decks[m_srcDeck].play->get() > 0.5;

        if (!playingA) {
            m_pArmedTitle->setText(QString("QUEUED  %1  [%2]").arg(m_bDisplayName, m_styleLabel));
            m_pArmedSub->setText(QString("Play Deck %1 (auto-mix at %2) or click MIX NOW")
                                         .arg(m_srcDeck + 1)
                                         .arg(formatMmSs(m_aTEnter)));
            m_pProgress->setValue(0);
            return;
        }

        if (rem > 0.04) {
            m_pArmedTitle->setText(QString("QUEUED  %1  [%2]").arg(m_bDisplayName, m_styleLabel));
            m_pArmedSub->setText(QString("Auto-mix at %1 (%2s remaining)")
                                         .arg(formatMmSs(m_aTEnter))
                                         .arg(QString::number(rem, 'f', 1)));
            double frac = std::clamp(posA / std::max(1.0, m_aTEnter), 0.0, 1.0);
            m_pProgress->setValue(static_cast<int>(frac * 1000.0));
            return;
        }

        // SAFETY GUARD (LIVE SET): If Deck A is ALREADY past the bit-identical lead-in
        // window [m_aTEnter .. m_aTEnter + 1.40s], NEVER engage Deck 3 past the end of the WAV!
        // Keep Deck A playing untouched and let the DJ click MIX NOW (jumps cleanly to m_aTEnter - 1.2s) or CANCEL.
        if (posA > m_aTEnter + 1.40) {
            m_pArmedTitle->setText(QString("READY  %1  [%2]").arg(m_bDisplayName, m_styleLabel));
            m_pArmedSub->setText(QString("Deck %1 is past %2 — click MIX NOW to jump & mix, or CANCEL")
                                         .arg(m_srcDeck + 1)
                                         .arg(formatMmSs(m_aTEnter)));
            m_pProgress->setValue(1000);
            m_pDropNowBtn->setEnabled(true);
            return;
        }

        // Wait until Deck 3 has decoded the bridge WAV and Deck A is inside the 1-bar bit-identical lead-in
        if (deckDurSec(2) < 1.0 || posA < m_aTEnter + 0.02) {
            return;
        }

        // Engage audio-thread sample-locked link: Deck 3 follows Deck A at offset = -m_aTEnter
        m_srcStartTotalGain = deckTotalGain(m_srcDeck);
        matchBridgeGain(m_srcStartTotalGain);
        m_decks[2].orientation->set(1.0);
        m_decks[2].mute->set(0.0);
        m_decks[2].rate->set(0.0);
        m_decks[2].volume->set(0.0);
        m_decks[2].aiLinkLeader->set(static_cast<double>(m_srcDeck + 1));
        m_decks[2].aiLinkOffsetSec->set(-m_aTEnter);
        m_decks[2].aiLinkActive->set(1.0);
        m_decks[2].play->set(1.0);

        m_lockWaitTicks = 0;
        m_state = State::LockingEntry;
        m_pDropNowBtn->setEnabled(false);
        return;
    }

    // ------------------------------------------------------------------
    // STATE: LOCKING ENTRY (Audio thread locks Deck 3 to Deck A inside 1-bar bit-identical lead-in)
    // ------------------------------------------------------------------
    if (m_state == State::LockingEntry) {
        ++m_lockWaitTicks;
        matchBridgeGain(m_srcStartTotalGain);
        bool locked = m_decks[2].aiLinkLocked && m_decks[2].aiLinkLocked->get() > 0.5;
        double vu3 = m_decks[2].vuMeter ? m_decks[2].vuMeter->get() : 0.0;
        double vuA = m_decks[m_srcDeck].vuMeter ? m_decks[m_srcDeck].vuMeter->get() : 0.0;
        bool readyToSwap = (locked && m_lockWaitTicks >= kMinEntryLockTicks && vu3 > 0.002)
                || m_lockWaitTicks >= kMaxEntryLockTicks;
        if (readyToSwap) {
            logSpliceEvent(QString("ENTRY_SWAP ticks=%1 locked=%2 vuA=%3 vu3=%4 posA=%5 pos3=%6")
                                   .arg(m_lockWaitTicks)
                                   .arg(locked ? 1 : 0)
                                   .arg(vuA, 0, 'f', 4)
                                   .arg(vu3, 0, 'f', 4)
                                   .arg(deckPosSec(m_srcDeck), 0, 'f', 3)
                                   .arg(deckPosSec(2), 0, 'f', 3));
            // LIVE-SET SAFETY: Never swap to a silent/unlocked Deck 3!
            if (!locked && vu3 <= 0.001) {
                logSpliceEvent(QString("ENTRY_ABORT_SILENT ticks=%1 locked=0 vu3=%2 -> keeping srcDeck live")
                                       .arg(m_lockWaitTicks)
                                       .arg(vu3, 0, 'f', 4));
                m_decks[2].play->set(0.0);
                m_decks[2].volume->set(0.0);
                m_decks[2].aiLinkActive->set(0.0);
                m_decks[m_srcDeck].volume->set(1.0);
                m_state = State::Armed;
                m_pDropNowBtn->setEnabled(true);
                return;
            }
            // Bit-identical sample-locked instant gain swap (Deck 3 confirmed emitting audio!)
            // Keep Deck A playing silently at volume=0 so its scrolling waveform & jog wheel NEVER freeze!
            stopCuePreview();
            resetDeckMixerNeutral(m_srcDeck);
            resetDeckMixerNeutral(m_dstDeck);
            m_decks[2].volume->set(1.0);
            m_decks[m_srcDeck].volume->set(0.0);
            m_decks[2].aiLinkActive->set(0.0);
            m_state = State::Bridging;
        }
        return;
    }

    // ------------------------------------------------------------------
    // STATE: BRIDGING (Deck 3 plays gate-verified transition -> Deck B)
    // ------------------------------------------------------------------
    if (m_state == State::Bridging) {
        double pos3 = deckPosSec(2);
        double fracBridge = std::clamp(pos3 / std::max(0.5, m_bridgeHandoffSec), 0.0, 1.0);

        // Smoothly interpolate Deck 3 ReplayGain compensation from Deck A -> Deck B
        double dstGain = deckTotalGain(m_dstDeck);
        matchBridgeGain(m_srcStartTotalGain * (1.0 - fracBridge) + dstGain * fracBridge);

        // Center crossfader gently while Deck 3 runs so Target Deck B is guaranteed audible
        if (m_pCrossfader) {
            double xf = m_pCrossfader->get();
            if (std::abs(xf) > 0.01) {
                m_pCrossfader->set(xf * 0.90);
            } else if (xf != 0.0) {
                m_pCrossfader->set(0.0);
            }
        }

        double remDrop = m_bridgeHandoffSec - pos3;
        if (remDrop > 0.0) {
            double bpmEff = m_bBpm > 30.0 ? m_bBpm : 128.0;
            if (bpmEff < 95.0) {
                bpmEff *= 2.0;
            }
            double barSec = 4.0 * 60.0 / bpmEff;
            int barsLeft = std::max(1, static_cast<int>(std::ceil(remDrop / barSec)));
            m_pArmedTitle->setText(QString("MIXING  %1  (%2 BARS)").arg(m_bDisplayName).arg(barsLeft));
            m_pArmedSub->setText(QString("%1  ·  %2s")
                                         .arg(m_styleLabel)
                                         .arg(QString::number(remDrop, 'f', 1)));
            m_pProgress->setValue(static_cast<int>(fracBridge * 1000.0));
            return;
        }

        // Now inside the 1-bar bit-identical master_B tail! Sample-lock Deck B to Deck 3!
        m_pArmedTitle->setText(QString("DECK %1 HANDOFF  %2").arg(m_dstDeck + 1).arg(m_bDisplayName));
        m_pProgress->setValue(1000);

        double durB = deckDurSec(m_dstDeck);
        if (durB > 5.0 && pos3 >= m_bridgeHandoffSec + 0.06) {
            matchBridgeGain(dstGain);
            m_decks[m_dstDeck].mute->set(0.0);
            m_decks[m_dstDeck].rate->set(0.0);
            m_decks[m_dstDeck].syncMode->set(0.0);
            m_decks[m_dstDeck].quantize->set(0.0);
            m_decks[m_dstDeck].volume->set(0.0);
            m_decks[m_dstDeck].aiLinkLeader->set(3.0); // [Channel3] is leader!
            m_decks[m_dstDeck].aiLinkOffsetSec->set(m_bTPost - m_bridgeHandoffSec);
            m_decks[m_dstDeck].aiLinkActive->set(1.0);
            m_decks[m_dstDeck].play->set(1.0);
            m_lockWaitTicks = 0;
            m_state = State::LockingExit;
        }
        return;
    }

    // ------------------------------------------------------------------
    // STATE: LOCKING EXIT (Audio thread locks Deck B to Deck 3 inside 1-bar bit-identical master_B tail)
    // ------------------------------------------------------------------
    if (m_state == State::LockingExit) {
        ++m_lockWaitTicks;
        matchBridgeGain(deckTotalGain(m_dstDeck));
        bool locked = m_decks[m_dstDeck].aiLinkLocked && m_decks[m_dstDeck].aiLinkLocked->get() > 0.5;
        double vu3 = m_decks[2].vuMeter ? m_decks[2].vuMeter->get() : 0.0;
        double vuB = m_decks[m_dstDeck].vuMeter ? m_decks[m_dstDeck].vuMeter->get() : 0.0;
        bool readyToSwap = (locked && m_lockWaitTicks >= kMinExitLockTicks && vuB > 0.002)
                || m_lockWaitTicks >= kMaxExitLockTicks;
        if (readyToSwap) {
            logSpliceEvent(QString("EXIT_SWAP ticks=%1 locked=%2 vu3=%3 vuB=%4 pos3=%5 posB=%6")
                                   .arg(m_lockWaitTicks)
                                   .arg(locked ? 1 : 0)
                                   .arg(vu3, 0, 'f', 4)
                                   .arg(vuB, 0, 'f', 4)
                                   .arg(deckPosSec(2), 0, 'f', 3)
                                   .arg(deckPosSec(m_dstDeck), 0, 'f', 3));
            // Bit-identical sample-locked instant handoff (Deck B confirmed emitting real audio!)
            m_decks[m_dstDeck].volume->set(1.0);
            m_decks[2].volume->set(0.0);
            m_decks[m_dstDeck].aiLinkActive->set(0.0);
            m_decks[2].play->set(0.0);
            m_decks[m_srcDeck].play->set(0.0);
            clearPreviewRanges();
            m_activeSourceDeck = m_dstDeck;
            m_slammedHoldTicks = 180;
            m_state = State::JustSlammed;
            m_pArmedTitle->setText(QString("DECK %1 LIVE  %2").arg(m_dstDeck + 1).arg(m_bDisplayName));
            m_pArmedSub->setText(QStringLiteral("Loading next related tracks..."));
        }
        return;
    }

    // ------------------------------------------------------------------
    // STATE: JUST SLAMMED
    // ------------------------------------------------------------------
    if (m_state == State::JustSlammed) {
        if (--m_slammedHoldTicks <= 0) {
            enterIdleState();
        }
    }
}

#include "widget/moc_aicopilotwidget.cpp"
