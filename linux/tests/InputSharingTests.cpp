#include "InputBackend.h"
#include "InputModels.h"
#include "InputSharingCoordinator.h"
#include "PortalInputBackend.h"
#include "X11InputBackend.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>

#include <functional>

namespace {

struct InjectedEvent {
    QString kind;
    QString detail;
    bool down = false;
    QRectF rect;
    double x = 0;
    double y = 0;
};

class FakeBackend final : public InputBackend {
public:
    using InputBackend::InputBackend;

    QList<ScreenMetrics> screenList{{1920, 1080, 1, 0, 0}};
    QPointF cursor{960, 540};
    bool captureActive = false;
    bool physicalInputMonitoring = false;
    bool receivingEnabled = false;
    QList<QPointF> warps;
    QList<InjectedEvent> injected;

    QList<ScreenMetrics> screens() const override { return screenList; }
    QRectF screenRect(int index) const override
    {
        if (index < 0 || index >= screenList.size())
            return QRectF();
        const ScreenMetrics &metrics = screenList.at(index);
        return QRectF(metrics.localX, metrics.localY, metrics.width, metrics.height);
    }
    QPointF cursorPos() const override { return cursor; }
    void warpCursor(const QPointF &position) override { warps.append(position); }
    void setReceivingEnabled(bool enabled) override { receivingEnabled = enabled; }
    bool startCapture(const QPointF &) override { captureActive = true; return true; }
    void stopCapture() override { captureActive = false; }
    bool startPhysicalInputMonitor() override { physicalInputMonitoring = true; return true; }
    void stopPhysicalInputMonitor() override { physicalInputMonitoring = false; }
    void injectMove(const QRectF &rect, double normalizedX, double normalizedY) override
    {
        injected.append(InjectedEvent{QStringLiteral("move"), QString(), false, rect, normalizedX, normalizedY});
    }
    void injectButton(const QString &button, bool down) override
    {
        injected.append(InjectedEvent{QStringLiteral("button"), button, down, QRectF(), 0, 0});
    }
    void injectWheel(double deltaX, double deltaY) override
    {
        injected.append(InjectedEvent{QStringLiteral("wheel"), QString(), false, QRectF(), deltaX, deltaY});
    }
    void injectKey(const QString &canonicalKey, bool down) override
    {
        injected.append(InjectedEvent{QStringLiteral("key"), canonicalKey, down, QRectF(), 0, 0});
    }

    void fakeMotion(double deltaX, double deltaY) { emit captureMotion(deltaX, deltaY); }
    void fakeKey(const QString &key, bool down) { emit captureKey(key, down); }
    void fakePhysicalInput() { emit physicalInputActivity(); }
    void fakeInjectionFailed(const QString &reason) { emit injectionFailed(reason); }
};

void require(bool condition, const char *what)
{
    if (!condition)
        qFatal("FAILED: %s", what);
}

bool waitUntil(const std::function<bool()> &condition, int timeoutMs = 2000)
{
    QDeadlineTimer deadline(timeoutMs);
    while (!deadline.hasExpired()) {
        if (condition())
            return true;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }
    return condition();
}

void testLayoutStore()
{
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("layout.json"));
    ScreenLayoutStore store(path);
    require(store.merge(QStringLiteral("mac"), {{1920, 1080, 1, 0, 0}}), "first merge changes the store");
    require(store.merge(QStringLiteral("deck"), {{1280, 800, 1, 0, 0}}), "second device merges");
    const auto deck = store.entries().value(QStringLiteral("deck#0"));
    require(deck.x == 1920, "new device is placed right of existing screens");

    // A drag survives later hellos with unchanged sizes.
    ScreenLayoutEntry moved = deck;
    moved.x = -1280;
    moved.y = 100;
    store.applyPositionUpdates({moved});
    require(!store.merge(QStringLiteral("deck"), {{1280, 800, 1, 0, 0}}), "re-merge with same size is a no-op");
    require(store.entries().value(QStringLiteral("deck#0")).x == -1280, "dragged position is preserved");

    // Persistence round-trip.
    ScreenLayoutStore reloaded(path);
    require(reloaded.entries().size() == 2, "layout store persists across reloads");
    require(reloaded.entries().value(QStringLiteral("deck#0")).y == 100, "positions persist across reloads");

