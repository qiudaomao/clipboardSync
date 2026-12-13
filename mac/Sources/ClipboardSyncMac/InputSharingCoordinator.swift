import ApplicationServices
import AppKit
import CoreGraphics
import Foundation
import IOKit
import IOKit.hid

/// Private CoreGraphics SPI. `CGDisplayHideCursor` is a no-op for a background
/// (`.accessory`) app that never owns the foreground — which is exactly our case while
/// relaying input to a peer. Setting the `SetsCursorInBackground` connection property
/// once lets our hide/show calls take effect regardless of which app is frontmost.
@_silgen_name("CGSSetConnectionProperty")
private func CGSSetConnectionProperty(_ cid: Int32, _ targetCID: Int32, _ key: CFString, _ value: CFTypeRef) -> CGError

@_silgen_name("_CGSDefaultConnection")
private func CGSDefaultConnection() -> Int32

final class InputSharingCoordinator {
    var onMessage: ((InputMessage) -> Void)?
    var onStatus: ((String) -> Void)?
    /// Fired only for a hardware mouse or touchpad report while this device waits in Auto mode.
    /// It deliberately bypasses Quartz event injection, so relayed input cannot elect itself.
    var onLocalPhysicalInput: (() -> Void)?
    /// Debug key-event trace (sent, received, injected) for the key HUD; nil when the HUD is off.
    /// May fire off the main thread.
    var onKeyEvent: ((KeyEventHUD.Direction, String) -> Void)?

    private let deviceId: String
    private let layoutStore: ScreenLayoutStore
    private var role: SyncMode = .client
    private var config = AppConfig.defaults
    private var peerCount = 0
    private var deviceEnabled: [String: Bool] = [:]
    private var deviceNames: [String: String] = [:]
    private var activeScreenId: String?
    private var activeTargetDeviceId: String?
    private var lastCrossedEdge: ScreenEdge = .right
    private var virtualCursor = CGPoint.zero
    private var receivingRemote = false
    private var receivingScreenId: String?
    private var remotePressedMouseButtons: Set<String> = []
    // Synthesized CGEvents carry no click count on their own, and macOS only recognises a
    // double-click when the second down/up pair arrives with `mouseEventClickState` >= 2 — the
    // controller's raw hook sends independent clicks, so consecutive-click state is rebuilt here.
    private var remoteClickState: Int64 = 1
    private var lastRemoteClickButton: String?
    private var lastRemoteClickTime = Date.distantPast
    private var lastRemoteClickPoint = CGPoint.zero
    private var remotePressedSourceModifierKeys: Set<String> = []
    private var remotePressedModifierKeys: Set<String> = []
    private var eventTap: CFMachPort?
    private var eventSource: CFRunLoopSource?
    private var hardwareInputManager: IOHIDManager?
    private var lastModifierKeys: Set<String> = []
    private var lastCapsLockOn = false
    private let mouseMoveSendInterval: TimeInterval = 1.0 / 60.0
    private var lastMouseMoveSentAt = Date.distantPast
    private var pendingMouseMoveTimer: DispatchSourceTimer?
    private var suppressUntil = Date.distantPast
    private var didRequestAccessibility = false
    private var didRequestInputMonitoring = false
    private var localCursorHidden = false
    private var cgCursorHidden = false
    private var didAllowBackgroundCursorHide = false
    private var localCursorDetached = false
    private var cursorHideWindow: NSWindow?
    private var cursorHideObservers: [NSObjectProtocol] = []
    private weak var previousOwnKeyWindow: NSWindow?
    private var previousFrontmostApplication: NSRunningApplication?
    private static let transparentCursor: NSCursor = {
        let size = NSSize(width: 1, height: 1)
        let image = NSImage(size: size)
        image.lockFocus()
        NSColor.clear.set()
        NSRect(origin: .zero, size: size).fill()
        image.unlockFocus()
        return NSCursor(image: image, hotSpot: .zero)
    }()
    private var lastAutoActivityAt = Date.distantPast
    private let autoActivityMinimumInterval: TimeInterval = 0.25
    private var hardwareInputMonitorUnavailable = false
    private static let nonPhysicalHIDTransports = [
        kIOHIDTransportVirtualValue,
        kIOHIDTransportAirPlayValue,
        kIOHIDTransportFIFOValue
    ]

    /// Source for repositioning our own cursor at hand-back. `CGWarpMouseCursorPosition` makes
    /// the window server suppress hardware mouse events for ~0.25s afterwards (and
    /// `CGAssociateMouseAndMouseCursorPosition(1)` does not reliably lift it), which left the
    /// cursor dead at the edge every time it crossed back from a peer. Posting a synthetic
    /// mouse-move from a source whose suppression interval is zero moves the cursor through the
    /// normal event path with no suppression at all.
    private let returnMoveEventSource: CGEventSource? = {
        let source = CGEventSource(stateID: .hidSystemState)
        source?.localEventsSuppressionInterval = 0
        return source
    }()

    init(deviceId: String, layoutStore: ScreenLayoutStore) {
        self.deviceId = deviceId
        self.layoutStore = layoutStore
    }

    deinit {
        for observer in cursorHideObservers {
            NotificationCenter.default.removeObserver(observer)
        }
        cursorHideObservers.removeAll()
    }

    func start() {
        updateInputState()
    }

    func stop() {
        sendPressedModifierKeyUps()
        removeEventTap()
        removeHardwareInputMonitor()
        hardwareInputMonitorUnavailable = false
        showLocalCursor()
        reattachLocalMouseToCursor()
        activeScreenId = nil
        activeTargetDeviceId = nil
        receivingRemote = false
        receivingScreenId = nil
        releaseRemotePressedMouseButtons()
        cancelPendingMouseMove()
        releaseRemoteModifiers()
    }

    func update(config: AppConfig, role: SyncMode, peerCount: Int, deviceEnabled: [String: Bool], deviceNames: [String: String]) {
        let shouldReleaseRemoteModifiers = self.config.keyboardModifierMap != config.keyboardModifierMap
        self.config = config
        self.role = role
        self.peerCount = peerCount
        self.deviceEnabled = deviceEnabled
        self.deviceNames = deviceNames
        if shouldReleaseRemoteModifiers {
            releaseRemoteModifiers()
        }
        updateInputState()
    }

    func makeHello(deviceName: String, deviceAddress: String?) -> InputMessage {
        InputMessage.hello(
            origin: deviceId,
            role: role,
            deviceName: deviceName,
            deviceAddress: deviceAddress,
            screens: Self.currentScreens(),
            enabled: config.inputSharingEnabled && peerCount > 0,
            controlDeviceId: effectiveControlDeviceId,
            controlDeviceAuto: config.controlDeviceAuto
        )
    }

    func handle(_ message: InputMessage) {
        guard message.origin != deviceId, message.target == nil || message.target == deviceId else {
            return
        }

        if message.kind == "hello" {
            updateStatus()
            return
        }

        guard canReceiveRemoteInput else {
            return
        }

        switch message.kind {
        case "capture":
            handleCapture(message.capture)
        case "mouseMove":
            handleRemoteMouseMove(message.mouse)
        case "mouseButton":
            handleRemoteMouseButton(message.mouse)
        case "mouseWheel":
            handleRemoteMouseWheel(message.mouse)
        case "key":
            handleRemoteKey(message.key)
        default:
            break
        }
    }

    private var effectiveControlDeviceId: String {
        guard let controlDeviceId = config.controlDeviceId, !controlDeviceId.isEmpty else {
            return deviceId
        }
        return controlDeviceId
    }

    private var isController: Bool {
        config.inputSharingEnabled && peerCount > 0 && effectiveControlDeviceId == deviceId
    }

    /// The HID monitor is active only while another device is the current controller. Once this
    /// device is elected, the regular event tap owns controller-side capture instead.
    private var shouldMonitorLocalPhysicalInput: Bool {
        config.inputSharingEnabled && peerCount > 0 && config.controlDeviceAuto && !isController
    }

    private var canReceiveRemoteInput: Bool {
        guard config.inputSharingEnabled, peerCount > 0, hasAccessibilityPermission else {
            return false
        }
        return effectiveControlDeviceId != deviceId
    }

    private var hasKnownRemotePeer: Bool {
        layoutStore.entries.values.contains { $0.deviceId != deviceId && deviceEnabled[$0.deviceId] == true }
    }

    private func updateInputState() {
        if config.inputSharingEnabled {
            requestMissingPermissionsIfNeeded()
        }

        if shouldMonitorLocalPhysicalInput {
            ensureHardwareInputMonitor()
        } else {
            removeHardwareInputMonitor()
            hardwareInputMonitorUnavailable = false
        }

        if isController, hasAccessibilityPermission, hasInputMonitoringPermission {
            ensureEventTap()
        } else {
            if activeScreenId != nil {
                endRemoteCapture(returnToScreenId: nil)
            }
            removeEventTap()
            cancelPendingMouseMove()
        }
        // A controller that vanishes mid-session (app quit, network drop) never sends its
        // capture "end", so any modifiers it left pressed have to be released here when
        // receiving stops being possible — otherwise they stay held system-wide.
        if !canReceiveRemoteInput {
            releaseRemoteModifiers()
            releaseRemotePressedMouseButtons()
            receivingRemote = false
            receivingScreenId = nil
        }
        updateStatus()
    }

