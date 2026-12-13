#include "PortalInputBackend.h"

#include <QCursor>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusReply>
#include <QDBusUnixFileDescriptor>
#include <QDebug>
#include <QGuiApplication>
#include <QHash>
#include <QScreen>
#include <QSocketNotifier>
#include <QTimer>
#include <QUuid>

#include <libei.h>

#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>

namespace {

const QString PortalService = QStringLiteral("org.freedesktop.portal.Desktop");
const QString PortalPath = QStringLiteral("/org/freedesktop/portal/desktop");
const QString RemoteDesktopInterface = QStringLiteral("org.freedesktop.portal.RemoteDesktop");
const QString RequestInterface = QStringLiteral("org.freedesktop.portal.Request");
const QString SessionInterface = QStringLiteral("org.freedesktop.portal.Session");
const QString PropertiesInterface = QStringLiteral("org.freedesktop.DBus.Properties");

constexpr quint32 DeviceTypeKeyboard = 1u;
constexpr quint32 DeviceTypePointer = 2u;
constexpr quint32 PersistModeExplicitlyRevoked = 2u;
constexpr int DiscreteScrollStep = 120;

QList<QScreen *> orderedScreens()
{
    QList<QScreen *> screens = QGuiApplication::screens();
    std::sort(screens.begin(), screens.end(), [](const QScreen *a, const QScreen *b) {
        if (a->geometry().x() != b->geometry().x())
            return a->geometry().x() < b->geometry().x();
        return a->geometry().y() < b->geometry().y();
    });
    return screens;
}

const QHash<QString, quint32> &canonicalToEvdev()
{
    static const QHash<QString, quint32> map{
        {QStringLiteral("KeyA"), KEY_A}, {QStringLiteral("KeyB"), KEY_B},
        {QStringLiteral("KeyC"), KEY_C}, {QStringLiteral("KeyD"), KEY_D},
        {QStringLiteral("KeyE"), KEY_E}, {QStringLiteral("KeyF"), KEY_F},
        {QStringLiteral("KeyG"), KEY_G}, {QStringLiteral("KeyH"), KEY_H},
        {QStringLiteral("KeyI"), KEY_I}, {QStringLiteral("KeyJ"), KEY_J},
        {QStringLiteral("KeyK"), KEY_K}, {QStringLiteral("KeyL"), KEY_L},
        {QStringLiteral("KeyM"), KEY_M}, {QStringLiteral("KeyN"), KEY_N},
        {QStringLiteral("KeyO"), KEY_O}, {QStringLiteral("KeyP"), KEY_P},
        {QStringLiteral("KeyQ"), KEY_Q}, {QStringLiteral("KeyR"), KEY_R},
        {QStringLiteral("KeyS"), KEY_S}, {QStringLiteral("KeyT"), KEY_T},
        {QStringLiteral("KeyU"), KEY_U}, {QStringLiteral("KeyV"), KEY_V},
        {QStringLiteral("KeyW"), KEY_W}, {QStringLiteral("KeyX"), KEY_X},
        {QStringLiteral("KeyY"), KEY_Y}, {QStringLiteral("KeyZ"), KEY_Z},
        {QStringLiteral("Digit0"), KEY_0}, {QStringLiteral("Digit1"), KEY_1},
        {QStringLiteral("Digit2"), KEY_2}, {QStringLiteral("Digit3"), KEY_3},
        {QStringLiteral("Digit4"), KEY_4}, {QStringLiteral("Digit5"), KEY_5},
        {QStringLiteral("Digit6"), KEY_6}, {QStringLiteral("Digit7"), KEY_7},
        {QStringLiteral("Digit8"), KEY_8}, {QStringLiteral("Digit9"), KEY_9},
        {QStringLiteral("F1"), KEY_F1}, {QStringLiteral("F2"), KEY_F2},
        {QStringLiteral("F3"), KEY_F3}, {QStringLiteral("F4"), KEY_F4},
        {QStringLiteral("F5"), KEY_F5}, {QStringLiteral("F6"), KEY_F6},
        {QStringLiteral("F7"), KEY_F7}, {QStringLiteral("F8"), KEY_F8},
        {QStringLiteral("F9"), KEY_F9}, {QStringLiteral("F10"), KEY_F10},
        {QStringLiteral("F11"), KEY_F11}, {QStringLiteral("F12"), KEY_F12},
        {QStringLiteral("Space"), KEY_SPACE}, {QStringLiteral("Enter"), KEY_ENTER},
        {QStringLiteral("CapsLock"), KEY_CAPSLOCK}, {QStringLiteral("Tab"), KEY_TAB},
        {QStringLiteral("Escape"), KEY_ESC}, {QStringLiteral("Backspace"), KEY_BACKSPACE},
        {QStringLiteral("Delete"), KEY_DELETE},
        {QStringLiteral("ArrowLeft"), KEY_LEFT}, {QStringLiteral("ArrowRight"), KEY_RIGHT},
        {QStringLiteral("ArrowUp"), KEY_UP}, {QStringLiteral("ArrowDown"), KEY_DOWN},
        {QStringLiteral("Home"), KEY_HOME}, {QStringLiteral("End"), KEY_END},
        {QStringLiteral("PageUp"), KEY_PAGEUP}, {QStringLiteral("PageDown"), KEY_PAGEDOWN},
        {QStringLiteral("Shift"), KEY_LEFTSHIFT}, {QStringLiteral("Control"), KEY_LEFTCTRL},
        {QStringLiteral("Alt"), KEY_LEFTALT}, {QStringLiteral("Meta"), KEY_LEFTMETA},
        {QStringLiteral("Minus"), KEY_MINUS}, {QStringLiteral("Equal"), KEY_EQUAL},
        {QStringLiteral("BracketLeft"), KEY_LEFTBRACE}, {QStringLiteral("BracketRight"), KEY_RIGHTBRACE},
        {QStringLiteral("Backslash"), KEY_BACKSLASH}, {QStringLiteral("Semicolon"), KEY_SEMICOLON},
        {QStringLiteral("Quote"), KEY_APOSTROPHE}, {QStringLiteral("Comma"), KEY_COMMA},
        {QStringLiteral("Period"), KEY_DOT}, {QStringLiteral("Slash"), KEY_SLASH},
        {QStringLiteral("Backquote"), KEY_GRAVE},
    };
    return map;
}

} // namespace

