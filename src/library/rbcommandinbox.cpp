#include "library/rbcommandinbox.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSaveFile>
#include <QSet>
#include <QTimer>
#include <QUrl>
#include <memory>
#include <utility>

#include "library/dao/playlistdao.h"
#include "library/dao/trackschema.h"
#include "library/trackcollection.h"
#include "library/trackcollectionmanager.h"
#include "moc_rbcommandinbox.cpp"
#include "track/trackid.h"
#include "util/assert.h"
#include "util/cmdlineargs.h"

namespace {

constexpr int kChunkSize = 100;
constexpr int kDebounceMillis = 500;

const QStringList kAudioFileSuffixes = {
        QStringLiteral("mp3"),
        QStringLiteral("m4a"),
        QStringLiteral("wav"),
        QStringLiteral("flac"),
        QStringLiteral("aac"),
        QStringLiteral("aif"),
        QStringLiteral("aiff"),
        QStringLiteral("ogg"),
        QStringLiteral("opus"),
};

void appendAudioFilesRecursively(const QString& dirPath, QStringList* pPaths) {
    QStringList found;
    QDirIterator it(dirPath, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (kAudioFileSuffixes.contains(QFileInfo(path).suffix().toLower())) {
            found.append(path);
        }
    }
    found.sort();
    pPaths->append(found);
}

} // namespace

struct RbCommandInbox::Job {
    QString filePath;
    QString baseName;
    QString command;
    QString playlistName;
    int playlistId = -1;
    int autoDjId = -1;
    bool queueAutoDj = false;
    QStringList pendingFilePaths;
    int nextChunkIndex = 0;
    QSet<TrackId> playlistTrackIds;
    QStringList missing;
    int added = 0;
    int skipped = 0;
    QString error;
};

RbCommandInbox::RbCommandInbox(
        TrackCollectionManager* pTrackCollectionManager,
        QObject* pParent)
        : QObject(pParent),
          m_pTrackCollectionManager(pTrackCollectionManager) {
    DEBUG_ASSERT(m_pTrackCollectionManager);
    m_settingsPath = CmdlineArgs::Instance().getSettingsPath();
    QDir().mkpath(m_settingsPath);
    const QString configPath = QDir(m_settingsPath).filePath("tidal-sync.json");
    if (!QFileInfo::exists(configPath)) {
        QSaveFile config(configPath);
        if (config.open(QIODevice::WriteOnly)) {
            config.write(R"({"enabled":true,"mode":"mock","poll_interval_sec":20,"playlist_prefix":"TIDAL: ","fetch_mode":"local_then_placeholder","queue_autodj":false,"playlists":[]})");
            config.commit();
        }
    }
    m_tidalPoll.setSingleShot(true);
    m_tidalDebounce.setSingleShot(true);
    m_tidalDebounce.setInterval(500);
    m_tidalTimeout.setSingleShot(true);
    connect(&m_tidalTimeout, &QTimer::timeout, this, [this] { m_tidalProcess.kill(); });
    connect(&m_tidalPoll, &QTimer::timeout, this, [this] { startTidalSync(); });
    connect(&m_tidalDebounce, &QTimer::timeout, this, [this] {
        watchTidalFiles();
        startTidalSync();
    });
    connect(&m_tidalWatcher, &QFileSystemWatcher::fileChanged, this, [this](const QString&) { m_tidalDebounce.start(); });
    connect(&m_tidalWatcher, &QFileSystemWatcher::directoryChanged, this, [this](const QString&) { watchTidalFiles(); });
    m_tidalWatcher.addPath(m_settingsPath);
    watchTidalFiles();
    connect(&m_tidalRefresh, &ControlObject::valueChanged, this, [this](double value) { if (value > 0) startTidalSync(true); });
    connect(&m_tidalProcess, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this, [this](int code, QProcess::ExitStatus status) {
        finishTidalSync(code == 0 && status == QProcess::NormalExit);
    });
    connect(&m_tidalProcess, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finishTidalSync(false);
    });
    QTimer::singleShot(1000, this, [this] { startTidalSync(); });

    m_inboxPath = QDir(CmdlineArgs::Instance().getSettingsPath())
                          .filePath(QStringLiteral("rb-inbox"));
    m_donePath = QDir(m_inboxPath).filePath(QStringLiteral("done"));
    m_failedPath = QDir(m_inboxPath).filePath(QStringLiteral("failed"));

    if (!QDir().mkpath(m_donePath)) {
        qWarning() << "RB inbox: could not create" << m_donePath;
    }
    if (!QDir().mkpath(m_failedPath)) {
        qWarning() << "RB inbox: could not create" << m_failedPath;
    }

    m_watcher.addPath(m_inboxPath);
    connect(&m_watcher,
            &QFileSystemWatcher::directoryChanged,
            this,
            [this](const QString& directory) {
                Q_UNUSED(directory);
                QTimer::singleShot(
                        kDebounceMillis, this, &RbCommandInbox::slotScanInbox);
            });

    // Perform the initial scan once the event loop is running, so a large
    // backlog cannot delay startup.
    QTimer::singleShot(0, this, &RbCommandInbox::slotScanInbox);
}

