#pragma once

#include "InputBackend.h"

#include <QList>
#include <QPointF>
#include <QRectF>
#include <QSet>
#include <QString>
#include <QVariantMap>

#include <optional>

class QSocketNotifier;

struct ei;
struct ei_device;

// Wayland backend for compositors that expose the XDG Desktop Portal
// RemoteDesktop v2 interface with libei (KDE Plasma 6 / KWin, GNOME / Mutter,
// etc.) rather than the wlroots virtual-input protocols.
//
// Remote input injection runs natively over the portal's ConnectToEIS socket
// using libei in sender mode, so pointer coordinates track the compositor's
// live ei_region geometry across display scale and resolution changes without
// going through XWayland's XTest bridge.
class PortalInputBackend final : public InputBackend {
    Q_OBJECT
public:
    explicit PortalInputBackend(const QString &restoreToken = QString(), QObject *parent = nullptr);
    ~PortalInputBackend() override;

    // True when org.freedesktop.portal.RemoteDesktop v2+ is available on the
    // session bus with both keyboard and pointer device types supported.
    static bool available();

    // Pure geometry helper shared with tests: maps a normalized [0, 1] point on
    // `targetLogicalRect` onto the corresponding EIS absolute-pointer region.
    static QPointF resolveAbsolutePosition(const QRectF &targetLogicalRect,
        const QList<QRectF> &logicalScreens, const QList<QRectF> &eisRegions,
        double normalizedX, double normalizedY);

    QList<ScreenMetrics> screens() const override;
    QRectF screenRect(int index) const override;
    QPointF cursorPos() const override;
    void warpCursor(const QPointF &position) override;

    void setReceivingEnabled(bool enabled) override;

    bool startCapture(const QPointF &anchor) override;
    void stopCapture() override;

    bool startPhysicalInputMonitor() override;
    void stopPhysicalInputMonitor() override;

    void injectMove(const QRectF &screenRect, double normalizedX, double normalizedY) override;
    void injectButton(const QString &button, bool down) override;
    void injectWheel(double deltaX, double deltaY) override;
    void injectKey(const QString &canonicalKey, bool down) override;

signals:
    void restoreTokenChanged(const QString &token);

private slots:
    void handlePortalResponse(uint response, const QVariantMap &results);
    void handleSessionClosed(const QVariantMap &details);
    void handleEiEvents();

private:
    enum class PortalState {
        Idle,
        CreatingSession,
        SelectingDevices,
        StartingSession,
        Connected,
    };

    void startPortalSession();
    void selectDevices();
    void startSession();
    void connectToEis();
    void disconnectRequestSignal();
    void closePortalSession();
    void setUpEis(int fd);
    void tearDownEis();
    void scheduleRecovery();
    void failPortalSetup(const QString &reason, bool markDenied);
    void reassignDeviceCapabilities();
    QList<QRectF> pointerRegions() const;
    void sendAbsoluteMove(const QRectF &screenRect, double normalizedX, double normalizedY);

    QString makeToken() const;
    QString predictedRequestPath(const QString &token) const;
    bool subscribeToRequest(const QString &requestPath);

    QString restoreToken_;
    PortalState portalState_ = PortalState::Idle;
    QString activeRequestPath_;
    QString sessionPath_;
    bool sessionSignalConnected_ = false;
    bool receivingEnabled_ = false;
    bool sessionDenied_ = false;
    bool recoveryPending_ = false;

    ei *ei_ = nullptr;
    QSocketNotifier *eiNotifier_ = nullptr;
    QList<ei_device *> devices_;
    QSet<ei_device *> resumedDevices_;
    ei_device *absPointerDevice_ = nullptr;
    ei_device *buttonDevice_ = nullptr;
    ei_device *scrollDevice_ = nullptr;
    ei_device *keyboardDevice_ = nullptr;
    quint32 emulatingSequence_ = 0;

    struct PendingMove {
        QRectF screenRect;
        double normalizedX = 0;
        double normalizedY = 0;
    };
    std::optional<PendingMove> pendingMove_;

    double wheelRemainderX_ = 0;
    double wheelRemainderY_ = 0;
    bool captureFailureReported_ = false;
    bool monitorFailureReported_ = false;
};
