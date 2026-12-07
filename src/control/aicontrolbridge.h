#pragma once

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QString>
#include <memory>

class AiAutomixPlanControl;
class PlayerManager;
class QTcpServer;
class QTcpSocket;

/// Lightweight localhost-only (127.0.0.1:8795) HTTP/JSON control bridge for
/// external AI Co-Pilot policy/planner processes (e.g. ai-copilot-rs).
///
/// Endpoints:
/// - GET  /state            Live snapshot of Decks 1 & 2 + live plan state/bar
/// - POST /plan/load        Accepts TransitionPlan v1 JSON, loads b_path, arms executor
/// - POST /plan/trigger_now Jumps src_deck 1 bar before a_exit_start_sec (or immediate)
/// - POST /plan/cancel      Cancels automation without muting or pausing a live deck
/// - POST /control          Sets any Mixxx ControlObject { group, key, value }
class AiControlBridge : public QObject {
    Q_OBJECT
  public:
    static constexpr quint16 kDefaultPort = 8795;

    AiControlBridge(
            std::shared_ptr<PlayerManager> pPlayerManager,
            AiAutomixPlanControl* pPlanControl,
            QObject* pParent = nullptr);
    ~AiControlBridge() override;

    /// Binds to 127.0.0.1:<port>. Returns true on success.
    bool start(quint16 port = kDefaultPort);
    void stop();

    bool isListening() const;
    quint16 port() const;

  private slots:
    void onNewConnection();
    void onSocketReadyRead();
    void onSocketDisconnected();

  private:
    struct HttpRequest {
        QByteArray method;
        QByteArray path;
        QByteArray body;
    };

    void handleRequest(QTcpSocket* pSocket, const HttpRequest& req);
    void handleGetState(QTcpSocket* pSocket);
    void handlePostPlanLoad(QTcpSocket* pSocket, const QByteArray& body);
    void handlePostPlanTriggerNow(QTcpSocket* pSocket, const QByteArray& body);
    void handlePostPlanCancel(QTcpSocket* pSocket);
    void handlePostControl(QTcpSocket* pSocket, const QByteArray& body);

    QString loadedTrackPath(int deckNumber) const;
    void sendJsonResponse(
            QTcpSocket* pSocket,
            int statusCode,
            const QByteArray& statusText,
            const QByteArray& jsonBody);

    std::shared_ptr<PlayerManager> m_pPlayerManager;
    AiAutomixPlanControl* m_pPlanControl = nullptr;
    QTcpServer* m_pServer = nullptr;
    QHash<QTcpSocket*, QByteArray> m_readBuffers;
};