    // A machine's own monitors re-sync to its reported local arrangement on every merge (drags
    // move a group as one, so a merge is the only way intra-group geometry can change): a
    // hot-plugged monitor lands at its real relative position, and a later rearrangement
    // reshapes the group around its dragged top-left anchor.
    require(store.merge(QStringLiteral("deck"), {{1280, 800, 1, 0, 0}, {1080, 1920, 1, 1280, 0}}),
        "hot-plugged monitor changes the store");
    require(store.entries().value(QStringLiteral("deck#1")).x == 0
            && store.entries().value(QStringLiteral("deck#1")).y == 100,
        "hot-plugged monitor lands at its real relative position");
    require(store.merge(QStringLiteral("deck"), {{1280, 800, 1, 0, 800}, {1080, 1920, 1, 0, -1120}}),
        "rearranged monitors change the store");
    require(store.entries().value(QStringLiteral("deck#0")).x == -1280
            && store.entries().value(QStringLiteral("deck#0")).y == 100
            && store.entries().value(QStringLiteral("deck#1")).x == -1280
            && store.entries().value(QStringLiteral("deck#1")).y == -1820,
        "rearrangement reshapes the group while the anchor screen keeps its position");
    require(!store.merge(QStringLiteral("deck"), {{1280, 800, 1, 0, 800}, {1080, 1920, 1, 0, -1120}}),
        "re-merge with unchanged arrangement is a no-op");

    // Sleep/wake reports transient configurations (a monitor briefly missing, local origins
    // reset); once the settled configuration is merged again the group must land exactly where
    // it was, not drift.
    require(store.merge(QStringLiteral("deck"), {{1280, 800, 1, 0, 0}}), "transient single-monitor state merges");
    require(store.merge(QStringLiteral("deck"), {{1280, 800, 1, 0, 800}, {1080, 1920, 1, 0, -1120}}),
        "settled configuration merges back");
    require(store.entries().value(QStringLiteral("deck#0")).x == -1280
            && store.entries().value(QStringLiteral("deck#0")).y == 100
            && store.entries().value(QStringLiteral("deck#1")).x == -1280
            && store.entries().value(QStringLiteral("deck#1")).y == -1820,
        "group returns to its exact pre-sleep position");

    // Unplugged monitors drop out.
    require(store.merge(QStringLiteral("mac"), {}), "unplugged screens are removed");
    require(!store.entries().contains(QStringLiteral("mac#0")), "removed screen is gone");
}

void testNeighborGeometry()
{
    QHash<QString, ScreenLayoutEntry> entries;
    entries.insert(QStringLiteral("me#0"), ScreenLayoutEntry{QStringLiteral("me#0"), QStringLiteral("me"), 0, 0, 1920, 1080});
    entries.insert(QStringLiteral("peer#0"), ScreenLayoutEntry{QStringLiteral("peer#0"), QStringLiteral("peer"), 1920, 0, 1280, 800});
    entries.insert(QStringLiteral("off#0"), ScreenLayoutEntry{QStringLiteral("off#0"), QStringLiteral("off"), -1280, 0, 1280, 800});
    const QHash<QString, bool> enabled{{QStringLiteral("peer"), true}, {QStringLiteral("off"), false}};

    const auto *right = InputSharingCoordinator::neighborEntry(entries, ScreenEdge::Right,
        entries.value(QStringLiteral("me#0")).rect(), {QStringLiteral("me#0")}, 400, QStringLiteral("me"), enabled);
    require(right && right->screenId == QStringLiteral("peer#0"), "right edge finds the enabled peer");

    const auto *left = InputSharingCoordinator::neighborEntry(entries, ScreenEdge::Left,
        entries.value(QStringLiteral("me#0")).rect(), {QStringLiteral("me#0")}, 400, QStringLiteral("me"), enabled);
    require(left == nullptr, "input-sharing-disabled devices are not crossed into");

    const auto *outside = InputSharingCoordinator::neighborEntry(entries, ScreenEdge::Right,
        entries.value(QStringLiteral("me#0")).rect(), {QStringLiteral("me#0")}, 1050, QStringLiteral("me"), enabled);
    require(outside == nullptr, "cross axis outside the candidate span finds nothing");

    require(InputSharingCoordinator::exitedEdge(QPointF(2000, 400), QRectF(0, 0, 1920, 1080)) == ScreenEdge::Right,
        "exited edge is detected");
    require(!InputSharingCoordinator::exitedEdge(QPointF(500, 400), QRectF(0, 0, 1920, 1080)).has_value(),
        "inside point exits no edge");
}