    private func updateStatus() {
        let status: String
        if !config.inputSharingEnabled {
            status = AppText.text("input.off")
        } else if peerCount == 0 {
            status = AppText.text("input.waitingPeer")
        } else if !hasAccessibilityPermission {
            status = AppText.text("input.grantAccessibility")
        } else if (isController || shouldMonitorLocalPhysicalInput) && !hasInputMonitoringPermission {
            status = AppText.text("input.grantInputMonitoring")
        } else if shouldMonitorLocalPhysicalInput && hardwareInputMonitorUnavailable {
            status = AppText.text("input.autoMonitorUnavailable")
        } else if isController && !hasKnownRemotePeer {
            status = AppText.text("input.waitingPeerScreen")
        } else if isController, let activeTargetDeviceId {
            status = AppText.format("input.controllingPeer", deviceNames[activeTargetDeviceId] ?? activeTargetDeviceId)
        } else if isController {
            status = AppText.text("input.ready")
        } else {
            status = AppText.text("input.receiving")
        }
        onStatus?(status)
    }

    private func ensureEventTap() {
        guard eventTap == nil else {
            return
        }

        guard hasInputMonitoringPermission else {
            onStatus?(AppText.text("input.grantInputMonitoring"))
            requestInputMonitoringPermission()
            return
        }

        let mask =
            (1 << CGEventType.mouseMoved.rawValue) |
            (1 << CGEventType.leftMouseDragged.rawValue) |
            (1 << CGEventType.rightMouseDragged.rawValue) |
            (1 << CGEventType.otherMouseDragged.rawValue) |
            (1 << CGEventType.leftMouseDown.rawValue) |
            (1 << CGEventType.leftMouseUp.rawValue) |
            (1 << CGEventType.rightMouseDown.rawValue) |
            (1 << CGEventType.rightMouseUp.rawValue) |
            (1 << CGEventType.otherMouseDown.rawValue) |
            (1 << CGEventType.otherMouseUp.rawValue) |
            (1 << CGEventType.scrollWheel.rawValue) |
            (1 << CGEventType.keyDown.rawValue) |
            (1 << CGEventType.keyUp.rawValue) |
            (1 << CGEventType.flagsChanged.rawValue)

        let userInfo = Unmanaged.passUnretained(self).toOpaque()
        guard let tap = CGEvent.tapCreate(
            tap: .cgSessionEventTap,
            place: .headInsertEventTap,
            options: .defaultTap,
            eventsOfInterest: CGEventMask(mask),
            callback: Self.eventCallback,
            userInfo: userInfo
        ) else {
            onStatus?(AppText.text("input.grantBoth"))
            requestMissingPermissionsIfNeeded()
            return
        }

        eventTap = tap
        eventSource = CFMachPortCreateRunLoopSource(kCFAllocatorDefault, tap, 0)
        if let eventSource {
            CFRunLoopAddSource(CFRunLoopGetMain(), eventSource, .commonModes)
        }
        CGEvent.tapEnable(tap: tap, enable: true)
    }

    private func removeEventTap() {
        if let eventSource {
            CFRunLoopRemoveSource(CFRunLoopGetMain(), eventSource, .commonModes)
        }
        if let eventTap {
            CFMachPortInvalidate(eventTap)
        }
        eventTap = nil
        eventSource = nil
    }

    /// Quartz can carry events injected by this app or another process. Auto election must use a
    /// lower-level source instead: IOHIDManager reports only incoming HID values from the local
    /// mouse or touchpad, before CGEvent posting/injection is involved. Keyboard activity never
    /// elects a controller: a user may deliberately use a mouse on one device and a keyboard on
    /// another at the same time.
    private func ensureHardwareInputMonitor() {
        guard hardwareInputManager == nil else {
            hardwareInputMonitorUnavailable = false
            return
        }
        guard hasInputMonitoringPermission else {
            onStatus?(AppText.text("input.grantInputMonitoring"))
            requestInputMonitoringPermission()
            return
        }

        let manager = IOHIDManagerCreate(kCFAllocatorDefault, IOOptionBits(kIOHIDOptionsTypeNone))
        let matches: [[String: Any]] = [
            [kIOHIDDeviceUsagePageKey as String: kHIDPage_GenericDesktop,
             kIOHIDDeviceUsageKey as String: kHIDUsage_GD_Mouse],
            [kIOHIDDeviceUsagePageKey as String: kHIDPage_Digitizer,
             kIOHIDDeviceUsageKey as String: kHIDUsage_Dig_TouchPad]
        ]
        IOHIDManagerSetDeviceMatchingMultiple(manager, matches as CFArray)
        let userInfo = Unmanaged.passUnretained(self).toOpaque()
        IOHIDManagerRegisterDeviceMatchingCallback(manager, Self.hardwareDeviceMatchedCallback, userInfo)
        IOHIDManagerRegisterDeviceRemovalCallback(manager, Self.hardwareDeviceRemovedCallback, userInfo)
        IOHIDManagerRegisterInputValueCallback(manager, Self.hardwareInputCallback, userInfo)
        IOHIDManagerScheduleWithRunLoop(manager, CFRunLoopGetMain(), CFRunLoopMode.commonModes.rawValue)
        let result = IOHIDManagerOpen(manager, IOOptionBits(kIOHIDOptionsTypeNone))
        guard result == kIOReturnSuccess else {
            IOHIDManagerUnscheduleFromRunLoop(manager, CFRunLoopGetMain(), CFRunLoopMode.commonModes.rawValue)
            hardwareInputMonitorUnavailable = true
            NSLog("Failed to start Auto control hardware-input monitor: IOReturn \(result)")
            return
        }
        hardwareInputManager = manager
        hardwareInputMonitorUnavailable = false
        NSLog("Auto control hardware-input monitor started")
    }

    private func removeHardwareInputMonitor() {
        guard let manager = hardwareInputManager else {
            return
        }
        IOHIDManagerUnscheduleFromRunLoop(manager, CFRunLoopGetMain(), CFRunLoopMode.commonModes.rawValue)
        IOHIDManagerClose(manager, IOOptionBits(kIOHIDOptionsTypeNone))
        hardwareInputManager = nil
        NSLog("Auto control hardware-input monitor stopped")
    }

    private static let hardwareDeviceMatchedCallback: IOHIDDeviceCallback = { context, result, _, device in
        guard result == kIOReturnSuccess, let context else {
            return
        }
        let coordinator = Unmanaged<InputSharingCoordinator>.fromOpaque(context).takeUnretainedValue()
        coordinator.logHardwareDevice(device, action: "matched")
    }

    private static let hardwareDeviceRemovedCallback: IOHIDDeviceCallback = { context, result, _, device in
        guard result == kIOReturnSuccess, let context else {
            return
        }
        let coordinator = Unmanaged<InputSharingCoordinator>.fromOpaque(context).takeUnretainedValue()
        coordinator.logHardwareDevice(device, action: "removed")
    }

    private static let hardwareInputCallback: IOHIDValueCallback = { context, result, _, value in
        guard result == kIOReturnSuccess, let context else {
            return
        }
        let coordinator = Unmanaged<InputSharingCoordinator>.fromOpaque(context).takeUnretainedValue()
        coordinator.handleHardwareInput(value)
    }

    private func handleHardwareInput(_ value: IOHIDValue) {
        let element = IOHIDValueGetElement(value)
        switch IOHIDElementGetType(element) {
        case kIOHIDElementTypeInput_Misc,
             kIOHIDElementTypeInput_Button,
             kIOHIDElementTypeInput_Axis,
             kIOHIDElementTypeInput_ScanCodes:
            break
        default:
            return
        }
        // Device matching is intentionally broad enough to enumerate composite hardware such
        // as a MacBook keyboard/trackpad or a keyboard that also exposes a mouse collection.
        // IOHIDManager then sends every input value from each enumerated device, including its
        // keyboard collections. Classify the value's application-collection ancestry here so a
        // keyboard report cannot elect this device merely because the same hardware also has a
        // pointing collection.
        guard !IOHIDElementIsVirtual(element),
              let collection = Self.pointerApplicationCollection(for: element) else {
            return
        }
        let device = IOHIDElementGetDevice(element)
        guard Self.isPhysicalPointingDevice(device) else {
            return
        }
        guard shouldMonitorLocalPhysicalInput else {
            return
        }
        let now = Date()
        guard now.timeIntervalSince(lastAutoActivityAt) >= autoActivityMinimumInterval else {
            return
        }
        lastAutoActivityAt = now
        let product = Self.deviceStringProperty(device, key: kIOHIDProductKey as String) ?? "unknown"
        let transport = Self.deviceStringProperty(device, key: kIOHIDTransportKey as String) ?? "built-in"
        NSLog(
            "Auto control detected local physical pointer input: product=\(product), "
            + "transport=\(transport), collection=\(collection.usagePage):\(collection.usage), "
            + "element=\(IOHIDElementGetUsagePage(element)):\(IOHIDElementGetUsage(element))"
        )
        onLocalPhysicalInput?()
    }

    /// Returns only the Mouse or Touch Pad application collection that owns this value. A HID
    /// device can expose several top-level collections, so checking only the device's usage pairs
    /// is insufficient: a keyboard collection on combined hardware must remain keyboard-only.
    private static func pointerApplicationCollection(for element: IOHIDElement) -> (usagePage: UInt32, usage: UInt32)? {
        var current: IOHIDElement? = element
        while let node = current {
            if IOHIDElementGetType(node) == kIOHIDElementTypeCollection,
               IOHIDElementGetCollectionType(node) == kIOHIDElementCollectionTypeApplication {
                let usagePage = IOHIDElementGetUsagePage(node)
                let usage = IOHIDElementGetUsage(node)
                if (usagePage == kHIDPage_GenericDesktop && usage == kHIDUsage_GD_Mouse)
                    || (usagePage == kHIDPage_Digitizer && usage == kHIDUsage_Dig_TouchPad) {
                    return (usagePage, usage)
                }
            }
            current = IOHIDElementGetParent(node)
        }
        return nil
    }

