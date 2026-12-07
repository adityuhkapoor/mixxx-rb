#pragma once

#include <QtGlobal>

#ifdef Q_OS_MACOS

#include <CoreAudio/CoreAudio.h>

#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <atomic>
#include <memory>

/// Watches the macOS CoreAudio device list and emits a debounced signal
/// whenever audio hardware is added or removed.
///
/// The CoreAudio property listener runs on the Qt main thread's dispatch
/// queue, so no CoreAudio data is touched from another thread. Device changes
/// are coalesced for kDebounceIntervalMs because USB re-enumeration produces
/// several notifications.
class CoreAudioDeviceWatcher : public QObject {
    Q_OBJECT
  public:
    explicit CoreAudioDeviceWatcher(QObject* pParent = nullptr);
    ~CoreAudioDeviceWatcher() override;

  signals:
    /// Emitted after the device list has been stable for kDebounceIntervalMs.
    /// removedDeviceNames contains every CoreAudio device that was seen to
    /// disappear since the previous emission.
    void devicesChanged(const QStringList& removedDeviceNames);

  private slots:
    void slotDeviceListChanged();
    void slotDebounceTimeout();

  private:
    struct ListenerState {
        std::atomic<QObject*> pWatcher{nullptr};
    };

    QTimer m_debounceTimer;
    AudioObjectPropertyAddress m_propertyAddress;
    AudioObjectPropertyListenerBlock m_listenerBlock;
    bool m_listenerInstalled;
    std::shared_ptr<ListenerState> m_state;
    QSet<QString> m_lastDeviceNames;
    QSet<QString> m_removedDeviceNames;
};

#endif // Q_OS_MACOS
