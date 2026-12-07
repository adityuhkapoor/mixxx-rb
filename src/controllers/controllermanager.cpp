#include "controllers/controllermanager.h"

#include <QSet>
#include <QThread>
#include <QTimer>

#include "controllers/controller.h"
#include "controllers/controllerlearningeventfilter.h"
#include "controllers/controllermappinginfoenumerator.h"
#include "controllers/defs_controllers.h"
#include "engine/cdjjogcontroller.h"
#include "moc_controllermanager.cpp"
#include "preferences/dialog/dlgpreferences.h"
#include "util/cmdlineargs.h"
#include "util/compatibility/qmutex.h"
#include "util/duration.h"
#include "util/thread_affinity.h"
#include "util/time.h"

#ifdef __PORTMIDI__
#include "controllers/midi/portmidienumerator.h"
#endif

#ifdef __HSS1394__
#include "controllers/midi/hss1394enumerator.h"
#endif

#ifdef __HID__
#include "controllers/hid/hidenumerator.h"
#endif

#ifdef __BULK__
#include "controllers/bulk/bulkenumerator.h"
#endif

// http://developer.qt.nokia.com/wiki/Threads_Events_QObjects

// Poll every 1ms (where possible) for good controller response
#ifdef __LINUX__
// Many Linux distros ship with the system tick set to 250Hz so 1ms timer
// reportedly causes CPU hosage. See Bug #990992 rryan 6/2012
const mixxx::Duration ControllerManager::kPollInterval = mixxx::Duration::fromMillis(5);
#else
const mixxx::Duration ControllerManager::kPollInterval = mixxx::Duration::fromMillis(1);
#endif

namespace {
/// Strip slashes and spaces from device name, so that it can be used as config
/// key or a filename.
QString sanitizeDeviceName(QString name) {
    return name.replace(" ", "_").replace("/", "_").replace("\\", "_");
}

QFileInfo findMappingFile(const QString& pathOrFilename, const QStringList& paths) {
    QFileInfo fileInfo(pathOrFilename);
    if (fileInfo.isAbsolute()) {
        return fileInfo;
    }

    for (const QString& path : paths) {
        fileInfo = QFileInfo(QDir(path).absoluteFilePath(pathOrFilename));
        if (fileInfo.exists()) {
            return fileInfo;
        }
    }

    return QFileInfo();
}

// Legacy code referred to mappings as "presets", so "[ControllerPreset]" must be
// kept for backwards compatibility.
const QString kSettingsGroup = QLatin1String("[ControllerPreset]");

/// Normalize controller and audio-device names so "DDJ-400 Audio Out" can be
/// matched against the controller name "DDJ-400". Used only to decide whether
/// an audio device change could also have affected a MIDI controller.
QString normalizeControllerName(QString name) {
    name = name.trimmed().toCaseFolded();
    name.replace('_', ' ');

    static const QStringList kPortSuffixes = {
            QStringLiteral(" audio out"),
            QStringLiteral(" audio in"),
            QStringLiteral(" audio"),
            QStringLiteral(" midi out"),
            QStringLiteral(" midi in"),
            QStringLiteral(" midi"),
            QStringLiteral(" output"),
            QStringLiteral(" input"),
    };
    bool stripped = true;
    while (stripped) {
        stripped = false;
        for (const QString& suffix : kPortSuffixes) {
            if (name.endsWith(suffix)) {
                name.chop(suffix.size());
                name = name.trimmed();
                stripped = true;
            }
        }
    }
    return name.simplified();
}

} // anonymous namespace

QString firstAvailableFilename(QSet<QString>& filenames,
        const QString& originalFilename) {
    QString filename = originalFilename;
    int i = 1;
    while (filenames.contains(filename)) {
        i++;
        filename = QString("%1--%2").arg(originalFilename, QString::number(i));
    }
    filenames.insert(filename);
    return filename;
}

bool controllerCompare(Controller* a, Controller* b) {
    return a->getName() < b->getName();
}