    /// Synthetic HID providers are visible to IOHIDManager too. A built-in device is physical;
    /// otherwise require a real transport and reject transports explicitly used for virtual or
    /// remotely forwarded devices. This keeps CGEvent injection and virtual-HID remappers from
    /// electing themselves while retaining USB, Bluetooth, SPI, I2C, and future physical buses.
    private static func isPhysicalPointingDevice(_ device: IOHIDDevice) -> Bool {
        if let builtIn = IOHIDDeviceGetProperty(device, kIOHIDBuiltInKey as CFString) as? NSNumber,
           builtIn.boolValue {
            return true
        }
        guard let transport = deviceStringProperty(device, key: kIOHIDTransportKey as String),
              !transport.isEmpty else {
            return false
        }
        return !nonPhysicalHIDTransports.contains { $0.caseInsensitiveCompare(transport) == .orderedSame }
    }

    private static func deviceStringProperty(_ device: IOHIDDevice, key: String) -> String? {
        IOHIDDeviceGetProperty(device, key as CFString) as? String
    }

    private func logHardwareDevice(_ device: IOHIDDevice, action: String) {
        let product = Self.deviceStringProperty(device, key: kIOHIDProductKey as String) ?? "unknown"
        let transport = Self.deviceStringProperty(device, key: kIOHIDTransportKey as String) ?? "none"
        let builtIn = (IOHIDDeviceGetProperty(device, kIOHIDBuiltInKey as CFString) as? NSNumber)?.boolValue ?? false
        let physicalTransport = Self.isPhysicalPointingDevice(device)
        NSLog(
            "Auto control HID device \(action): product=\(product), transport=\(transport), "
            + "builtIn=\(builtIn), physicalTransport=\(physicalTransport)"
        )
    }

    private static let eventCallback: CGEventTapCallBack = { _, type, event, userInfo in
        guard let userInfo else {
            return Unmanaged.passUnretained(event)
        }
        let coordinator = Unmanaged<InputSharingCoordinator>.fromOpaque(userInfo).takeUnretainedValue()
        if type == .tapDisabledByTimeout || type == .tapDisabledByUserInput {
            if let eventTap = coordinator.eventTap {
                CGEvent.tapEnable(tap: eventTap, enable: true)
            }
            return Unmanaged.passUnretained(event)
        }
        return coordinator.handleLocalEvent(type: type, event: event)
    }

    private func handleLocalEvent(type: CGEventType, event: CGEvent) -> Unmanaged<CGEvent>? {
        guard isController, hasAccessibilityPermission, hasInputMonitoringPermission, Date() >= suppressUntil else {
            return Unmanaged.passUnretained(event)
        }

        switch type {
        case .mouseMoved, .leftMouseDragged, .rightMouseDragged, .otherMouseDragged:
            return handleLocalMouseMove(event)
        case .leftMouseDown, .leftMouseUp, .rightMouseDown, .rightMouseUp, .otherMouseDown, .otherMouseUp:
            guard activeScreenId != nil else {
                return Unmanaged.passUnretained(event)
            }
            flushPendingMouseMove()
            sendMouseButton(type: type, event: event)
            return nil
        case .scrollWheel:
            guard activeScreenId != nil else {
                return Unmanaged.passUnretained(event)
            }
            flushPendingMouseMove()
            sendMouseWheel(event)
            return nil
        case .keyDown, .keyUp:
            guard activeScreenId != nil else {
                return Unmanaged.passUnretained(event)
            }
            sendKey(event, action: type == .keyDown ? "down" : "up")
            return nil
        case .flagsChanged:
            guard activeScreenId != nil else {
                return Unmanaged.passUnretained(event)
            }
            sendModifierChanges(event)
            return nil
        default:
            return Unmanaged.passUnretained(event)
        }
    }

    private func handleLocalMouseMove(_ event: CGEvent) -> Unmanaged<CGEvent>? {
        if activeScreenId == nil {
            guard
                let current = currentLocalScreen(at: event.location),
                let currentEntry = layoutStore.entries[current.screenId]
            else {
                return Unmanaged.passUnretained(event)
            }
            guard let match = crossingNeighbor(
                at: event.location,
                currentEntry: currentEntry,
                currentRealRect: current.realRect
            ) else {
                return Unmanaged.passUnretained(event)
            }
            startRemoteCapture(target: match.neighbor, canvasPoint: match.canvasPoint, edge: match.edge)
            return nil
        }

        let dx = event.getDoubleValueField(.mouseEventDeltaX)
        let dy = event.getDoubleValueField(.mouseEventDeltaY)
        virtualCursor.x += dx
        virtualCursor.y += dy

        advanceRemoteCursor()
        return nil
    }

    /// Which of this machine's own monitors currently contains the cursor, alongside that
    /// monitor's real Quartz rect.
    private func currentLocalScreen(at location: CGPoint) -> (screenId: String, realRect: CGRect)? {
        for (index, displayId) in Self.activeDisplayIds().enumerated() {
            let rect = CGDisplayBounds(displayId)
            if rect.contains(location) {
                return ("\(deviceId)#\(index)", rect)
            }
        }
        return nil
    }

    /// Local cursor is in Quartz global coordinates, relative to the current monitor's real rect.
    /// The shared layout canvas uses the same top-left-origin, y-down convention, so translating
    /// is just an offset by that monitor's own layout entry origin. The four-edge check is against
    /// the CURRENT monitor's own real bounds, not the union of all this machine's monitors — for
    /// an irregular layout (e.g. one monitor taller than the other) the union's top edge only
    /// coincides with the taller monitor, so a cursor over the shorter one could never reach it.
    /// Checking the current monitor's own edges instead still can't wrongly trigger at an internal
    /// seam between two of this machine's own screens: the neighbor search below always excludes
    /// this device's own screens on this first hop, so it naturally finds nothing there and lets
    /// the OS carry the cursor across the seam on its own.
    private func crossingNeighbor(
        at location: CGPoint,
        currentEntry: ScreenLayoutEntry,
        currentRealRect: CGRect
    ) -> (edge: ScreenEdge, neighbor: ScreenLayoutEntry, canvasPoint: CGPoint)? {
        let threshold = 2.0
        let canvasPoint = CGPoint(
            x: currentEntry.x + (location.x - currentRealRect.minX),
            y: currentEntry.y + (location.y - currentRealRect.minY)
        )

        var candidateEdges: [ScreenEdge] = []
        if Double(location.x) >= Double(currentRealRect.maxX) - threshold { candidateEdges.append(.right) }
        if Double(location.x) <= Double(currentRealRect.minX) + threshold { candidateEdges.append(.left) }
        if Double(location.y) <= Double(currentRealRect.minY) + threshold { candidateEdges.append(.top) }
        if Double(location.y) >= Double(currentRealRect.maxY) - threshold { candidateEdges.append(.bottom) }

        let ownScreenIds = Set(layoutStore.entries.values.filter { $0.deviceId == deviceId }.map(\.screenId))

        for edge in candidateEdges {
            let crossAxis = (edge == .left || edge == .right) ? canvasPoint.y : canvasPoint.x
            if let match = neighbor(beyond: edge, of: currentEntry.rect, excludingScreenIds: ownScreenIds, crossAxis: crossAxis) {
                return (edge, match, canvasPoint)
            }
        }
        return nil
    }

    /// Finds the closest enabled screen positioned beyond `edge` of `rect` whose span across the
    /// perpendicular axis covers `crossAxis`. Tolerates a small gap so screens dragged in the
    /// layout window don't need to touch pixel-perfectly. A candidate belonging to this device
    /// itself is always eligible (used to detect "back to my own screen" hand-offs).
    private func neighbor(beyond edge: ScreenEdge, of rect: CGRect, excludingScreenIds: Set<String>, crossAxis: Double) -> ScreenLayoutEntry? {
        let epsilon = 48.0
        var best: ScreenLayoutEntry?
        var bestGap = Double.greatestFiniteMagnitude

        for entry in layoutStore.entries.values where !excludingScreenIds.contains(entry.screenId) {
            guard entry.deviceId == deviceId || deviceEnabled[entry.deviceId] == true else {
                continue
            }
            let candidate = entry.rect
            let gap: Double
            switch edge {
            case .right:
                guard candidate.maxY > crossAxis, candidate.minY < crossAxis else { continue }
                gap = candidate.minX - rect.maxX
            case .left:
                guard candidate.maxY > crossAxis, candidate.minY < crossAxis else { continue }
                gap = rect.minX - candidate.maxX
            case .bottom:
                guard candidate.maxX > crossAxis, candidate.minX < crossAxis else { continue }
                gap = candidate.minY - rect.maxY
            case .top:
                guard candidate.maxX > crossAxis, candidate.minX < crossAxis else { continue }
                gap = rect.minY - candidate.maxY
            }
            guard gap >= -epsilon, gap < bestGap else { continue }
            bestGap = gap
            best = entry
        }
        return best
    }

    private func exitedEdge(of point: CGPoint, rect: CGRect) -> ScreenEdge? {
        let left = rect.minX - point.x
        let right = point.x - rect.maxX
        let top = rect.minY - point.y
        let bottom = point.y - rect.maxY
        let maxOverflow = max(max(left, right), max(top, bottom))
        guard maxOverflow > 0 else {
            return nil
        }
        if maxOverflow == left { return .left }
        if maxOverflow == right { return .right }
        if maxOverflow == top { return .top }
        return .bottom
    }

    private func clamp(_ point: CGPoint, to rect: CGRect) -> CGPoint {
        CGPoint(x: min(max(point.x, rect.minX), rect.maxX), y: min(max(point.y, rect.minY), rect.maxY))
    }

