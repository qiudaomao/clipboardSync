#include "AppController.h"

#include "ClipboardService.h"
#include "CryptoBox.h"
#include "FileTransferCoordinator.h"
#include "InputSharingCoordinator.h"
#include "MainWindow.h"
#include "PortForwardCoordinator.h"
#include "ScreenLayoutDialog.h"
#include "SleepPreventionController.h"
#include "TimePlanDialog.h"
#include "BulkFrame.h"
#include "SyncTransport.h"
#include "TunnelFrame.h"
#include "UpdateController.h"
#include "PortalInputBackend.h"
#include "WaylandInputBackend.h"
#include "X11InputBackend.h"

#include <QAction>
#include <QApplication>
#include <QCursor>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QHostInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QIcon>
#include <QMenu>
#include <QMessageBox>
#include <QNetworkInterface>
#include <QScreen>
#include <QFile>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QSystemTrayIcon>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace {
constexpr int CursorReportIntervalMs = 50;
constexpr qint64 CursorBroadcastIntervalMs = 250;
constexpr qint64 CursorReceiveIntervalMs = 125;
constexpr double CursorBroadcastMinDelta = 0.0025;
const QStringList RealtimeInputKinds{QStringLiteral("capture"), QStringLiteral("mouseMove"),
    QStringLiteral("mouseButton"), QStringLiteral("mouseWheel"), QStringLiteral("key")};
}

AppController::AppController(QObject *parent)
    : QObject(parent), config_(AppConfig::load()), capabilities_(LinuxCapabilities::detect()),
      clipboard_(new ClipboardService(this)), files_(new FileTransferCoordinator(this)),
      portForward_(new PortForwardCoordinator(this)), transport_(new SyncTransport(this)),
      updates_(new UpdateController(this)), sleepPrevention_(new SleepPreventionController(this))
{
    // On Wayland sessions XTest only reaches XWayland clients (or goes through
    // a compositor-specific XWayland EIS bridge that can desync on scale
    // changes), so prefer native Wayland injection: wlroots virtual-input
    // protocols first (Hyprland, Sway, ...), then XDG Desktop Portal
    // RemoteDesktop v2 + libei (KDE Plasma 6, GNOME, ...). X11 sessions keep
    // the full XTest backend.
    if (capabilities_.session == LinuxCapabilities::Session::Wayland && WaylandInputBackend::available()) {
        qInfo() << "Input backend: Wayland virtual pointer/keyboard";
        inputBackend_ = new WaylandInputBackend(this);
    } else if (capabilities_.session == LinuxCapabilities::Session::Wayland && PortalInputBackend::available()) {
        qInfo() << "Input backend: Wayland RemoteDesktop portal (libei)";
        auto *portal = new PortalInputBackend(config_.portalRestoreToken, this);
        connect(portal, &PortalInputBackend::restoreTokenChanged, this, [this](const QString &token) {
            config_.portalRestoreToken = token;
            try {
                config_.save();
            } catch (const std::exception &error) {
                qWarning("Failed to save RemoteDesktop portal restore token: %s", error.what());
            }
        });
        inputBackend_ = portal;
    } else {
        qInfo() << "Input backend: X11 XTest";
        inputBackend_ = new X11InputBackend(this);
    }
    input_ = new InputSharingCoordinator(inputBackend_, &layoutStore_, this);
}