ControllerManager::ControllerManager(UserSettingsPointer pConfig)
        : QObject(),
          m_pConfig(pConfig),
          // WARNING: Do not parent m_pControllerLearningEventFilter to
          // ControllerManager because the CM is moved to its own thread and runs
          // its own event loop.
          m_pControllerLearningEventFilter(new ControllerLearningEventFilter()),
          m_pollTimer(this),
          m_hotplugRetryTimer(this),
          m_hotplugRescanPending(false),
          m_skipPoll(false) {
    qRegisterMetaType<std::shared_ptr<LegacyControllerMapping>>(
            "std::shared_ptr<LegacyControllerMapping>");

    // Create controller mapping paths in the user's home directory.
    QString userMappings = userMappingsPath(m_pConfig);
    if (!QDir(userMappings).exists()) {
        qDebug() << "Creating user controller mappings directory:" << userMappings;
        QDir().mkpath(userMappings);
    }

    m_pollTimer.setTimerType(Qt::PreciseTimer);
    m_pollTimer.setInterval(kPollInterval.toIntegerMillis());
    connect(&m_pollTimer, &QTimer::timeout, this, &ControllerManager::slotPollDevices);

    // If a device change happens while the preferences dialog is open, retry
    // once it has been closed. The dialog owns controller pointers until then.
    m_hotplugRetryTimer.setSingleShot(true);
    m_hotplugRetryTimer.setInterval(1000);
    connect(&m_hotplugRetryTimer,
            &QTimer::timeout,
            this,
            &ControllerManager::slotHotplugRescan);

    m_pThread = new QThread;
    m_pThread->setObjectName("Controller");

    // Moves all children (including the poll timer) to m_pThread
    moveToThread(m_pThread);

    // Controller processing needs to be prioritized since it can affect the
    // audio directly, like when scratching
    m_pThread->start(QThread::HighPriority);

    connect(this, &ControllerManager::requestInitialize, this, &ControllerManager::slotInitialize);
    connect(this,
            &ControllerManager::requestSetUpDevices,
            this,
            &ControllerManager::slotSetUpDevices);
    connect(this, &ControllerManager::requestShutdown, this, &ControllerManager::slotShutdown);

    // Signal that we should run slotInitialize once our event loop has started
    // up.
    emit requestInitialize(); // clazy:exclude=incorrect-emit
}

ControllerManager::~ControllerManager() {
    emit requestShutdown();
    m_pThread->wait();
    delete m_pThread;
    delete m_pControllerLearningEventFilter;
}

ControllerLearningEventFilter* ControllerManager::getControllerLearningEventFilter() const {
    return m_pControllerLearningEventFilter;
}

void ControllerManager::slotInitialize() {
    qDebug() << "ControllerManager:slotInitialize";

    // Initialize mapping info parsers. This object is only for use in the main
    // thread. Do not touch it from within ControllerManager.
    m_pMainThreadUserMappingEnumerator = QSharedPointer<MappingInfoEnumerator>(
            new MappingInfoEnumerator(userMappingsPath(m_pConfig)));
    m_pMainThreadSystemMappingEnumerator = QSharedPointer<MappingInfoEnumerator>(
            new MappingInfoEnumerator(resourceMappingsPath(m_pConfig)));

    // Instantiate all enumerators. Enumerators can take a long time to
    // construct since they interact with host MIDI APIs.
#ifdef __PORTMIDI__
    m_enumerators.append(new PortMidiEnumerator());
#endif
#ifdef __HSS1394__
    m_enumerators.append(new Hss1394Enumerator(m_pConfig));
#endif
#ifdef __BULK__
    m_enumerators.append(new BulkEnumerator(m_pConfig));
#endif
#ifdef __HID__
    m_enumerators.append(new HidEnumerator());
#endif
}

void ControllerManager::slotShutdown() {
    stopPolling();

    // Clear m_enumerators before deleting the enumerators to prevent other code
    // paths from accessing them.
    auto locker = lockMutex(&m_mutex);
    QList<ControllerEnumerator*> enumerators = m_enumerators;
    m_enumerators.clear();
    locker.unlock();

    // Delete enumerators and they'll delete their Devices
    for (ControllerEnumerator* pEnumerator : enumerators) {
        delete pEnumerator;
    }

    // Stop the processor after the enumerators since the engines live in it
    m_pThread->quit();
}

void ControllerManager::updateControllerList() {
    // NOTE: This is called on startup and from slotHotplugRescan(). Hotplug
    // rescanning is skipped while DlgPreferences is visible because
    // DlgPrefControllers holds pointers to the Controller objects that would
    // be deleted and recreated here.
    auto locker = lockMutex(&m_mutex);
    if (m_enumerators.isEmpty()) {
        qWarning() << "updateControllerList called but no enumerators have been added!";
        return;
    }
    QList<ControllerEnumerator*> enumerators = m_enumerators;
    locker.unlock();

    QList<Controller*> newDeviceList;
    for (ControllerEnumerator* pEnumerator : enumerators) {
        newDeviceList.append(pEnumerator->queryDevices());
    }

    locker.relock();
    if (newDeviceList != m_controllers) {
        m_controllers = newDeviceList;
        locker.unlock();
        emit devicesChanged();
    }
}