void testReceiverInjection()
{
    QTemporaryDir directory;
    ScreenLayoutStore store(directory.filePath(QStringLiteral("layout.json")));
    store.merge(QStringLiteral("me"), {{1920, 1080, 1, 0, 0}});
    FakeBackend backend;
    InputSharingCoordinator coordinator(&backend, &store);
    coordinator.configure(QStringLiteral("me"));

    InputSharingCoordinator::Settings settings;
    settings.enabled = true;
    settings.controlDeviceId = QStringLiteral("controller");
    settings.reverseMouseVerticalScroll = true;
    settings.modifierMap.control = QStringLiteral("Alt");
    coordinator.update(settings, QStringLiteral("client"), 1,
        {{QStringLiteral("controller"), true}}, {{QStringLiteral("controller"), QStringLiteral("Controller")}});

    const auto message = [](const QString &kind, const QString &payloadKey, const QJsonObject &payload) {
        return QJsonObject{{QStringLiteral("type"), QStringLiteral("input")},
            {QStringLiteral("origin"), QStringLiteral("controller")},
            {QStringLiteral("target"), QStringLiteral("me")}, {QStringLiteral("kind"), kind},
            {payloadKey, payload}};
    };

    coordinator.handle(message(QStringLiteral("capture"), QStringLiteral("capture"),
        QJsonObject{{QStringLiteral("action"), QStringLiteral("start")},
            {QStringLiteral("screenId"), QStringLiteral("me#0")},
            {QStringLiteral("normalizedX"), 0.0}, {QStringLiteral("normalizedY"), 0.5}}));
    require(!backend.injected.isEmpty() && backend.injected.last().kind == QStringLiteral("move"),
        "capture start warps the local cursor");
    require(backend.injected.last().rect == QRectF(0, 0, 1920, 1080), "warp resolves the receiving screen rect");

    coordinator.handle(message(QStringLiteral("mouseButton"), QStringLiteral("mouse"),
        QJsonObject{{QStringLiteral("action"), QStringLiteral("down")}, {QStringLiteral("button"), QStringLiteral("left")},
            {QStringLiteral("normalizedX"), 0.25}, {QStringLiteral("normalizedY"), 0.25}}));
    require(backend.injected.last().kind == QStringLiteral("button") && backend.injected.last().down,
        "mouse button is injected");

    coordinator.handle(message(QStringLiteral("mouseWheel"), QStringLiteral("mouse"),
        QJsonObject{{QStringLiteral("deltaX"), 0.0}, {QStringLiteral("deltaY"), 1.0}}));
    require(backend.injected.last().kind == QStringLiteral("wheel") && backend.injected.last().y == -1.0,
        "reverse vertical scroll flips deltaY");

    backend.injected.clear();
    coordinator.handle(message(QStringLiteral("key"), QStringLiteral("key"),
        QJsonObject{{QStringLiteral("action"), QStringLiteral("down")}, {QStringLiteral("key"), QStringLiteral("KeyA")},
            {QStringLiteral("modifiers"), QJsonArray{QStringLiteral("Control")}}}));
    require(backend.injected.size() == 2, "modifier and key are both injected");
    require(backend.injected.first().kind == QStringLiteral("key")
            && backend.injected.first().detail == QStringLiteral("Alt") && backend.injected.first().down,
        "receive key mapping remaps Control to Alt");
    require(backend.injected.last().detail == QStringLiteral("KeyA"), "the non-modifier key is injected unmapped");

    backend.injected.clear();
    coordinator.handle(message(QStringLiteral("capture"), QStringLiteral("capture"),
        QJsonObject{{QStringLiteral("action"), QStringLiteral("end")},
            {QStringLiteral("screenId"), QStringLiteral("me#0")}}));
    require(!backend.injected.isEmpty() && backend.injected.last().detail == QStringLiteral("Alt")
            && !backend.injected.last().down,
        "capture end releases remotely pressed modifiers");
}