PortalInputBackend::PortalInputBackend(const QString &restoreToken, QObject *parent)
    : InputBackend(parent), restoreToken_(restoreToken)
{
}

PortalInputBackend::~PortalInputBackend()
{
    tearDownEis();
    closePortalSession();
}

bool PortalInputBackend::available()
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
        return false;
    QDBusInterface props(PortalService, PortalPath, PropertiesInterface, bus);
    if (!props.isValid())
        return false;
    const QDBusReply<QVariantMap> reply = props.call(QStringLiteral("GetAll"), RemoteDesktopInterface);
    if (!reply.isValid())
        return false;
    const QVariantMap values = reply.value();
    const quint32 version = values.value(QStringLiteral("version")).toUInt();
    const quint32 deviceTypes = values.value(QStringLiteral("AvailableDeviceTypes")).toUInt();
    const quint32 required = DeviceTypeKeyboard | DeviceTypePointer;
    return version >= 2 && (deviceTypes & required) == required;
}

QPointF PortalInputBackend::resolveAbsolutePosition(const QRectF &targetLogicalRect,
    const QList<QRectF> &logicalScreens, const QList<QRectF> &eisRegions,
    double normalizedX, double normalizedY)
{
    const double clampedX = std::clamp(normalizedX, 0.0, 1.0);
    const double clampedY = std::clamp(normalizedY, 0.0, 1.0);

    QRectF region;
    if (!eisRegions.isEmpty()) {
        if (eisRegions.size() == logicalScreens.size()) {
            for (int i = 0; i < logicalScreens.size(); ++i) {
                const QRectF &logical = logicalScreens.at(i);
                if (std::abs(logical.x() - targetLogicalRect.x()) <= 1.0
                    && std::abs(logical.y() - targetLogicalRect.y()) <= 1.0
                    && std::abs(logical.width() - targetLogicalRect.width()) <= 1.0
                    && std::abs(logical.height() - targetLogicalRect.height()) <= 1.0) {
                    region = eisRegions.at(i);
                    break;
                }
            }
        } else if (eisRegions.size() == 1) {
            region = eisRegions.first();
        }
        if (!region.isValid()) {
            for (const QRectF &candidate : eisRegions)
                region = region.united(candidate);
        }
    }
    if (!region.isValid())
        region = targetLogicalRect;

    // libei discards absolute positions that land on or outside region.x + width,
    // so clamp the upper edge to width - 1 (still strictly inside [x, x + width)).
    const double x = region.x() + clampedX * std::max(region.width() - 1.0, 0.0);
    const double y = region.y() + clampedY * std::max(region.height() - 1.0, 0.0);
    return QPointF(x, y);
}