    private func startRemoteCapture(target: ScreenLayoutEntry, canvasPoint: CGPoint, edge: ScreenEdge) {
        // Baseline the caps-lock state so a session that starts with caps already on doesn't
        // read the first flagsChanged as a toggle.
        lastCapsLockOn = CGEventSource.flagsState(.combinedSessionState).contains(.maskAlphaShift)
        virtualCursor = clamp(canvasPoint, to: target.rect)
        activeScreenId = target.screenId
        activeTargetDeviceId = target.deviceId
        lastCrossedEdge = edge
        hideLocalCursor()
        detachLocalMouseFromCursor()
        sendCapture(action: "start", targetDeviceId: target.deviceId, screenId: target.screenId, edge: edge, entry: target)
        sendMouseMoveNow()
        updateStatus()
    }

    /// Walks the shared layout each time the virtual cursor leaves the currently active screen's
    /// rect, handing capture off to whichever neighbor covers that boundary (which may be another
    /// screen on the same remote machine, or one of this controller's own screens, ending remote
    /// capture) and sticking at the edge when there's none.
    private func advanceRemoteCursor() {
        guard let activeScreenId, let activeTargetDeviceId, let activeEntry = layoutStore.entries[activeScreenId] else {
            endRemoteCapture(returnToScreenId: nil)
            return
        }

        let rect = activeEntry.rect
        guard let edge = exitedEdge(of: virtualCursor, rect: rect) else {
            queueMouseMove()
            return
        }

        let crossAxis = (edge == .left || edge == .right) ? virtualCursor.y : virtualCursor.x
        guard let match = neighbor(beyond: edge, of: rect, excludingScreenIds: [activeScreenId], crossAxis: crossAxis) else {
            virtualCursor = clamp(virtualCursor, to: rect)
            queueMouseMove()
            return
        }

        lastCrossedEdge = edge

        if match.deviceId == deviceId {
            virtualCursor = clamp(virtualCursor, to: match.rect)
            endRemoteCapture(returnToScreenId: match.screenId)
            return
        }

        cancelPendingMouseMove()
        // Moving between two monitors of the SAME peer is a hand-off, not a hand-back: sending
        // "end" there made the receiver tear down its capture state mid-gesture, which dropped
        // any drag crossing the boundary and released held modifiers. Send only the "start" that
        // tells it which monitor the normalized coordinates now refer to.
        if match.deviceId != activeTargetDeviceId {
            sendPressedModifierKeyUps()
            sendCapture(action: "end", targetDeviceId: activeTargetDeviceId, screenId: activeScreenId, edge: edge, entry: activeEntry)
        }
        virtualCursor = clamp(virtualCursor, to: match.rect)
        self.activeScreenId = match.screenId
        self.activeTargetDeviceId = match.deviceId
        sendCapture(action: "start", targetDeviceId: match.deviceId, screenId: match.screenId, edge: edge, entry: match)
        sendMouseMoveNow()
        updateStatus()
    }

    private func endRemoteCapture(returnToScreenId: String?) {
        guard let currentScreenId = activeScreenId, let currentTargetDeviceId = activeTargetDeviceId else {
            return
        }
        showLocalCursor()
        cancelPendingMouseMove()
        sendPressedModifierKeyUps()
        sendCapture(action: "end", targetDeviceId: currentTargetDeviceId, screenId: currentScreenId, edge: lastCrossedEdge, entry: layoutStore.entries[currentScreenId])
        activeScreenId = nil
        activeTargetDeviceId = nil
        // Unfreeze BEFORE the warp so the warp runs on an associated cursor; the warp itself
        // then re-calls associate to release the window server's post-warp hardware-event
        // suppression (the SDL/deskflow recipe — the release only works reliably when the call
        // isn't also flipping the association state).
        reattachLocalMouseToCursor()
        if let returnToScreenId {
            warpLocalCursorToReturnPoint(screenId: returnToScreenId)
        }
        updateStatus()
    }

    private func warpLocalCursorToReturnPoint(screenId: String) {
        guard let localEntry = layoutStore.entries[screenId] else {
            return
        }
        let realRect = localScreenRealRect(forScreenId: screenId) ?? Self.desktopBounds()
        let raw = CGPoint(
            x: realRect.minX + (virtualCursor.x - localEntry.x),
            y: realRect.minY + (virtualCursor.y - localEntry.y)
        )
        let clampedX = min(max(raw.x, realRect.minX), max(realRect.maxX - 2, realRect.minX))
        let clampedY = min(max(raw.y, realRect.minY), max(realRect.maxY - 2, realRect.minY))
        let point = CGPoint(x: clampedX, y: clampedY)
        // Set the tap-suppression window BEFORE posting: the return point sits inside the
        // crossing threshold band, so our own injected move would otherwise instantly
        // re-trigger crossingNeighbor and bounce capture straight back to the peer.
        suppressUntil = Date().addingTimeInterval(0.08)
        if let event = CGEvent(mouseEventSource: returnMoveEventSource, mouseType: .mouseMoved, mouseCursorPosition: point, mouseButton: .left) {
            event.post(tap: .cghidEventTap)
        } else {
            CGWarpMouseCursorPosition(point)
            CGAssociateMouseAndMouseCursorPosition(1)
        }
    }

    private func sendCapture(action: String, targetDeviceId: String, screenId: String, edge: ScreenEdge, entry: ScreenLayoutEntry?) {
        let normalized = entry.map(normalizedPoint) ?? (x: 0, y: 0)
        onMessage?(InputMessage(
            type: "input",
            origin: deviceId,
            target: targetDeviceId,
            kind: "capture",
            role: nil,
            deviceName: nil,
            deviceAddress: nil,
            screens: nil,
            enabled: nil,
            controlDeviceId: nil,
            layout: nil,
            capture: InputCapturePayload(
                action: action,
                edge: edge.rawValue,
                screenId: screenId,
                normalizedX: normalized.x,
                normalizedY: normalized.y
            ),
            mouse: nil,
            key: nil,
            sentAt: Date().timeIntervalSince1970
        ))
    }

    private func normalizedPoint(in entry: ScreenLayoutEntry) -> (x: Double, y: Double) {
        let x = min(max((virtualCursor.x - entry.x) / max(entry.width, 1), 0), 1)
        let y = min(max((virtualCursor.y - entry.y) / max(entry.height, 1), 0), 1)
        return (x, y)
    }

    private func sendMouseMove() {
        guard let target = activeTargetDeviceId, let screenId = activeScreenId, let entry = layoutStore.entries[screenId] else {
            return
        }
        let normalized = normalizedPoint(in: entry)
        onMessage?(InputMessage(
            type: "input",
            origin: deviceId,
            target: target,
            kind: "mouseMove",
            role: nil,
            deviceName: nil,
            deviceAddress: nil,
            screens: nil,
            enabled: nil,
            controlDeviceId: nil,
            layout: nil,
            capture: nil,
            mouse: InputMousePayload(
                action: "move",
                button: nil,
                normalizedX: normalized.x,
                normalizedY: normalized.y,
                deltaX: nil,
                deltaY: nil,
                modifiers: nil
            ),
            key: nil,
            sentAt: Date().timeIntervalSince1970
        ))
    }

    private func queueMouseMove() {
        let elapsed = Date().timeIntervalSince(lastMouseMoveSentAt)
        if elapsed >= mouseMoveSendInterval {
            sendMouseMoveNow()
            return
        }

        guard pendingMouseMoveTimer == nil else {
            return
        }

        let delay = mouseMoveSendInterval - elapsed
        let timer = DispatchSource.makeTimerSource(queue: .main)
        timer.schedule(deadline: .now() + delay)
        timer.setEventHandler { [weak self] in
            guard let self else {
                return
            }
            self.pendingMouseMoveTimer = nil
            guard self.activeScreenId != nil else {
                return
            }
            self.sendMouseMoveNow()
        }
        pendingMouseMoveTimer = timer
        timer.resume()
    }

    private func sendMouseMoveNow() {
        cancelPendingMouseMove()
        lastMouseMoveSentAt = Date()
        sendMouseMove()
    }

    private func flushPendingMouseMove() {
        guard pendingMouseMoveTimer != nil else {
            return
        }
        sendMouseMoveNow()
    }

    private func cancelPendingMouseMove() {
        pendingMouseMoveTimer?.cancel()
        pendingMouseMoveTimer = nil
    }

    private func sendMouseButton(type: CGEventType, event: CGEvent) {
        guard let target = activeTargetDeviceId, let screenId = activeScreenId, let entry = layoutStore.entries[screenId] else {
            return
        }
        let action = type == .leftMouseDown || type == .rightMouseDown || type == .otherMouseDown ? "down" : "up"
        let button: String
        switch type {
        case .rightMouseDown, .rightMouseUp:
            button = "right"
        case .otherMouseDown, .otherMouseUp:
            // Every non-left/right button arrives as `otherMouse`; only the button number
            // distinguishes the wheel click from the thumb buttons, so reporting them all as
            // "middle" lost back/forward on the way out.
            switch event.getIntegerValueField(.mouseEventButtonNumber) {
            case 3:
                button = "back"
            case 4:
                button = "forward"
            default:
                button = "middle"
            }
        default:
            button = "left"
        }
        let normalized = normalizedPoint(in: entry)
        onMessage?(InputMessage(
            type: "input",
            origin: deviceId,
            target: target,
            kind: "mouseButton",
            role: nil,
            deviceName: nil,
            deviceAddress: nil,
            screens: nil,
            enabled: nil,
            controlDeviceId: nil,
            layout: nil,
            capture: nil,
            mouse: InputMousePayload(
                action: action,
                button: button,
                normalizedX: normalized.x,
                normalizedY: normalized.y,
                deltaX: nil,
                deltaY: nil,
                modifiers: Array(lastModifierKeys).sorted()
            ),
            key: nil,
            sentAt: Date().timeIntervalSince1970
        ))
    }