QList<Controller*> ControllerManager::getControllers() const {
    const auto locker = lockMutex(&m_mutex);
    return m_controllers;
}

QList<Controller*> ControllerManager::getControllerList(bool bOutputDevices, bool bInputDevices) {
    qDebug() << "ControllerManager::getControllerList";

    auto locker = lockMutex(&m_mutex);
    QList<Controller*> controllers = m_controllers;
    locker.unlock();

    // Create a list of controllers filtered to match the given input/output
    // options.
    QList<Controller*> filteredDeviceList;

    for (Controller* device : controllers) {
        if ((bOutputDevices == device->isOutputDevice()) ||
                (bInputDevices == device->isInputDevice())) {
            filteredDeviceList.push_back(device);
        }
    }
    return filteredDeviceList;
}

QString ControllerManager::getConfiguredMappingFileForDevice(const QString& name) {
    return m_pConfig->getValueString(ConfigKey(kSettingsGroup, sanitizeDeviceName(name)));
}

void ControllerManager::setHotplugAudioDeviceNames(const QStringList& deviceNames) {
    const auto locker = lockMutex(&m_mutex);
    m_hotplugAudioDeviceNames = deviceNames;
}

QSet<QString> ControllerManager::enabledControllerNames() const {
    QSet<QString> enabledNames;
    const QList<ConfigKey> keys =
            m_pConfig->getKeysWithGroup(QStringLiteral("[Controller]"));
    for (const ConfigKey& key : keys) {
        if (!m_pConfig->getValue<int>(ConfigKey(key.group, key.item), 0)) {
            continue;
        }
        if (m_pConfig->getValueString(ConfigKey(kSettingsGroup, key.item)).isEmpty()) {
            continue;
        }
        enabledNames.insert(normalizeControllerName(key.item));
    }
    return enabledNames;
}

bool ControllerManager::hotplugNamesMatchControllers(const QStringList& deviceNames,
        const QSet<QString>& enabledNames) const {
    for (const QString& deviceName : deviceNames) {
        const QString normalizedDevice = normalizeControllerName(deviceName);
        if (normalizedDevice.isEmpty()) {
            continue;
        }
        for (const QString& enabledName : enabledNames) {
            if (enabledName.isEmpty()) {
                continue;
            }
            // DDJ-400 Audio Out -> DDJ-400. Also accept vendor-prefixed
            // CoreAudio names such as "Pioneer DDJ-400 Audio Out".
            if (normalizedDevice == enabledName ||
                    (enabledName.size() >= 3 &&
                            normalizedDevice.contains(enabledName)) ||
                    (normalizedDevice.size() >= 3 &&
                            enabledName.contains(normalizedDevice))) {
                return true;
            }
        }
    }
    return false;
}

void ControllerManager::slotSetUpDevices() {
    qDebug() << "ControllerManager: Setting up devices";

    updateControllerList();
    const QList<Controller*> deviceList = getControllerList(false, true);
    QStringList mappingPaths(getMappingPaths(m_pConfig));

    for (Controller* pController : deviceList) {
        QString name = pController->getName();

        if (pController->isOpen()) {
            for (int deck = 1; deck <= 16; ++deck) {
                CDJJogController::forDeck(deck)->invalidateSession();
            }
            pController->close();
        }

        // The filename for this device name.
        QString deviceName = sanitizeDeviceName(name);

        // Check if device is enabled
        if (!m_pConfig->getValue(ConfigKey("[Controller]", deviceName), 0)) {
            continue;
        }

        // Check if device has a configured mapping
        QString mappingFilePath = getConfiguredMappingFileForDevice(deviceName);
        if (mappingFilePath.isEmpty()) {
            continue;
        }

        qDebug() << "Searching for controller mapping" << mappingFilePath
                 << "in paths:" << mappingPaths.join(",");
        QFileInfo mappingFile = findMappingFile(mappingFilePath, mappingPaths);
        if (!mappingFile.exists()) {
            qDebug() << "Could not find" << mappingFilePath << "in any mapping path.";
            continue;
        }

        std::shared_ptr<LegacyControllerMapping> pMapping =
                LegacyControllerMappingFileHandler::loadMapping(
                        mappingFile, resourceMappingsPath(m_pConfig));

        if (!pMapping) {
            continue;
        }
        pMapping->loadSettings(m_pConfig, pController->getName());

        // This runs on the main thread but LegacyControllerMapping is not thread safe, so clone it.
        pController->setMapping(std::move(pMapping));

        // If we are in safe mode, skip opening controllers.
        if (CmdlineArgs::Instance().getSafeMode()) {
            qDebug() << "We are in safe mode -- skipping opening controller.";
            continue;
        }

        qDebug() << "Opening controller:" << name;

        int value = pController->open();
        if (value != 0) {
            qWarning() << "There was a problem opening" << name;
            continue;
        }
    }

    pollIfAnyControllersOpen();
    m_lastEnabledControllerNames = enabledControllerNames();
}