QList<ScreenMetrics> PortalInputBackend::screens() const
{
    QList<ScreenMetrics> result;
    for (const QScreen *screen : orderedScreens()) {
        const QRect geometry = screen->geometry();
        result.append(ScreenMetrics{static_cast<double>(geometry.width()), static_cast<double>(geometry.height()),
            screen->devicePixelRatio(), static_cast<double>(geometry.x()), static_cast<double>(geometry.y())});
    }
    return result;
}

QRectF PortalInputBackend::screenRect(int index) const
{
    const QList<QScreen *> list = orderedScreens();
    if (index < 0 || index >= list.size())
        return QRectF();
    return list.at(index)->geometry();
}

QPointF PortalInputBackend::cursorPos() const
{
    return QCursor::pos();
}

void PortalInputBackend::warpCursor(const QPointF &position)
{
    if (!ei_ || !absPointerDevice_ || !resumedDevices_.contains(absPointerDevice_))
        return;
    ei_device_pointer_motion_absolute(absPointerDevice_, position.x(), position.y());
    ei_device_frame(absPointerDevice_, ei_now(ei_));
}

void PortalInputBackend::setReceivingEnabled(bool enabled)
{
    const bool wasEnabled = receivingEnabled_;
    receivingEnabled_ = enabled;
    if (!enabled) {
        sessionDenied_ = false;
        pendingMove_.reset();
        return;
    }
    if (!wasEnabled)
        sessionDenied_ = false;
    if (!sessionDenied_ && portalState_ == PortalState::Idle && !ei_)
        startPortalSession();
}

bool PortalInputBackend::startCapture(const QPointF &)
{
    if (!captureFailureReported_) {
        captureFailureReported_ = true;
        const QString reason = QStringLiteral(
            "controlling other devices is not yet supported through the Wayland portal backend");
        qWarning().noquote() << "Portal input:" << reason;
        QMetaObject::invokeMethod(this, [this, reason] { emit captureFailed(reason); }, Qt::QueuedConnection);
    }
    return false;
}

void PortalInputBackend::stopCapture() {}

bool PortalInputBackend::startPhysicalInputMonitor()
{
    if (!monitorFailureReported_) {
        monitorFailureReported_ = true;
        const QString reason = QStringLiteral(
            "Auto control cannot observe local mouse movement on this Wayland compositor; "
            "pick a fixed Control Device or control from another device");
        qWarning().noquote() << "Portal input:" << reason;
        QMetaObject::invokeMethod(this, [this, reason] { emit physicalInputMonitorFailed(reason); },
            Qt::QueuedConnection);
    }
    return false;
}

void PortalInputBackend::stopPhysicalInputMonitor() {}

void PortalInputBackend::injectMove(const QRectF &screenRect, double normalizedX, double normalizedY)
{
    if (!ei_ || !absPointerDevice_ || !resumedDevices_.contains(absPointerDevice_)) {
        pendingMove_ = PendingMove{screenRect, normalizedX, normalizedY};
        if (receivingEnabled_ && !sessionDenied_ && portalState_ == PortalState::Idle && !ei_)
            startPortalSession();
        return;
    }
    sendAbsoluteMove(screenRect, normalizedX, normalizedY);
}

