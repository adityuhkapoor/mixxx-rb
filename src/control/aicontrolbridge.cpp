#include "control/aicontrolbridge.h"

#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QTcpServer>
#include <QTcpSocket>
#include <cmath>

#include "control/controlobject.h"
#include "engine/controls/aiautomixplancontrol.h"
#include "mixer/basetrackplayer.h"
#include "mixer/playermanager.h"
#include "preferences/configobject.h"
#include "track/track.h"

namespace {

constexpr int kMaxRequestBytes = 1024 * 1024; // 1 MiB safety cap

double readControlOrDefault(
        const QString& group,
        const QString& key,
        double fallback) {
    const ConfigKey ck(group, key);
    if (!ControlObject::exists(ck)) {
        return fallback;
    }
    return ControlObject::get(ck);
}

QByteArray serializeJson(const QJsonObject& obj) {
    return QJsonDocument(obj).toJson(QJsonDocument::Compact);
}

QByteArray makeErrorJson(const QString& message) {
    QJsonObject obj;
    obj.insert(QStringLiteral("ok"), false);
    obj.insert(QStringLiteral("error"), message);
    return serializeJson(obj);
}

QJsonArray overriddenNamesFromMask(uint32_t mask) {
    QJsonArray arr;
    for (uint32_t i = 0; i < static_cast<uint32_t>(mixxx::ai::PlanParam::Count); ++i) {
        if ((mask & (1u << i)) != 0) {
            arr.append(QString::fromLatin1(
                    mixxx::ai::planParamToString(static_cast<mixxx::ai::PlanParam>(i))));
        }
    }
    if ((mask & (1u << static_cast<uint32_t>(mixxx::ai::PlanParam::Count))) != 0) {
        arr.append(QStringLiteral("rate_ratio"));
    }
    return arr;
}

} // namespace

AiControlBridge::AiControlBridge(
        std::shared_ptr<PlayerManager> pPlayerManager,
        AiAutomixPlanControl* pPlanControl,
        QObject* pParent)
        : QObject(pParent),
          m_pPlayerManager(std::move(pPlayerManager)),
          m_pPlanControl(pPlanControl),
          m_pServer(new QTcpServer(this)) {
    connect(m_pServer, &QTcpServer::newConnection, this, &AiControlBridge::onNewConnection);
}

AiControlBridge::~AiControlBridge() {
    stop();
}

bool AiControlBridge::start(quint16 port) {
    if (m_pServer->isListening()) {
        return true;
    }
    if (m_pPlanControl) {
        m_pPlanControl->bindControls();
    }
    return m_pServer->listen(QHostAddress::LocalHost, port);
}

void AiControlBridge::stop() {
    if (m_pServer && m_pServer->isListening()) {
        m_pServer->close();
    }
    const auto sockets = m_readBuffers.keys();
    m_readBuffers.clear();
    for (QTcpSocket* pSock : sockets) {
        if (pSock) {
            pSock->disconnectFromHost();
            pSock->deleteLater();
        }
    }
}

bool AiControlBridge::isListening() const {
    return m_pServer && m_pServer->isListening();
}

quint16 AiControlBridge::port() const {
    return (m_pServer && m_pServer->isListening()) ? m_pServer->serverPort() : 0;
}

void AiControlBridge::onNewConnection() {
    while (m_pServer->hasPendingConnections()) {
        QTcpSocket* pSocket = m_pServer->nextPendingConnection();
        if (!pSocket) {
            continue;
        }
        m_readBuffers.insert(pSocket, QByteArray());
        connect(pSocket, &QTcpSocket::readyRead, this, &AiControlBridge::onSocketReadyRead);
        connect(pSocket, &QTcpSocket::disconnected, this, &AiControlBridge::onSocketDisconnected);
    }
}

void AiControlBridge::onSocketDisconnected() {
    auto* pSocket = qobject_cast<QTcpSocket*>(sender());
    if (!pSocket) {
        return;
    }
    m_readBuffers.remove(pSocket);
    pSocket->deleteLater();
}