void ControllerManager::slotHotplugRescan() {
    DEBUG_ASSERT_QOBJECT_THREAD_AFFINITY(this);

    if (DlgPreferences::isAnyDialogVisible()) {
        // DlgPrefControllers keeps raw Controller pointers in its pages. Do
        // not delete/recreate the controller list under it.
        m_hotplugRescanPending = true;
        if (!m_hotplugRetryTimer.isActive()) {
            m_hotplugRetryTimer.start();
        }
        qDebug() << "RB hotplug: controller rescan deferred, preferences dialog is open";
        return;
    }

    m_hotplugRetryTimer.stop();
    m_hotplugRescanPending = false;

    if (m_enumerators.isEmpty()) {
        return;
    }

    const QSet<QString> enabledNames = enabledControllerNames();
    if (enabledNames.isEmpty()) {
        return;
    }

    QStringList hotplugDeviceNames;
    {
        const auto locker = lockMutex(&m_mutex);
        hotplugDeviceNames = m_hotplugAudioDeviceNames;
        m_hotplugAudioDeviceNames.clear();
    }

    const QList<Controller*> controllersBefore = getControllers();
    bool anyEnabledControllerOpen = false;
    for (Controller* pController : controllersBefore) {
        if (pController->isOpen() &&
                enabledNames.contains(normalizeControllerName(pController->getName()))) {
            anyEnabledControllerOpen = true;
            break;
        }
    }

    const bool audioDeviceMatchesController =
            hotplugNamesMatchControllers(hotplugDeviceNames, enabledNames);
    const bool enabledSetChanged = enabledNames != m_lastEnabledControllerNames;
    if (!audioDeviceMatchesController &&
            !enabledSetChanged &&
            anyEnabledControllerOpen) {
        // A purely unrelated audio change (e.g. AirPods connecting). Keep the
        // MIDI devices open instead of churning mappings.
        qDebug() << "RB hotplug: unrelated audio device change, keeping controllers open";
        return;
    }

    // All PortMidi devices must be closed before Pm_Terminate().
    for (Controller* pController : controllersBefore) {
        if (pController->isOpen()) {
            for (int deck = 1; deck <= 16; ++deck) {
                CDJJogController::forDeck(deck)->invalidateSession();
            }
            pController->close();
        }
    }

#ifdef __PORTMIDI__
    QList<ControllerEnumerator*> enumerators;
    {
        const auto locker = lockMutex(&m_mutex);
        enumerators = m_enumerators;
    }
    for (ControllerEnumerator* pEnumerator : enumerators) {
        if (auto* pPortMidiEnumerator =
                        qobject_cast<PortMidiEnumerator*>(pEnumerator)) {
            pPortMidiEnumerator->reinitialize();
        }
    }
#endif

    // Re-enumerates, reloads the configured mappings and opens the devices.
    slotSetUpDevices();

    bool reopened = false;
    for (Controller* pController : getControllers()) {
        if (pController->isOpen() &&
                enabledNames.contains(normalizeControllerName(pController->getName()))) {
            qInfo() << "RB hotplug: reopened controller" << pController->getName();
            reopened = true;
        }
    }
    m_lastEnabledControllerNames = enabledNames;

    // The MIDI port can show up later than the USB audio device. Retry a few
    // times so a replugged controller never stays dead mid-set.
    constexpr int kMaxRescanRetries = 8;
    if (reopened) {
        m_hotplugRescanRetries = 0;
    } else if (m_hotplugRescanRetries < kMaxRescanRetries) {
        ++m_hotplugRescanRetries;
        qInfo() << "RB hotplug: controller not back yet, retry" << m_hotplugRescanRetries;
        QTimer::singleShot(1500, this, &ControllerManager::slotHotplugRescan);
    } else {
        qWarning() << "RB hotplug: controller did not come back after retries";
        m_hotplugRescanRetries = 0;
    }
}

void ControllerManager::pollIfAnyControllersOpen() {
    auto locker = lockMutex(&m_mutex);
    QList<Controller*> controllers = m_controllers;
    locker.unlock();

    bool shouldPoll = false;
    for (Controller* pController : controllers) {
        if (pController->isOpen() && pController->isPolling()) {
            shouldPoll = true;
        }
    }
    if (shouldPoll) {
        startPolling();
    } else {
        stopPolling();
    }
}