void PortalInputBackend::sendAbsoluteMove(const QRectF &screenRect, double normalizedX, double normalizedY)
{
    if (!ei_ || !absPointerDevice_ || !resumedDevices_.contains(absPointerDevice_))
        return;
    QList<QRectF> logicalScreens;
    const QList<QScreen *> qtScreens = orderedScreens();
    logicalScreens.reserve(qtScreens.size());
    for (const QScreen *screen : qtScreens)
        logicalScreens.append(screen->geometry());
    const QPointF position = resolveAbsolutePosition(screenRect, logicalScreens,
        pointerRegions(), normalizedX, normalizedY);
    ei_device_pointer_motion_absolute(absPointerDevice_, position.x(), position.y());
    ei_device_frame(absPointerDevice_, ei_now(ei_));
}

void PortalInputBackend::injectButton(const QString &button, bool down)
{
    if (!ei_ || !buttonDevice_ || !resumedDevices_.contains(buttonDevice_))
        return;
    const quint32 code = button == QStringLiteral("right") ? BTN_RIGHT
        : button == QStringLiteral("middle")               ? BTN_MIDDLE
        : button == QStringLiteral("back")                 ? BTN_SIDE
        : button == QStringLiteral("forward")              ? BTN_EXTRA
                                                           : BTN_LEFT;
    ei_device_button_button(buttonDevice_, code, down);
    ei_device_frame(buttonDevice_, ei_now(ei_));
}

void PortalInputBackend::injectWheel(double deltaX, double deltaY)
{
    if (!ei_ || !scrollDevice_ || !resumedDevices_.contains(scrollDevice_))
        return;
    wheelRemainderX_ += deltaX;
    wheelRemainderY_ += deltaY;
    int stepsX = 0;
    int stepsY = 0;
    while (std::abs(wheelRemainderY_) >= 1.0) {
        const int step = wheelRemainderY_ > 0 ? 1 : -1;
        wheelRemainderY_ -= step;
        // Positive wire deltaY means scroll up; EIS positive is downward.
        stepsY -= step;
    }
    while (std::abs(wheelRemainderX_) >= 1.0) {
        const int step = wheelRemainderX_ > 0 ? 1 : -1;
        wheelRemainderX_ -= step;
        stepsX += step;
    }
    if (stepsX != 0 || stepsY != 0) {
        ei_device_scroll_discrete(scrollDevice_, stepsX * DiscreteScrollStep, stepsY * DiscreteScrollStep);
        ei_device_frame(scrollDevice_, ei_now(ei_));
    }
}

void PortalInputBackend::injectKey(const QString &canonicalKey, bool down)
{
    if (!ei_ || !keyboardDevice_ || !resumedDevices_.contains(keyboardDevice_))
        return;
    const quint32 evdevCode = canonicalToEvdev().value(canonicalKey, 0);
    if (evdevCode == 0) {
        qWarning() << "Portal input: no evdev mapping for key" << canonicalKey;
        return;
    }
    ei_device_keyboard_key(keyboardDevice_, evdevCode, down);
    ei_device_frame(keyboardDevice_, ei_now(ei_));
}

// ---- XDG Desktop Portal RemoteDesktop handshake ----

QString PortalInputBackend::makeToken() const
{
    return QStringLiteral("clipboardsync_") + QUuid::createUuid().toString(QUuid::Id128);
}

QString PortalInputBackend::predictedRequestPath(const QString &token) const
{
    QString sender = QDBusConnection::sessionBus().baseService();
    if (sender.startsWith(u':'))
        sender.remove(0, 1);
    sender.replace(u'.', u'_');
    return QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2").arg(sender, token);
}

bool PortalInputBackend::subscribeToRequest(const QString &requestPath)
{
    disconnectRequestSignal();
    const bool connected = QDBusConnection::sessionBus().connect(PortalService, requestPath,
        RequestInterface, QStringLiteral("Response"), this,
        SLOT(handlePortalResponse(uint,QVariantMap)));
    if (connected)
        activeRequestPath_ = requestPath;
    return connected;
}

void PortalInputBackend::disconnectRequestSignal()
{
    if (activeRequestPath_.isEmpty())
        return;
    QDBusConnection::sessionBus().disconnect(PortalService, activeRequestPath_,
        RequestInterface, QStringLiteral("Response"), this,
        SLOT(handlePortalResponse(uint,QVariantMap)));
    activeRequestPath_.clear();
}

