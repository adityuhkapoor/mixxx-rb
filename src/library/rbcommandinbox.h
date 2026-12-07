#pragma once

#include <QFileSystemWatcher>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QTimer>
#include <memory>

#include "control/controlobject.h"
#include "control/controlpushbutton.h"

class TrackCollectionManager;

/// Watches `<settingsPath>/rb-inbox/` for JSON commands and applies them to the
/// library and playlists on the main thread.
///
/// Commands are processed oldest first by file name. Track imports are spread
/// over multiple event-loop turns so a large batch cannot stall the GUI or the
/// audio engine.
class RbCommandInbox : public QObject {
    Q_OBJECT

  public:
    explicit RbCommandInbox(
            TrackCollectionManager* pTrackCollectionManager,
            QObject* pParent = nullptr);
    ~RbCommandInbox() override;

  private slots:
    void slotScanInbox();
    void slotProcessChunk();

  private:
    void startTidalSync(bool manual = false);
    void finishTidalSync(bool success);
    void watchTidalFiles();
    struct Job;
    QString m_settingsPath;
    QFileSystemWatcher m_tidalWatcher;
    QTimer m_tidalPoll;
    QTimer m_tidalDebounce;
    QTimer m_tidalTimeout;
    QProcess m_tidalProcess;
    ControlPushButton m_tidalRefresh{ConfigKey("[RB]", "tidal_refresh")};
    ControlObject m_tidalSyncing{ConfigKey("[RB]", "tidal_syncing")};
    int m_tidalFailures = 0;
    bool m_tidalPending = false;
    bool m_tidalPendingManual = false;
    bool m_tidalActive = false;

    void startNextCommand();
    bool loadCommand(Job* pJob);
    bool preparePlaylist(Job* pJob);
    void processNextChunk();
    void finishJob(bool ok, const QString& error = QString());

    QString m_inboxPath;
    QString m_donePath;
    QString m_failedPath;
    TrackCollectionManager* m_pTrackCollectionManager;
    QFileSystemWatcher m_watcher;
    std::unique_ptr<Job> m_pJob;
};