RbCommandInbox::~RbCommandInbox() {
    m_tidalProcess.disconnect(this);
    if (m_tidalProcess.state() != QProcess::NotRunning) {
        m_tidalProcess.terminate();
        if (!m_tidalProcess.waitForFinished(300)) {
            m_tidalProcess.kill();
            m_tidalProcess.waitForFinished(300);
        }
    }
}

void RbCommandInbox::watchTidalFiles() {
    for (const QString& name : {QStringLiteral("tidal-sync.json"),
                 QStringLiteral("tidal-mock-playlist.json")}) {
        const QString path = QDir(m_settingsPath).filePath(name);
        if (QFileInfo::exists(path) && !m_tidalWatcher.files().contains(path)) {
            m_tidalWatcher.addPath(path);
            m_tidalDebounce.start();
        }
    }
}

void RbCommandInbox::startTidalSync(bool manual) {
    QFile config(QDir(m_settingsPath).filePath("tidal-sync.json"));
    QJsonObject root;
    if (config.open(QIODevice::ReadOnly)) {
        root = QJsonDocument::fromJson(config.readAll()).object();
    }
    if (!manual && !root.value("enabled").toBool(true)) {
        m_tidalPoll.start(20000); // Re-read configuration even without file notifications.
        return;
    }
    if (m_tidalActive) {
        m_tidalPending = true;
        m_tidalPendingManual |= manual;
        return;
    }
    m_tidalPoll.stop();
    QString script;
    QStringList candidates{
            QDir(m_settingsPath).filePath("tools/rb-tidal-sync.py"),
            QDir(QCoreApplication::applicationDirPath()).filePath("../Resources/tools/rb-tidal-sync.py"),
            QDir(CmdlineArgs::Instance().getResourcePath()).filePath("tools/rb-tidal-sync.py")};
    const QString rbRoot = qEnvironmentVariable("MIXXX_RB_ROOT");
    if (!rbRoot.isEmpty()) {
        candidates.append(QDir(rbRoot).filePath("tools/rb-tidal-sync.py"));
    }
    for (const QString& candidate : candidates) {
        if (QFileInfo::exists(candidate)) {
            script = candidate;
            break;
        }
    }
    m_tidalActive = true;
    m_tidalSyncing.set(1);
    m_tidalProcess.setProgram("python3");
    m_tidalProcess.setArguments({script, "--sync", "--settings-path", m_settingsPath});
    m_tidalProcess.start();
    m_tidalTimeout.start(180000);
}

void RbCommandInbox::finishTidalSync(bool success) {
    if (!m_tidalActive)
        return;
    m_tidalActive = false;
    m_tidalTimeout.stop();
    m_tidalSyncing.set(0);
    const QByteArray output = m_tidalProcess.readAllStandardOutput().trimmed();
    const QByteArray errors = m_tidalProcess.readAllStandardError().trimmed();
    if (!output.isEmpty())
        qInfo() << "RB Tidal:" << output;
    // Avoid logging process stderr: OAuth/server errors can contain credentials.
    if (!success)
        qWarning() << "RB Tidal: sync failed; retrying with backoff";
    Q_UNUSED(errors);
    m_tidalFailures = success ? 0 : qMin(m_tidalFailures + 1, 5);
    QFile config(QDir(m_settingsPath).filePath("tidal-sync.json"));
    int interval = 20;
    if (config.open(QIODevice::ReadOnly)) {
        interval = qBound(5, QJsonDocument::fromJson(config.readAll()).object().value("poll_interval_sec").toInt(20), 600);
    }
    const int delay = success ? interval : qMin(20 * (1 << (m_tidalFailures - 1)), 300);
    watchTidalFiles();
    if (m_tidalPending) {
        const bool manual = m_tidalPendingManual;
        m_tidalPending = m_tidalPendingManual = false;
        QTimer::singleShot(0, this, [this, manual] { startTidalSync(manual); });
    } else {
        m_tidalPoll.start(delay * 1000);
    }
}