void PortalInputBackend::startPortalSession()
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        failPortalSetup(QStringLiteral("D-Bus session bus is unavailable"), false);
        return;
    }
    const QString requestToken = makeToken();
    const QString sessionToken = makeToken();
    const QString expectedPath = predictedRequestPath(requestToken);
    if (!subscribeToRequest(expectedPath)) {
        failPortalSetup(QStringLiteral("Could not subscribe to RemoteDesktop portal response"), false);
        return;
    }

    QVariantMap options;
    options.insert(QStringLiteral("handle_token"), requestToken);
    options.insert(QStringLiteral("session_handle_token"), sessionToken);

    QDBusMessage call = QDBusMessage::createMethodCall(PortalService, PortalPath,
        RemoteDesktopInterface, QStringLiteral("CreateSession"));
    call << options;
    const QDBusReply<QDBusObjectPath> reply = bus.call(call);
    if (!reply.isValid()) {
        failPortalSetup(QStringLiteral("RemoteDesktop CreateSession failed: %1").arg(reply.error().message()), false);
        return;
    }
    const QString returnedPath = reply.value().path();
    if (!returnedPath.isEmpty() && returnedPath != expectedPath)
        subscribeToRequest(returnedPath);
    portalState_ = PortalState::CreatingSession;
    qInfo() << "Portal input: creating RemoteDesktop session";
}

void PortalInputBackend::selectDevices()
{
    const QString requestToken = makeToken();
    const QString expectedPath = predictedRequestPath(requestToken);
    if (!subscribeToRequest(expectedPath)) {
        failPortalSetup(QStringLiteral("Could not subscribe to SelectDevices response"), false);
        return;
    }

    QVariantMap options;
    options.insert(QStringLiteral("handle_token"), requestToken);
    options.insert(QStringLiteral("types"), QVariant::fromValue<quint32>(DeviceTypeKeyboard | DeviceTypePointer));
    options.insert(QStringLiteral("persist_mode"), QVariant::fromValue<quint32>(PersistModeExplicitlyRevoked));
    if (!restoreToken_.isEmpty())
        options.insert(QStringLiteral("restore_token"), restoreToken_);

    QDBusMessage call = QDBusMessage::createMethodCall(PortalService, PortalPath,
        RemoteDesktopInterface, QStringLiteral("SelectDevices"));
    call << QVariant::fromValue(QDBusObjectPath(sessionPath_)) << options;
    const QDBusReply<QDBusObjectPath> reply = QDBusConnection::sessionBus().call(call);
    if (!reply.isValid()) {
        failPortalSetup(QStringLiteral("RemoteDesktop SelectDevices failed: %1").arg(reply.error().message()), false);
        return;
    }
    const QString returnedPath = reply.value().path();
    if (!returnedPath.isEmpty() && returnedPath != expectedPath)
        subscribeToRequest(returnedPath);
    portalState_ = PortalState::SelectingDevices;
}

void PortalInputBackend::startSession()
{
    const QString requestToken = makeToken();
    const QString expectedPath = predictedRequestPath(requestToken);
    if (!subscribeToRequest(expectedPath)) {
        failPortalSetup(QStringLiteral("Could not subscribe to RemoteDesktop Start response"), false);
        return;
    }

    QVariantMap options;
    options.insert(QStringLiteral("handle_token"), requestToken);

    QDBusMessage call = QDBusMessage::createMethodCall(PortalService, PortalPath,
        RemoteDesktopInterface, QStringLiteral("Start"));
    call << QVariant::fromValue(QDBusObjectPath(sessionPath_)) << QString() << options;
    const QDBusReply<QDBusObjectPath> reply = QDBusConnection::sessionBus().call(call);
    if (!reply.isValid()) {
        failPortalSetup(QStringLiteral("RemoteDesktop Start failed: %1").arg(reply.error().message()), false);
        return;
    }
    const QString returnedPath = reply.value().path();
    if (!returnedPath.isEmpty() && returnedPath != expectedPath)
        subscribeToRequest(returnedPath);
    portalState_ = PortalState::StartingSession;
}

