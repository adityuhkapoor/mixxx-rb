#pragma once

#include <QFrame>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QSlider>
#include <QString>
#include <QTimer>
#include <QVector>
#include <QWidget>
#include <memory>

class AiAutomixPlanControl;
class ControlProxy;
class PlayerManager;
class QNetworkReply;

class AiCopilotWidget : public QWidget {
    Q_OBJECT
  public:
    explicit AiCopilotWidget(
            std::shared_ptr<PlayerManager> pPlayerManager,
            QWidget* parent = nullptr);
    ~AiCopilotWidget() override;

    void setPlanControl(AiAutomixPlanControl* pPlanControl) {
        m_pPlanControl = pPlanControl;
    }

  public slots:
    void toggleCollapsed();

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private slots:
    void onTick();
    void onMixCurrentDecksClicked();
    void onCueCurrentDecksClicked();
    void onCuePreviewClicked();
    void onDropNowClicked();
    void onCancelClicked();
    void onRefreshClicked();
    void onAutoSetToggled(bool checked);

  private:
    enum class State {
        Idle,
        Preparing,
        Armed,
        LockingEntry,
        Bridging,
        LockingExit,
        JustSlammed,
    };

    struct Suggestion {
        QString bPath;
        QString bTitle;
        QString bArtist;
        double bBpm = 0.0;
        double aT0 = -1.0;
        double aTEnd = -1.0;
        double bTStart = -1.0;
        double bT0 = -1.0;
        int shiftSt = 0;
        double cocola = 0.0;
        double rating10 = 0.0;
        QString style;
        QString badge;
        QString regime;
        bool cached = false;
    };

    struct DeckControls {
        std::unique_ptr<ControlProxy> play;
        std::unique_ptr<ControlProxy> playposition;
        std::unique_ptr<ControlProxy> duration;
        std::unique_ptr<ControlProxy> trackSamples;
        std::unique_ptr<ControlProxy> volume;
        std::unique_ptr<ControlProxy> pregain;
        std::unique_ptr<ControlProxy> totalGain;
        std::unique_ptr<ControlProxy> vuMeter;
        std::unique_ptr<ControlProxy> mute;
        std::unique_ptr<ControlProxy> pfl;
        std::unique_ptr<ControlProxy> rate;
        std::unique_ptr<ControlProxy> orientation;
        std::unique_ptr<ControlProxy> syncMode;
        std::unique_ptr<ControlProxy> quantize;
        std::unique_ptr<ControlProxy> aiLinkActive;
        std::unique_ptr<ControlProxy> aiLinkLeader;
        std::unique_ptr<ControlProxy> aiLinkOffsetSec;
        std::unique_ptr<ControlProxy> aiLinkLocked;
        std::unique_ptr<ControlProxy> previewStart;
        std::unique_ptr<ControlProxy> previewEnd;
        std::unique_ptr<ControlProxy> previewEnabled;
    };

    void setupUi();
    void initDeckControls();
    void fetchSuggestions(int sourceDeck);
    void renderSuggestionCards();
    void armSuggestion(int idx);
    void previewSuggestion(int idx);
    void startPreviewPlayback(const QString& bridgePath);
    void updateBarHeight();
    void requestPrepare(
            int sourceDeck,
            int targetDeck,
            const QString& aPath,
            const QString& bPath,
            const QString& bDisplayName,
            double aT0,
            double bT0);
    void requestLivePlan(
            int sourceDeck,
            int targetDeck,
            const QString& aPath,
            const QString& bPath,
            const QString& bDisplayName);
    void armFromPreparedMeta(
            int sourceDeck,
            int targetDeck,
            const QString& aPath,
            const QString& bPath,
            const QString& bDisplayName,
            const QJsonObject& obj);
    void ensureLiveEqAndFilterEnabled();
    void resetDeckMixerNeutral(int deckIdx);
    void tickLivePlan();
    void sendCancelToDaemon();
    void clearAllDeckLinks();
    void setDeckPreviewRangeSec(int deckIdx, double startSec, double endSec);
    void clearPreviewRanges();
    void stopCuePreview();
    void matchBridgeGain(double targetTotalGain);
    void enterIdleState();
    void updateActiveDeckBanner();
    int detectActiveDeck() const;
    QString trackPathOnDeck(int deckIdx) const;
    QString trackLabelOnDeck(int deckIdx) const;
    double deckPosSec(int deckIdx) const;
    double deckDurSec(int deckIdx) const;
    double deckTotalGain(int deckIdx) const;
    static bool verifyWavSha256(const QString& filePath, const QString& expectedHex);

    std::shared_ptr<PlayerManager> m_pPlayerManager;
    AiAutomixPlanControl* m_pPlanControl = nullptr;
    QNetworkAccessManager* m_pNet;
    QTimer* m_pTimer;