void ControllerManager::startPolling() {
    // Start the polling timer.
    if (!m_pollTimer.isActive()) {
        m_pollTimer.start();
        qDebug() << "Controller polling started.";
    }
}

void ControllerManager::stopPolling() {
    m_pollTimer.stop();
    qDebug() << "Controller polling stopped.";
}

void ControllerManager::slotPollDevices() {
    // Note: this function is called from a high priority thread which
    // may stall the GUI or may reduce the available CPU time for other
    // High Priority threads like caching reader or broadcasting more
    // then desired, if it is called endless loop like.
    //
    // This especially happens if a controller like the 3x Speed
    // Stanton SCS.1D emits more massages than Mixxx is able to handle
    // or a controller like Hercules RMX2 goes wild. In such a case the
    // receive buffer is stacked up every call to insane values > 500 messages.
    //
    // To avoid this we pick here a strategies similar like the audio
    // thread. In case pollDevice() takes longer than a call cycle
    // we are cooperative a skip the next cycle to free at least some
    // CPU time
    //
    // Some random test data form a i5-3317U CPU @ 1.70GHz Running
    // Ubuntu Trusty:
    // * Idle poll: ~5 µs.
    // * 5 messages burst (full midi bandwidth): ~872 µs.

    if (m_skipPoll) {
        // skip poll in overload situation
        m_skipPoll = false;
        // qDebug() << "ControllerManager::pollDevices() skip";
        return;
    }

    mixxx::Duration start = mixxx::Time::elapsed();
    for (Controller* pDevice : std::as_const(m_controllers)) {
        if (pDevice->isOpen() && pDevice->isPolling()) {
            pDevice->poll();
        }
    }

    mixxx::Duration duration = mixxx::Time::elapsed() - start;
    if (duration > kPollInterval) {
        m_skipPoll = true;
    }
    // qDebug() << "ControllerManager::pollDevices()" << duration << start;
}

void ControllerManager::openController(Controller* pController) {
    DEBUG_ASSERT_QOBJECT_THREAD_AFFINITY(this);
    if (!pController) {
        return;
    }
    if (pController->isOpen()) {
        for (int deck = 1; deck <= 16; ++deck) {
            CDJJogController::forDeck(deck)->invalidateSession();
        }
        pController->close();
    }
    int result = pController->open();
    pollIfAnyControllersOpen();

    // If successfully opened the device, apply the mapping and save the
    // preference setting.
    if (result == 0) {
        // Update configuration to reflect controller is enabled.
        m_pConfig->setValue(
                ConfigKey("[Controller]", sanitizeDeviceName(pController->getName())), 1);
    }
}

void ControllerManager::closeController(Controller* pController) {
    DEBUG_ASSERT_QOBJECT_THREAD_AFFINITY(this);
    if (!pController) {
        return;
    }
    for (int deck = 1; deck <= 16; ++deck) {
        CDJJogController::forDeck(deck)->invalidateSession();
    }
    pController->close();
    pollIfAnyControllersOpen();
    // Update configuration to reflect controller is disabled.
    m_pConfig->setValue(
            ConfigKey("[Controller]", sanitizeDeviceName(pController->getName())), 0);
}

void ControllerManager::slotApplyMapping(Controller* pController,
        std::shared_ptr<LegacyControllerMapping> pMapping,
        bool bEnabled) {
    VERIFY_OR_DEBUG_ASSERT(pController) {
        qWarning() << "slotApplyMapping got invalid controller!";
        return;
    }

    closeController(pController);
    ConfigKey key(kSettingsGroup, sanitizeDeviceName(pController->getName()));
    if (!pMapping) {
        // Unset the controller mapping for this controller
        pController->setMapping(nullptr);
        m_pConfig->remove(key);
        emit mappingApplied(false);
        return;
    }

    VERIFY_OR_DEBUG_ASSERT(!pMapping->isDirty()) {
        qWarning() << "Mapping is dirty, changes might be lost on restart!";
    }

    // Save the file path/name in the config so it can be auto-loaded at
    // startup next time
    m_pConfig->set(key, pMapping->filePath());

    pController->setMapping(std::move(pMapping));

    if (bEnabled) {
        openController(pController);
        emit mappingApplied(pController->isMappable());
    } else {
        emit mappingApplied(false);
    }
}

// static
QList<QString> ControllerManager::getMappingPaths(UserSettingsPointer pConfig) {
    QList<QString> scriptPaths;
    scriptPaths.append(userMappingsPath(pConfig));
    scriptPaths.append(resourceMappingsPath(pConfig));
    return scriptPaths;
}