void testControllerEdgeCrossing()
{
    QTemporaryDir directory;
    ScreenLayoutStore store(directory.filePath(QStringLiteral("layout.json")));
    store.merge(QStringLiteral("me"), {{1920, 1080, 1, 0, 0}});
    store.merge(QStringLiteral("peer"), {{1280, 800, 1, 0, 0}});
    FakeBackend backend;
    InputSharingCoordinator coordinator(&backend, &store);
    coordinator.configure(QStringLiteral("me"));

    QList<QJsonObject> sent;
    QObject::connect(&coordinator, &InputSharingCoordinator::messageReady,
        [&sent](const QJsonObject &message, const QString &) { sent.append(message); });

    InputSharingCoordinator::Settings settings;
    settings.enabled = true; // controlDeviceId empty: this device is the controller
    coordinator.update(settings, QStringLiteral("server"), 1,
        {{QStringLiteral("peer"), true}}, {{QStringLiteral("peer"), QStringLiteral("Peer")}});

    backend.cursor = QPointF(1919.5, 500);
    require(waitUntil([&backend] { return backend.captureActive; }), "edge crossing starts capture");
    require(waitUntil([&sent] {
        return !sent.isEmpty() && sent.first().value(QStringLiteral("kind")) == QStringLiteral("capture")
            && sent.first().value(QStringLiteral("capture")).toObject().value(QStringLiteral("action"))
            == QStringLiteral("start");
    }), "capture start message is sent");
    require(sent.first().value(QStringLiteral("target")) == QStringLiteral("peer"),
        "capture start targets the neighbor device");

    // Moving far left crosses back onto our own screen and ends the capture.
    sent.clear();
    backend.fakeMotion(-3000, 0);
    require(waitUntil([&backend] { return !backend.captureActive; }), "crossing back ends capture");
    bool sawEnd = false;
    for (const auto &message : sent)
        if (message.value(QStringLiteral("kind")) == QStringLiteral("capture")
            && message.value(QStringLiteral("capture")).toObject().value(QStringLiteral("action"))
                == QStringLiteral("end"))
            sawEnd = true;
    require(sawEnd, "capture end message is sent");
    require(!backend.warps.isEmpty(), "the local cursor is warped to the return point");
}

void testAutoControlObservesOnlyMouseBackendActivity()
{
    QTemporaryDir directory;
    ScreenLayoutStore store(directory.filePath(QStringLiteral("layout.json")));
    store.merge(QStringLiteral("me"), {{1920, 1080, 1, 0, 0}});
    FakeBackend backend;
    InputSharingCoordinator coordinator(&backend, &store);
    coordinator.configure(QStringLiteral("me"));

    int physicalMouseEvents = 0;
    QObject::connect(&coordinator, &InputSharingCoordinator::localPhysicalInput,
        [&physicalMouseEvents] { ++physicalMouseEvents; });

    InputSharingCoordinator::Settings settings;
    settings.enabled = true;
    settings.controlDeviceAuto = true;
    settings.controlDeviceId = QStringLiteral("controller");
    coordinator.update(settings, QStringLiteral("client"), 1,
        {{QStringLiteral("controller"), true}}, {{QStringLiteral("controller"), QStringLiteral("Controller")}});
    require(backend.physicalInputMonitoring,
        "Auto observes local physical mouse input while another device is controller");
    require(coordinator.makeHello(QStringLiteral("Receiver"), QString()).value(QStringLiteral("controlDeviceAuto")).toBool(),
        "Auto mode is advertised to the server and peers");

    backend.fakeKey(QStringLiteral("KeyA"), true);
    require(physicalMouseEvents == 0,
        "keyboard activity never requests an Auto control election");

    backend.fakePhysicalInput();
    require(waitUntil([&physicalMouseEvents] { return physicalMouseEvents == 1; }),
        "physical mouse activity is reported for server-authoritative Auto election");

    settings.controlDeviceAuto = false;
    coordinator.update(settings, QStringLiteral("client"), 1,
        {{QStringLiteral("controller"), true}}, {{QStringLiteral("controller"), QStringLiteral("Controller")}});
    require(!backend.physicalInputMonitoring,
        "manual control selection disables Auto mouse observation");
}