void RbCommandInbox::slotScanInbox() {
    if (m_pJob) {
        return;
    }
    if (!m_watcher.directories().contains(m_inboxPath)) {
        m_watcher.addPath(m_inboxPath);
    }
    startNextCommand();
}

void RbCommandInbox::startNextCommand() {
    if (m_pJob) {
        return;
    }

    const QDir inboxDir(m_inboxPath);
    const QStringList fileNames = inboxDir.entryList(
            QStringList{QStringLiteral("*.json")}, QDir::Files, QDir::Name);
    QString fileName;
    for (const QString& candidate : fileNames) {
        if (!candidate.endsWith(
                    QStringLiteral(".result.json"), Qt::CaseInsensitive)) {
            fileName = candidate;
            break;
        }
    }
    if (fileName.isEmpty()) {
        return;
    }

    auto pJob = std::make_unique<Job>();
    pJob->filePath = inboxDir.filePath(fileName);
    pJob->baseName = fileName.left(fileName.size() -
            QStringLiteral(".json").size());
    pJob->playlistId = -1;

    qInfo() << "RB inbox: start" << fileName;

    m_pJob = std::move(pJob);
    if (!loadCommand(m_pJob.get())) {
        finishJob(false, m_pJob->error);
        return;
    }
    if (!preparePlaylist(m_pJob.get())) {
        finishJob(false, m_pJob->error);
        return;
    }
    if (m_pJob->pendingFilePaths.isEmpty()) {
        finishJob(true);
        return;
    }
    processNextChunk();
}

bool RbCommandInbox::loadCommand(Job* pJob) {
    QFile file(pJob->filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        pJob->error = QStringLiteral("cannot read command file");
        return false;
    }

    QJsonParseError parseError;
    const QJsonDocument document =
            QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        pJob->error = QStringLiteral("JSON parse error: ") +
                parseError.errorString();
        return false;
    }
    if (!document.isObject()) {
        pJob->error = QStringLiteral("JSON root is not an object");
        return false;
    }

    const QJsonObject root = document.object();
    pJob->command = root.value(QStringLiteral("cmd"))
                            .toString(QStringLiteral("add_to_playlist"))
                            .trimmed();
    if (pJob->command != QStringLiteral("add_to_playlist") &&
            pJob->command != QStringLiteral("create_playlist") &&
            pJob->command != QStringLiteral("add_to_autodj")) {
        pJob->error = QStringLiteral("unsupported cmd: ") + pJob->command;
        return false;
    }

    pJob->playlistName =
            root.value(QStringLiteral("playlist")).toString();
    pJob->queueAutoDj = root.value("queue_autodj").toBool();
    if (pJob->command == QStringLiteral("add_to_autodj"))
        pJob->playlistName = AUTODJ_TABLE;
    if (pJob->playlistName.isEmpty()) {
        pJob->error = QStringLiteral("missing playlist");
        return false;
    }

    if (pJob->command == QStringLiteral("create_playlist")) {
        return true;
    }

    const QJsonValue filesValue = root.value(QStringLiteral("files"));
    if (filesValue.isUndefined() || filesValue.isNull()) {
        return true;
    }
    if (!filesValue.isArray()) {
        pJob->error = QStringLiteral("files must be an array");
        return false;
    }

    for (const QJsonValue& value : filesValue.toArray()) {
        if (!value.isString()) {
            continue;
        }
        const QString path = value.toString();
        if (path.isEmpty()) {
            continue;
        }

        const QFileInfo info(path);
        if (info.isDir()) {
            appendAudioFilesRecursively(path, &pJob->pendingFilePaths);
        } else if (info.exists() && info.isFile()) {
            pJob->pendingFilePaths.append(path);
        } else {
            pJob->missing.append(path);
        }
    }

    return true;
}

bool RbCommandInbox::preparePlaylist(Job* pJob) {
    PlaylistDAO& dao =
            m_pTrackCollectionManager->internalCollection()->getPlaylistDAO();
    int playlistId = dao.getPlaylistIdFromName(pJob->playlistName);
    if (playlistId == -1) {
        playlistId = dao.createPlaylist(pJob->playlistName,
                pJob->command == QStringLiteral("add_to_autodj") ? PlaylistDAO::PLHT_AUTO_DJ : PlaylistDAO::PLHT_NOT_HIDDEN);
    }
    if (playlistId == -1) {
        pJob->error = QStringLiteral("could not create playlist");
        return false;
    }
    pJob->playlistId = playlistId;
    if (pJob->queueAutoDj && pJob->command != QStringLiteral("add_to_autodj")) {
        pJob->autoDjId = dao.getPlaylistIdFromName(AUTODJ_TABLE);
        if (pJob->autoDjId < 0)
            pJob->autoDjId = dao.createPlaylist(AUTODJ_TABLE, PlaylistDAO::PLHT_AUTO_DJ);
        if (pJob->autoDjId < 0) {
            pJob->error = "cannot create Auto DJ";
            return false;
        }
    }

    const QList<TrackId> existingTrackIds = dao.getTrackIds(playlistId);
    for (const TrackId& trackId : existingTrackIds) {
        pJob->playlistTrackIds.insert(trackId);
    }
    return true;
}