    private func sendMouseWheel(_ event: CGEvent) {
        guard let target = activeTargetDeviceId, let screenId = activeScreenId, let entry = layoutStore.entries[screenId] else {
            return
        }
        let normalized = normalizedPoint(in: entry)
        onMessage?(InputMessage(
            type: "input",
            origin: deviceId,
            target: target,
            kind: "mouseWheel",
            role: nil,
            deviceName: nil,
            deviceAddress: nil,
            screens: nil,
            enabled: nil,
            controlDeviceId: nil,
            layout: nil,
            capture: nil,
            mouse: InputMousePayload(
                action: "wheel",
                button: nil,
                normalizedX: normalized.x,
                normalizedY: normalized.y,
                deltaX: event.getDoubleValueField(.scrollWheelEventDeltaAxis2),
                deltaY: event.getDoubleValueField(.scrollWheelEventDeltaAxis1),
                modifiers: nil
            ),
            key: nil,
            sentAt: Date().timeIntervalSince1970
        ))
    }

    private func sendKey(_ event: CGEvent, action: String) {
        let code = CGKeyCode(event.getIntegerValueField(.keyboardEventKeycode))
        guard let key = Self.macKeyToCanonical[code] else {
            return
        }
        sendKeyPayload(key: key, action: action, modifiers: Self.modifiers(from: event.flags))
    }

    private func sendModifierChanges(_ event: CGEvent) {
        // Caps lock never arrives as keyDown/keyUp — only as a flagsChanged with the alphaShift
        // flag reflecting the new LOCK STATE (and a second, identical-flags event on key
        // release). Diffing the flag sends exactly one tap per toggle, and sending it as a
        // down+up pair matters because the receiver's OS toggles its caps state on key-down.
        let capsLockOn = event.flags.contains(.maskAlphaShift)
        if capsLockOn != lastCapsLockOn {
            lastCapsLockOn = capsLockOn
            sendKeyPayload(key: "CapsLock", action: "down", modifiers: [])
            sendKeyPayload(key: "CapsLock", action: "up", modifiers: [])
        }

        let next = Set(Self.modifiers(from: event.flags))
        for key in next.subtracting(lastModifierKeys) {
            sendKeyPayload(key: key, action: "down", modifiers: Array(next).sorted())
        }
        for key in lastModifierKeys.subtracting(next) {
            sendKeyPayload(key: key, action: "up", modifiers: Array(next).sorted())
        }
        lastModifierKeys = next
    }

    private func sendPressedModifierKeyUps() {
        guard !lastModifierKeys.isEmpty else {
            return
        }
        for key in lastModifierKeys.sorted() {
            sendKeyPayload(key: key, action: "up", modifiers: [])
        }
        lastModifierKeys.removeAll()
    }

    private func sendKeyPayload(key: String, action: String, modifiers: [String]) {
        guard let target = activeTargetDeviceId else {
            return
        }
        onKeyEvent?(.sent, Self.describeKey(key, action: action, modifiers: modifiers))
        onMessage?(InputMessage(
            type: "input",
            origin: deviceId,
            target: target,
            kind: "key",
            role: nil,
            deviceName: nil,
            deviceAddress: nil,
            screens: nil,
            enabled: nil,
            controlDeviceId: nil,
            layout: nil,
            capture: nil,
            mouse: nil,
            key: InputKeyPayload(action: action, key: key, modifiers: modifiers),
            sentAt: Date().timeIntervalSince1970
        ))
    }

    private func handleCapture(_ capture: InputCapturePayload?) {
        guard let capture else {
            return
        }
        if capture.action == "start" {
            // Already receiving means this is a hand-off between two of our own monitors rather
            // than a fresh capture, and a drag may be in flight across it. Wiping the pressed
            // buttons here stopped `remoteDragEventType` resolving, so post-crossing moves went
            // out as plain moves while the button was still physically down — a window being
            // dragged simply stopped following the cursor at the screen boundary.
            let isScreenHandoff = receivingRemote
            receivingRemote = true
            receivingScreenId = capture.screenId
            if !isScreenHandoff {
                remotePressedMouseButtons.removeAll()
                releaseRemoteModifiers()
            }
            if isScreenHandoff, let eventType = remoteDragEventType {
                // Warping mid-drag moves the cursor without telling the drag, which drops it.
                // Carry the drag onto the new monitor with a drag event instead.
                let point = pointFor(normalizedX: capture.normalizedX, normalizedY: capture.normalizedY)
                postMouseEvent(type: eventType, button: remoteDragButton, at: point, clickState: remoteClickState)
            } else {
                warpTo(normalizedX: capture.normalizedX, normalizedY: capture.normalizedY)
            }
        } else if capture.action == "end" {
            // A real hand-back: drop anything still held. Clearing the set without posting the
            // matching up event left the button down as far as macOS was concerned.
            releaseRemotePressedMouseButtons()
            releaseRemoteModifiers()
            receivingRemote = false
            receivingScreenId = nil
        }
    }

    private func handleRemoteMouseMove(_ mouse: InputMousePayload?) {
        guard receivingRemote, let mouse, let x = mouse.normalizedX, let y = mouse.normalizedY else {
            return
        }
        let point = pointFor(normalizedX: x, normalizedY: y)
        if let eventType = remoteDragEventType {
            // Drags inherit the initiating click's count, matching real events — a double-click-
            // and-drag selects by word only when its drag events also report clickState 2.
            postMouseEvent(type: eventType, button: remoteDragButton, at: point, clickState: remoteClickState)
        } else {
            postMouseEvent(type: .mouseMoved, button: .left, at: point)
        }
    }

    private func handleRemoteMouseButton(_ mouse: InputMousePayload?) {
        guard receivingRemote, let mouse else {
            return
        }
        // Button events stamped with the controller's modifier snapshot reconcile just
        // like key events, so a stale held modifier can't turn a plain click into a
        // Cmd/Ctrl-click (and a real modifier-click re-asserts any lost modifier).
        if let modifiers = mouse.modifiers {
            remotePressedSourceModifierKeys = Set(modifiers)
            reconcileRemoteModifierState()
        }
        let buttonName = canonicalMouseButton(mouse.button)
        let button = cgMouseButton(for: buttonName)
        let point = mouse.normalizedX.flatMap { x in
            mouse.normalizedY.map { y in pointFor(normalizedX: x, normalizedY: y) }
        } ?? currentCursorLocation()
        let eventType: CGEventType
        switch (buttonName, mouse.action) {
        case ("right", "down"):
            eventType = .rightMouseDown
        case ("right", "up"):
            eventType = .rightMouseUp
        case ("middle", "down"), ("back", "down"), ("forward", "down"):
            eventType = .otherMouseDown
        case ("middle", "up"), ("back", "up"), ("forward", "up"):
            eventType = .otherMouseUp
        case (_, "down"):
            eventType = .leftMouseDown
        default:
            eventType = .leftMouseUp
        }

        if mouse.action == "down" {
            if remotePressedMouseButtons.isEmpty {
                activateWindowUnderRemoteClick(at: point)
            }
            remotePressedMouseButtons.insert(buttonName)
            let now = Date()
            if buttonName == lastRemoteClickButton,
               now.timeIntervalSince(lastRemoteClickTime) <= NSEvent.doubleClickInterval,
               abs(point.x - lastRemoteClickPoint.x) <= 5,
               abs(point.y - lastRemoteClickPoint.y) <= 5 {
                remoteClickState += 1
            } else {
                remoteClickState = 1
            }
            lastRemoteClickButton = buttonName
            lastRemoteClickTime = now
            lastRemoteClickPoint = point
        }
        postMouseEvent(type: eventType, button: button, at: point, clickState: remoteClickState)
        if mouse.action == "up" {
            remotePressedMouseButtons.remove(buttonName)
        }
    }

    private func handleRemoteMouseWheel(_ mouse: InputMousePayload?) {
        guard receivingRemote, let mouse else {
            return
        }
        if let x = mouse.normalizedX, let y = mouse.normalizedY {
            warpTo(normalizedX: x, normalizedY: y)
        }
        let deltaY = config.reverseMouseVerticalScroll ? -(mouse.deltaY ?? 0) : (mouse.deltaY ?? 0)
        guard let event = CGEvent(
            scrollWheelEvent2Source: nil,
            units: .line,
            wheelCount: 2,
            wheel1: Int32(deltaY),
            wheel2: Int32(mouse.deltaX ?? 0),
            wheel3: 0
        ) else {
            return
        }
        // Modifier+scroll gestures (Cmd/Ctrl zoom, Shift horizontal) need the held
        // modifiers on the wheel event itself.
        event.flags = Self.flags(from: Array(remotePressedModifierKeys))
        post(event)
    }

    private var remoteDragEventType: CGEventType? {
        if remotePressedMouseButtons.contains("left") {
            return .leftMouseDragged
        }
        if remotePressedMouseButtons.contains("right") {
            return .rightMouseDragged
        }
        if remotePressedMouseButtons.contains("middle") {
            return .otherMouseDragged
        }
        return nil
    }

    private var remoteDragButton: CGMouseButton {
        if remotePressedMouseButtons.contains("left") {
            return .left
        }
        if remotePressedMouseButtons.contains("right") {
            return .right
        }
        if remotePressedMouseButtons.contains("middle") {
            return .center
        }
        return .left
    }

    /// Posts the matching up event for every button the peer still holds, so control never
    /// returns to the peer leaving a button stuck down on this machine.
    private func releaseRemotePressedMouseButtons() {
        guard !remotePressedMouseButtons.isEmpty else {
            return
        }
        let point = currentCursorLocation()
        for button in remotePressedMouseButtons.sorted() {
            let type: CGEventType
            switch button {
            case "right":
                type = .rightMouseUp
            case "middle", "back", "forward":
                type = .otherMouseUp
            default:
                type = .leftMouseUp
            }
            postMouseEvent(type: type, button: cgMouseButton(for: button), at: point)
        }
        remotePressedMouseButtons.removeAll()
    }