void PortalInputBackend::connectToEis()
{
    QDBusMessage call = QDBusMessage::createMethodCall(PortalService, PortalPath,
        RemoteDesktopInterface, QStringLiteral("ConnectToEIS"));
    call << QVariant::fromValue(QDBusObjectPath(sessionPath_)) << QVariantMap();
    const QDBusReply<QDBusUnixFileDescriptor> reply = QDBusConnection::sessionBus().call(call);
    if (!reply.isValid() || !reply.value().isValid()) {
        const QString message = reply.isValid()
            ? QStringLiteral("RemoteDesktop ConnectToEIS returned an invalid file descriptor")
            : QStringLiteral("RemoteDesktop ConnectToEIS failed: %1").arg(reply.error().message());
        failPortalSetup(message, false);
        return;
    }
    const int dupFd = fcntl(reply.value().fileDescriptor(), F_DUPFD_CLOEXEC, 0);
    if (dupFd < 0) {
        failPortalSetup(QStringLiteral("Could not duplicate EIS file descriptor"), false);
        return;
    }
    portalState_ = PortalState::Connected;
    setUpEis(dupFd);
}

void PortalInputBackend::handlePortalResponse(uint response, const QVariantMap &results)
{
    disconnectRequestSignal();
    const PortalState state = portalState_;

    if (response != 0) {
        const bool userCancelled = response == 1;
        const QString reason = userCancelled
            ? QStringLiteral("remote control permission was denied in the desktop prompt")
            : QStringLiteral("RemoteDesktop portal request failed (response %1)").arg(response);
        failPortalSetup(reason, userCancelled);
        return;
    }

    switch (state) {
    case PortalState::CreatingSession: {
        sessionPath_ = results.value(QStringLiteral("session_handle")).toString();
        if (sessionPath_.isEmpty()) {
            failPortalSetup(QStringLiteral("RemoteDesktop CreateSession returned no session handle"), false);
            return;
        }
        sessionSignalConnected_ = QDBusConnection::sessionBus().connect(PortalService, sessionPath_,
            SessionInterface, QStringLiteral("Closed"), this, SLOT(handleSessionClosed(QVariantMap)));
        selectDevices();
        break;
    }
    case PortalState::SelectingDevices:
        startSession();
        break;
    case PortalState::StartingSession: {
        const QString newToken = results.value(QStringLiteral("restore_token")).toString();
        if (!newToken.isEmpty() && newToken != restoreToken_) {
            restoreToken_ = newToken;
            emit restoreTokenChanged(restoreToken_);
        }
        const quint32 devices = results.value(QStringLiteral("devices")).toUInt();
        qInfo() << "Portal input: RemoteDesktop session started (devices=" << devices
                << "persisted=" << !newToken.isEmpty() << ")";
        connectToEis();
        break;
    }
    default:
        break;
    }
}

void PortalInputBackend::handleSessionClosed(const QVariantMap &)
{
    qWarning() << "Portal input: RemoteDesktop session was closed by the compositor";
    tearDownEis();
    sessionPath_.clear();
    sessionSignalConnected_ = false;
    portalState_ = PortalState::Idle;
    if (receivingEnabled_ && !sessionDenied_)
        scheduleRecovery();
}

void PortalInputBackend::closePortalSession()
{
    disconnectRequestSignal();
    if (!sessionPath_.isEmpty()) {
        if (sessionSignalConnected_) {
            QDBusConnection::sessionBus().disconnect(PortalService, sessionPath_,
                SessionInterface, QStringLiteral("Closed"), this, SLOT(handleSessionClosed(QVariantMap)));
            sessionSignalConnected_ = false;
        }
        QDBusMessage closeCall = QDBusMessage::createMethodCall(PortalService, sessionPath_,
            SessionInterface, QStringLiteral("Close"));
        QDBusConnection::sessionBus().call(closeCall, QDBus::NoBlock);
        sessionPath_.clear();
    }
    portalState_ = PortalState::Idle;
}

void PortalInputBackend::failPortalSetup(const QString &reason, bool markDenied)
{
    qWarning().noquote() << "Portal input:" << reason;
    tearDownEis();
    closePortalSession();
    if (markDenied)
        sessionDenied_ = true;
    emit injectionFailed(reason);
}

void PortalInputBackend::scheduleRecovery()
{
    if (recoveryPending_)
        return;
    recoveryPending_ = true;
    QTimer::singleShot(2000, this, [this] {
        recoveryPending_ = false;
        if (receivingEnabled_ && !sessionDenied_ && portalState_ == PortalState::Idle && !ei_)
            startPortalSession();
    });
}