void RbCommandInbox::slotProcessChunk() {
    processNextChunk();
}

void RbCommandInbox::processNextChunk() {
    if (!m_pJob) {
        return;
    }
    Job* pJob = m_pJob.get();

    const int chunkEnd = qMin(
            pJob->nextChunkIndex + kChunkSize,
            pJob->pendingFilePaths.size());
    QList<QUrl> urls;
    urls.reserve(chunkEnd - pJob->nextChunkIndex);
    for (int i = pJob->nextChunkIndex; i < chunkEnd; ++i) {
        urls.append(QUrl::fromLocalFile(pJob->pendingFilePaths.at(i)));
    }
    pJob->nextChunkIndex = chunkEnd;

    const QList<TrackId> resolvedTrackIds =
            m_pTrackCollectionManager->resolveTrackIdsFromUrls(urls, true);

    QList<TrackId> newTrackIds;
    for (const TrackId& trackId : resolvedTrackIds) {
        if (!trackId.isValid()) {
            continue;
        }
        if (pJob->playlistTrackIds.contains(trackId)) {
            ++pJob->skipped;
            continue;
        }
        pJob->playlistTrackIds.insert(trackId);
        newTrackIds.append(trackId);
    }

    if (!newTrackIds.isEmpty()) {
        PlaylistDAO& dao = m_pTrackCollectionManager->internalCollection()
                                   ->getPlaylistDAO();
        if (!dao.appendTracksToPlaylist(newTrackIds, pJob->playlistId)) {
            finishJob(false, QStringLiteral("could not append tracks"));
            return;
        }
        if (pJob->autoDjId >= 0 && !dao.appendTracksToPlaylist(newTrackIds, pJob->autoDjId)) {
            finishJob(false, QStringLiteral("could not append Auto DJ tracks"));
            return;
        }
        pJob->added += newTrackIds.size();
    }

    if (pJob->nextChunkIndex < pJob->pendingFilePaths.size()) {
        QTimer::singleShot(0, this, &RbCommandInbox::slotProcessChunk);
    } else {
        finishJob(true);
    }
}

void RbCommandInbox::finishJob(bool ok, const QString& error) {
    if (!m_pJob) {
        return;
    }
    Job* pJob = m_pJob.get();
    pJob->error = error;

    const QString targetDir = ok ? m_donePath : m_failedPath;
    const QString sourceFileName = QFileInfo(pJob->filePath).fileName();
    const QString targetPath = QDir(targetDir).filePath(sourceFileName);
    QFile::remove(targetPath);
    if (!QFile::rename(pJob->filePath, targetPath)) {
        qWarning() << "RB inbox: could not move" << sourceFileName << "to"
                   << targetDir;
    }

    QJsonObject result;
    result.insert(QStringLiteral("ok"), ok);
    result.insert(QStringLiteral("playlist"), pJob->playlistName);
    result.insert(QStringLiteral("playlist_id"), pJob->playlistId);
    result.insert(QStringLiteral("added"), pJob->added);
    result.insert(QStringLiteral("skipped"), pJob->skipped);
    result.insert(
            QStringLiteral("missing"), QJsonArray::fromStringList(pJob->missing));
    result.insert(QStringLiteral("error"), pJob->error);

    const QString resultPath = QDir(m_donePath).filePath(pJob->baseName + QStringLiteral(".result.json"));
    QFile resultFile(resultPath);
    if (resultFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        resultFile.write(QJsonDocument(result).toJson(QJsonDocument::Indented));
        resultFile.close();
    } else {
        qWarning() << "RB inbox: could not write" << resultPath;
    }

    qInfo() << "RB inbox: finish" << sourceFileName << (ok ? "ok" : "failed")
            << "added" << pJob->added << "skipped" << pJob->skipped
            << "missing" << pJob->missing.size();

    m_pJob.reset();
    QTimer::singleShot(0, this, &RbCommandInbox::startNextCommand);
}