    private func handleRemoteKey(_ key: InputKeyPayload?) {
        if let key, let onKeyEvent {
            let summary = Self.describeKey(key.key, action: key.action, modifiers: key.modifiers)
            onKeyEvent(.received, receivingRemote ? summary : summary + "  (dropped: not receiving)")
        }
        guard receivingRemote, let key else {
            return
        }
        if Self.modifierKeys.contains(key.key) {
            // The stamped snapshot already includes this event's own change and is
            // authoritative (same rationale as for regular keys below), so a modifier
            // keyup lost to a hook miss or dropped message heals on the next modifier
            // event instead of sticking until the next regular keystroke.
            remotePressedSourceModifierKeys = Set(key.modifiers)
            reconcileRemoteModifierState()
            return
        }

        if key.key == "CapsLock" {
            // A synthetic keycode-57 event doesn't flip macOS's caps-lock state; only the
            // IOKit modifier-lock API does. The sender emits a down+up pair per toggle, so
            // act on the down and swallow the up.
            if key.action == "down" {
                toggleLocalCapsLock()
            }
            return
        }

        guard let keyCode = Self.canonicalToMacKey[key.key] else {
            onKeyEvent?(.injected, "\(key.key): no macOS key mapping, skipped")
            return
        }
        // The controller stamps every key message with its live modifier snapshot, so treat it
        // as authoritative rather than unioning it with our own bookkeeping: a modifier keyup
        // the controller's hook missed (secure desktop, hook timeout) or a message lost to a
        // disconnect would otherwise leave the injected modifier held here until the next
        // capture hand-off.
        remotePressedSourceModifierKeys = Set(key.modifiers)
        reconcileRemoteModifierState()
        guard let event = CGEvent(keyboardEventSource: nil, virtualKey: keyCode, keyDown: key.action == "down") else {
            return
        }
        // Hardware arrow/nav/function key events carry implicit maskSecondaryFn (+ maskNumericPad
        // for arrows), and WindowServer's symbolic hotkeys only match when they're present — the
        // Spaces switch is registered as Control+Fn+Arrow, so a bare Control+Arrow never fires
        // it. Derive those bits from the key itself only. Never carry them over from the flags
        // the CGEvent constructor seeded: a nil source seeds from the session's current flag
        // state, which a previously posted arrow left holding fn+numpad, so every later key
        // re-posted them and they stuck until a real modifier flagsChanged reset the state.
        var flags = Self.flags(from: Array(mappedModifiers(remotePressedSourceModifierKeys)))
        if Self.secondaryFnKeys.contains(key.key) {
            flags.insert(.maskSecondaryFn)
        }
        if Self.arrowKeys.contains(key.key) || Self.numpadKeys.contains(key.key) {
            flags.insert(.maskNumericPad)
        }
        event.flags = flags
        onKeyEvent?(.injected, "keyCode \(keyCode) \(key.action == "down" ? "↓" : "↑")  flags=\(Self.describeFlags(flags))")
        post(event)
    }