// ---- libei sender event loop ----

void PortalInputBackend::setUpEis(int fd)
{
    tearDownEis();
    ei_ = ei_new_sender(nullptr);
    if (!ei_) {
        close(fd);
        failPortalSetup(QStringLiteral("Could not create a libei sender context"), false);
        return;
    }
    if (ei_setup_backend_fd(ei_, fd) != 0) {
        close(fd);
        failPortalSetup(QStringLiteral("Could not attach the RemoteDesktop EIS socket to libei"), false);
        return;
    }
    eiNotifier_ = new QSocketNotifier(ei_get_fd(ei_), QSocketNotifier::Read, this);
    connect(eiNotifier_, &QSocketNotifier::activated, this, &PortalInputBackend::handleEiEvents);
    qInfo() << "Portal input: libei sender attached; waiting for compositor seat and devices";
    handleEiEvents();
}

void PortalInputBackend::tearDownEis()
{
    if (eiNotifier_) {
        eiNotifier_->setEnabled(false);
        eiNotifier_->deleteLater();
        eiNotifier_ = nullptr;
    }
    for (ei_device *dev : devices_) {
        if (resumedDevices_.contains(dev))
            ei_device_stop_emulating(dev);
        ei_device_unref(dev);
    }
    devices_.clear();
    resumedDevices_.clear();
    absPointerDevice_ = nullptr;
    buttonDevice_ = nullptr;
    scrollDevice_ = nullptr;
    keyboardDevice_ = nullptr;
    wheelRemainderX_ = 0;
    wheelRemainderY_ = 0;
    if (ei_) {
        ei_unref(ei_);
        ei_ = nullptr;
    }
}

void PortalInputBackend::reassignDeviceCapabilities()
{
    absPointerDevice_ = nullptr;
    buttonDevice_ = nullptr;
    scrollDevice_ = nullptr;
    keyboardDevice_ = nullptr;
    for (ei_device *dev : devices_) {
        if (!absPointerDevice_ && ei_device_has_capability(dev, EI_DEVICE_CAP_POINTER_ABSOLUTE))
            absPointerDevice_ = dev;
        if (!buttonDevice_ && ei_device_has_capability(dev, EI_DEVICE_CAP_BUTTON))
            buttonDevice_ = dev;
        if (!scrollDevice_ && ei_device_has_capability(dev, EI_DEVICE_CAP_SCROLL))
            scrollDevice_ = dev;
        if (!keyboardDevice_ && ei_device_has_capability(dev, EI_DEVICE_CAP_KEYBOARD))
            keyboardDevice_ = dev;
    }
}

QList<QRectF> PortalInputBackend::pointerRegions() const
{
    QList<QRectF> regions;
    if (!absPointerDevice_)
        return regions;
    for (size_t index = 0;; ++index) {
        ei_region *region = ei_device_get_region(absPointerDevice_, index);
        if (!region)
            break;
        const double width = static_cast<double>(ei_region_get_width(region));
        const double height = static_cast<double>(ei_region_get_height(region));
        if (width > 0 && height > 0) {
            regions.append(QRectF(static_cast<double>(ei_region_get_x(region)),
                static_cast<double>(ei_region_get_y(region)), width, height));
        }
    }
    std::sort(regions.begin(), regions.end(), [](const QRectF &a, const QRectF &b) {
        if (a.x() != b.x())
            return a.x() < b.x();
        return a.y() < b.y();
    });
    return regions;
}

