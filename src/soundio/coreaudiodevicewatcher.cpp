#include "soundio/coreaudiodevicewatcher.h"

#ifdef Q_OS_MACOS

#include <Block.h>
#include <CoreAudio/CoreAudio.h>
#include <dispatch/dispatch.h>

#include <QDebug>
#include <QMetaObject>
#include <QVector>
#include <utility>

#include "moc_coreaudiodevicewatcher.cpp"

namespace {

/// Coalesce the burst of notifications caused by USB re-enumeration.
constexpr int kDebounceIntervalMs = 750;

AudioObjectPropertyAddress makeDeviceListAddress() {
    AudioObjectPropertyAddress address;
    address.mSelector = kAudioHardwarePropertyDevices;
    address.mScope = kAudioObjectPropertyScopeGlobal;
    address.mElement = kAudioObjectPropertyElementMain;
    return address;
}

QSet<QString> queryDeviceNames() {
    QSet<QString> names;

    AudioObjectPropertyAddress address = makeDeviceListAddress();
    UInt32 dataSize = 0;
    OSStatus status = AudioObjectGetPropertyDataSize(
            kAudioObjectSystemObject, &address, 0, nullptr, &dataSize);
    if (status != noErr || dataSize == 0) {
        return names;
    }

    const auto deviceCount = static_cast<int>(dataSize / sizeof(AudioDeviceID));
    QVector<AudioDeviceID> devices(deviceCount);
    status = AudioObjectGetPropertyData(kAudioObjectSystemObject,
            &address,
            0,
            nullptr,
            &dataSize,
            devices.data());
    if (status != noErr) {
        return names;
    }

    for (AudioDeviceID device : std::as_const(devices)) {
        AudioObjectPropertyAddress nameAddress;
        nameAddress.mSelector = kAudioObjectPropertyName;
        nameAddress.mScope = kAudioObjectPropertyScopeGlobal;
        nameAddress.mElement = kAudioObjectPropertyElementMain;

        CFStringRef deviceName = nullptr;
        UInt32 nameSize = sizeof(deviceName);
        status = AudioObjectGetPropertyData(
                device, &nameAddress, 0, nullptr, &nameSize, &deviceName);
        if (status == noErr && deviceName) {
            names.insert(QString::fromCFString(deviceName));
            CFRelease(deviceName);
        }
    }

    return names;
}

} // anonymous namespace

CoreAudioDeviceWatcher::CoreAudioDeviceWatcher(QObject* pParent)
        : QObject(pParent),
          m_debounceTimer(this),
          m_propertyAddress(makeDeviceListAddress()),
          m_listenerBlock(nullptr),
          m_listenerInstalled(false),
          m_state(std::make_shared<ListenerState>()),
          m_lastDeviceNames(queryDeviceNames()) {
    m_debounceTimer.setSingleShot(true);
    m_debounceTimer.setInterval(kDebounceIntervalMs);
    connect(&m_debounceTimer,
            &QTimer::timeout,
            this,
            &CoreAudioDeviceWatcher::slotDebounceTimeout);

    m_state->pWatcher.store(this, std::memory_order_release);

    // Do not capture `this` directly. The listener is installed on the main
    // dispatch queue, but a block can still be queued while the watcher is
    // being destroyed. ListenerState lets the destructor invalidate it first.
    auto state = m_state;
    AudioObjectPropertyListenerBlock listenerBlock =
            ^(UInt32, const AudioObjectPropertyAddress*) {
              QObject* pWatcher = state->pWatcher.load(std::memory_order_acquire);
              if (pWatcher) {
                  QMetaObject::invokeMethod(pWatcher,
                          "slotDeviceListChanged",
                          Qt::QueuedConnection);
              }
            };

    m_listenerBlock = Block_copy(listenerBlock);
    const OSStatus status = AudioObjectAddPropertyListenerBlock(
            kAudioObjectSystemObject,
            &m_propertyAddress,
            dispatch_get_main_queue(),
            m_listenerBlock);
    if (status != noErr) {
        qWarning() << "CoreAudio: failed to install device-list listener,"
                   << "OSStatus" << status;
        Block_release(m_listenerBlock);
        m_listenerBlock = nullptr;
        return;
    }
    m_listenerInstalled = true;
}

CoreAudioDeviceWatcher::~CoreAudioDeviceWatcher() {
    // Prevent a queued listener block from touching a destroyed QObject.
    m_state->pWatcher.store(nullptr, std::memory_order_release);

    if (m_listenerInstalled && m_listenerBlock) {
        AudioObjectRemovePropertyListenerBlock(kAudioObjectSystemObject,
                &m_propertyAddress,
                dispatch_get_main_queue(),
                m_listenerBlock);
        m_listenerInstalled = false;
    }
    if (m_listenerBlock) {
        Block_release(m_listenerBlock);
        m_listenerBlock = nullptr;
    }
}

void CoreAudioDeviceWatcher::slotDeviceListChanged() {
    const QSet<QString> currentDeviceNames = queryDeviceNames();

    for (const QString& previousName : std::as_const(m_lastDeviceNames)) {
        if (!currentDeviceNames.contains(previousName)) {
            // Keep the name until the debounce timer fires. A fast unplug and
            // replug may both happen before the debounce expires and the
            // device is already present again in `currentDeviceNames`.
            m_removedDeviceNames.insert(previousName);
        }
    }
    m_lastDeviceNames = currentDeviceNames;

    // Restart: act once, 750 ms after the last notification.
    m_debounceTimer.start();
}

void CoreAudioDeviceWatcher::slotDebounceTimeout() {
    const QStringList removedDeviceNames = m_removedDeviceNames.values();
    m_removedDeviceNames.clear();
    emit devicesChanged(removedDeviceNames);
}

#endif // Q_OS_MACOS