void AiControlBridge::onSocketReadyRead() {
    auto* pSocket = qobject_cast<QTcpSocket*>(sender());
    if (!pSocket) {
        return;
    }

    QByteArray& buf = m_readBuffers[pSocket];
    buf.append(pSocket->readAll());
    if (buf.size() > kMaxRequestBytes) {
        sendJsonResponse(
                pSocket,
                413,
                QByteArrayLiteral("Payload Too Large"),
                makeErrorJson(QStringLiteral("Request exceeds 1 MiB limit")));
        m_readBuffers.remove(pSocket);
        return;
    }

    const int headerEnd = buf.indexOf("\r\n\r\n");
    if (headerEnd < 0) {
        return; // Wait for complete headers
    }

    const QByteArray headerBlock = buf.left(headerEnd);
    const QList<QByteArray> lines = headerBlock.split('\n');
    if (lines.isEmpty()) {
        sendJsonResponse(
                pSocket,
                400,
                QByteArrayLiteral("Bad Request"),
                makeErrorJson(QStringLiteral("Empty HTTP request")));
        m_readBuffers.remove(pSocket);
        return;
    }

    const QList<QByteArray> requestLine = lines.first().trimmed().split(' ');
    if (requestLine.size() < 2) {
        sendJsonResponse(
                pSocket,
                400,
                QByteArrayLiteral("Bad Request"),
                makeErrorJson(QStringLiteral("Malformed HTTP request line")));
        m_readBuffers.remove(pSocket);
        return;
    }

    int contentLength = 0;
    for (int i = 1; i < lines.size(); ++i) {
        const QByteArray line = lines[i].trimmed();
        const int colon = line.indexOf(':');
        if (colon <= 0) {
            continue;
        }
        const QByteArray name = line.left(colon).trimmed().toLower();
        if (name == "content-length") {
            bool ok = false;
            const int parsed = line.mid(colon + 1).trimmed().toInt(&ok);
            if (!ok || parsed < 0 || parsed > kMaxRequestBytes) {
                sendJsonResponse(
                        pSocket,
                        400,
                        QByteArrayLiteral("Bad Request"),
                        makeErrorJson(QStringLiteral("Invalid Content-Length")));
                m_readBuffers.remove(pSocket);
                return;
            }
            contentLength = parsed;
        }
    }

    const int bodyStart = headerEnd + 4;
    if (buf.size() < bodyStart + contentLength) {
        return; // Wait for remaining body bytes
    }

    HttpRequest req;
    req.method = requestLine[0].toUpper();
    req.path = requestLine[1];
    const int queryPos = req.path.indexOf('?');
    if (queryPos >= 0) {
        req.path = req.path.left(queryPos);
    }
    req.body = buf.mid(bodyStart, contentLength);
    m_readBuffers.remove(pSocket);

    handleRequest(pSocket, req);
}

void AiControlBridge::handleRequest(QTcpSocket* pSocket, const HttpRequest& req) {
    if (req.method == "GET" && req.path == "/state") {
        handleGetState(pSocket);
        return;
    }
    if (req.method == "POST" && req.path == "/plan/load") {
        handlePostPlanLoad(pSocket, req.body);
        return;
    }
    if (req.method == "POST" && req.path == "/plan/trigger_now") {
        handlePostPlanTriggerNow(pSocket, req.body);
        return;
    }
    if (req.method == "POST" && req.path == "/plan/cancel") {
        handlePostPlanCancel(pSocket);
        return;
    }
    if (req.method == "POST" && req.path == "/control") {
        handlePostControl(pSocket, req.body);
        return;
    }

    sendJsonResponse(
            pSocket,
            404,
            QByteArrayLiteral("Not Found"),
            makeErrorJson(QStringLiteral("Unknown route: %1 %2")
                                  .arg(QString::fromLatin1(req.method),
                                          QString::fromLatin1(req.path))));
}

QString AiControlBridge::loadedTrackPath(int deckNumber) const {
    if (!m_pPlayerManager || deckNumber < 1) {
        return QString();
    }
    const QString group = PlayerManager::groupForDeck(deckNumber - 1);
    BaseTrackPlayer* pPlayer = m_pPlayerManager->getPlayer(group);
    if (!pPlayer) {
        return QString();
    }
    const TrackPointer pTrack = pPlayer->getLoadedTrack();
    return pTrack ? pTrack->getFileInfo().location() : QString();
}