void testCoordinateMappingAcrossScalingAndDpi()
{
    // X11/XWayland at 135% fractional scaling: Qt Wayland reports 1422x800 with
    // integer wl_output scale 2.0, while XRandR reports 1422x800. XRandR must
    // win so the right half is not doubled/clamped.
    const QRectF scaledLogical(0, 0, 1422, 800);
    const QList<QRectF> scaledScreens{scaledLogical};
    const QList<QRectF> scaledX11{QRectF(0, 0, 1422, 800)};
    require(X11InputBackend::resolveInjectPosition(scaledLogical, scaledScreens, scaledX11, 2.0, 0.0, 0.0)
            == QPoint(0, 0),
        "135% XWayland top-left maps to (0, 0)");
    require(X11InputBackend::resolveInjectPosition(scaledLogical, scaledScreens, scaledX11, 2.0, 0.5, 0.5)
            == QPoint(711, 400),
        "135% XWayland center maps to (711, 400)");
    require(X11InputBackend::resolveInjectPosition(scaledLogical, scaledScreens, scaledX11, 2.0, 1.0, 1.0)
            == QPoint(1421, 799),
        "135% XWayland bottom-right maps to (1421, 799) without DPR overshoot");

    // Native X11 at 200% scaling (logical 1920x1080, physical XRandR 3840x2160).
    const QRectF hidpiLogical(0, 0, 1920, 1080);
    const QList<QRectF> hidpiScreens{hidpiLogical};
    const QList<QRectF> hidpiX11{QRectF(0, 0, 3840, 2160)};
    require(X11InputBackend::resolveInjectPosition(hidpiLogical, hidpiScreens, hidpiX11, 1.0, 1.0, 1.0)
            == QPoint(3839, 2159),
        "native X11 HiDPI maps directly onto XRandR physical pixels");

    // Multi-monitor XRandR matching selects the second monitor's exact offset.
    const QList<QRectF> multiLogical{QRectF(0, 0, 1920, 1080), QRectF(1920, 0, 1440, 900)};
    const QList<QRectF> multiX11{QRectF(0, 0, 1920, 1080), QRectF(1920, 0, 2880, 1800)};
    require(X11InputBackend::resolveInjectPosition(multiLogical.at(1), multiLogical, multiX11, 1.0, 1.0, 0.5)
            == QPoint(1920 + 2879, 900),
        "multi-monitor X11 maps to the matching XRandR monitor");

    // Portal RemoteDesktop EIS regions: even if Qt reports 1422x800 while KWin
    // reports 1423x800, coordinates land strictly inside the EIS region.
    const QList<QRectF> kwinRegion135{QRectF(0, 0, 1423, 800)};
    const QPointF edge135 = PortalInputBackend::resolveAbsolutePosition(
        scaledLogical, scaledScreens, kwinRegion135, 1.0, 1.0);
    require(edge135 == QPointF(1422.0, 799.0),
        "Portal EIS 135% right/bottom edge stays strictly inside KWin region");

    // After switching 135% -> 100%, KWin publishes a 1920x1080 EIS region.
    const QRectF fullLogical(0, 0, 1920, 1080);
    const QList<QRectF> fullScreens{fullLogical};
    const QList<QRectF> kwinRegion100{QRectF(0, 0, 1920, 1080)};
    const QPointF edge100 = PortalInputBackend::resolveAbsolutePosition(
        fullLogical, fullScreens, kwinRegion100, 1.0, 0.5);
    require(edge100 == QPointF(1919.0, 539.5),
        "Portal EIS 100% right edge reaches 1919");
}

void testReceivingLifecycleAndInjectionFailure()
{
    QTemporaryDir directory;
    ScreenLayoutStore store(directory.filePath(QStringLiteral("layout.json")));
    store.merge(QStringLiteral("me"), {{1920, 1080, 1, 0, 0}});
    FakeBackend backend;
    InputSharingCoordinator coordinator(&backend, &store);
    coordinator.configure(QStringLiteral("me"));

    InputSharingCoordinator::Settings settings;
    settings.enabled = true;
    settings.controlDeviceId = QStringLiteral("controller");
    coordinator.update(settings, QStringLiteral("client"), 1,
        {{QStringLiteral("controller"), true}}, {{QStringLiteral("controller"), QStringLiteral("Controller")}});
    require(backend.receivingEnabled, "receiving lifecycle enables backend when another peer is controller");

    backend.fakeInjectionFailed(QStringLiteral("permission denied"));
    require(coordinator.statusText().contains(QStringLiteral("permission denied")),
        "injection failure is surfaced in coordinator status");

    coordinator.deactivate();
    require(!backend.receivingEnabled, "deactivate disables backend receiving lifecycle");
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    testLayoutStore();
    testNeighborGeometry();
    testReceiverInjection();
    testControllerEdgeCrossing();
    testAutoControlObservesOnlyMouseBackendActivity();
    testCoordinateMappingAcrossScalingAndDpi();
    testReceivingLifecycleAndInjectionFailure();
    qInfo("input-sharing-tests passed");
    return 0;
}