void AppController::start()
{
    qInfo().noquote() << "Linux capabilities:" << capabilities_.diagnosticSummary();
    buildUi();
    connect(sleepPrevention_, &SleepPreventionController::expired, this, [this] {
        config_.sleepPreventionDuration = SleepPreventionDuration::Disabled;
        config_.sleepPreventionUntil = {};
        config_.save();
        updateSleepPreventionMenu();
    });
    connect(sleepPrevention_, &SleepPreventionController::errorOccurred,
        this, &AppController::reportSleepPreventionError);
    connect(sleepPrevention_, &SleepPreventionController::inhibitionLost,
        this, [this](const QString &details) {
            config_.sleepPreventionDuration = SleepPreventionDuration::Disabled;
            config_.sleepPreventionUntil = {};
            config_.save();
            updateSleepPreventionMenu();
            reportSleepPreventionError(details);
        });
    connect(sleepPrevention_, &SleepPreventionController::stateChanged,
        this, &AppController::updateSleepPreventionMenu);
    sleepPreventionStatusTimer_.setInterval(30'000);
    connect(&sleepPreventionStatusTimer_, &QTimer::timeout,
        this, &AppController::updateSleepPreventionMenu);
    sleepPreventionStatusTimer_.start();
    bool savedSleepPreventionExpired = false;
    try {
        sleepPrevention_->setLowBatteryGuardEnabled(
            config_.disableSleepPreventionBelow20PercentOnBattery);
        savedSleepPreventionExpired = sleepPrevention_->restore(
            config_.sleepPreventionDuration, config_.sleepPreventionUntil,
            config_.sleepPreventionTimePlan);
    } catch (const std::exception &error) {
        reportSleepPreventionError(QString::fromUtf8(error.what()));
    }
    if (savedSleepPreventionExpired) {
        config_.sleepPreventionDuration = SleepPreventionDuration::Disabled;
        config_.sleepPreventionUntil = {};
        config_.save();
    }
    updateSleepPreventionMenu();
    connect(clipboard_, &ClipboardService::localMessageReady, this, &AppController::publishClipboard);
    connect(clipboard_, &ClipboardService::errorOccurred, this, &AppController::reportError);
    connect(clipboard_, &ClipboardService::filesApplied, this, [this](int count) {
        if (tray_ && tray_->isVisible())
            tray_->showMessage(QStringLiteral("Files received"),
                QStringLiteral("%1 file%2 on the clipboard. Paste to place %3 where you want.")
                    .arg(count).arg(count == 1 ? QStringLiteral(" is") : QStringLiteral("s are"),
                        count == 1 ? QStringLiteral("it") : QStringLiteral("them")));
    });
    connect(transport_, &SyncTransport::messageReceived, this, &AppController::receiveEnvelope);
    connect(transport_, &SyncTransport::statusChanged, this, &AppController::updateStatus);
    connect(transport_, &SyncTransport::errorOccurred, this, &AppController::reportError);
    connect(transport_, &SyncTransport::peerCountChanged, this, [this](int count) {
        const bool gained = count > peerCount_;
        peerCount_ = count;
        updateInputCoordinator();
        if (gained)
            announcePresence();
    });
    files_->configure(config_.deviceId);
    connect(files_, &FileTransferCoordinator::messageReady, this,
        [this](const QJsonObject &message, const QString &target) { publishEncrypted(message, true, target); });
    connect(files_, &FileTransferCoordinator::chunkReady, this, &AppController::publishFileChunk);
    connect(files_, &FileTransferCoordinator::filesReceived, clipboard_, &ClipboardService::applyReceivedFiles);
    connect(files_, &FileTransferCoordinator::statusChanged, this, &AppController::updateStatus);
    connect(files_, &FileTransferCoordinator::errorOccurred, this, &AppController::reportError);
    connect(portForward_, &PortForwardCoordinator::messageReady, this,
        [this](const QJsonObject &message, const QString &target) { publishEncrypted(message, true, target); });
    connect(portForward_, &PortForwardCoordinator::dataReady, this, &AppController::publishTunnelData);
    connect(transport_, &SyncTransport::binaryReceived, this, &AppController::handleBinaryFrame);
    connect(portForward_, &PortForwardCoordinator::statusChanged, this, &AppController::updateStatus);
    connect(portForward_, &PortForwardCoordinator::errorOccurred, this, &AppController::reportError);
    connect(updates_, &UpdateController::statusChanged, this, [this](const QString &status) {
        if (window_)
            window_->setUpdateStatus(status);
    });
    connect(updates_, &UpdateController::checkFailed, this, [this](const QString &details) {
        if (window_)
            window_->setUpdateStatus(details);
        reportError(details);
    });
    connect(updates_, &UpdateController::upToDate, this, [this] {
        if (window_)
            window_->setUpdateStatus(QStringLiteral("Clipboard Sync is up to date."));
    });
    connect(updates_, &UpdateController::updateAvailable, this,
        [this](const QString &version, const QUrl &url, const QString &action) {
            if (window_) {
                window_->setUpdateStatus(
                    QStringLiteral("Clipboard Sync %1 is available via %2.").arg(version, updates_->installSourceName()),
                    url, action);
            }
        });

    input_->configure(config_.deviceId);
    connect(input_, &InputSharingCoordinator::messageReady, this,
        [this](const QJsonObject &message, const QString &target) { publishEncrypted(message, true, target); });
    connect(input_, &InputSharingCoordinator::statusChanged, this, [this](const QString &status) {
        lastInputStatusText_ = status;
        if (inputStatusAction_)
            inputStatusAction_->setText(status);
        syncMainWindow();
    });
    connect(input_, &InputSharingCoordinator::localPhysicalInput,
        this, &AppController::handleLocalPhysicalMouseActivity);
    connect(qApp, &QCoreApplication::aboutToQuit, input_, &InputSharingCoordinator::deactivate);
    layoutStore_.merge(config_.deviceId, inputBackend_->screens());
    screenChangeTimer_.setSingleShot(true);
    screenChangeTimer_.setInterval(200);
    connect(&screenChangeTimer_, &QTimer::timeout, this, &AppController::announcePresence);
    for (QScreen *screen : QGuiApplication::screens())
        watchScreen(screen);
    connect(qGuiApp, &QGuiApplication::screenAdded, this, [this](QScreen *screen) {
        watchScreen(screen);
        scheduleScreenChangeSync();
    });
    connect(qGuiApp, &QGuiApplication::screenRemoved, this, [this](QScreen *) {
        scheduleScreenChangeSync();
    });
    cursorReportTimer_.setInterval(CursorReportIntervalMs);
    connect(&cursorReportTimer_, &QTimer::timeout, this, &AppController::reportLocalCursor);
    updateInputCoordinator();

    clipboard_->start();
    if (config_.isComplete() && !config_.paused) {
        restartSync();
    } else if (!config_.isComplete()) {
        updateStatus(QStringLiteral("Complete setup in Settings"));
        showSettings();
    } else {
        updateStatus(QStringLiteral("Sync paused"));
    }
    syncMainWindow();
    window_->refreshPortForwardRules(config_.portForwardRules, {}, false);
    if (window_) {
        QList<MainWindow::DeviceInfo> devs;
        devs.append(MainWindow::DeviceInfo{config_.deviceId, QHostInfo::localHostName(), localLanAddress(),
            roleString(), true, config_.inputSharingEnabled});
        window_->refreshPortForwardRules(config_.portForwardRules, devs, false);
    }
    updates_->check(false);
    auto *presenceTimer = new QTimer(this);
    presenceTimer->setInterval(10000);
    connect(presenceTimer, &QTimer::timeout, this, &AppController::announcePresence);
    presenceTimer->start();
    announcePresence();
}

void AppController::buildUi()
{
    QIcon appIcon(QStringLiteral(":/icons/app-icon.png"));
    if (appIcon.isNull()) {
        appIcon = QIcon::fromTheme(
            QStringLiteral("io.github.qiudaomao.clipboardsync"),
            QIcon::fromTheme(QStringLiteral("edit-paste")));
    }
    QApplication::setWindowIcon(appIcon);

    window_ = new MainWindow(capabilities_.trayAvailable);
    connect(window_, &MainWindow::togglePauseRequested, this, &AppController::togglePauseSync);
    connect(window_, &MainWindow::reconnectRequested, this, [this] {
        config_.paused = false;
        config_.save();
        restartSync();
    });
    connect(window_, &MainWindow::inputSharingToggled, this, &AppController::setInputSharingEnabled);
    connect(window_, &MainWindow::controlDeviceSelected, this, &AppController::setControlDevice);
    connect(window_, &MainWindow::autoControlSelected, this, &AppController::setAutoControlDevice);
    connect(window_, &MainWindow::sendFilesRequested, this, &AppController::sendFilesToPeer);
    connect(window_, &MainWindow::useHistoryEntryRequested, this, [this](const QJsonObject &entry) {
        clipboard_->applyRemote(entry);
        publishClipboard(entry);
    });
    connect(window_, &MainWindow::clearHistoryRequested, this, [this] {
        history_.clear();
        window_->refreshHistory(history_);
    });
    connect(window_, &MainWindow::layoutViewActiveChanged, this, [this](bool active) {
        if (active) {
            if (layoutStore_.merge(config_.deviceId, inputBackend_->screens())) {
                updateInputCoordinator();
                if (config_.mode == AppConfig::Mode::Server)
                    broadcastLayout();
            }
            refreshLayoutDialog();
        }
        broadcastLayoutWatch(active);
        updateCursorReporting();
    });
    connect(window_, &MainWindow::layoutChanged, this, &AppController::applyLocalLayoutChange);
    connect(window_, &MainWindow::forgetDeviceRequested, this, &AppController::forgetDevice);
    connect(window_, &MainWindow::portForwardRulesCommitted, this, &AppController::commitPortForwardRulesDirect);
    connect(window_, &MainWindow::sleepDurationSelected, this, &AppController::setSleepPrevention);
    connect(window_, &MainWindow::sleepTimePlanChanged, this, &AppController::applySleepPreventionTimePlan);
    connect(window_, &MainWindow::lowBatteryGuardToggled, this, &AppController::setLowBatterySleepPreventionGuard);
    connect(window_, &MainWindow::settingsSaved, this, &AppController::applySettings);
    connect(window_, &MainWindow::launchAtLoginToggled, this, [this](bool enabled) {
        try {
            setLaunchAtLogin(enabled);
        } catch (const std::exception &error) {
            reportError(QStringLiteral("Could not update launch-at-login: %1").arg(QString::fromUtf8(error.what())));
        }
        syncMainWindow();
    });
    connect(window_, &MainWindow::checkUpdatesRequested, this, [this] { updates_->check(true); });
    connect(window_, &MainWindow::installUpdateRequested, updates_, &UpdateController::installOrOpen);
    connect(window_, &MainWindow::clipboardFilesPollRequested, this, [this] {
        if (window_)
            window_->refreshClipboardFiles(peekClipboardFileNames());
    });

    // Minimal system tray menu matching Windows:
    // Open Clipboard Sync, live status (+ action when needed), Send Files from Clipboard,
    // Input Sharing & Control Device, Pause/Resume Sync, Quit.
    auto *menu = new QMenu;
    QAction *openAction = menu->addAction(QStringLiteral("Open Clipboard Sync"));
    QFont boldFont = openAction->font();
    boldFont.setBold(true);
    openAction->setFont(boldFont);
    connect(openAction, &QAction::triggered, window_, &MainWindow::showAndActivate);

    menu->addSeparator();
    trayStatusAction_ = menu->addAction(QStringLiteral("Status: Stopped"));
    trayStatusAction_->setEnabled(false);
    trayStatusFixAction_ = menu->addAction(QStringLiteral("Complete Setup..."));
    connect(trayStatusFixAction_, &QAction::triggered, this, [this] {
        if (!config_.isComplete()) {
            showSettings();
        } else {
            config_.paused = false;
            config_.save();
            restartSync();
        }
    });

    menu->addSeparator();
    sendFilesMenu_ = menu->addMenu(QStringLiteral("Send Files from Clipboard"));
    connect(menu, &QMenu::aboutToShow, this, &AppController::rebuildSendFilesMenu);
    rebuildSendFilesMenu();

    menu->addSeparator();
    inputStatusAction_ = menu->addAction(QStringLiteral("Input sharing is off"));
    inputStatusAction_->setEnabled(false);
    inputSharingAction_ = menu->addAction(QStringLiteral("Enable Input Sharing"));
    inputSharingAction_->setCheckable(true);
    inputSharingAction_->setChecked(config_.inputSharingEnabled);
    connect(inputSharingAction_, &QAction::triggered, this, &AppController::toggleInputSharing);
    controlDeviceMenu_ = menu->addMenu(QStringLiteral("Control Device"));
    rebuildControlDeviceMenu();

    menu->addSeparator();
    pauseAction_ = menu->addAction(QStringLiteral("Pause Sync"));
    connect(pauseAction_, &QAction::triggered, this, &AppController::togglePauseSync);

    menu->addSeparator();
    menu->addAction(QStringLiteral("Quit"), this, [this] {
        if (window_)
            window_->setAllowQuit(true);
        qApp->quit();
    });

    QIcon trayIcon(QStringLiteral(":/icons/tray-icon.png"));
    if (trayIcon.isNull())
        trayIcon = appIcon;
    tray_ = new QSystemTrayIcon(trayIcon, this);
    tray_->setToolTip(QStringLiteral("Clipboard Sync"));
    tray_->setContextMenu(menu);
    connect(tray_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick)
            window_->showAndActivate();
    });
    if (capabilities_.trayAvailable)
        tray_->show();

    window_->showAndActivate();
}