void AiControlBridge::handleGetState(QTcpSocket* pSocket) {
    QJsonObject decksObj;
    const double fxUnitMix = readControlOrDefault(
            QStringLiteral("[EffectRack1_EffectUnit1]"),
            QStringLiteral("mix"),
            0.0);

    for (int deckNum = 1; deckNum <= 2; ++deckNum) {
        const QString grp = QStringLiteral("[Channel%1]").arg(deckNum);
        const QString eqGrp = QStringLiteral("[EqualizerRack1_%1_Effect1]").arg(grp);
        const QString filterGrp = QStringLiteral("[QuickEffectRack1_%1]").arg(grp);
        const QString fxEnableKey = QStringLiteral("group_%1_enable").arg(grp);

        const double play = readControlOrDefault(grp, QStringLiteral("play"), 0.0);
        const double playpos = readControlOrDefault(grp, QStringLiteral("playposition"), 0.0);
        const double duration = readControlOrDefault(grp, QStringLiteral("duration"), 0.0);
        const double bpm = readControlOrDefault(grp, QStringLiteral("bpm"), 0.0);
        const double fileBpm = readControlOrDefault(grp, QStringLiteral("file_bpm"), 0.0);
        const double rate = readControlOrDefault(grp, QStringLiteral("rate"), 0.0);
        const double rateRatio = readControlOrDefault(grp, QStringLiteral("rate_ratio"), 1.0);
        const double volume = readControlOrDefault(grp, QStringLiteral("volume"), 1.0);
        const double eqLow = readControlOrDefault(eqGrp, QStringLiteral("parameter1"), 1.0);
        const double eqMid = readControlOrDefault(eqGrp, QStringLiteral("parameter2"), 1.0);
        const double eqHigh = readControlOrDefault(eqGrp, QStringLiteral("parameter3"), 1.0);
        const double filter = readControlOrDefault(filterGrp, QStringLiteral("super1"), 0.5);
        const double fxEnabled = readControlOrDefault(
                QStringLiteral("[EffectRack1_EffectUnit1]"), fxEnableKey, 0.0);
        const double loopEnabled = readControlOrDefault(grp, QStringLiteral("loop_enabled"), 0.0);
        const double keylock = readControlOrDefault(grp, QStringLiteral("keylock"), 0.0);

        QJsonObject d;
        d.insert(QStringLiteral("deck"), deckNum);
        d.insert(QStringLiteral("group"), grp);
        d.insert(QStringLiteral("play"), play);
        d.insert(QStringLiteral("playposition"), playpos);
        d.insert(QStringLiteral("position_sec"), playpos * duration);
        d.insert(QStringLiteral("duration"), duration);
        d.insert(QStringLiteral("bpm"), bpm);
        d.insert(QStringLiteral("file_bpm"), fileBpm);
        d.insert(QStringLiteral("rate"), rate);
        d.insert(QStringLiteral("rate_ratio"), rateRatio);
        d.insert(QStringLiteral("volume"), volume);
        d.insert(QStringLiteral("eq_low"), eqLow);
        d.insert(QStringLiteral("eq_mid"), eqMid);
        d.insert(QStringLiteral("eq_high"), eqHigh);
        d.insert(QStringLiteral("filter"), filter);
        d.insert(QStringLiteral("fx_wet"), fxEnabled > 0.5 ? fxUnitMix : 0.0);
        d.insert(QStringLiteral("loop_enabled"), loopEnabled);
        d.insert(QStringLiteral("keylock"), keylock);
        d.insert(QStringLiteral("track_path"), loadedTrackPath(deckNum));
        if (m_pPlanControl) {
            d.insert(
                    QStringLiteral("overridden"),
                    overriddenNamesFromMask(m_pPlanControl->overriddenMask(deckNum)));
        }

        decksObj.insert(QString::number(deckNum), d);
    }

    QJsonObject root;
    root.insert(QStringLiteral("ok"), true);
    root.insert(QStringLiteral("decks"), decksObj);
    if (m_pPlanControl) {
        root.insert(
                QStringLiteral("plan_state"),
                QString::fromLatin1(mixxx::ai::planStateToString(m_pPlanControl->state())));
        root.insert(QStringLiteral("plan_bar"), m_pPlanControl->currentBar());
        root.insert(QStringLiteral("plan_id"), m_pPlanControl->currentPlanId());
        root.insert(QStringLiteral("src_deck"), m_pPlanControl->currentSrcDeck());
        root.insert(QStringLiteral("dst_deck"), m_pPlanControl->currentDstDeck());
    } else {
        root.insert(QStringLiteral("plan_state"), QStringLiteral("unavailable"));
        root.insert(QStringLiteral("plan_bar"), 0.0);
        root.insert(QStringLiteral("plan_id"), QString());
    }

    sendJsonResponse(pSocket, 200, QByteArrayLiteral("OK"), serializeJson(root));
}