void PortalInputBackend::handleEiEvents()
{
    if (!ei_)
        return;
    ei_dispatch(ei_);
    while (ei_event *event = ei_get_event(ei_)) {
        switch (ei_event_get_type(event)) {
        case EI_EVENT_CONNECT:
            qInfo() << "Portal input: connected to compositor EIS server";
            break;
        case EI_EVENT_SEAT_ADDED: {
            ei_seat *seat = ei_event_get_seat(event);
            const bool hasAbs = ei_seat_has_capability(seat, EI_DEVICE_CAP_POINTER_ABSOLUTE);
            const bool hasBtn = ei_seat_has_capability(seat, EI_DEVICE_CAP_BUTTON);
            const bool hasScroll = ei_seat_has_capability(seat, EI_DEVICE_CAP_SCROLL);
            const bool hasKbd = ei_seat_has_capability(seat, EI_DEVICE_CAP_KEYBOARD);
            qInfo() << "Portal input: EIS seat added (abs=" << hasAbs
                    << "btn=" << hasBtn << "scroll=" << hasScroll << "kbd=" << hasKbd << ")";
            if (hasAbs)
                ei_seat_bind_capabilities(seat, EI_DEVICE_CAP_POINTER_ABSOLUTE, nullptr);
            if (hasBtn)
                ei_seat_bind_capabilities(seat, EI_DEVICE_CAP_BUTTON, nullptr);
            if (hasScroll)
                ei_seat_bind_capabilities(seat, EI_DEVICE_CAP_SCROLL, nullptr);
            if (hasKbd)
                ei_seat_bind_capabilities(seat, EI_DEVICE_CAP_KEYBOARD, nullptr);
            break;
        }
        case EI_EVENT_DEVICE_ADDED: {
            ei_device *dev = ei_event_get_device(event);
            devices_.append(ei_device_ref(dev));
            reassignDeviceCapabilities();
            const char *name = ei_device_get_name(dev);
            QStringList regionDescriptions;
            for (size_t idx = 0;; ++idx) {
                ei_region *region = ei_device_get_region(dev, idx);
                if (!region)
                    break;
                regionDescriptions.append(QStringLiteral("%1,%2 %3x%4@%5")
                    .arg(ei_region_get_x(region))
                    .arg(ei_region_get_y(region))
                    .arg(ei_region_get_width(region))
                    .arg(ei_region_get_height(region))
                    .arg(ei_region_get_physical_scale(region), 0, 'f', 2));
            }
            qInfo().noquote() << "Portal input: EIS device added:"
                              << QString::fromUtf8(name ? name : "<unnamed>")
                              << "abs=" << ei_device_has_capability(dev, EI_DEVICE_CAP_POINTER_ABSOLUTE)
                              << "btn=" << ei_device_has_capability(dev, EI_DEVICE_CAP_BUTTON)
                              << "scroll=" << ei_device_has_capability(dev, EI_DEVICE_CAP_SCROLL)
                              << "kbd=" << ei_device_has_capability(dev, EI_DEVICE_CAP_KEYBOARD)
                              << "regions=[" << regionDescriptions.join(QStringLiteral(", ")) << "]";
            break;
        }
        case EI_EVENT_DEVICE_RESUMED: {
            ei_device *dev = ei_event_get_device(event);
            if (!resumedDevices_.contains(dev)) {
                resumedDevices_.insert(dev);
                ei_device_start_emulating(dev, ++emulatingSequence_);
                const char *name = ei_device_get_name(dev);
                qInfo().noquote() << "Portal input: EIS device resumed:"
                                  << QString::fromUtf8(name ? name : "<unnamed>");
            }
            if (dev == absPointerDevice_ && pendingMove_) {
                const PendingMove move = *pendingMove_;
                pendingMove_.reset();
                sendAbsoluteMove(move.screenRect, move.normalizedX, move.normalizedY);
            }
            break;
        }
        case EI_EVENT_DEVICE_PAUSED: {
            ei_device *dev = ei_event_get_device(event);
            if (resumedDevices_.remove(dev))
                ei_device_stop_emulating(dev);
            break;
        }
        case EI_EVENT_DEVICE_REMOVED: {
            ei_device *dev = ei_event_get_device(event);
            const char *name = ei_device_get_name(dev);
            qInfo().noquote() << "Portal input: EIS device removed:"
                              << QString::fromUtf8(name ? name : "<unnamed>");
            resumedDevices_.remove(dev);
            if (devices_.removeOne(dev))
                ei_device_unref(dev);
            reassignDeviceCapabilities();
            break;
        }
        case EI_EVENT_DISCONNECT:
            qWarning() << "Portal input: EIS connection disconnected";
            ei_event_unref(event);
            tearDownEis();
            closePortalSession();
            if (receivingEnabled_ && !sessionDenied_)
                scheduleRecovery();
            return;
        default:
            break;
        }
        ei_event_unref(event);
    }
}