    // Option A Live Decks 1 & 2 Plan Execution state
    bool m_livePlanMode = false;
    bool m_livePlanArmed = false;
    bool m_livePlanSeenNonIdle = false;
    bool m_livePendingTrigger = false;
    QByteArray m_pendingPlanJson;
    QString m_liveTechnique;
    double m_liveConf10 = 0.0;
    double m_liveAExitStart = 0.0;
    double m_liveAExitEnd = 0.0;
    double m_liveBEntryStart = 0.0;
    double m_liveBDrop = 0.0;
    double m_liveTotalBars = 8.0;

    // Deck 0 = [Channel1], Deck 1 = [Channel2], Deck 2 = [Channel3] (invisible AI bridge deck)
    DeckControls m_decks[3];
    std::unique_ptr<ControlProxy> m_pCrossfader;
    std::unique_ptr<ControlProxy> m_pHeadMix;
    std::unique_ptr<ControlProxy> m_pPreviewPlay;
    std::unique_ptr<ControlProxy> m_pPreviewPos;
    std::unique_ptr<ControlProxy> m_pPreviewDur;
    std::unique_ptr<ControlProxy> m_pPreviewPfl;
    std::unique_ptr<ControlProxy> m_pPreviewVol;
    std::unique_ptr<ControlProxy> m_pPreviewMute;
    bool m_cuePreviewActive = false;
    bool m_cuePreviewHasStarted = false;
    bool m_previewScrubDragging = false;
    int m_cuePreviewStartTicks = 0;
    int m_activePreviewCardIdx = -1;
    int m_activePreviewSrcDeck = 0;
    int m_activePreviewDstDeck = 1;
    QString m_activePreviewAPath;
    QString m_activePreviewBPath;
    QString m_activePreviewDisplayName;
    QString m_activePreviewBridgePath;
    QJsonObject m_activePreviewMeta;
    QJsonObject m_cardCachedMeta[4];
    QPointer<QNetworkReply> m_activePreviewReply;
    bool m_savedHeadStateValid = false;
    double m_savedHeadMix = 0.0;
    double m_savedDeckPfl[2] = {0.0, 0.0};
    QString m_lastTrackPathOnDeck[2];

    State m_state = State::Idle;
    bool m_collapsed = false;
    bool m_autoSetEnabled = false;
    int m_autoSetDelayTicks = 0;
    int m_analyzingRetryTicks = 0;
    int m_activeSourceDeck = 0;
    QString m_lastQueriedPath;

    QPointer<QNetworkReply> m_activePrepareReply;
    QVector<Suggestion> m_suggestions;

    // Active Armed / Bridging transition plan (immutable once gate-verified)
    int m_srcDeck = 0;
    int m_dstDeck = 1;
    QString m_aPath;
    QString m_bPath;
    QString m_bDisplayName;
    QString m_bridgePath;
    QString m_styleLabel;
    double m_aTEnter = 0.0;
    double m_bridgeHandoffSec = 0.0;
    double m_bTPost = 0.0;
    double m_bridgeDur = 0.0;
    double m_bBpm = 128.0;
    double m_srcStartTotalGain = 1.0;
    bool m_dstPreSeeked = false;
    int m_lockWaitTicks = 0;
    int m_slammedHoldTicks = 0;
    int m_tickCount = 0;

    // UI elements
    QWidget* m_pBodyWrap = nullptr;
    QLabel* m_pStatusDot = nullptr;
    QLabel* m_pDeckLabel = nullptr;
    QPushButton* m_pAutoSetBtn = nullptr;
    QPushButton* m_pCueDecksBtn = nullptr;
    QPushButton* m_pMixDecksBtn = nullptr;
    QPushButton* m_pRefreshBtn = nullptr;
    QPushButton* m_pCollapseBtn = nullptr;

    QWidget* m_pCardsRow = nullptr;
    QVector<QWidget*> m_cardContainers;
    QVector<QPushButton*> m_cardButtons;
    QVector<QPushButton*> m_cardCueButtons;

    QFrame* m_pPreviewStrip = nullptr;
    QLabel* m_pPreviewLabel = nullptr;
    QProgressBar* m_pPreviewLoadBar = nullptr;
    QSlider* m_pPreviewScrub = nullptr;
    QLabel* m_pPreviewTime = nullptr;
    QPushButton* m_pPreviewReplayBtn = nullptr;
    QPushButton* m_pPreviewQueueBtn = nullptr;
    QPushButton* m_pPreviewStopBtn = nullptr;

    QFrame* m_pArmedPanel = nullptr;
    QLabel* m_pArmedTitle = nullptr;
    QLabel* m_pArmedSub = nullptr;
    QProgressBar* m_pProgress = nullptr;
    QPushButton* m_pCuePreviewBtn = nullptr;
    QPushButton* m_pDropNowBtn = nullptr;
    QPushButton* m_pCancelBtn = nullptr;
};