void AppController::syncMainWindow()
{
    if (!window_)
        return;

    MainWindow::UiState state;
    state.config = config_;
    state.statusText = lastStatusText_;
    state.inputStatusText = lastInputStatusText_;
    state.localLanAddress = localLanAddress();
    state.sessionSummary = QStringLiteral("%1 · %2").arg(capabilities_.sessionName(), capabilities_.desktop);
    state.capabilityLimitations = capabilities_.limitations;
    state.peerCount = peerCount_;
    state.needsSetup = !config_.isComplete();
    state.isPaused = config_.paused;
    state.isTransportActive = transportActive_;
    state.launchAtLogin = launchAtLoginEnabled();
    state.effectiveControlDeviceId = effectiveControlDeviceId();
    state.clipboardFileNames = peekClipboardFileNames();
    state.sleepSelection = sleepPrevention_->selection();
    state.sleepStatusText = sleepPreventionStatusText();
    if (sleepPrevention_->suspensionReason() != SleepPreventionSuspensionReason::None)
        state.sleepSuspension = sleepPrevention_->suspensionReason();
    state.lowBatteryGuard = sleepPrevention_->lowBatteryGuardEnabled();
    state.sleepTimePlan = sleepPrevention_->timePlan();
    state.installSourceName = updates_->installSourceName();

    state.devices.append(MainWindow::DeviceInfo{
        config_.deviceId,
        QHostInfo::localHostName(),
        state.localLanAddress,
        roleString(),
        true,
        config_.inputSharingEnabled
    });
    QStringList peerIds = devices_.keys();
    std::sort(peerIds.begin(), peerIds.end(), [this](const QString &a, const QString &b) {
        return deviceDisplayName(a).localeAwareCompare(deviceDisplayName(b)) < 0;
    });
    for (const QString &id : peerIds) {
        const PeerDevice &peer = devices_.value(id);
        state.devices.append(MainWindow::DeviceInfo{
            id,
            peer.name.isEmpty() ? QStringLiteral("Unknown Device") : peer.name,
            peer.address,
            peer.role,
            false,
            peer.inputEnabled
        });
    }

    window_->refreshState(state);
    window_->refreshPortForwardRules(config_.portForwardRules, state.devices, false);

    // Sync minimal tray items too
    if (trayStatusAction_) {
        const QString symbol = state.needsSetup
            ? QStringLiteral("⚠")
            : (peerCount_ > 0 ? QStringLiteral("●") : (!transportActive_ ? QStringLiteral("○") : QStringLiteral("◌")));
        trayStatusAction_->setText(QStringLiteral("%1 Status: %2").arg(symbol, lastStatusText_));
    }
    if (trayStatusFixAction_) {
        trayStatusFixAction_->setVisible(!config_.paused && (state.needsSetup || !transportActive_));
        trayStatusFixAction_->setText(state.needsSetup ? QStringLiteral("Complete Setup...") : QStringLiteral("Reconnect"));
    }
    if (pauseAction_) {
        pauseAction_->setVisible(!state.needsSetup);
        pauseAction_->setText((config_.paused || !transportActive_)
            ? QStringLiteral("Resume Sync")
            : QStringLiteral("Pause Sync"));
    }
    rebuildSendFilesMenu();
}

void AppController::rebuildSendFilesMenu()
{
    if (!sendFilesMenu_)
        return;
    sendFilesMenu_->clear();
    const QStringList names = peekClipboardFileNames();
    if (names.isEmpty()) {
        sendFilesMenu_->setTitle(QStringLiteral("Send Files from Clipboard (no file copied)"));
        sendFilesMenu_->setEnabled(false);
        return;
    }
    const QString summary = names.size() > 1
        ? QStringLiteral("%1 +%2").arg(names.first()).arg(names.size() - 1)
        : names.first();
    sendFilesMenu_->setTitle(QStringLiteral("Send Files from Clipboard (%1)").arg(summary));
    sendFilesMenu_->setEnabled(true);

    if (devices_.isEmpty()) {
        sendFilesMenu_->addAction(QStringLiteral("No Connected Devices"))->setEnabled(false);
        return;
    }
    QStringList peerIds = devices_.keys();
    std::sort(peerIds.begin(), peerIds.end(), [this](const QString &a, const QString &b) {
        return deviceDisplayName(a).localeAwareCompare(deviceDisplayName(b)) < 0;
    });
    for (const QString &id : peerIds) {
        const QString title = deviceDisplayName(id);
        connect(sendFilesMenu_->addAction(title), &QAction::triggered, this, [this, id, title] {
            sendFilesToPeer(id, title);
        });
    }
}

void AppController::togglePauseSync()
{
    config_.paused = !config_.paused;
    config_.save();
    if (config_.paused) {
        transport_->stop();
        transportActive_ = false;
        peerCount_ = 0;
        updateStatus(QStringLiteral("Sync paused"));
        updateInputCoordinator();
    } else {
        restartSync();
    }
    syncMainWindow();
}

void AppController::setSleepPrevention(SleepPreventionDuration duration)
{
    QDateTime expiration;
    try {
        expiration = sleepPrevention_->setDuration(duration);
    } catch (const std::exception &error) {
        reportSleepPreventionError(QString::fromUtf8(error.what()));
        return;
    }
    config_.sleepPreventionDuration = duration;
    config_.sleepPreventionUntil = expiration;
    config_.save();
    updateSleepPreventionMenu();
}

void AppController::applySleepPreventionTimePlan(const SleepTimePlan &plan)
{
    try {
        sleepPrevention_->setTimePlan(plan);
    } catch (const std::exception &error) {
        reportSleepPreventionError(QString::fromUtf8(error.what()));
        return;
    }
    config_.sleepPreventionTimePlan = plan;
    config_.save();
    updateSleepPreventionMenu();
}

void AppController::setLowBatterySleepPreventionGuard(bool enabled)
{
    try {
        sleepPrevention_->setLowBatteryGuardEnabled(enabled);
    } catch (const std::exception &error) {
        reportSleepPreventionError(QString::fromUtf8(error.what()));
        return;
    }
    config_.disableSleepPreventionBelow20PercentOnBattery = enabled;
    config_.save();
    updateSleepPreventionMenu();
}

void AppController::updateSleepPreventionMenu()
{
    syncMainWindow();
}