void AiControlBridge::handlePostPlanLoad(QTcpSocket* pSocket, const QByteArray& body) {
    if (!m_pPlanControl) {
        sendJsonResponse(
                pSocket,
                503,
                QByteArrayLiteral("Service Unavailable"),
                makeErrorJson(QStringLiteral("AiAutomixPlanControl is not attached")));
        return;
    }

    mixxx::ai::CompiledPlan compiled{};
    QString err;
    if (!m_pPlanControl->loadPlanJson(body, &compiled, &err)) {
        sendJsonResponse(
                pSocket,
                400,
                QByteArrayLiteral("Bad Request"),
                makeErrorJson(err));
        return;
    }

    bool dstTrackLoading = false;
    const QString bPath = QString::fromUtf8(compiled.bPath);
    if (m_pPlayerManager && !bPath.isEmpty()) {
        const QString currentlyLoaded = loadedTrackPath(compiled.dstDeck);
        if (currentlyLoaded != bPath) {
            m_pPlayerManager->slotLoadToDeck(bPath, compiled.dstDeck);
            dstTrackLoading = true;
        }
    }

    // If src_deck is completely empty and a_path was supplied, load a_path onto src_deck
    // without ever disrupting a deck that already has a track loaded.
    const QString aPath = QString::fromUtf8(compiled.aPath);
    if (m_pPlayerManager && !aPath.isEmpty() && loadedTrackPath(compiled.srcDeck).isEmpty()) {
        m_pPlayerManager->slotLoadToDeck(aPath, compiled.srcDeck);
    }

    QJsonObject resp;
    resp.insert(QStringLiteral("ok"), true);
    resp.insert(QStringLiteral("plan_id"), QString::fromUtf8(compiled.planId));
    resp.insert(QStringLiteral("plan_state"), QStringLiteral("armed"));
    resp.insert(QStringLiteral("src_deck"), compiled.srcDeck);
    resp.insert(QStringLiteral("dst_deck"), compiled.dstDeck);
    resp.insert(QStringLiteral("total_bars"), compiled.totalBars);
    resp.insert(QStringLiteral("dst_track_loading"), dstTrackLoading);
    sendJsonResponse(pSocket, 200, QByteArrayLiteral("OK"), serializeJson(resp));
}

void AiControlBridge::handlePostPlanTriggerNow(QTcpSocket* pSocket, const QByteArray& body) {
    if (!m_pPlanControl) {
        sendJsonResponse(
                pSocket,
                503,
                QByteArrayLiteral("Service Unavailable"),
                makeErrorJson(QStringLiteral("AiAutomixPlanControl is not attached")));
        return;
    }

    bool immediate = false;
    if (!body.trimmed().isEmpty()) {
        QJsonParseError parseErr{};
        const QJsonDocument doc = QJsonDocument::fromJson(body, &parseErr);
        if (parseErr.error == QJsonParseError::NoError && doc.isObject()) {
            immediate = doc.object().value(QStringLiteral("immediate")).toBool(false);
        }
    }

    QString err;
    if (!m_pPlanControl->triggerNow(immediate, &err)) {
        sendJsonResponse(
                pSocket,
                409,
                QByteArrayLiteral("Conflict"),
                makeErrorJson(err));
        return;
    }

    QJsonObject resp;
    resp.insert(QStringLiteral("ok"), true);
    resp.insert(
            QStringLiteral("plan_state"),
            QString::fromLatin1(mixxx::ai::planStateToString(m_pPlanControl->state())));
    resp.insert(QStringLiteral("plan_bar"), m_pPlanControl->currentBar());
    resp.insert(QStringLiteral("immediate"), immediate);
    sendJsonResponse(pSocket, 200, QByteArrayLiteral("OK"), serializeJson(resp));
}

void AiControlBridge::handlePostPlanCancel(QTcpSocket* pSocket) {
    if (!m_pPlanControl) {
        sendJsonResponse(
                pSocket,
                503,
                QByteArrayLiteral("Service Unavailable"),
                makeErrorJson(QStringLiteral("AiAutomixPlanControl is not attached")));
        return;
    }

    m_pPlanControl->cancel();

    QJsonObject resp;
    resp.insert(QStringLiteral("ok"), true);
    resp.insert(QStringLiteral("plan_state"), QStringLiteral("cancelled"));
    sendJsonResponse(pSocket, 200, QByteArrayLiteral("OK"), serializeJson(resp));
}