    private func toggleLocalCapsLock() {
        let service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("IOHIDSystem"))
        guard service != 0 else {
            return
        }
        defer { IOObjectRelease(service) }
        var connect: io_connect_t = 0
        guard IOServiceOpen(service, mach_task_self_, UInt32(kIOHIDParamConnectType), &connect) == KERN_SUCCESS else {
            return
        }
        defer { IOServiceClose(connect) }
        var on = false
        guard IOHIDGetModifierLockState(connect, Int32(kIOHIDCapsLockState), &on) == KERN_SUCCESS else {
            onKeyEvent?(.injected, "CapsLock: reading the lock state failed, skipped")
            return
        }
        IOHIDSetModifierLockState(connect, Int32(kIOHIDCapsLockState), !on)
        onKeyEvent?(.injected, "CapsLock lock \(on ? "on → off" : "off → on")")
    }

    private func reconcileRemoteModifierState() {
        let desired = mappedModifiers(remotePressedSourceModifierKeys)
        for modifier in Self.modifierKeyOrder where !desired.contains(modifier) && remotePressedModifierKeys.contains(modifier) {
            remotePressedModifierKeys.remove(modifier)
            postModifierEvent(modifier: modifier, keyDown: false)
        }
        for modifier in Self.modifierKeyOrder where desired.contains(modifier) && !remotePressedModifierKeys.contains(modifier) {
            remotePressedModifierKeys.insert(modifier)
            postModifierEvent(modifier: modifier, keyDown: true)
        }
    }

    private func mappedModifiers(_ modifiers: Set<String>) -> Set<String> {
        Set(modifiers.map { config.keyboardModifierMap.target(for: $0) })
    }

    private func postModifierEvent(modifier: String, keyDown: Bool) {
        guard let keyCode = Self.canonicalToMacKey[modifier] else {
            return
        }
        guard let event = CGEvent(keyboardEventSource: nil, virtualKey: keyCode, keyDown: keyDown) else {
            return
        }
        event.type = .flagsChanged
        event.flags = Self.flags(from: Array(remotePressedModifierKeys))
        onKeyEvent?(.injected, "\(modifier) keyCode \(keyCode) \(keyDown ? "↓" : "↑") flagsChanged  flags=\(Self.describeFlags(event.flags))")
        post(event)
    }

    private func releaseRemoteModifiers() {
        guard !remotePressedModifierKeys.isEmpty else {
            remotePressedSourceModifierKeys.removeAll()
            return
        }
        for key in Self.modifierKeyOrder where remotePressedModifierKeys.contains(key) {
            remotePressedModifierKeys.remove(key)
            postModifierEvent(modifier: key, keyDown: false)
        }
        remotePressedSourceModifierKeys.removeAll()
        remotePressedModifierKeys.removeAll()
    }

    private func warpTo(normalizedX: Double, normalizedY: Double) {
        let point = pointFor(normalizedX: normalizedX, normalizedY: normalizedY)
        CGWarpMouseCursorPosition(point)
        suppressUntil = Date().addingTimeInterval(0.08)
    }

    /// Maps a normalized 0...1 point onto the monitor we're currently receiving remote input for
    /// (`receivingScreenId`), falling back to the whole local desktop union if that screen can't
    /// be resolved (e.g. it was unplugged mid-session).
    private func pointFor(normalizedX: Double, normalizedY: Double) -> CGPoint {
        let rect = receivingScreenId.flatMap(localScreenRealRect) ?? Self.desktopBounds()
        return CGPoint(
            x: rect.minX + CGFloat(min(max(normalizedX, 0), 1)) * rect.width,
            y: rect.minY + CGFloat(min(max(normalizedY, 0), 1)) * rect.height
        )
    }

    /// macOS 27 (Golden Gate) betas stopped activating a window when a synthetic click lands on
    /// its body — only title-bar chrome still activates. Until Apple fixes or documents that,
    /// explicitly focus the window under the click point before posting the mouse-down.
    private static let needsSyntheticClickActivationWorkaround =
        ProcessInfo.processInfo.operatingSystemVersion.majorVersion >= 27

    private func activateWindowUnderRemoteClick(at point: CGPoint) {
        guard Self.needsSyntheticClickActivationWorkaround else {
            return
        }
        guard let pid = windowOwnerPid(at: point), pid != getpid(),
              let app = NSRunningApplication(processIdentifier: pid), !app.isActive else {
            return
        }

        let appElement = AXUIElementCreateApplication(pid)
        var hit: AXUIElement?
        if AXUIElementCopyElementAtPosition(appElement, Float(point.x), Float(point.y), &hit) == .success,
           let hit {
            var windowRef: CFTypeRef?
            if AXUIElementCopyAttributeValue(hit, kAXWindowAttribute as CFString, &windowRef) == .success,
               let windowRef, CFGetTypeID(windowRef) == AXUIElementGetTypeID() {
                let window = windowRef as! AXUIElement
                AXUIElementSetAttributeValue(window, kAXMainAttribute as CFString, kCFBooleanTrue)
                AXUIElementPerformAction(window, kAXRaiseAction as CFString)
            }
        }
        if #available(macOS 14.0, *) {
            app.activate()
        } else {
            app.activate(options: [])
        }
    }

    /// Topmost normal-layer window containing `point`, so we only activate the app the click
    /// actually lands on (and skip menu bar, Dock, and other shell chrome).
    private func windowOwnerPid(at point: CGPoint) -> pid_t? {
        guard let windows = CGWindowListCopyWindowInfo([.optionOnScreenOnly, .excludeDesktopElements], kCGNullWindowID) as? [[String: Any]] else {
            return nil
        }
        for window in windows {
            guard let layer = window[kCGWindowLayer as String] as? Int, layer == 0,
                  let boundsDict = window[kCGWindowBounds as String] as? [String: CGFloat] else {
                continue
            }
            let bounds = CGRect(
                x: boundsDict["X"] ?? 0,
                y: boundsDict["Y"] ?? 0,
                width: boundsDict["Width"] ?? 0,
                height: boundsDict["Height"] ?? 0
            )
            guard bounds.contains(point) else {
                continue
            }
            return window[kCGWindowOwnerPID as String] as? pid_t
        }
        return nil
    }

    private func postMouseEvent(type: CGEventType, button: CGMouseButton, at point: CGPoint, clickState: Int64 = 0) {
        guard let event = CGEvent(mouseEventSource: nil, mouseType: type, mouseCursorPosition: point, mouseButton: button) else {
            return
        }
        // Hardware pointer events carry the held-modifier flags; without them a remote
        // Cmd/Ctrl/Shift-click reaches apps as a plain click.
        event.flags = Self.flags(from: Array(remotePressedModifierKeys))
        if clickState > 0 {
            event.setIntegerValueField(.mouseEventClickState, value: clickState)
        }
        CGWarpMouseCursorPosition(point)
        post(event)
    }

    private func post(_ event: CGEvent) {
        suppressUntil = Date().addingTimeInterval(0.08)
        event.post(tap: .cghidEventTap)
    }

    private func currentCursorLocation() -> CGPoint {
        CGEvent(source: nil)?.location ?? .zero
    }

    /// Hides this machine's own cursor while the mouse is being relayed onto a peer's screen, so the
    /// controller doesn't show a stray arrow parked at the screen edge.
    ///
    /// On macOS 14/15/26+, `SetsCursorInBackground` + `CGDisplayHideCursor` alone is ignored for an
    /// inactive `.accessory` app without a key window under the cursor. Placing a tiny, hit-testable
    /// invisible borderless key window (`alpha = 0.01`, no shadow, `.screenSaver` level) directly
    /// under the frozen cursor while activating our `.accessory` app (which does not take over the
    /// Dock or menu bar) grants WindowServer cursor ownership so the 1x1 transparent cursor and
    /// `CGDisplayHideCursor` take effect reliably; `showLocalCursor()` tears it down and restores
    /// the previously frontmost application.
    private func hideLocalCursor() {
        guard !localCursorHidden else {
            return
        }
        localCursorHidden = true

        let myPid = ProcessInfo.processInfo.processIdentifier
        if let frontmost = NSWorkspace.shared.frontmostApplication, frontmost.processIdentifier != myPid {
            previousFrontmostApplication = frontmost
            previousOwnKeyWindow = nil
        } else {
            previousFrontmostApplication = nil
            previousOwnKeyWindow = NSApp.keyWindow
        }

        let window = ensureCursorHideWindow()
        let cgLocation = currentCursorLocation()
        let primaryHeight = CGDisplayBounds(CGMainDisplayID()).height
        let nsLocation = NSPoint(x: cgLocation.x, y: primaryHeight - cgLocation.y)
        let coverSize: CGFloat = 64
        window.setFrame(
            NSRect(x: nsLocation.x - coverSize / 2, y: nsLocation.y - coverSize / 2, width: coverSize, height: coverSize),
            display: true
        )

        NSApp.activate(ignoringOtherApps: true)
        window.makeKeyAndOrderFront(nil)
        if let contentView = window.contentView {
            window.invalidateCursorRects(for: contentView)
        }
        applyHiddenCursor()
    }

    private func showLocalCursor() {
        guard localCursorHidden else {
            return
        }
        localCursorHidden = false
        if cgCursorHidden {
            cgCursorHidden = false
            CGDisplayShowCursor(CGMainDisplayID())
        }
        NSCursor.arrow.set()
        cursorHideWindow?.orderOut(nil)

        let ownWindow = previousOwnKeyWindow
        let frontmostApp = previousFrontmostApplication
        previousOwnKeyWindow = nil
        previousFrontmostApplication = nil

        if let ownWindow, ownWindow.isVisible {
            ownWindow.makeKeyAndOrderFront(nil)
        } else if let frontmostApp, !frontmostApp.isTerminated {
            frontmostApp.activate()
        }
    }

    private func applyHiddenCursor() {
        guard localCursorHidden else {
            return
        }
        Self.transparentCursor.set()
        allowBackgroundCursorHideIfNeeded()
        if !cgCursorHidden {
            cgCursorHidden = true
            CGDisplayHideCursor(CGMainDisplayID())
        }
    }

    private func ensureCursorHideWindow() -> NSWindow {
        if let existing = cursorHideWindow {
            return existing
        }
        let window = CursorHideWindow(
            contentRect: NSRect(x: 0, y: 0, width: 64, height: 64),
            styleMask: [.borderless],
            backing: .buffered,
            defer: false
        )
        window.isOpaque = false
        window.backgroundColor = NSColor(white: 0, alpha: 0.01)
        window.hasShadow = false
        window.ignoresMouseEvents = false
        window.level = .screenSaver
        window.collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary, .stationary, .ignoresCycle]
        window.isReleasedWhenClosed = false

        let view = CursorHideView(frame: NSRect(x: 0, y: 0, width: 64, height: 64), hiddenCursor: Self.transparentCursor)
        let trackingArea = NSTrackingArea(
            rect: .zero,
            options: [.cursorUpdate, .activeAlways, .inVisibleRect],
            owner: view,
            userInfo: nil
        )
        view.addTrackingArea(trackingArea)
        window.contentView = view
        cursorHideWindow = window

        let center = NotificationCenter.default
        cursorHideObservers.append(
            center.addObserver(forName: NSWindow.didBecomeKeyNotification, object: window, queue: .main) { [weak self] _ in
                self?.applyHiddenCursor()
            }
        )
        cursorHideObservers.append(
            center.addObserver(forName: NSApplication.didBecomeActiveNotification, object: NSApp, queue: .main) { [weak self] _ in
                self?.applyHiddenCursor()
            }
        )
        return window
    }

    /// While relaying input to a peer, freeze the local (hidden) cursor in place instead of
    /// letting it wander and pin against this machine's physical screen edges. A pinned cursor
    /// rubs against macOS edge behaviors — menu-bar/notch barriers, rounded-corner containment,
    /// Dock-reveal pressure — which absorb or distort pointer motion, felt on the peer as
    /// stutter, sticking, and jumps whenever its cursor is near a screen edge. Mouse-moved
    /// events keep delivering delta values while disassociated, so relaying is unaffected.
    private func detachLocalMouseFromCursor() {
        guard !localCursorDetached else {
            return
        }
        localCursorDetached = true
        CGAssociateMouseAndMouseCursorPosition(0)
    }

    private func reattachLocalMouseToCursor() {
        guard localCursorDetached else {
            return
        }
        localCursorDetached = false
        CGAssociateMouseAndMouseCursorPosition(1)
    }

    private func allowBackgroundCursorHideIfNeeded() {
        guard !didAllowBackgroundCursorHide else {
            return
        }
        didAllowBackgroundCursorHide = true
        let connection = CGSDefaultConnection()
        _ = CGSSetConnectionProperty(connection, connection, "SetsCursorInBackground" as CFString, kCFBooleanTrue)
    }

    static func currentScreens() -> [ScreenMetrics] {
        let scale = Double(NSScreen.main?.backingScaleFactor ?? 1)
        return activeDisplayIds().map { displayId in
            let bounds = CGDisplayBounds(displayId)
            return ScreenMetrics(
                width: Double(bounds.width),
                height: Double(bounds.height),
                scale: scale,
                localX: Double(bounds.origin.x),
                localY: Double(bounds.origin.y)
            )
        }
    }

    /// This machine's own monitor for `screenId` (parsed as `"<deviceId>#<index>"`), resolved
    /// against the current live display list. Used both to warp the local cursor back onto the
    /// right monitor when returning from remote capture, and to warp a remote peer's input onto
    /// the right one of our own monitors when receiving.
    private func localScreenRealRect(forScreenId screenId: String) -> CGRect? {
        guard screenId.hasPrefix("\(deviceId)#"), let index = Int(screenId.dropFirst(deviceId.count + 1)) else {
            return nil
        }
        let displays = Self.activeDisplayIds()
        guard displays.indices.contains(index) else {
            return nil
        }
        return CGDisplayBounds(displays[index])
    }

    /// This machine's actual cursor position, described as a normalized point on whichever of its
    /// own screens currently contains it, plus that screen's id. Used both to show a local "you are
    /// here" dot in the Screen Layout window and to report live position to peers watching it.
    /// Returns nil if the monitor the cursor is currently on hasn't been registered in `entries` yet.
    static func currentLocalCursorReport(deviceId: String, entries: [ScreenLayoutEntry]) -> (screenId: String, normalizedX: Double, normalizedY: Double)? {
        guard !deviceId.isEmpty else {
            return nil
        }
        let location = CGEvent(source: nil)?.location ?? .zero
        for (index, displayId) in activeDisplayIds().enumerated() {
            let bounds = CGDisplayBounds(displayId)
            guard bounds.contains(location) else {
                continue
            }
            let screenId = "\(deviceId)#\(index)"
            guard entries.contains(where: { $0.screenId == screenId }) else {
                return nil
            }
            let normalizedX = min(max(Double(location.x - bounds.minX) / max(Double(bounds.width), 1), 0), 1)
            let normalizedY = min(max(Double(location.y - bounds.minY) / max(Double(bounds.height), 1), 0), 1)
            return (screenId, normalizedX, normalizedY)
        }
        return nil
    }

    /// The system's active displays, ordered by physical position (left-to-right, then top-to-
    /// bottom) rather than raw `CGGetActiveDisplayList` enumeration order. Raw order isn't
    /// guaranteed stable across relaunches or sleep/wake, which would otherwise make a monitor's
    /// index-based screenId (and therefore its saved layout position/size) drift or swap with
    /// another monitor's between sessions.
    static func activeDisplayIds() -> [CGDirectDisplayID] {
        var displayCount: UInt32 = 0
        guard CGGetActiveDisplayList(0, nil, &displayCount) == .success, displayCount > 0 else {
            return [CGMainDisplayID()]
        }

        var displays = [CGDirectDisplayID](repeating: 0, count: Int(displayCount))
        let error = displays.withUnsafeMutableBufferPointer { buffer in
            CGGetActiveDisplayList(displayCount, buffer.baseAddress, &displayCount)
        }
        guard error == .success else {
            return [CGMainDisplayID()]
        }
        return Array(displays.prefix(Int(displayCount))).sorted { lhs, rhs in
            let lhsBounds = CGDisplayBounds(lhs)
            let rhsBounds = CGDisplayBounds(rhs)
            if lhsBounds.origin.x != rhsBounds.origin.x {
                return lhsBounds.origin.x < rhsBounds.origin.x
            }
            return lhsBounds.origin.y < rhsBounds.origin.y
        }
    }

    private static func desktopBounds() -> CGRect {
        let bounds = activeDisplayIds().reduce(CGRect.null) { result, display in
            let displayBounds = CGDisplayBounds(display)
            return result.isNull ? displayBounds : result.union(displayBounds)
        }
        return bounds.isNull ? CGDisplayBounds(CGMainDisplayID()) : bounds
    }

    private func canonicalMouseButton(_ button: String?) -> String {
        switch button {
        case "right":
            return "right"
        case "middle":
            return "middle"
        case "back":
            return "back"
        case "forward":
            return "forward"
        default:
            return "left"
        }
    }

    /// macOS addresses the thumb buttons as plain button numbers 3 and 4 on an `otherMouse`
    /// event; AppKit's Back/Forward handling and browsers read exactly those numbers.
    private func cgMouseButton(for button: String) -> CGMouseButton {
        switch button {
        case "right":
            return .right
        case "middle":
            return .center
        case "back":
            return CGMouseButton(rawValue: 3) ?? .center
        case "forward":
            return CGMouseButton(rawValue: 4) ?? .center
        default:
            return .left
        }
    }

    private static let modifierKeyOrder = ["Shift", "Control", "Alt", "Meta"]
    private static let modifierKeys = Set(modifierKeyOrder)
    private static let arrowKeys: Set<String> = ["ArrowLeft", "ArrowRight", "ArrowUp", "ArrowDown"]
    private static let secondaryFnKeys: Set<String> = arrowKeys.union([
        "Home", "End", "PageUp", "PageDown", "Delete",
        "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12"
    ])
    /// Real keypad events carry NX_NUMERICPADMASK; apps that distinguish the keypad from the
    /// main block (spreadsheets, calculators, games) read it, so injected keypad keys set it too.
    private static let numpadKeys: Set<String> = [
        "Numpad0", "Numpad1", "Numpad2", "Numpad3", "Numpad4",
        "Numpad5", "Numpad6", "Numpad7", "Numpad8", "Numpad9",
        "NumpadDecimal", "NumpadMultiply", "NumpadAdd", "NumpadDivide", "NumpadSubtract"
    ]

    private var hasAccessibilityPermission: Bool {
        AXIsProcessTrusted()
    }

    private var hasInputMonitoringPermission: Bool {
        CGPreflightListenEventAccess()
    }

    private func requestMissingPermissionsIfNeeded() {
        if !hasAccessibilityPermission {
            requestAccessibilityPermission()
        }
        if (isController || shouldMonitorLocalPhysicalInput), !hasInputMonitoringPermission {
            requestInputMonitoringPermission()
        }
    }

    private func requestAccessibilityPermission() {
        guard !didRequestAccessibility else {
            return
        }
        didRequestAccessibility = true
        let options = [
            kAXTrustedCheckOptionPrompt.takeUnretainedValue() as String: true
        ] as CFDictionary
        _ = AXIsProcessTrustedWithOptions(options)
    }

    private func requestInputMonitoringPermission() {
        guard !didRequestInputMonitoring else {
            return
        }
        didRequestInputMonitoring = true
        DispatchQueue.main.async {
            _ = CGRequestListenEventAccess()
        }
    }

    private static func modifiers(from flags: CGEventFlags) -> [String] {
        var result: [String] = []
        if flags.contains(.maskShift) {
            result.append("Shift")
        }
        if flags.contains(.maskControl) {
            result.append("Control")
        }
        if flags.contains(.maskAlternate) {
            result.append("Alt")
        }
        if flags.contains(.maskCommand) {
            result.append("Meta")
        }
        return result
    }

    /// Alongside the documented device-independent masks, real hardware events carry a
    /// device-dependent bit per physical modifier key (NX_DEVICEL*KEYMASK) plus
    /// maskNonCoalesced. Remote-control apps — Screen Sharing/VNC viewers, VMs, Wine —
    /// identify which modifier key to forward from those device bits, so synthetic events
    /// without them type fine in local apps but the modifiers vanish inside a Screen
    /// Sharing window. Left-hand bits, matching the left-hand keycodes we inject.
    private static func describeKey(_ key: String, action: String, modifiers: [String]) -> String {
        let arrow = action == "down" ? "↓" : action == "up" ? "↑" : action
        return "\(key) \(arrow)  mods=[\(modifiers.joined(separator: ","))]"
    }

    private static func describeFlags(_ flags: CGEventFlags) -> String {
        let names: [(CGEventFlags, String)] = [
            (.maskShift, "shift"), (.maskControl, "ctrl"), (.maskAlternate, "opt"),
            (.maskCommand, "cmd"), (.maskAlphaShift, "caps"), (.maskSecondaryFn, "fn"),
            (.maskNumericPad, "numpad"),
        ]
        let present = names.filter { flags.contains($0.0) }.map(\.1)
        return present.isEmpty ? "none" : present.joined(separator: "+")
    }

    private static func flags(from modifiers: [String]) -> CGEventFlags {
        var flags: CGEventFlags = [.maskNonCoalesced]
        if modifiers.contains("Shift") {
            flags.insert(.maskShift)
            flags.insert(CGEventFlags(rawValue: 0x2)) // NX_DEVICELSHIFTKEYMASK
        }
        if modifiers.contains("Control") {
            flags.insert(.maskControl)
            flags.insert(CGEventFlags(rawValue: 0x1)) // NX_DEVICELCTLKEYMASK
        }
        if modifiers.contains("Alt") {
            flags.insert(.maskAlternate)
            flags.insert(CGEventFlags(rawValue: 0x20)) // NX_DEVICELALTKEYMASK
        }
        if modifiers.contains("Meta") {
            flags.insert(.maskCommand)
            flags.insert(CGEventFlags(rawValue: 0x8)) // NX_DEVICELCMDKEYMASK
        }
        return flags
    }

    private static let macKeyToCanonical: [CGKeyCode: String] = [
        0: "KeyA", 1: "KeyS", 2: "KeyD", 3: "KeyF", 4: "KeyH", 5: "KeyG", 6: "KeyZ", 7: "KeyX",
        8: "KeyC", 9: "KeyV", 11: "KeyB", 12: "KeyQ", 13: "KeyW", 14: "KeyE", 15: "KeyR",
        16: "KeyY", 17: "KeyT", 18: "Digit1", 19: "Digit2", 20: "Digit3", 21: "Digit4",
        22: "Digit6", 23: "Digit5", 24: "Equal", 25: "Digit9", 26: "Digit7", 27: "Minus",
        28: "Digit8", 29: "Digit0", 30: "BracketRight", 31: "KeyO", 32: "KeyU", 33: "BracketLeft",
        34: "KeyI", 35: "KeyP", 36: "Enter", 37: "KeyL", 38: "KeyJ", 39: "Quote", 40: "KeyK",
        41: "Semicolon", 42: "Backslash", 43: "Comma", 44: "Slash", 45: "KeyN", 46: "KeyM",
        47: "Period", 48: "Tab", 49: "Space", 50: "Backquote", 51: "Backspace", 53: "Escape",
        55: "Meta", 56: "Shift", 58: "Alt", 59: "Control", 60: "Shift", 61: "Alt", 62: "Control",
        96: "F5", 97: "F6", 98: "F7", 99: "F3", 100: "F8", 101: "F9", 103: "F11",
        109: "F10", 111: "F12", 115: "Home", 116: "PageUp", 117: "Delete", 118: "F4",
        119: "End", 120: "F2", 121: "PageDown", 122: "F1", 123: "ArrowLeft", 124: "ArrowRight",
        125: "ArrowDown", 126: "ArrowUp",
        // Numeric keypad. Absent from this table, every keypad press was dropped by `sendKey`
        // (an unmapped keycode returns early), so the whole keypad went nowhere. Keypad Enter
        // and Equals deliberately fold onto the main-block "Enter"/"Equal" because Windows has
        // no distinct virtual key for either; the keypad's own numerals stay distinct so the
        // receiver can reproduce them with maskNumericPad set, as real keypad events carry.
        82: "Numpad0", 83: "Numpad1", 84: "Numpad2", 85: "Numpad3", 86: "Numpad4",
        87: "Numpad5", 88: "Numpad6", 89: "Numpad7", 91: "Numpad8", 92: "Numpad9",
        65: "NumpadDecimal", 67: "NumpadMultiply", 69: "NumpadAdd", 75: "NumpadDivide",
        78: "NumpadSubtract", 76: "Enter", 81: "Equal", 71: "NumLock"
    ]

    /// Several keycodes share a canonical name, so the winner must be chosen deliberately.
    /// Iterating the dictionary directly picked an arbitrary one — Swift randomizes hash order
    /// per process — which let "Equal" bind to the keypad's equals (81) instead of the main
    /// row's (24) on some launches. The keypad key ignores Shift, so Shift+= typed "=" rather
    /// than "+". Ascending keycode is deterministic and picks the intended key in every case
    /// here: main-row Equal (24) over keypad (81), Return (36) over keypad Enter (76), and the
    /// left modifier over the right.
    private static let canonicalToMacKey: [String: CGKeyCode] = {
        var result: [String: CGKeyCode] = [:]
        for keyCode in macKeyToCanonical.keys.sorted() {
            guard let canonical = macKeyToCanonical[keyCode], result[canonical] == nil else {
                continue
            }
            result[canonical] = keyCode
        }
        return result
    }()
}

private final class CursorHideWindow: NSWindow {
    override var canBecomeKey: Bool { true }
    override var canBecomeMain: Bool { false }
}

private final class CursorHideView: NSView {
    private let hiddenCursor: NSCursor

    init(frame: NSRect, hiddenCursor: NSCursor) {
        self.hiddenCursor = hiddenCursor
        super.init(frame: frame)
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("init(coder:) has not been implemented")
    }

    override func resetCursorRects() {
        addCursorRect(bounds, cursor: hiddenCursor)
    }

    override func cursorUpdate(with event: NSEvent) {
        hiddenCursor.set()
    }
}