QString AppController::sleepPreventionStatusText() const
{
    const bool paused = sleepPrevention_->suspensionReason()
        != SleepPreventionSuspensionReason::None;
    switch (sleepPrevention_->selection()) {
    case SleepPreventionDuration::Disabled:
        return QStringLiteral("Status: Off");
    case SleepPreventionDuration::Forever:
        return paused
            ? QStringLiteral("Status: Paused — Forever selected")
            : QStringLiteral("Status: On — Forever");
    case SleepPreventionDuration::TimePlan:
        // The battery pause only matters while the plan would otherwise be preventing sleep;
        // outside every planned hour, reporting "Paused" would blame the wrong thing.
        if (sleepPrevention_->timePlan().isEmpty())
            return QStringLiteral("Status: Off — Time Plan has no selected hours");
        if (!sleepPrevention_->isInsideTimePlan())
            return QStringLiteral("Status: Off — outside the Time Plan");
        return paused
            ? QStringLiteral("Status: Paused — Time Plan")
            : QStringLiteral("Status: On — Time Plan");
    case SleepPreventionDuration::OneHour:
    case SleepPreventionDuration::TwoHours:
    case SleepPreventionDuration::FourHours:
    case SleepPreventionDuration::SixHours:
    case SleepPreventionDuration::EightHours:
        break;
    }

    if (!sleepPrevention_->expiresAt().isValid())
        throw std::logic_error("A timed sleep-prevention selection has no expiration");
    const qint64 remainingSeconds = std::max<qint64>(0,
        QDateTime::currentDateTimeUtc().secsTo(sleepPrevention_->expiresAt().toUTC()));
    const qint64 remainingMinutes = (remainingSeconds + 59) / 60;
    const qint64 hours = remainingMinutes / 60;
    const qint64 minutes = remainingMinutes % 60;
    if (hours > 0) {
        return paused
            ? QStringLiteral("Status: Paused — %1 h %2 min remaining").arg(hours).arg(minutes)
            : QStringLiteral("Status: %1 h %2 min remaining").arg(hours).arg(minutes);
    }
    return paused
        ? QStringLiteral("Status: Paused — %1 min remaining").arg(minutes)
        : QStringLiteral("Status: %1 min remaining").arg(minutes);
}

void AppController::reportSleepPreventionError(const QString &details)
{
    qCritical().noquote() << "System sleep prevention failed:" << details;
    QMessageBox::critical(window_, QStringLiteral("Could Not Update Sleep Prevention"),
        QStringLiteral("Clipboard Sync could not update system sleep prevention:\n\n%1").arg(details));
    updateSleepPreventionMenu();
}

void AppController::showSettings()
{
    if (!window_)
        return;
    window_->navigateTo(MainWindow::Section::Settings, !config_.isComplete());
    window_->showAndActivate();
}

void AppController::applySettings(const AppConfig &nextConfig)
{
    config_ = nextConfig;
    config_.save();
    restartSync();
    updateInputCoordinator(true);
    syncMainWindow();
}

void AppController::restartSync()
{
    try {
        transport_->start(config_);
        transportActive_ = true;
        files_->cancelAll();
        portForward_->stop();
        portForward_->configure(config_.deviceId, config_.portForwardRules, knownDeviceIds());
    } catch (const std::exception &error) {
        transportActive_ = false;
        reportError(QStringLiteral("Could not start sync: %1").arg(QString::fromUtf8(error.what())));
    }
    syncMainWindow();
}

void AppController::publishClipboard(QJsonObject message)
{
    addHistory(message);
    if (config_.paused || !config_.isComplete())
        return;
    message.insert(QStringLiteral("origin"), config_.deviceId);
    // An image is the one large clipboard payload, so it ships as a binary BulkFrame with the
    // pixels as raw bytes instead of base64 inside JSON. Text and the inline-files path stay on the
    // JSON envelope, where their size makes the binary framing pointless.
    if (message.value(QStringLiteral("kind")).toString() == QStringLiteral("image")) {
        publishClipboardImage(message);
        return;
    }
    publishEncrypted(message, false);
}