void AiControlBridge::handlePostControl(QTcpSocket* pSocket, const QByteArray& body) {
    QJsonParseError parseErr{};
    const QJsonDocument doc = QJsonDocument::fromJson(body, &parseErr);
    if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
        sendJsonResponse(
                pSocket,
                400,
                QByteArrayLiteral("Bad Request"),
                makeErrorJson(QStringLiteral("Invalid JSON body: %1").arg(parseErr.errorString())));
        return;
    }

    const QJsonObject root = doc.object();

    // Optional batch form: { "controls": [ { "group": "...", "key": "...", "value": 0.5 }, ... ] }
    if (root.contains(QStringLiteral("controls")) &&
            root.value(QStringLiteral("controls")).isArray()) {
        const QJsonArray items = root.value(QStringLiteral("controls")).toArray();
        QJsonArray results;
        for (const QJsonValue& val : items) {
            if (!val.isObject()) {
                continue;
            }
            const QJsonObject item = val.toObject();
            const QString group = item.value(QStringLiteral("group")).toString();
            const QString key = item.value(QStringLiteral("key")).toString();
            const QJsonValue v = item.value(QStringLiteral("value"));
            if (group.isEmpty() || key.isEmpty() || !v.isDouble()) {
                continue;
            }
            const double num = v.toDouble();
            if (!std::isfinite(num)) {
                continue;
            }
            const ConfigKey ck(group, key);
            if (!ControlObject::exists(ck)) {
                continue;
            }
            ControlObject::set(ck, num);
            QJsonObject entry;
            entry.insert(QStringLiteral("group"), group);
            entry.insert(QStringLiteral("key"), key);
            entry.insert(QStringLiteral("value"), ControlObject::get(ck));
            results.append(entry);
        }
        QJsonObject resp;
        resp.insert(QStringLiteral("ok"), true);
        resp.insert(QStringLiteral("applied"), results);
        sendJsonResponse(pSocket, 200, QByteArrayLiteral("OK"), serializeJson(resp));
        return;
    }

    // Standard single-control form: { "group": "[Channel1]", "key": "volume", "value": 0.8 }
    const QString group = root.value(QStringLiteral("group")).toString();
    const QString key = root.value(QStringLiteral("key")).toString();
    const QJsonValue val = root.value(QStringLiteral("value"));
    if (group.isEmpty() || key.isEmpty() || !val.isDouble()) {
        sendJsonResponse(
                pSocket,
                400,
                QByteArrayLiteral("Bad Request"),
                makeErrorJson(QStringLiteral("Expected JSON object with string 'group', string 'key', and numeric 'value'")));
        return;
    }

    const double numVal = val.toDouble();
    if (!std::isfinite(numVal)) {
        sendJsonResponse(
                pSocket,
                400,
                QByteArrayLiteral("Bad Request"),
                makeErrorJson(QStringLiteral("'value' must be finite")));
        return;
    }

    const ConfigKey ck(group, key);
    if (!ControlObject::exists(ck)) {
        sendJsonResponse(
                pSocket,
                404,
                QByteArrayLiteral("Not Found"),
                makeErrorJson(QStringLiteral("ControlObject not found: %1,%2").arg(group, key)));
        return;
    }

    ControlObject::set(ck, numVal);
    const double readback = ControlObject::get(ck);

    QJsonObject resp;
    resp.insert(QStringLiteral("ok"), true);
    resp.insert(QStringLiteral("group"), group);
    resp.insert(QStringLiteral("key"), key);
    resp.insert(QStringLiteral("value"), readback);
    sendJsonResponse(pSocket, 200, QByteArrayLiteral("OK"), serializeJson(resp));
}

void AiControlBridge::sendJsonResponse(
        QTcpSocket* pSocket,
        int statusCode,
        const QByteArray& statusText,
        const QByteArray& jsonBody) {
    if (!pSocket) {
        return;
    }
    QByteArray response;
    response.reserve(160 + jsonBody.size());
    response.append("HTTP/1.1 ");
    response.append(QByteArray::number(statusCode));
    response.append(' ');
    response.append(statusText);
    response.append("\r\nContent-Type: application/json; charset=utf-8\r\nContent-Length: ");
    response.append(QByteArray::number(jsonBody.size()));
    response.append("\r\nConnection: close\r\n\r\n");
    response.append(jsonBody);

    pSocket->write(response);
    pSocket->flush();
    pSocket->disconnectFromHost();
}

#include "moc_aicontrolbridge.cpp"