void AppController::publishClipboardImage(const QJsonObject &message)
{
    QJsonObject image = message.value(QStringLiteral("image")).toObject();
    const QByteArray pixels = QByteArray::fromBase64(
        image.value(QStringLiteral("dataBase64")).toString().toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
    // The metadata carries the image with an emptied blob; the pixels ride as the frame payload.
    image.insert(QStringLiteral("dataBase64"), QString());
    QJsonObject meta = message;
    meta.insert(QStringLiteral("image"), image);
    publishBulk(BulkFrame::Kind::ClipboardImage, meta, QString(), pixels);
}

void AppController::publishFileChunk(const QJsonObject &meta, const QString &target, const QByteArray &data)
{
    publishBulk(BulkFrame::Kind::FileChunk, meta, target, data);
}

void AppController::publishBulk(BulkFrame::Kind kind, const QJsonObject &meta, const QString &target, const QByteArray &payload)
{
    if (config_.paused || !config_.isComplete())
        return;
    try {
        const QByteArray metaJson = QJsonDocument(meta).toJson(QJsonDocument::Compact);
        transport_->sendBinary(
            BulkFrame::encode(kind, metaJson, config_.deviceId, target, payload, config_.password, config_.encryptTransport),
            target);
    } catch (const std::exception &error) {
        reportError(QStringLiteral("Could not encode outgoing payload: %1").arg(QString::fromUtf8(error.what())));
    }
}

void AppController::addHistory(const QJsonObject &message)
{
    const QString kind = message.value(QStringLiteral("kind")).toString();
    if (kind != QStringLiteral("text") && kind != QStringLiteral("image"))
        return;
    QJsonObject entry = message;
    entry.remove(QStringLiteral("origin"));
    entry.insert(QStringLiteral("sentAt"), QDateTime::currentMSecsSinceEpoch() / 1000.0);
    QJsonObject stableNew = entry;
    stableNew.remove(QStringLiteral("sentAt"));
    for (int index = 0; index < history_.size(); ++index) {
        QJsonObject stableOld = history_.at(index);
        stableOld.remove(QStringLiteral("sentAt"));
        if (stableOld == stableNew) {
            history_.removeAt(index);
            break;
        }
    }
    history_.prepend(entry);
    while (history_.size() > 10)
        history_.removeLast();
    if (window_)
        window_->refreshHistory(history_);
}

QString AppController::historyTitle(const QJsonObject &message)
{
    const QString timestamp = QDateTime::fromMSecsSinceEpoch(
        static_cast<qint64>(message.value(QStringLiteral("sentAt")).toDouble() * 1000))
        .toString(QStringLiteral("HH:mm"));
    if (message.value(QStringLiteral("kind")).toString() == QStringLiteral("image")) {
        const int size = message.value(QStringLiteral("image")).toObject().value(QStringLiteral("size")).toInt();
        const QString formatted = size >= 1024 * 1024
            ? QStringLiteral("%1 MB").arg(size / 1024.0 / 1024.0, 0, 'f', 1)
            : QStringLiteral("%1 KB").arg(std::max(1, size / 1024));
        return QStringLiteral("%1  Image (%2)").arg(timestamp, formatted);
    }
    QString compact = message.value(QStringLiteral("text")).toString().simplified();
    if (compact.size() > 42)
        compact = compact.left(42) + QStringLiteral("…");
    return QStringLiteral("%1  %2").arg(timestamp, compact.isEmpty() ? QStringLiteral("Text") : compact);
}

void AppController::publishEncrypted(QJsonObject message, bool realtime, const QString &target)
{
    if (config_.paused || !config_.isComplete()) return;
    try {
        // The password always authenticates the message; the checkbox only
        // chooses between AES-GCM encryption and the cheaper HMAC-signed
        // plaintext envelope for trusted networks.
        const QByteArray plaintext = QJsonDocument(message).toJson(QJsonDocument::Compact);
        QJsonObject envelope = config_.encryptTransport
            ? CryptoBox::encrypt(plaintext, config_.password, realtime)
            : CryptoBox::sign(plaintext, config_.password);
        envelope.insert(QStringLiteral("from"), config_.deviceId);
        if (!target.isEmpty()) envelope.insert(QStringLiteral("to"), target);
        transport_->send(QString::fromUtf8(QJsonDocument(envelope).toJson(QJsonDocument::Compact)), target);
    } catch (const std::exception &error) {
        reportError(QStringLiteral("Could not encode outgoing message: %1").arg(QString::fromUtf8(error.what())));
    }
}

void AppController::publishTunnelData(const QString &connectionId, const QString &target, const QByteArray &payload)
{
    if (config_.paused || !config_.isComplete()) return;
    try {
        transport_->sendBinary(
            TunnelFrame::encode(connectionId, config_.deviceId, target, payload,
                config_.password, config_.encryptTransport),
            target);
    } catch (const std::exception &error) {
        reportError(QStringLiteral("Could not encode tunnel data: %1").arg(QString::fromUtf8(error.what())));
    }
}

void AppController::handleBinaryFrame(const QByteArray &frame)
{
    // A binary frame is either a port-forward `data` chunk (TunnelFrame) or a large clipboard/file
    // payload (BulkFrame); the first wire byte says which.
    if (BulkFrame::isBulkFrame(frame)) {
        handleBulkFrame(frame);
        return;
    }
    const TunnelFrame::Decoded decoded = TunnelFrame::decode(frame, config_.password);
    // Wrong password, tampering, or a malformed frame: drop it silently, exactly as the envelope
    // path does for a payload it cannot authenticate.
    if (!decoded.valid || decoded.origin == config_.deviceId || decoded.target != config_.deviceId)
        return;
    portForward_->handleData(decoded.connectionId, decoded.payload);
}

void AppController::handleBulkFrame(const QByteArray &frame)
{
    const BulkFrame::Decoded decoded = BulkFrame::decode(frame, config_.password);
    // A clipboard image is a broadcast (empty target); a file chunk is addressed to us.
    if (!decoded.valid || decoded.origin == config_.deviceId
        || (!decoded.target.isEmpty() && decoded.target != config_.deviceId))
        return;

    const QJsonObject meta = QJsonDocument::fromJson(decoded.meta).object();
    switch (decoded.kind) {
    case BulkFrame::Kind::ClipboardImage: {
        if (!decoded.target.isEmpty())
            return;
        // Rebuild the message the existing clipboard path expects: the metadata's image with its
        // emptied dataBase64 refilled from the raw frame bytes.
        QJsonObject image = meta.value(QStringLiteral("image")).toObject();
        image.insert(QStringLiteral("dataBase64"), QString::fromLatin1(decoded.payload.toBase64()));
        QJsonObject message = meta;
        message.insert(QStringLiteral("image"), image);
        if (clipboard_->applyRemote(message))
            addHistory(message);
        break;
    }
    case BulkFrame::Kind::FileChunk:
        files_->handleChunk(meta, decoded.payload);
        break;
    }
}

void AppController::announcePresence()
{
    // Keep our own screens registered (covers monitor hot-plug and scale changes)
    // before the hello advertises them.
    if (layoutStore_.merge(config_.deviceId, inputBackend_->screens())) {
        qInfo() << "Local screen geometry changed; refreshing layout and announcing";
        refreshLayoutDialog();
        updateInputCoordinator();
        if (config_.mode == AppConfig::Mode::Server)
            broadcastLayout();
    }
    sendInputHello();
    if (config_.mode == AppConfig::Mode::Server) publishPortForwards();
}

void AppController::watchScreen(QScreen *screen)
{
    if (!screen)
        return;
    connect(screen, &QScreen::geometryChanged, this, [this](const QRect &) {
        scheduleScreenChangeSync();
    });
    connect(screen, &QScreen::logicalDotsPerInchChanged, this, [this](qreal) {
        scheduleScreenChangeSync();
    });
}

void AppController::scheduleScreenChangeSync()
{
    screenChangeTimer_.start();
}

void AppController::commitPortForwardRulesDirect(const QJsonArray &rules)
{
    config_.portForwardRules = rules;
    config_.save();
    portForward_->configure(config_.deviceId, config_.portForwardRules, knownDeviceIds());
    publishPortForwards();
}

void AppController::publishPortForwards()
{
    QJsonObject message{{QStringLiteral("type"), QStringLiteral("input")},
        {QStringLiteral("origin"), config_.deviceId}, {QStringLiteral("kind"), QStringLiteral("forwards")},
        {QStringLiteral("role"), roleString()},
        {QStringLiteral("forwards"), config_.portForwardRules},
        {QStringLiteral("sentAt"), QDateTime::currentMSecsSinceEpoch() / 1000.0}};
    publishEncrypted(message, true);
}

bool AppController::launchAtLoginEnabled() const
{
    const bool flatpak = !qEnvironmentVariable("FLATPAK_ID").isEmpty();
    const QString config = flatpak ? QDir::homePath() + QStringLiteral("/.config")
                                   : QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
    return QFile::exists(config + QStringLiteral("/autostart/io.github.qiudaomao.clipboardsync.desktop"));
}

void AppController::setLaunchAtLogin(bool enabled)
{
    const bool flatpak = !qEnvironmentVariable("FLATPAK_ID").isEmpty();
    const QString config = flatpak ? QDir::homePath() + QStringLiteral("/.config")
                                   : QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
    const QString directory = config + QStringLiteral("/autostart");
    const QString path = directory + QStringLiteral("/io.github.qiudaomao.clipboardsync.desktop");
    if (!enabled) {
        if (QFile::exists(path) && !QFile::remove(path)) throw std::runtime_error("failed to remove autostart entry");
        return;
    }
    if (!QDir().mkpath(directory)) throw std::runtime_error("failed to create autostart directory");
    QString executable = QCoreApplication::applicationFilePath();
    executable.replace(u'\\', QStringLiteral("\\\\")).replace(u' ', QStringLiteral("\\ "));
    const QByteArray desktop = QStringLiteral("[Desktop Entry]\nType=Application\nName=Clipboard Sync\nExec=%1\nTerminal=false\nX-GNOME-Autostart-enabled=true\n")
        .arg(executable).toUtf8();
    QSaveFile output(path);
    if (!output.open(QIODevice::WriteOnly) || output.write(desktop) != desktop.size() || !output.commit())
        throw std::runtime_error("failed to write autostart entry");
}

QStringList AppController::peekClipboardFileNames() const
{
    const QStringList paths = clipboard_->filePaths();
    QStringList names;
    for (const QString &path : paths) {
        const QFileInfo fi(path);
        if (fi.isFile())
            names.append(fi.fileName());
    }
    return names;
}

void AppController::sendFilesToPeer(const QString &targetId, const QString &targetName)
{
    const QStringList paths = clipboard_->filePaths();
    if (paths.isEmpty()) {
        updateStatus(QStringLiteral("Copy one or more files to the clipboard first"));
        return;
    }
    files_->sendFiles(paths, targetId, targetName);
}

void AppController::receiveEnvelope(const QString &payload)
{
    try {
        QJsonParseError error;
        const QJsonDocument envelopeDocument = QJsonDocument::fromJson(payload.toUtf8(), &error);
        if (error.error != QJsonParseError::NoError || !envelopeDocument.isObject())
            throw std::runtime_error("Malformed WebSocket JSON message");
        // Both envelope kinds prove knowledge of the sync password, so either
        // is accepted regardless of this device's own transport setting.
        const QString envelopeType = envelopeDocument.object().value(QStringLiteral("type")).toString();
        QByteArray plaintext;
        if (envelopeType == QStringLiteral("encrypted"))
            plaintext = CryptoBox::decrypt(envelopeDocument.object(), config_.password);
        else if (envelopeType == QStringLiteral("signed"))
            plaintext = CryptoBox::verify(envelopeDocument.object(), config_.password);
        else
            throw std::runtime_error("Unauthenticated message rejected");
        const QJsonDocument messageDocument = QJsonDocument::fromJson(plaintext, &error);
        if (error.error != QJsonParseError::NoError || !messageDocument.isObject())
            throw std::runtime_error("Malformed authenticated JSON message");
        const QJsonObject message = messageDocument.object();
        if (message.value(QStringLiteral("origin")).toString() == config_.deviceId)
            return;
        const QString type = message.value(QStringLiteral("type")).toString();
        if (type == QStringLiteral("clipboard")) {
            if (clipboard_->applyRemote(message))
                addHistory(message);
        }
        else if (type == QStringLiteral("file") && message.value(QStringLiteral("target")).toString() == config_.deviceId)
            files_->handle(message);
        else if (type == QStringLiteral("tunnel") && message.value(QStringLiteral("target")).toString() == config_.deviceId)
            portForward_->handle(message);
        else if (type == QStringLiteral("input"))
            handleInputMessage(message);
    } catch (const std::exception &error) {
        reportError(QStringLiteral("Rejected incoming message: %1").arg(QString::fromUtf8(error.what())));
    }
}

void AppController::handleInputMessage(const QJsonObject &message)
{
    const QString kind = message.value(QStringLiteral("kind")).toString();
    const QString target = message.value(QStringLiteral("target")).toString();
    if (!target.isEmpty() && target != config_.deviceId
        && kind != QStringLiteral("layoutForget")) // forget carries the victim in target
        return;

    if (RealtimeInputKinds.contains(kind)) {
        input_->handle(message);
        return;
    }
    if (kind == QStringLiteral("cursor")) {
        handleCursorMessage(message);
        return;
    }

    rememberInputDevice(message);

    if (kind == QStringLiteral("autoControlActivity")) {
        handleAutoControlActivity(message);
        return;
    }

    if (kind == QStringLiteral("config")) {
        handleInputConfig(message);
        return;
    }
    if (kind == QStringLiteral("layout")) {
        handleLayoutMessage(message);
        return;
    }
    if (kind == QStringLiteral("layoutForget")) {
        handleLayoutForget(message);
        return;
    }
    if (kind == QStringLiteral("layoutWatch")) {
        handleLayoutWatch(message);
        return;
    }
    if (kind == QStringLiteral("forwards")) {
        const QString role = message.value(QStringLiteral("role")).toString();
        if ((config_.mode == AppConfig::Mode::ChildDevice && role == QStringLiteral("server"))
            || (config_.mode == AppConfig::Mode::Server && role == QStringLiteral("client"))) {
            config_.portForwardRules = message.value(QStringLiteral("forwards")).toArray();
            config_.save();
            portForward_->configure(config_.deviceId, config_.portForwardRules, knownDeviceIds());
            if (config_.mode == AppConfig::Mode::Server) {
                QJsonObject accepted = message;
                accepted.insert(QStringLiteral("origin"), config_.deviceId);
                accepted.insert(QStringLiteral("role"), QStringLiteral("server"));
                publishEncrypted(accepted, true);
            }
            if (window_) {
                QList<MainWindow::DeviceInfo> devs;
                devs.append(MainWindow::DeviceInfo{config_.deviceId, QHostInfo::localHostName(), localLanAddress(),
                    roleString(), true, config_.inputSharingEnabled});
                for (auto it = devices_.cbegin(); it != devices_.cend(); ++it) {
                    devs.append(MainWindow::DeviceInfo{it.key(), it->name, it->address, it->role, false, it->inputEnabled});
                }
                window_->refreshPortForwardRules(config_.portForwardRules, devs, true);
            }
        }
        return;
    }
    if (kind == QStringLiteral("hello")) {
        if (config_.mode == AppConfig::Mode::ChildDevice
            && message.value(QStringLiteral("role")).toString() == QStringLiteral("server")) {
            const QString controlDeviceId = message.value(QStringLiteral("controlDeviceId")).toString();
            const bool controlDeviceAuto = message.value(QStringLiteral("controlDeviceAuto")).toBool(false);
            if (!controlDeviceId.isEmpty()
                && (config_.controlDeviceId != controlDeviceId || config_.controlDeviceAuto != controlDeviceAuto)) {
                qInfo().noquote() << "Adopting server control device:" << controlDeviceId.left(8);
                config_.controlDeviceId = controlDeviceId;
                config_.controlDeviceAuto = controlDeviceAuto;
                config_.save();
                updateInputCoordinator();
            }
        }
        input_->handle(message);
        if (config_.mode == AppConfig::Mode::Server)
            sendInputHello();
    }
}

void AppController::rememberInputDevice(const QJsonObject &message)
{
    const QString origin = message.value(QStringLiteral("origin")).toString();
    if (origin.isEmpty() || origin == config_.deviceId)
        return;
    const bool wasOffline = !devices_.contains(origin);
    PeerDevice device = devices_.value(origin);
    const auto previousEnabled = device.inputEnabled;
    const QString previousName = device.name;
    const QString previousAddress = device.address;
    if (message.contains(QStringLiteral("enabled")) && message.value(QStringLiteral("enabled")).isBool())
        device.inputEnabled = message.value(QStringLiteral("enabled")).toBool();
    const QString name = message.value(QStringLiteral("deviceName")).toString();
    if (!name.isEmpty())
        device.name = name;
    const QString address = message.value(QStringLiteral("deviceAddress")).toString();
    if (!address.isEmpty())
        device.address = address;
    const QString role = message.value(QStringLiteral("role")).toString();
    if (!role.isEmpty())
        device.role = role;
    device.lastSeenMs = QDateTime::currentMSecsSinceEpoch();
    devices_.insert(origin, device);

    bool layoutChanged = false;
    if (message.contains(QStringLiteral("screens")) && message.value(QStringLiteral("screens")).isArray()) {
        QList<ScreenMetrics> screens;
        for (const auto &value : message.value(QStringLiteral("screens")).toArray())
            if (value.isObject())
                screens.append(ScreenMetrics::fromJson(value.toObject()));
        layoutChanged = layoutStore_.merge(origin, screens);
        if (layoutChanged && config_.mode == AppConfig::Mode::Server)
            broadcastLayout();
    }
    if (layoutChanged || wasOffline || device.inputEnabled != previousEnabled
        || device.name != previousName || device.address != previousAddress) {
        refreshLayoutDialog();
        updateInputCoordinator();
    }
    if (wasOffline)
        portForward_->configure(config_.deviceId, config_.portForwardRules, knownDeviceIds());
}

void AppController::handleInputConfig(const QJsonObject &message)
{
    const QString role = message.value(QStringLiteral("role")).toString();
    const QString controlDeviceId = message.value(QStringLiteral("controlDeviceId")).toString();
    const bool controlDeviceAuto = message.value(QStringLiteral("controlDeviceAuto")).toBool(false);
    const auto apply = [this, &controlDeviceId, controlDeviceAuto] {
        if (controlDeviceId.isEmpty()
            || (config_.controlDeviceId == controlDeviceId && config_.controlDeviceAuto == controlDeviceAuto))
            return false;
        config_.controlDeviceId = controlDeviceId;
        config_.controlDeviceAuto = controlDeviceAuto;
        config_.save();
        updateInputCoordinator();
        return true;
    };
    if (config_.mode == AppConfig::Mode::Server) {
        if (role != QStringLiteral("client"))
            return;
        apply();
        sendInputConfig();
    } else if (role == QStringLiteral("server")) {
        apply();
    }
}

void AppController::handleAutoControlActivity(const QJsonObject &message)
{
    const QString origin = message.value(QStringLiteral("origin")).toString();
    if (config_.mode != AppConfig::Mode::Server)
        return;
    if (message.value(QStringLiteral("role")).toString() != QStringLiteral("client")
        || !config_.inputSharingEnabled || !config_.controlDeviceAuto
        || !devices_.contains(origin) || devices_.value(origin).inputEnabled != true) {
        qInfo().noquote() << "Ignoring Auto-control physical mouse activity from" << origin.left(8);
        return;
    }
    electAutoControlDevice(origin);
}

void AppController::handleLocalPhysicalMouseActivity()
{
    if (!config_.controlDeviceAuto || !config_.inputSharingEnabled || peerCount_ == 0)
        return;
    if (config_.mode == AppConfig::Mode::Server) {
        electAutoControlDevice(config_.deviceId);
        return;
    }
    if (config_.paused || !config_.isComplete())
        return;
    qInfo() << "Requesting Auto control election from local physical mouse input";
    QJsonObject message{{QStringLiteral("type"), QStringLiteral("input")},
        {QStringLiteral("origin"), config_.deviceId}, {QStringLiteral("kind"), QStringLiteral("autoControlActivity")},
        {QStringLiteral("role"), roleString()},
        {QStringLiteral("sentAt"), QDateTime::currentMSecsSinceEpoch() / 1000.0}};
    publishEncrypted(message, true);
}

void AppController::electAutoControlDevice(const QString &deviceId)
{
    if (!config_.controlDeviceAuto || config_.controlDeviceId == deviceId)
        return;
    config_.controlDeviceId = deviceId;
    config_.save();
    qInfo().noquote() << "Auto control elected" << deviceId.left(8)
                      << "after local physical mouse input";
    updateInputCoordinator();
    sendInputConfig();
}

void AppController::handleLayoutMessage(const QJsonObject &message)
{
    if (!message.value(QStringLiteral("layout")).isArray())
        return;
    const auto layout = ScreenLayoutStore::listFromJson(message.value(QStringLiteral("layout")).toArray());
    const QString role = message.value(QStringLiteral("role")).toString();
    if (config_.mode == AppConfig::Mode::Server) {
        if (role != QStringLiteral("client"))
            return;
        layoutStore_.applyPositionUpdates(layout);
        broadcastLayout();
    } else {
        if (role != QStringLiteral("server"))
            return;
        layoutStore_.applySnapshot(layout);
    }
    refreshLayoutDialog();
    updateInputCoordinator();
}

void AppController::handleLayoutForget(const QJsonObject &message)
{
    if (config_.mode != AppConfig::Mode::Server)
        return;
    const QString target = message.value(QStringLiteral("target")).toString();
    if (target.isEmpty())
        return;
    devices_.remove(target);
    layoutWatchers_.remove(target);
    if (layoutStore_.remove(target))
        broadcastLayout();
    refreshLayoutDialog();
    updateInputCoordinator();
}

void AppController::handleLayoutWatch(const QJsonObject &message)
{
    const QString origin = message.value(QStringLiteral("origin")).toString();
    if (message.value(QStringLiteral("enabled")).toBool())
        layoutWatchers_.insert(origin);
    else
        layoutWatchers_.remove(origin);
    updateCursorReporting();
}

void AppController::handleCursorMessage(const QJsonObject &message)
{
    if (!window_ || !window_->isLayoutViewActive())
        return;
    const QJsonObject cursor = message.value(QStringLiteral("cursor")).toObject();
    const QString origin = message.value(QStringLiteral("origin")).toString();
    const QString screenId = cursor.value(QStringLiteral("screenId")).toString();
    const QString key = origin + QStringLiteral("\x1f") + screenId;
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    if (nowMs - lastCursorReceivedAtMs_.value(key, 0) < CursorReceiveIntervalMs)
        return;
    lastCursorReceivedAtMs_.insert(key, nowMs);
    window_->updateRemoteCursor(origin, screenId,
        cursor.value(QStringLiteral("normalizedX")).toDouble(),
        cursor.value(QStringLiteral("normalizedY")).toDouble());
}

void AppController::updateInputCoordinator(bool sendHello)
{
    InputSharingCoordinator::Settings settings;
    settings.enabled = config_.inputSharingEnabled;
    settings.controlDeviceId = config_.controlDeviceId;
    settings.controlDeviceAuto = config_.controlDeviceAuto;
    settings.reverseMouseVerticalScroll = config_.reverseMouseVerticalScroll;
    settings.modifierMap = config_.keyboardModifierMap;
    input_->update(settings, roleString(), peerCount_, deviceEnabledMap(), deviceDisplayNames());
    if (inputSharingAction_) {
        const QSignalBlocker blocker(inputSharingAction_);
        inputSharingAction_->setChecked(config_.inputSharingEnabled);
    }
    if (controlDeviceMenu_)
        rebuildControlDeviceMenu();
    syncMainWindow();
    if (sendHello)
        sendInputHello();
}

void AppController::sendInputHello()
{
    if (config_.paused || !config_.isComplete())
        return;
    publishEncrypted(input_->makeHello(QHostInfo::localHostName(), localLanAddress()), true);
}

void AppController::sendInputConfig()
{
    QJsonObject message{{QStringLiteral("type"), QStringLiteral("input")},
        {QStringLiteral("origin"), config_.deviceId}, {QStringLiteral("kind"), QStringLiteral("config")},
        {QStringLiteral("role"), roleString()},
        {QStringLiteral("deviceName"), QHostInfo::localHostName()},
        {QStringLiteral("controlDeviceId"), effectiveControlDeviceId()},
        {QStringLiteral("controlDeviceAuto"), config_.controlDeviceAuto},
        {QStringLiteral("sentAt"), QDateTime::currentMSecsSinceEpoch() / 1000.0}};
    const QString address = localLanAddress();
    if (!address.isEmpty())
        message.insert(QStringLiteral("deviceAddress"), address);
    publishEncrypted(message, true);
}

void AppController::broadcastLayout()
{
    QJsonObject message{{QStringLiteral("type"), QStringLiteral("input")},
        {QStringLiteral("origin"), config_.deviceId}, {QStringLiteral("kind"), QStringLiteral("layout")},
        {QStringLiteral("role"), roleString()},
        {QStringLiteral("layout"), layoutStore_.snapshotJson()},
        {QStringLiteral("sentAt"), QDateTime::currentMSecsSinceEpoch() / 1000.0}};
    publishEncrypted(message, true);
}

void AppController::sendLayoutRequest(const QList<ScreenLayoutEntry> &entries)
{
    QJsonArray layout;
    for (const auto &entry : entries)
        layout.append(entry.toJson());
    QJsonObject message{{QStringLiteral("type"), QStringLiteral("input")},
        {QStringLiteral("origin"), config_.deviceId}, {QStringLiteral("kind"), QStringLiteral("layout")},
        {QStringLiteral("role"), roleString()}, {QStringLiteral("layout"), layout},
        {QStringLiteral("sentAt"), QDateTime::currentMSecsSinceEpoch() / 1000.0}};
    publishEncrypted(message, true);
}

void AppController::sendLayoutForget(const QString &deviceId)
{
    QJsonObject message{{QStringLiteral("type"), QStringLiteral("input")},
        {QStringLiteral("origin"), config_.deviceId}, {QStringLiteral("target"), deviceId},
        {QStringLiteral("kind"), QStringLiteral("layoutForget")}, {QStringLiteral("role"), roleString()},
        {QStringLiteral("sentAt"), QDateTime::currentMSecsSinceEpoch() / 1000.0}};
    publishEncrypted(message, true);
}

void AppController::refreshLayoutDialog()
{
    if (window_)
        window_->refreshLayout(layoutStore_.snapshot(), config_.deviceId, deviceDisplayNames(),
            onlineDeviceIds(), deviceEnabledMap());
}

void AppController::applyLocalLayoutChange(const QList<ScreenLayoutEntry> &entries)
{
    // Apply to the local copy immediately regardless of role; the server
    // request still propagates the change to the canonical table.
    layoutStore_.applyPositionUpdates(entries);
    if (config_.mode == AppConfig::Mode::Server)
        broadcastLayout();
    else
        sendLayoutRequest(entries);
    refreshLayoutDialog();
    updateInputCoordinator();
}

void AppController::forgetDevice(const QString &deviceId)
{
    devices_.remove(deviceId);
    layoutWatchers_.remove(deviceId);
    if (config_.controlDeviceId == deviceId) {
        config_.controlDeviceId.clear();
        config_.save();
        updateInputCoordinator();
        sendInputConfig();
    }
    const bool changed = layoutStore_.remove(deviceId);
    refreshLayoutDialog();
    updateInputCoordinator();
    if (config_.mode == AppConfig::Mode::Server) {
        if (changed)
            broadcastLayout();
    } else {
        sendLayoutForget(deviceId);
    }
}

void AppController::broadcastLayoutWatch(bool enabled)
{
    if (peerCount_ == 0)
        return;
    QJsonObject message{{QStringLiteral("type"), QStringLiteral("input")},
        {QStringLiteral("origin"), config_.deviceId}, {QStringLiteral("kind"), QStringLiteral("layoutWatch")},
        {QStringLiteral("enabled"), enabled},
        {QStringLiteral("sentAt"), QDateTime::currentMSecsSinceEpoch() / 1000.0}};
    publishEncrypted(message, true);
}

void AppController::updateCursorReporting()
{
    const bool shouldReport = (window_ && window_->isLayoutViewActive()) || !layoutWatchers_.isEmpty();
    if (shouldReport && !cursorReportTimer_.isActive()) {
        cursorReportTimer_.start();
        reportLocalCursor();
    } else if (!shouldReport) {
        cursorReportTimer_.stop();
    }
}

void AppController::reportLocalCursor()
{
    const QPointF position = QCursor::pos();
    const QList<ScreenMetrics> screens = inputBackend_->screens();
    QString screenId;
    double normalizedX = 0;
    double normalizedY = 0;
    for (int index = 0; index < screens.size(); ++index) {
        const QRectF rect = inputBackend_->screenRect(index);
        if (!rect.isValid() || !rect.contains(position))
            continue;
        const QString candidate = screenIdFor(config_.deviceId, index);
        if (!layoutStore_.entries().contains(candidate))
            break;
        screenId = candidate;
        normalizedX = std::clamp((position.x() - rect.left()) / std::max(rect.width(), 1.0), 0.0, 1.0);
        normalizedY = std::clamp((position.y() - rect.top()) / std::max(rect.height(), 1.0), 0.0, 1.0);
        break;
    }
    if (window_ && window_->isLayoutViewActive())
        window_->setLocalCursor(screenId, normalizedX, normalizedY);
    if (screenId.isEmpty() || peerCount_ == 0)
        return;

    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    const bool movedEnough = lastCursorBroadcastScreenId_ != screenId
        || std::abs(normalizedX - lastCursorBroadcastX_) >= CursorBroadcastMinDelta
        || std::abs(normalizedY - lastCursorBroadcastY_) >= CursorBroadcastMinDelta;
    if (!movedEnough || nowMs - lastCursorBroadcastMs_ < CursorBroadcastIntervalMs)
        return;
    lastCursorBroadcastMs_ = nowMs;
    lastCursorBroadcastScreenId_ = screenId;
    lastCursorBroadcastX_ = normalizedX;
    lastCursorBroadcastY_ = normalizedY;
    QJsonObject message{{QStringLiteral("type"), QStringLiteral("input")},
        {QStringLiteral("origin"), config_.deviceId}, {QStringLiteral("kind"), QStringLiteral("cursor")},
        {QStringLiteral("cursor"), QJsonObject{{QStringLiteral("screenId"), screenId},
            {QStringLiteral("normalizedX"), normalizedX}, {QStringLiteral("normalizedY"), normalizedY}}},
        {QStringLiteral("sentAt"), QDateTime::currentMSecsSinceEpoch() / 1000.0}};
    publishEncrypted(message, true);
}

void AppController::setInputSharingEnabled(bool enabled)
{
    if (config_.inputSharingEnabled == enabled)
        return;
    config_.inputSharingEnabled = enabled;
    config_.save();
    updateInputCoordinator(true);
    refreshLayoutDialog();
}

void AppController::toggleInputSharing()
{
    setInputSharingEnabled(!config_.inputSharingEnabled);
}

void AppController::setControlDevice(const QString &deviceId)
{
    qInfo().noquote() << "Control device selected locally:" << deviceId.left(8)
                      << (config_.mode == AppConfig::Mode::Server
                             ? QStringLiteral("(applying as server)")
                             : QStringLiteral("(requesting from server)"));
    config_.controlDeviceAuto = false;
    config_.controlDeviceId = deviceId;
    config_.save();
    updateInputCoordinator();
    sendInputConfig();
}

void AppController::setAutoControlDevice()
{
    // The user selected Auto on this device, so it becomes the initial controller without waiting
    // for a second physical mouse move after the tray-menu click.
    config_.controlDeviceAuto = true;
    config_.controlDeviceId = config_.deviceId;
    config_.save();
    qInfo() << "Control device set to Auto; local mouse is the initial controller";
    updateInputCoordinator();
    sendInputConfig();
}

void AppController::rebuildControlDeviceMenu()
{
    controlDeviceMenu_->clear();
    const QString selectedId = effectiveControlDeviceId();
    QStringList ids{config_.deviceId};
    QStringList peerIds = devices_.keys();
    std::sort(peerIds.begin(), peerIds.end(), [this](const QString &a, const QString &b) {
        return deviceDisplayName(a).localeAwareCompare(deviceDisplayName(b)) < 0;
    });
    ids.append(peerIds);
    if (!ids.contains(selectedId))
        ids.append(selectedId);
    const QString selectedTitle = selectedId == config_.deviceId
        ? QStringLiteral("%1 (this device)").arg(deviceDisplayName(selectedId))
        : deviceDisplayName(selectedId);
    QAction *autoAction = controlDeviceMenu_->addAction(
        QStringLiteral("Auto (mouse; current: %1)").arg(selectedTitle));
    autoAction->setCheckable(true);
    autoAction->setChecked(config_.controlDeviceAuto);
    connect(autoAction, &QAction::triggered, this, &AppController::setAutoControlDevice);
    controlDeviceMenu_->addSeparator();
    for (const QString &id : ids) {
        const QString title = id == config_.deviceId
            ? QStringLiteral("%1 (this device)").arg(deviceDisplayName(id))
            : deviceDisplayName(id);
        QAction *action = controlDeviceMenu_->addAction(title);
        action->setCheckable(true);
        action->setChecked(!config_.controlDeviceAuto && id == selectedId);
        connect(action, &QAction::triggered, this, [this, id] { setControlDevice(id); });
    }
}

QString AppController::effectiveControlDeviceId() const
{
    return config_.controlDeviceId.isEmpty() ? config_.deviceId : config_.controlDeviceId;
}

QString AppController::roleString() const
{
    return config_.mode == AppConfig::Mode::Server ? QStringLiteral("server") : QStringLiteral("client");
}

QString AppController::deviceDisplayName(const QString &deviceId) const
{
    if (deviceId == config_.deviceId)
        return QHostInfo::localHostName();
    const PeerDevice device = devices_.value(deviceId);
    if (device.name.isEmpty())
        return QStringLiteral("Offline Device");
    return device.address.isEmpty() ? device.name
                                    : QStringLiteral("%1 (%2)").arg(device.name, device.address);
}

QHash<QString, QString> AppController::deviceDisplayNames() const
{
    QHash<QString, QString> names{{config_.deviceId, QHostInfo::localHostName()}};
    for (auto it = devices_.cbegin(); it != devices_.cend(); ++it)
        names.insert(it.key(), deviceDisplayName(it.key()));
    return names;
}

QHash<QString, bool> AppController::deviceEnabledMap() const
{
    QHash<QString, bool> map{{config_.deviceId, config_.inputSharingEnabled}};
    for (auto it = devices_.cbegin(); it != devices_.cend(); ++it)
        if (it->inputEnabled.has_value())
            map.insert(it.key(), *it->inputEnabled);
    return map;
}

QSet<QString> AppController::onlineDeviceIds() const
{
    QSet<QString> ids{config_.deviceId};
    for (auto it = devices_.cbegin(); it != devices_.cend(); ++it)
        ids.insert(it.key());
    return ids;
}

QSet<QString> AppController::knownDeviceIds() const
{
    return QSet<QString>(devices_.keyBegin(), devices_.keyEnd());
}

QString AppController::localLanAddress()
{
    for (const QHostAddress &address : QNetworkInterface::allAddresses()) {
        if (address.protocol() != QAbstractSocket::IPv4Protocol || address.isLoopback()
            || address.isLinkLocal())
            continue;
        return address.toString();
    }
    return QString();
}

void AppController::reportError(const QString &details)
{
    qWarning().noquote() << details;
    updateStatus(details);
}

void AppController::updateStatus(const QString &status)
{
    lastStatusText_ = status;
    if (tray_)
        tray_->setToolTip(QStringLiteral("Clipboard Sync\n%1").arg(status));
    syncMainWindow();
}
