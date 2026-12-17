using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Text.Json;
using System.Text.Json.Serialization;
using System.Threading;
using System.Threading.Tasks;

namespace ClipboardSyncWin;

internal enum PortForwardStatusLight
{
    Gray,
    Green,
    Red
}

internal readonly record struct PortForwardRuleStatus(PortForwardStatusLight Light, string Tooltip);

internal sealed record PortForwardDeviceOption(string Id, string Title);

internal sealed record DeviceSummary(
    string Id,
    string Name,
    string? Address,
    string? Role,
    bool IsLocal,
    bool? InputEnabled)
{
    public string BaseTitle
    {
        get
        {
            var resolved = string.IsNullOrWhiteSpace(Name) ? AppText.Text("device.unknown") : Name;
            return string.IsNullOrWhiteSpace(Address) ? resolved : $"{resolved} ({Address})";
        }
    }

    public string Title
    {
        get
        {
            var state = InputEnabled is null
                ? AppText.Text("state.unknown")
                : InputEnabled.Value ? AppText.Text("state.enabled") : AppText.Text("state.disabled");
            return AppText.Format("device.titleStatus", BaseTitle, state);
        }
    }
}

internal sealed record SleepStatusSnapshot(
    SleepPreventionDuration Selection,
    string StatusText,
    SleepPreventionSuspensionReason? SuspensionReason,
    bool LowBatteryGuardEnabled,
    SleepTimePlan TimePlan);

internal sealed class AppController : IDisposable
{
    private static readonly JsonSerializerOptions MessageJsonOptions = new()
    {
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
        PropertyNameCaseInsensitive = true,
        DefaultIgnoreCondition = JsonIgnoreCondition.WhenWritingNull
    };

    private const string RunRegistryKeyPath = @"Software\Microsoft\Windows\CurrentVersion\Run";
    private const string RunRegistryValueName = "ClipboardSync";
    private const int CursorReportIntervalMs = 33;
    private const double CursorBroadcastMinDelta = 0.0025;
    private static readonly TimeSpan PresenceStaleTimeout = TimeSpan.FromSeconds(15);
    private static readonly TimeSpan CursorBroadcastInterval = TimeSpan.FromMilliseconds(250);
    private static readonly TimeSpan CursorReceiveInterval = TimeSpan.FromMilliseconds(125);

    private sealed class TrackedPeer
    {
        public string Id { get; init; } = "";
        public string? Name { get; init; }
        public string? Address { get; init; }
        public string? Role { get; init; }
        public bool? InputEnabled { get; init; }
        public DateTimeOffset LastSeen { get; init; } = DateTimeOffset.UtcNow;

        public string BaseTitle
        {
            get
            {
                var name = string.IsNullOrWhiteSpace(Name) ? AppText.Text("device.unknown") : Name!;
                return string.IsNullOrWhiteSpace(Address) ? name : $"{name} ({Address})";
            }
        }
    }

    private readonly SynchronizationContext uiContext;
    private readonly Action<Action> dispatchToUi;
    private readonly Icon appIcon;
    private readonly Icon trayIcon;
    private readonly ClipboardMonitor clipboardMonitor;
    private readonly FileTransferCoordinator fileTransferCoordinator = new();
    private readonly ScreenLayoutStore screenLayoutStore = new();
    private readonly PortForwardStore portForwardStore = new();
    private readonly PortForwardCoordinator portForwardCoordinator = new();
    private readonly InputSharingCoordinator inputCoordinator;
    private readonly SleepPreventionController sleepPreventionController;
    private readonly WinUpdateController updateController;
    private readonly object inputCoordinatorLock = new();

    private readonly Dictionary<string, TrackedPeer> inputDevices = [];
    private readonly Dictionary<string, PortForwardStatus> localForwardStatuses = [];
    private readonly Dictionary<string, PortForwardStatus> remoteForwardStatuses = [];
    private readonly List<ClipboardHistoryEntry> history = [];
    private readonly HashSet<string> layoutWatchers = [];
    private readonly Dictionary<string, DateTimeOffset> lastCursorMessageAt = [];

    private readonly System.Windows.Forms.Timer presenceTimer;
    private readonly System.Windows.Forms.Timer sleepStatusTimer = new() { Interval = 30_000 };
    private System.Windows.Forms.Timer? cursorReportTimer;
    private KeyEventHudForm? keyEventHud;

    private AppConfig config;
    private ISyncTransport? transport;
    private bool isSyncPaused;
    private int peerCount;
    private bool pendingInputConfigSync;
    private string status = AppText.Text("status.stopped");
    private string inputStatus = AppText.Text("input.off");
    private bool isLocalLayoutViewOpen;
    private DateTimeOffset lastCursorBroadcastAt = DateTimeOffset.MinValue;
    private string? lastCursorBroadcastScreenId;
    private double lastCursorBroadcastX;
    private double lastCursorBroadcastY;
    private bool disposed;

    public event Action? StateChanged;
    public event Action? HistoryChanged;
    public event Action? LayoutChanged;
    public event Action<string?, double?, double?>? LocalCursorChanged;
    public event Action<string, string, double, double>? RemoteCursorChanged;
    public event Action? PortForwardRulesChanged;
    public event Action? PortForwardStatusesChanged;
    public event Action<string, string>? NotificationRequested;
    public event Action<string, string>? ErrorRequested;
    public event Action? ShutdownRequested;

    public bool InitialSetupPending { get; }
    public AppConfig ConfigSnapshot => config.Clone();
    public string LocalDeviceId => config.DeviceId;
    public string Status => status;
    public string InputStatus => inputStatus;
    public bool IsSyncPaused => isSyncPaused;
    public int PeerCount => peerCount;
    public bool NeedsSetup => !CanStartTransport(config);
    public bool IsTransportActive => transport is not null;
    public bool IsKeyEventHudVisible => keyEventHud is { IsDisposed: false };
    public Icon AppIcon => appIcon;
    public Icon TrayIcon => trayIcon;
    public IReadOnlyList<ClipboardHistoryEntry> History => history;

    public string EffectiveControlDeviceId =>
        string.IsNullOrWhiteSpace(config.ControlDeviceId) ? config.DeviceId : config.ControlDeviceId!;

    public string AppVersion
    {
        get
        {
            var version = Assembly.GetExecutingAssembly()
                .GetCustomAttribute<AssemblyInformationalVersionAttribute>()?
                .InformationalVersion;
            return string.IsNullOrWhiteSpace(version)
                ? System.Windows.Forms.Application.ProductVersion
                : version;
        }
    }

    public AppController(SynchronizationContext uiContext, Action<Action> dispatchToUi)
    {
        this.uiContext = uiContext ?? throw new ArgumentNullException(nameof(uiContext));
        this.dispatchToUi = dispatchToUi ?? throw new ArgumentNullException(nameof(dispatchToUi));

        InitialSetupPending = !ConfigStore.HasSavedConfiguration;
        config = ConfigStore.Load();
        RepairLaunchAtLoginPath();

        appIcon = LoadIconAsset("clipboard-sync-icon.ico");
        trayIcon = LoadIconAsset("tray-icon.ico", fallback: appIcon);
        sleepPreventionController = new SleepPreventionController(uiContext);
        inputCoordinator = new InputSharingCoordinator(config.DeviceId, screenLayoutStore);
        updateController = new WinUpdateController(appIcon, RequestShutdown, uiContext);
        clipboardMonitor = new ClipboardMonitor();

        clipboardMonitor.LocalContentChanged += content => Publish(content);
        clipboardMonitor.LocalSkipped += reason => OnUi(() =>
        {
            status = reason;
            RaiseStateChanged();
        });

        // Realtime input & tunnel frames bypass the UI thread to avoid queueing behind UI work.
        inputCoordinator.MessageReady += PublishInput;
        inputCoordinator.StatusChanged += text => OnUi(() =>
        {
            inputStatus = text;
            RaiseStateChanged();
        });
        inputCoordinator.LocalPhysicalInput += () => OnUi(HandleLocalPhysicalMouseActivity);

        portForwardCoordinator.MessageReady += PublishTunnel;
        portForwardCoordinator.DataReady += PublishTunnelDataAsync;
        portForwardCoordinator.StatusChanged += text => OnUi(() =>
        {
            status = text;
            RaiseStateChanged();
        });
        portForwardCoordinator.StatusesChanged += statuses => OnUi(() => HandleLocalForwardStatuses(statuses));

        fileTransferCoordinator.Configure(config.DeviceId);
        fileTransferCoordinator.ChunkReady += PublishFileChunk;
        fileTransferCoordinator.MessageReady += message => _ = SendEncrypted(message, realtime: true, routedTo: message.Target);
        fileTransferCoordinator.StatusChanged += text => OnUi(() =>
        {
            status = text;
            RaiseStateChanged();
        });
        fileTransferCoordinator.FilesReceived += paths => OnUi(() =>
        {
            clipboardMonitor.ApplyReceivedFilePaths(paths);
            status = AppText.Text("status.filesReceived");
            RaiseStateChanged();
            NotificationRequested?.Invoke(AppText.Text("app.name"), AppText.Text("status.filesReceivedPasteHint"));
        });

        presenceTimer = new System.Windows.Forms.Timer { Interval = 5000 };
        presenceTimer.Tick += (_, _) =>
        {
            RegisterLocalScreen();
            SendInputHello();
            PruneStaleDevices();
        };

        sleepPreventionController.Expired += () =>
        {
            config.SleepPreventionDuration = SleepPreventionDuration.Disabled;
            config.SleepPreventionUntil = null;
            ConfigStore.Save(config);
            RaiseStateChanged();
        };
        sleepPreventionController.Failure += HandleSleepPreventionError;
        sleepPreventionController.StateChanged += RaiseStateChanged;
        sleepStatusTimer.Tick += (_, _) => RaiseStateChanged();
    }

    public void Start()
    {
        sleepStatusTimer.Start();
        var savedSleepPreventionExpired = false;
        try
        {
            sleepPreventionController.SetLowBatteryGuardEnabled(
                config.DisableSleepPreventionBelow20PercentOnBattery);
            savedSleepPreventionExpired = sleepPreventionController.Restore(
                config.SleepPreventionDuration,
                config.SleepPreventionUntil,
                SleepTimePlan.FromStorageValue(config.SleepPreventionTimePlan));
        }
        catch (Exception ex)
        {
            HandleSleepPreventionError(ex);
        }

        if (savedSleepPreventionExpired)
        {
            config.SleepPreventionDuration = SleepPreventionDuration.Disabled;
            config.SleepPreventionUntil = null;
            ConfigStore.Save(config);
        }

        clipboardMonitor.Start();
        RegisterLocalScreen();
        inputCoordinator.Start();
        UpdateInputCoordinator();
        RestartTransport();
        presenceTimer.Start();
        RaiseStateChanged();
    }

    public void Dispose()
    {
        if (disposed)
        {
            return;
        }
        disposed = true;

        presenceTimer.Stop();
        presenceTimer.Dispose();
        cursorReportTimer?.Stop();
        cursorReportTimer?.Dispose();
        sleepStatusTimer.Stop();
        sleepStatusTimer.Dispose();

        if (keyEventHud is not null)
        {
            inputCoordinator.KeyEvent -= OnKeyEventForHud;
            keyEventHud.Close();
            keyEventHud.Dispose();
            keyEventHud = null;
        }

        transport?.Dispose();
        updateController.Dispose();
        fileTransferCoordinator.Dispose();
        portForwardCoordinator.Dispose();
        inputCoordinator.Dispose();
        clipboardMonitor.Dispose();
        sleepPreventionController.Dispose();
        if (!ReferenceEquals(trayIcon, appIcon))
        {
            trayIcon.Dispose();
        }
        appIcon.Dispose();
    }

    public IReadOnlyList<DeviceSummary> GetDevices()
    {
        var devices = new List<DeviceSummary>
        {
            new(
                config.DeviceId,
                Environment.MachineName,
                NetworkAddress.LocalLanIPv4Address(),
                config.Mode == SyncMode.Server ? "server" : "client",
                IsLocal: true,
                InputEnabled: config.InputSharingEnabled)
        };

        devices.AddRange(inputDevices.Values
            .Where(item => item.Id != config.DeviceId)
            .Select(item => new DeviceSummary(
                item.Id,
                string.IsNullOrWhiteSpace(item.Name) ? AppText.Text("device.unknown") : item.Name!,
                item.Address,
                item.Role,
                IsLocal: false,
                InputEnabled: item.InputEnabled))
            .OrderBy(item => item.BaseTitle, StringComparer.CurrentCultureIgnoreCase));

        return devices;
    }

    public IReadOnlyList<DeviceSummary> GetOnlinePeers()
    {
        return GetDevices().Where(device => !device.IsLocal).ToList();
    }

    public List<string>? PeekClipboardFileNames() => clipboardMonitor.PeekFileNamesForManualSend();

    public SleepStatusSnapshot GetSleepStatus()
    {
        var paused = sleepPreventionController.SuspensionReason is not null;
        var text = sleepPreventionController.Selection switch
        {
            SleepPreventionDuration.Disabled => AppText.Text("sleep.statusOff"),
            SleepPreventionDuration.Forever => AppText.Text(
                paused ? "sleep.statusPausedForever" : "sleep.statusForever"),
            SleepPreventionDuration.TimePlan => FormatTimePlanSleepPreventionStatus(paused),
            _ => FormatTimedSleepPreventionStatus(paused)
        };
        return new SleepStatusSnapshot(
            sleepPreventionController.Selection,
            text,
            sleepPreventionController.SuspensionReason,
            sleepPreventionController.LowBatteryGuardEnabled,
            sleepPreventionController.TimePlan.Clone());
    }

    public List<ScreenLayoutEntry> GetScreenLayoutSnapshot() => screenLayoutStore.Snapshot();
    public Dictionary<string, string> GetDeviceDisplayNames() => DeviceDisplayNames();
    public HashSet<string> GetOnlineDeviceIds() => OnlineDeviceIds();
    public Dictionary<string, bool> GetDeviceEnabledMap() => DeviceEnabledMap();

    public List<PortForwardRule> GetPortForwardRules() => portForwardStore.Snapshot();

    public List<PortForwardDeviceOption> GetPortForwardDeviceOptions()
    {
        var localTitle = GetDevices().First().BaseTitle;
        var options = new List<PortForwardDeviceOption>
        {
            new(config.DeviceId, localTitle)
        };
        options.AddRange(inputDevices.Values
            .Where(device => device.Id != config.DeviceId)
            .OrderBy(device => device.BaseTitle, StringComparer.CurrentCultureIgnoreCase)
            .Select(device => new PortForwardDeviceOption(device.Id, device.BaseTitle)));

        var knownIds = options.Select(option => option.Id).ToHashSet();
        foreach (var rule in portForwardStore.Snapshot())
        {
            foreach (var referencedId in new[] { rule.InDeviceId, rule.OutDeviceId })
            {
                if (!string.IsNullOrEmpty(referencedId) && knownIds.Add(referencedId))
                {
                    var shortId = referencedId.Length > 8 ? referencedId[..8] : referencedId;
                    options.Add(new PortForwardDeviceOption(referencedId, $"{AppText.Text("forward.offlineDevice")} ({shortId})"));
                }
            }
        }
        return options;
    }

    public Dictionary<string, PortForwardRuleStatus> GetPortForwardDisplayStatuses()
    {
        var online = OnlineDeviceIds();
        var result = new Dictionary<string, PortForwardRuleStatus>();
        foreach (var rule in portForwardStore.Snapshot())
        {
            result[rule.Id] = DisplayStatus(rule, online);
        }
        return result;
    }

    public bool IsLaunchAtLoginEnabled()
    {
        using var key = Microsoft.Win32.Registry.CurrentUser.OpenSubKey(RunRegistryKeyPath);
        return key?.GetValue(RunRegistryValueName) is not null;
    }

    public void SetLaunchAtLogin(bool enabled)
    {
        try
        {
            using var key = Microsoft.Win32.Registry.CurrentUser.CreateSubKey(RunRegistryKeyPath);
            if (enabled)
            {
                key.SetValue(RunRegistryValueName, $"\"{System.Windows.Forms.Application.ExecutablePath}\"");
            }
            else
            {
                key.DeleteValue(RunRegistryValueName, throwOnMissingValue: false);
            }
        }
        catch (Exception ex)
        {
            status = ex.Message;
        }
        RaiseStateChanged();
    }

    public void ApplyConfig(AppConfig nextConfig)
    {
        var previousConfig = config.Clone();
        nextConfig = nextConfig.Clone();
        nextConfig.DeviceId = config.DeviceId;
        nextConfig.ControlDeviceId = config.ControlDeviceId;
        nextConfig.ControlDeviceAuto = config.ControlDeviceAuto;
        nextConfig.SleepPreventionDuration = config.SleepPreventionDuration;
        nextConfig.SleepPreventionUntil = config.SleepPreventionUntil;
        nextConfig.SleepPreventionTimePlan = config.SleepPreventionTimePlan;
        nextConfig.DisableSleepPreventionBelow20PercentOnBattery = config.DisableSleepPreventionBelow20PercentOnBattery;
        nextConfig.Normalize();

        var shouldRestartTransport = RequiresTransportRestart(previousConfig, nextConfig);
        var shouldSendHello = previousConfig.InputSharingEnabled != nextConfig.InputSharingEnabled;

        config = nextConfig;
        ConfigStore.Save(config);
        if (shouldRestartTransport)
        {
            pendingInputConfigSync = true;
            RestartTransport();
            return;
        }

        UpdateInputCoordinator(sendHello: shouldSendHello);
        if (shouldSendHello)
        {
            LayoutChanged?.Invoke();
        }
        RaiseStateChanged();
    }

    public void TogglePauseSync()
    {
        if (transport is null)
        {
            isSyncPaused = false;
            RestartTransport();
        }
        else
        {
            isSyncPaused = true;
            StopTransport();
        }
    }

    public void Reconnect()
    {
        isSyncPaused = false;
        RestartTransport();
    }

    public void SetInputSharingEnabled(bool enabled)
    {
        if (config.InputSharingEnabled == enabled)
        {
            return;
        }
        config.InputSharingEnabled = enabled;
        ConfigStore.Save(config);
        UpdateInputCoordinator(sendHello: true);
        LayoutChanged?.Invoke();
    }

    public void SetControlDevice(string controlDeviceId)
    {
        config.ControlDeviceAuto = false;
        config.ControlDeviceId = controlDeviceId;
        ConfigStore.Save(config);
        System.Diagnostics.Trace.WriteLine($"Control device set manually: {controlDeviceId[..Math.Min(8, controlDeviceId.Length)]}");
        UpdateInputCoordinator();
        SyncInputConfig();
    }

    public void SetAutoControlDevice()
    {
        config.ControlDeviceAuto = true;
        config.ControlDeviceId = config.DeviceId;
        ConfigStore.Save(config);
        System.Diagnostics.Trace.WriteLine("Control device set to Auto; local mouse is the initial controller.");
        UpdateInputCoordinator();
        SyncInputConfig();
    }

    public void SetKeyEventHudVisible(bool visible)
    {
        if (!visible)
        {
            if (keyEventHud is not null)
            {
                inputCoordinator.KeyEvent -= OnKeyEventForHud;
                keyEventHud.Close();
                keyEventHud.Dispose();
                keyEventHud = null;
                System.Diagnostics.Trace.WriteLine("Key event HUD disabled");
                RaiseStateChanged();
            }
            return;
        }

        if (keyEventHud is { IsDisposed: false })
        {
            return;
        }

        keyEventHud = new KeyEventHudForm();
        keyEventHud.FormClosed += (_, _) =>
        {
            inputCoordinator.KeyEvent -= OnKeyEventForHud;
            keyEventHud = null;
            RaiseStateChanged();
        };
        keyEventHud.Show();
        inputCoordinator.KeyEvent += OnKeyEventForHud;
        System.Diagnostics.Trace.WriteLine("Key event HUD enabled");
        RaiseStateChanged();
    }

    public void SendFilesToDevice(string targetId, string targetName)
    {
        var paths = clipboardMonitor.ReadFilePathsForManualSend();
        if (paths is null)
        {
            status = AppText.Text("status.copyFilesFirst");
            RaiseStateChanged();
            return;
        }

        if (isSyncPaused)
        {
            status = AppText.Text("status.syncPaused");
            RaiseStateChanged();
            return;
        }

        if (transport is null)
        {
            RestartTransport();
        }
        if (transport is null)
        {
            return;
        }

        fileTransferCoordinator.SendFiles(paths, targetId, targetName);
    }

    public bool UseHistoryItem(Guid id)
    {
        var entry = history.FirstOrDefault(item => item.Id == id);
        if (entry is null)
        {
            return false;
        }

        if (!clipboardMonitor.ApplyContent(entry.Content))
        {
            status = AppText.Text("status.restoreHistoryFailed");
            RaiseStateChanged();
            return false;
        }

        AddHistory(entry.Content);
        Publish(entry.Content, recordHistory: false);
        return true;
    }

    public void ClearHistory()
    {
        history.Clear();
        HistoryChanged?.Invoke();
    }

    public void SetLayoutViewActive(bool active)
    {
        if (isLocalLayoutViewOpen == active)
        {
            return;
        }
        isLocalLayoutViewOpen = active;
        if (active)
        {
            RegisterLocalScreen();
        }
        BroadcastLayoutWatch(enabled: active);
        UpdateCursorReporting();
    }

    public void ApplyLocalLayoutChange(List<ScreenLayoutEntry> entries)
    {
        screenLayoutStore.ApplyPositionUpdates(entries);
        if (config.Mode == SyncMode.Server)
        {
            BroadcastLayout();
        }
        else
        {
            SendLayoutRequest(entries);
        }
        UpdateInputCoordinator();
    }

    public void ForgetDevice(string id)
    {
        if (id == config.DeviceId)
        {
            return;
        }
        RemoveKnownDevice(id);
        if (config.ControlDeviceId == id)
        {
            config.ControlDeviceId = null;
            ConfigStore.Save(config);
            UpdateInputCoordinator();
            SyncInputConfig();
        }
        var changed = screenLayoutStore.Remove(id);
        RaiseStateChanged();
        if (changed)
        {
            LayoutChanged?.Invoke();
        }
        if (config.Mode == SyncMode.Server)
        {
            if (changed)
            {
                BroadcastLayout();
            }
        }
        else
        {
            SendLayoutForgetRequest(id);
        }
    }

    public void ApplyPortForwardRules(List<PortForwardRule> rules)
    {
        portForwardStore.ApplySnapshot(rules);
        PruneForwardStatuses();
        SendForwards();
        UpdatePortForwardCoordinator();
        PortForwardStatusesChanged?.Invoke();
    }

    /// <summary>
    /// Selects a sleep prevention duration. Returns true if Time Plan was selected while its
    /// schedule is still empty so the UI can guide the user to the schedule grid.
    /// </summary>
    public bool SetSleepPrevention(SleepPreventionDuration duration)
    {
        DateTimeOffset? expiration;
        try
        {
            expiration = sleepPreventionController.Select(duration);
        }
        catch (Exception ex)
        {
            HandleSleepPreventionError(ex);
            return false;
        }

        config.SleepPreventionDuration = duration;
        config.SleepPreventionUntil = expiration;
        ConfigStore.Save(config);
        RaiseStateChanged();

        return duration == SleepPreventionDuration.TimePlan
            && SleepTimePlan.FromStorageValue(config.SleepPreventionTimePlan).IsEmpty;
    }

    public void ApplySleepTimePlan(SleepTimePlan plan)
    {
        try
        {
            sleepPreventionController.SetTimePlan(plan);
        }
        catch (Exception ex)
        {
            HandleSleepPreventionError(ex);
            return;
        }
        config.SleepPreventionTimePlan = plan.StorageValue;
        ConfigStore.Save(config);
        RaiseStateChanged();
    }

    public void SetLowBatterySleepGuard(bool enabled)
    {
        if (sleepPreventionController.LowBatteryGuardEnabled == enabled)
        {
            return;
        }
        try
        {
            sleepPreventionController.SetLowBatteryGuardEnabled(enabled);
        }
        catch (Exception ex)
        {
            HandleSleepPreventionError(ex);
            return;
        }
        config.DisableSleepPreventionBelow20PercentOnBattery = enabled;
        ConfigStore.Save(config);
        RaiseStateChanged();
    }

    public void CheckForUpdates() => updateController.CheckForUpdates();

    public Task<UpdateHistoryLoadResult> FetchUpdateHistoryAsync() => updateController.FetchUpdateHistoryAsync();

    public static void OpenProjectHomepage()
    {
        System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo("https://clipboardsync.fuzhuo.me")
        {
            UseShellExecute = true
        });
    }

    public static void OpenFeedbackEmail()
    {
        System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo("mailto:qiudaomao@gmail.com?subject=Clipboard%20Sync%20Feedback")
        {
            UseShellExecute = true
        });
    }

    public static void OpenUri(Uri uri)
    {
        System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(uri.AbsoluteUri)
        {
            UseShellExecute = true
        });
    }

    public void RequestShutdown()
    {
        OnUi(() => ShutdownRequested?.Invoke());
    }

    public static bool CanStartTransport(AppConfig item)
    {
        if (string.IsNullOrEmpty(item.Password))
        {
            return false;
        }
        if (item.Mode == SyncMode.Client)
        {
            return !string.IsNullOrWhiteSpace(item.Host) && !NetworkAddress.IsLoopbackHost(item.Host);
        }
        return true;
    }

    private void OnKeyEventForHud(KeyHudDirection direction, string detail) =>
        OnUi(() => keyEventHud?.Record(direction, detail));

    private void HandleSleepPreventionError(Exception error)
    {
        System.Diagnostics.Trace.WriteLine($"System sleep prevention failed: {error}");
        ErrorRequested?.Invoke(
            AppText.Text("sleep.errorTitle"),
            AppText.Format("sleep.errorMessage", error.Message));
        RaiseStateChanged();
    }

    private string FormatTimePlanSleepPreventionStatus(bool paused)
    {
        if (sleepPreventionController.TimePlan.IsEmpty)
        {
            return AppText.Text("sleep.statusTimePlanEmpty");
        }
        if (!sleepPreventionController.IsInsideTimePlan)
        {
            return AppText.Text("sleep.statusTimePlanOff");
        }
        return AppText.Text(paused ? "sleep.statusPausedTimePlan" : "sleep.statusTimePlanOn");
    }

    private string FormatTimedSleepPreventionStatus(bool paused)
    {
        var expiration = sleepPreventionController.ExpiresAt
            ?? throw new InvalidOperationException("A timed sleep-prevention selection has no expiration.");
        var remainingMinutes = Math.Max(0, (int)Math.Ceiling((expiration - DateTimeOffset.UtcNow).TotalMinutes));
        var hours = remainingMinutes / 60;
        var minutes = remainingMinutes % 60;
        if (hours > 0)
        {
            return AppText.Format(
                paused ? "sleep.statusPausedRemainingHoursMinutes" : "sleep.statusRemainingHoursMinutes",
                hours,
                minutes);
        }
        return AppText.Format(
            paused ? "sleep.statusPausedRemainingMinutes" : "sleep.statusRemainingMinutes",
            minutes);
    }

    private void PruneStaleDevices()
    {
        var cutoff = DateTimeOffset.UtcNow - PresenceStaleTimeout;
        var staleIds = inputDevices.Values.Where(d => d.LastSeen < cutoff).Select(d => d.Id).ToList();
        if (staleIds.Count == 0)
        {
            return;
        }

        foreach (var staleId in staleIds)
        {
            RemoveKnownDevice(staleId);
        }

        UpdateCursorReporting();
        UpdateInputCoordinator();
        LayoutChanged?.Invoke();
    }

    private void RemoveKnownDevice(string staleId)
    {
        inputDevices.Remove(staleId);
        layoutWatchers.Remove(staleId);
    }

    private void ClearAllKnownPeers()
    {
        if (inputDevices.Count == 0)
        {
            return;
        }
        foreach (var staleId in inputDevices.Keys.ToList())
        {
            RemoveKnownDevice(staleId);
        }

        UpdateCursorReporting();
        UpdateInputCoordinator();
        LayoutChanged?.Invoke();
    }

    private void RememberInputDevice(InputMessage message)
    {
        if (message.Origin == config.DeviceId)
        {
            return;
        }

        var wasOffline = !inputDevices.TryGetValue(message.Origin, out var existing);
        var newInputEnabled = message.Enabled ?? existing?.InputEnabled;
        var inputEnabledChanged = newInputEnabled != existing?.InputEnabled;
        var newName = message.DeviceName ?? existing?.Name;
        var newAddress = message.DeviceAddress ?? existing?.Address;
        var identityChanged = newName != existing?.Name || newAddress != existing?.Address;

        inputDevices[message.Origin] = new TrackedPeer
        {
            Id = message.Origin,
            Name = newName,
            Address = newAddress,
            Role = message.Role ?? existing?.Role,
            InputEnabled = newInputEnabled,
            LastSeen = DateTimeOffset.UtcNow
        };

        var layoutChanged = message.Screens is { } screens && screenLayoutStore.Merge(message.Origin, screens);
        if (layoutChanged && config.Mode == SyncMode.Server)
        {
            BroadcastLayout();
        }
        if (layoutChanged || wasOffline || inputEnabledChanged || identityChanged)
        {
            LayoutChanged?.Invoke();
            UpdateInputCoordinator();
        }
        else
        {
            RaiseStateChanged();
        }
    }

    private HashSet<string> OnlineDeviceIds() => new(inputDevices.Keys) { config.DeviceId };

    private Dictionary<string, bool> DeviceEnabledMap()
    {
        var map = new Dictionary<string, bool> { [config.DeviceId] = config.InputSharingEnabled };
        foreach (var device in inputDevices.Values)
        {
            if (device.InputEnabled is { } enabled)
            {
                map[device.Id] = enabled;
            }
        }
        return map;
    }

    private Dictionary<string, string> DeviceDisplayNames()
    {
        var names = new Dictionary<string, string> { [config.DeviceId] = Environment.MachineName };
        foreach (var device in inputDevices.Values)
        {
            names[device.Id] = device.BaseTitle;
        }
        return names;
    }

    private void RegisterLocalScreen()
    {
        if (screenLayoutStore.Merge(config.DeviceId, InputSharingCoordinator.CurrentScreens()))
        {
            LayoutChanged?.Invoke();
            if (config.Mode == SyncMode.Server)
            {
                BroadcastLayout();
            }
        }
    }

    private void BroadcastLayout()
    {
        if (transport is null)
        {
            return;
        }
        PublishInput(new InputMessage
        {
            Type = "input",
            Origin = config.DeviceId,
            Kind = "layout",
            Role = config.Mode == SyncMode.Server ? "server" : "client",
            Layout = screenLayoutStore.Snapshot(),
            SentAt = DateTimeOffset.UtcNow.ToUnixTimeMilliseconds() / 1000.0
        });
    }

    private void SendLayoutRequest(List<ScreenLayoutEntry> entries)
    {
        if (transport is null)
        {
            return;
        }
        PublishInput(new InputMessage
        {
            Type = "input",
            Origin = config.DeviceId,
            Kind = "layout",
            Role = config.Mode == SyncMode.Server ? "server" : "client",
            Layout = entries,
            SentAt = DateTimeOffset.UtcNow.ToUnixTimeMilliseconds() / 1000.0
        });
    }

    private void SendLayoutForgetRequest(string forgottenId)
    {
        if (transport is null)
        {
            return;
        }
        PublishInput(new InputMessage
        {
            Type = "input",
            Origin = config.DeviceId,
            Target = forgottenId,
            Kind = "layoutForget",
            Role = config.Mode == SyncMode.Server ? "server" : "client",
            SentAt = DateTimeOffset.UtcNow.ToUnixTimeMilliseconds() / 1000.0
        });
    }

    private void HandleLayoutForgetMessage(InputMessage message)
    {
        if (config.Mode != SyncMode.Server || message.Target is not { } target)
        {
            return;
        }
        inputDevices.Remove(target);
        layoutWatchers.Remove(target);
        if (screenLayoutStore.Remove(target))
        {
            BroadcastLayout();
        }
        RaiseStateChanged();
        LayoutChanged?.Invoke();
    }

    private void HandleLocalForwardStatuses(List<PortForwardStatus> statuses)
    {
        localForwardStatuses.Clear();
        foreach (var s in statuses)
        {
            localForwardStatuses[s.Id] = s;
        }
        SendForwardStatuses();
        PortForwardStatusesChanged?.Invoke();
    }

    private void SendForwardStatuses()
    {
        if (transport is null || peerCount == 0)
        {
            return;
        }
        PublishInput(new InputMessage
        {
            Type = "input",
            Origin = config.DeviceId,
            Kind = "forwardStatus",
            Role = config.Mode == SyncMode.Server ? "server" : "client",
            ForwardStatuses = localForwardStatuses.Values.ToList(),
            SentAt = DateTimeOffset.UtcNow.ToUnixTimeMilliseconds() / 1000.0
        });
    }

    private void HandleForwardStatusMessage(InputMessage message)
    {
        if (message.ForwardStatuses is not { } statuses)
        {
            return;
        }
        foreach (var s in statuses)
        {
            remoteForwardStatuses[s.Id] = s;
        }
        PortForwardStatusesChanged?.Invoke();
    }

    private void PruneForwardStatuses()
    {
        var liveIds = portForwardStore.Snapshot().Select(rule => rule.Id).ToHashSet();
        foreach (var id in localForwardStatuses.Keys.Where(id => !liveIds.Contains(id)).ToList())
        {
            localForwardStatuses.Remove(id);
        }
        foreach (var id in remoteForwardStatuses.Keys.Where(id => !liveIds.Contains(id)).ToList())
        {
            remoteForwardStatuses.Remove(id);
        }
    }

    private PortForwardRuleStatus DisplayStatus(PortForwardRule rule, HashSet<string> online)
    {
        if (!rule.Enabled)
        {
            return new PortForwardRuleStatus(PortForwardStatusLight.Gray, AppText.Text("forward.statusDisabled"));
        }
        if (rule.InDeviceId != config.DeviceId && !online.Contains(rule.InDeviceId))
        {
            return new PortForwardRuleStatus(PortForwardStatusLight.Gray, AppText.Text("forward.statusOffline"));
        }
        if (rule.OutDeviceId != config.DeviceId && !online.Contains(rule.OutDeviceId))
        {
            return new PortForwardRuleStatus(PortForwardStatusLight.Gray, AppText.Text("forward.statusOutOffline"));
        }
        var ruleStatus = rule.InDeviceId == config.DeviceId
            ? localForwardStatuses.GetValueOrDefault(rule.Id)
            : remoteForwardStatuses.GetValueOrDefault(rule.Id);
        if (ruleStatus is null)
        {
            return new PortForwardRuleStatus(PortForwardStatusLight.Gray, AppText.Text("forward.statusStarting"));
        }
        return ruleStatus.Ok
            ? new PortForwardRuleStatus(PortForwardStatusLight.Green, AppText.Format("forward.statusListening", rule.InPort))
            : new PortForwardRuleStatus(PortForwardStatusLight.Red, AppText.Format("forward.statusFailed", ruleStatus.Reason ?? ""));
    }

    private void SendForwards()
    {
        if (transport is null)
        {
            return;
        }
        PublishInput(new InputMessage
        {
            Type = "input",
            Origin = config.DeviceId,
            Kind = "forwards",
            Role = config.Mode == SyncMode.Server ? "server" : "client",
            Forwards = portForwardStore.Snapshot(),
            SentAt = DateTimeOffset.UtcNow.ToUnixTimeMilliseconds() / 1000.0
        });
    }

    private void HandleForwardsMessage(InputMessage message)
    {
        if (message.Forwards is not { } forwards)
        {
            return;
        }
        if (config.Mode == SyncMode.Server)
        {
            if (message.Role != "client")
            {
                return;
            }
            portForwardStore.ApplySnapshot(forwards);
            SendForwards();
        }
        else
        {
            if (message.Role != "server")
            {
                return;
            }
            portForwardStore.ApplySnapshot(forwards);
        }
        PruneForwardStatuses();
        UpdatePortForwardCoordinator();
        PortForwardRulesChanged?.Invoke();
    }

    private void UpdatePortForwardCoordinator()
    {
        portForwardCoordinator.Update(
            config.DeviceId,
            portForwardStore.Snapshot(),
            transport is not null,
            new HashSet<string>(inputDevices.Keys));
        PortForwardStatusesChanged?.Invoke();
    }

    private void PublishTunnel(TunnelMessage message)
    {
        _ = SendEncrypted(message, realtime: true, routedTo: message.Target);
    }

    private async Task PublishTunnelDataAsync(string connectionId, string target, byte[] payload)
    {
        byte[] frame;
        try
        {
            frame = TunnelFrame.Encode(connectionId, config.DeviceId, target, payload, config.Password, config.EncryptTransport);
        }
        catch
        {
            OnUi(() =>
            {
                status = AppText.Text("status.encryptionFailed");
                RaiseStateChanged();
            });
            return;
        }

        if (frame.Length > ClipboardLimits.MaxWebSocketMessageBytes)
        {
            OnUi(() =>
            {
                status = AppText.Text("status.clipboardPayloadTooLarge");
                RaiseStateChanged();
            });
            return;
        }

        var active = transport;
        if (active is not null)
        {
            await active.SendBinaryAsync(frame, target).ConfigureAwait(false);
        }
    }

    private async Task HandleBinaryFrameAsync(byte[] frame)
    {
        if (BulkFrame.IsBulkFrame(frame))
        {
            HandleBulkFrame(frame);
            return;
        }

        TunnelFrame.Decoded decoded;
        try
        {
            decoded = TunnelFrame.Decode(frame, config.Password);
        }
        catch
        {
            return;
        }

        if (decoded.Origin == config.DeviceId || decoded.Target != config.DeviceId)
        {
            return;
        }
        await portForwardCoordinator.HandleDataAsync(decoded.ConnectionId, decoded.Payload).ConfigureAwait(false);
    }

    private void HandleBulkFrame(byte[] frame)
    {
        BulkFrame.Decoded decoded;
        try
        {
            decoded = BulkFrame.Decode(frame, config.Password);
        }
        catch
        {
            return;
        }
        if (decoded.Origin == config.DeviceId
            || (decoded.Target.Length != 0 && decoded.Target != config.DeviceId))
        {
            return;
        }

        switch (decoded.Kind)
        {
            case BulkFrame.Kind.ClipboardImage:
            {
                if (decoded.Target.Length != 0)
                {
                    return;
                }
                SyncMessage? meta;
                try
                {
                    meta = JsonSerializer.Deserialize<SyncMessage>(decoded.Meta, MessageJsonOptions);
                }
                catch
                {
                    return;
                }
                if (meta?.Image is not { } metaImage)
                {
                    return;
                }
                metaImage.DataBase64 = Convert.ToBase64String(decoded.Payload);
                OnUi(() =>
                {
                    var content = ClipboardContent.FromMessage(meta);
                    if (content is not null && clipboardMonitor.ApplyContent(content))
                    {
                        AddHistory(content);
                    }
                });
                break;
            }
            case BulkFrame.Kind.FileChunk:
            {
                FileTransferMessage? meta;
                try
                {
                    meta = JsonSerializer.Deserialize<FileTransferMessage>(decoded.Meta, MessageJsonOptions);
                }
                catch
                {
                    return;
                }
                if (meta is not null)
                {
                    fileTransferCoordinator.HandleChunk(meta, decoded.Payload);
                }
                break;
            }
        }
    }

    private void HandleTunnelMessage(byte[] plaintext)
    {
        TunnelMessage? message;
        try
        {
            message = JsonSerializer.Deserialize<TunnelMessage>(plaintext, MessageJsonOptions);
        }
        catch
        {
            return;
        }

        if (message?.Type != "tunnel" || message.Origin == config.DeviceId || message.Target != config.DeviceId)
        {
            return;
        }
        portForwardCoordinator.Handle(message);
    }

    private void HandleFileMessage(byte[] plaintext)
    {
        FileTransferMessage? message;
        try
        {
            message = JsonSerializer.Deserialize<FileTransferMessage>(plaintext, MessageJsonOptions);
        }
        catch
        {
            return;
        }

        if (message?.Type != "file" || message.Origin == config.DeviceId || message.Target != config.DeviceId)
        {
            return;
        }
        fileTransferCoordinator.Handle(message);
    }

    private void BroadcastLayoutWatch(bool enabled)
    {
        if (transport is null || peerCount == 0)
        {
            return;
        }
        PublishInput(new InputMessage
        {
            Type = "input",
            Origin = config.DeviceId,
            Kind = "layoutWatch",
            Enabled = enabled,
            SentAt = DateTimeOffset.UtcNow.ToUnixTimeMilliseconds() / 1000.0
        });
    }

    private void HandleLayoutWatchMessage(InputMessage message)
    {
        if (message.Enabled == true)
        {
            layoutWatchers.Add(message.Origin);
        }
        else
        {
            layoutWatchers.Remove(message.Origin);
        }
        UpdateCursorReporting();
    }

    private void UpdateCursorReporting()
    {
        var shouldReport = isLocalLayoutViewOpen || layoutWatchers.Count > 0;
        if (!shouldReport)
        {
            cursorReportTimer?.Stop();
            cursorReportTimer?.Dispose();
            cursorReportTimer = null;
            return;
        }

        if (cursorReportTimer is not null)
        {
            return;
        }
        cursorReportTimer = new System.Windows.Forms.Timer { Interval = CursorReportIntervalMs };
        cursorReportTimer.Tick += (_, _) => ReportLocalCursor();
        cursorReportTimer.Start();
        ReportLocalCursor();
    }

    private void ReportLocalCursor()
    {
        var report = InputSharingCoordinator.CurrentLocalCursorReport(config.DeviceId, screenLayoutStore.Snapshot());
        if (isLocalLayoutViewOpen)
        {
            LocalCursorChanged?.Invoke(report?.ScreenId, report?.NormalizedX, report?.NormalizedY);
        }
        if (report is { } value)
        {
            BroadcastCursorPosition(value.ScreenId, value.NormalizedX, value.NormalizedY);
        }
    }

    private void BroadcastCursorPosition(string screenId, double normalizedX, double normalizedY)
    {
        if (transport is null || peerCount == 0)
        {
            return;
        }

        var now = DateTimeOffset.UtcNow;
        var movedEnough =
            lastCursorBroadcastScreenId != screenId ||
            Math.Abs(normalizedX - lastCursorBroadcastX) >= CursorBroadcastMinDelta ||
            Math.Abs(normalizedY - lastCursorBroadcastY) >= CursorBroadcastMinDelta;

        if (!movedEnough || now - lastCursorBroadcastAt < CursorBroadcastInterval)
        {
            return;
        }

        lastCursorBroadcastAt = now;
        lastCursorBroadcastScreenId = screenId;
        lastCursorBroadcastX = normalizedX;
        lastCursorBroadcastY = normalizedY;

        PublishInput(new InputMessage
        {
            Type = "input",
            Origin = config.DeviceId,
            Kind = "cursor",
            Cursor = new InputCursorPayload { ScreenId = screenId, NormalizedX = normalizedX, NormalizedY = normalizedY },
            SentAt = DateTimeOffset.UtcNow.ToUnixTimeMilliseconds() / 1000.0
        });
    }

    private void HandleCursorMessage(InputMessage message)
    {
        if (message.Cursor is not { } cursor || !isLocalLayoutViewOpen)
        {
            return;
        }
        RemoteCursorChanged?.Invoke(message.Origin, cursor.ScreenId, cursor.NormalizedX, cursor.NormalizedY);
    }

    private void HandleLayoutMessage(InputMessage message)
    {
        if (message.Layout is not { } layout)
        {
            return;
        }

        if (config.Mode == SyncMode.Server)
        {
            if (message.Role != "client")
            {
                return;
            }
            screenLayoutStore.ApplyPositionUpdates(layout);
            BroadcastLayout();
        }
        else
        {
            if (message.Role != "server")
            {
                return;
            }
            screenLayoutStore.ApplySnapshot(layout);
        }

        LayoutChanged?.Invoke();
        UpdateInputCoordinator();
    }

    private bool RequiresTransportRestart(AppConfig previous, AppConfig next)
    {
        if (transport is null && CanStartTransport(next))
        {
            return true;
        }
        if (CanStartTransport(previous) != CanStartTransport(next))
        {
            return true;
        }
        if (previous.Mode != next.Mode || previous.Port != next.Port)
        {
            return true;
        }
        if ((previous.Mode == SyncMode.Client || next.Mode == SyncMode.Client) &&
            previous.Host != next.Host)
        {
            return true;
        }
        return false;
    }

    private void RestartTransport()
    {
        isSyncPaused = false;
        transport?.Dispose();
        peerCount = 0;
        fileTransferCoordinator.CancelAll();
        layoutWatchers.Clear();
        UpdateCursorReporting();
        UpdateInputCoordinator();

        if (string.IsNullOrEmpty(config.Password))
        {
            transport = null;
            status = AppText.Text("status.setSyncPassword");
            RaiseStateChanged();
            return;
        }

        if (config.Mode == SyncMode.Client && string.IsNullOrWhiteSpace(config.Host))
        {
            transport = null;
            status = AppText.Text("status.setServerLanIp");
            RaiseStateChanged();
            return;
        }

        if (config.Mode == SyncMode.Client && NetworkAddress.IsLoopbackHost(config.Host))
        {
            transport = null;
            status = AppText.Text("status.useLanIp");
            RaiseStateChanged();
            return;
        }

        transport = config.Mode == SyncMode.Server
            ? new ServerTransport(config.Port) { LocalDeviceId = config.DeviceId }
            : (ISyncTransport)new ClientTransport(config.Host, config.Port);

        transport.StatusChanged += text => OnUi(() =>
        {
            status = text;
            RaiseStateChanged();
        });
        transport.MessageReceived += (payload, _) => HandleMessage(payload);
        transport.BinaryReceived += HandleBinaryFrameAsync;
        transport.PeerCountChanged += count => OnUi(() =>
        {
            var previousCount = peerCount;
            peerCount = count;
            UpdateInputCoordinator(sendHello: true);
            if (config.Mode == SyncMode.Server || pendingInputConfigSync)
            {
                SendInputConfig();
                pendingInputConfigSync = false;
            }
            if (isLocalLayoutViewOpen)
            {
                BroadcastLayoutWatch(enabled: true);
            }
            if (config.Mode == SyncMode.Server && count > 0)
            {
                SendForwards();
            }
            if (count > 0)
            {
                SendForwardStatuses();
            }
            if (count == 0 && previousCount > 0)
            {
                ClearAllKnownPeers();
            }
        });
        transport.Start();
        RaiseStateChanged();
    }

    private void StopTransport()
    {
        transport?.Dispose();
        transport = null;
        peerCount = 0;
        fileTransferCoordinator.CancelAll();
        layoutWatchers.Clear();
        UpdateCursorReporting();
        UpdateInputCoordinator();
        status = AppText.Text(isSyncPaused ? "status.syncPaused" : "status.stopped");
        RaiseStateChanged();
    }

    private static void RepairLaunchAtLoginPath()
    {
        try
        {
            using var key = Microsoft.Win32.Registry.CurrentUser.OpenSubKey(RunRegistryKeyPath, writable: true);
            if (key?.GetValue(RunRegistryValueName) is string current)
            {
                var expected = $"\"{System.Windows.Forms.Application.ExecutablePath}\"";
                if (!string.Equals(current, expected, StringComparison.OrdinalIgnoreCase))
                {
                    key.SetValue(RunRegistryValueName, expected);
                }
            }
        }
        catch
        {
            // Best effort; the settings toggle can still rewrite the entry.
        }
    }

    private static Icon LoadIconAsset(string fileName, Icon? fallback = null)
    {
        var iconPath = Path.Combine(AppContext.BaseDirectory, "Assets", fileName);
        if (File.Exists(iconPath))
        {
            return new Icon(iconPath);
        }
        return fallback ?? SystemIcons.Application;
    }

    private bool Publish(ClipboardContent content, bool recordHistory = true)
    {
        if (content.Kind == "image" && content.Image is { } image)
        {
            byte[] pixels;
            try
            {
                pixels = Convert.FromBase64String(image.DataBase64);
            }
            catch
            {
                return false;
            }
            PublishClipboardImage(image, pixels);
        }
        else if (!SendEncrypted(content.ToMessage(config.DeviceId)))
        {
            return false;
        }

        if (recordHistory)
        {
            AddHistory(content);
        }
        return true;
    }

    private void PublishClipboardImage(ClipboardImagePayload image, byte[] pixels)
    {
        var meta = new SyncMessage
        {
            Type = "clipboard",
            Origin = config.DeviceId,
            Kind = "image",
            Image = new ClipboardImagePayload
            {
                MimeType = image.MimeType,
                FileName = image.FileName,
                DataBase64 = "",
                Size = image.Size
            },
            SentAt = DateTimeOffset.UtcNow.ToUnixTimeMilliseconds() / 1000.0
        };
        PublishBulk(BulkFrame.Kind.ClipboardImage, meta, target: null, pixels);
    }

    private void PublishFileChunk(FileTransferMessage message, byte[] data)
    {
        PublishBulk(BulkFrame.Kind.FileChunk, message, message.Target, data);
    }

    private void PublishBulk<T>(BulkFrame.Kind kind, T meta, string? target, byte[] payload)
    {
        byte[] frame;
        try
        {
            var metaBytes = JsonSerializer.SerializeToUtf8Bytes(meta, MessageJsonOptions);
            frame = BulkFrame.Encode(kind, metaBytes, config.DeviceId, target, payload, config.Password, config.EncryptTransport);
        }
        catch
        {
            OnUi(() =>
            {
                status = AppText.Text("status.encryptionFailed");
                RaiseStateChanged();
            });
            return;
        }

        if (frame.Length > ClipboardLimits.MaxWebSocketMessageBytes)
        {
            OnUi(() =>
            {
                status = AppText.Text("status.clipboardPayloadTooLarge");
                RaiseStateChanged();
            });
            return;
        }

        _ = transport?.SendBinaryAsync(frame, target);
    }

    private void PublishInput(InputMessage message)
    {
        _ = SendEncrypted(message, realtime: true, routedTo: message.Target, viaInputChannel: true);
    }

    private bool SendEncrypted<T>(T message, bool realtime = false, string? routedTo = null, bool viaInputChannel = false)
    {
        var payloadBytes = JsonSerializer.SerializeToUtf8Bytes(message, MessageJsonOptions);
        byte[] envelopeBytes;
        try
        {
            if (!config.EncryptTransport)
            {
                var envelope = CryptoBox.Sign(payloadBytes, config.Password);
                envelope.From = config.DeviceId;
                envelope.To = routedTo;
                envelopeBytes = JsonSerializer.SerializeToUtf8Bytes(envelope, MessageJsonOptions);
            }
            else
            {
                var envelope = realtime
                    ? CryptoBox.EncryptRealtime(payloadBytes, config.Password)
                    : CryptoBox.Encrypt(payloadBytes, config.Password);
                envelope.From = config.DeviceId;
                envelope.To = routedTo;
                envelopeBytes = JsonSerializer.SerializeToUtf8Bytes(envelope, MessageJsonOptions);
            }
        }
        catch
        {
            OnUi(() =>
            {
                status = AppText.Text("status.encryptionFailed");
                RaiseStateChanged();
            });
            return false;
        }

        if (envelopeBytes.Length > ClipboardLimits.MaxWebSocketMessageBytes)
        {
            OnUi(() =>
            {
                status = AppText.Text(realtime ? "status.inputPayloadTooLarge" : "status.clipboardPayloadTooLarge");
                RaiseStateChanged();
            });
            return false;
        }

        var payload = System.Text.Encoding.UTF8.GetString(envelopeBytes);
        _ = transport?.SendAsync(payload, routedTo, viaInputChannel);
        return true;
    }

    private void HandleMessage(string payload)
    {
        try
        {
            byte[] plaintext;
            var envelope = JsonSerializer.Deserialize<EncryptedEnvelope>(payload, MessageJsonOptions);
            if (envelope is null)
            {
                return;
            }
            if (envelope.Type == "encrypted")
            {
                plaintext = CryptoBox.Decrypt(envelope, config.Password);
            }
            else if (envelope.Type == "signed")
            {
                var signedEnvelope = JsonSerializer.Deserialize<SignedEnvelope>(payload, MessageJsonOptions);
                if (signedEnvelope is null)
                {
                    return;
                }
                plaintext = CryptoBox.Verify(signedEnvelope, config.Password);
            }
            else
            {
                return;
            }
            var header = JsonSerializer.Deserialize<MessageHeader>(plaintext, MessageJsonOptions);

            switch (header?.Type)
            {
                case "clipboard":
                    OnUi(() => HandleClipboardMessage(plaintext));
                    break;
                case "input":
                    if (header.Kind == "cursor" && !isLocalLayoutViewOpen)
                    {
                        return;
                    }
                    HandleInputMessage(plaintext);
                    break;
                case "tunnel":
                    HandleTunnelMessage(plaintext);
                    break;
                case "file":
                    HandleFileMessage(plaintext);
                    break;
            }
        }
        catch
        {
            return;
        }
    }

    private void HandleClipboardMessage(byte[] plaintext)
    {
        SyncMessage? message;
        try
        {
            message = JsonSerializer.Deserialize<SyncMessage>(plaintext, MessageJsonOptions);
        }
        catch
        {
            return;
        }

        if (message?.Type != "clipboard" || message.Origin == config.DeviceId)
        {
            return;
        }

        var content = ClipboardContent.FromMessage(message);
        if (content is not null && clipboardMonitor.ApplyContent(content))
        {
            AddHistory(content);
            if (content.Kind == "files")
            {
                status = AppText.Text("status.filesReceived");
                RaiseStateChanged();
                NotificationRequested?.Invoke(AppText.Text("app.name"), AppText.Text("status.filesReceivedPasteHint"));
            }
        }
    }

    private void HandleInputMessage(byte[] plaintext)
    {
        InputMessage? message;
        try
        {
            message = JsonSerializer.Deserialize<InputMessage>(plaintext, MessageJsonOptions);
        }
        catch
        {
            return;
        }

        if (message?.Type != "input" || message.Origin == config.DeviceId)
        {
            return;
        }

        if (IsRealtimeInputMessage(message))
        {
            HandleRealtimeInputMessage(message);
            return;
        }

        OnUi(() => HandleInputControlMessage(message));
    }

    private static bool IsRealtimeInputMessage(InputMessage message)
    {
        return message.Kind is "capture" or "mouseMove" or "mouseButton" or "mouseWheel" or "key";
    }

    private void HandleRealtimeInputMessage(InputMessage message)
    {
        lock (inputCoordinatorLock)
        {
            inputCoordinator.Handle(message);
        }
    }

    private void HandleInputControlMessage(InputMessage message)
    {
        if (message.Kind == "cursor")
        {
            if (ShouldHandleCursorMessage(message))
            {
                HandleCursorMessage(message);
            }
            return;
        }

        RememberInputDevice(message);

        if (message.Kind == "autoControlActivity")
        {
            HandleAutoControlActivity(message);
            return;
        }
        if (message.Kind == "config")
        {
            HandleInputConfig(message);
            return;
        }
        if (message.Kind == "layout")
        {
            HandleLayoutMessage(message);
            return;
        }
        if (message.Kind == "layoutForget")
        {
            HandleLayoutForgetMessage(message);
            return;
        }
        if (message.Kind == "layoutWatch")
        {
            HandleLayoutWatchMessage(message);
            return;
        }
        if (message.Kind == "forwards")
        {
            HandleForwardsMessage(message);
            return;
        }
        if (message.Kind == "forwardStatus")
        {
            HandleForwardStatusMessage(message);
            return;
        }

        if (message.Kind == "hello" && config.Mode == SyncMode.Client && message.Role == "server")
        {
            if (!string.IsNullOrEmpty(message.ControlDeviceId) &&
                (config.ControlDeviceId != message.ControlDeviceId ||
                 config.ControlDeviceAuto != (message.ControlDeviceAuto ?? false)))
            {
                config.ControlDeviceId = message.ControlDeviceId;
                config.ControlDeviceAuto = message.ControlDeviceAuto ?? false;
                ConfigStore.Save(config);
                UpdateInputCoordinator();
            }
        }

        lock (inputCoordinatorLock)
        {
            inputCoordinator.Handle(message);
        }
        if (message.Kind == "hello" && config.Mode == SyncMode.Server)
        {
            SendInputHello();
        }
    }

    private bool ShouldHandleCursorMessage(InputMessage message)
    {
        if (message.Cursor is null || !isLocalLayoutViewOpen)
        {
            return false;
        }

        var key = $"{message.Origin}\0{message.Cursor.ScreenId}";
        var now = DateTimeOffset.UtcNow;
        if (lastCursorMessageAt.TryGetValue(key, out var lastSeen) && now - lastSeen < CursorReceiveInterval)
        {
            return false;
        }

        lastCursorMessageAt[key] = now;
        return true;
    }

    private void HandleInputConfig(InputMessage message)
    {
        if (config.Mode == SyncMode.Server)
        {
            if (message.Role != "client")
            {
                return;
            }
            ApplyInputConfig(message);
            SendInputConfig();
            return;
        }

        if (message.Role == "server")
        {
            ApplyInputConfig(message);
        }
    }

    private bool ApplyInputConfig(InputMessage message)
    {
        if (string.IsNullOrEmpty(message.ControlDeviceId))
        {
            return false;
        }
        var controlDeviceAuto = message.ControlDeviceAuto ?? false;
        if (config.ControlDeviceId == message.ControlDeviceId && config.ControlDeviceAuto == controlDeviceAuto)
        {
            return false;
        }
        config.ControlDeviceId = message.ControlDeviceId;
        config.ControlDeviceAuto = controlDeviceAuto;
        ConfigStore.Save(config);
        UpdateInputCoordinator();
        return true;
    }

    private void HandleAutoControlActivity(InputMessage message)
    {
        if (config.Mode != SyncMode.Server)
        {
            return;
        }
        if (message.Role != "client" || !config.InputSharingEnabled ||
            !config.ControlDeviceAuto || !inputDevices.TryGetValue(message.Origin, out var device) ||
            device.InputEnabled != true)
        {
            System.Diagnostics.Trace.WriteLine($"Ignoring Auto-control mouse activity from {message.Origin}.");
            return;
        }
        ElectAutoControlDevice(message.Origin);
    }

    private void HandleLocalPhysicalMouseActivity()
    {
        if (!config.ControlDeviceAuto || !config.InputSharingEnabled || peerCount == 0)
        {
            return;
        }
        if (config.Mode == SyncMode.Server)
        {
            ElectAutoControlDevice(config.DeviceId);
            return;
        }
        if (transport is null)
        {
            return;
        }
        System.Diagnostics.Trace.WriteLine("Requesting Auto control election from local physical mouse input.");
        PublishInput(new InputMessage
        {
            Type = "input",
            Origin = config.DeviceId,
            Kind = "autoControlActivity",
            Role = "client",
            SentAt = DateTimeOffset.UtcNow.ToUnixTimeMilliseconds() / 1000.0
        });
    }

    private void ElectAutoControlDevice(string controlDeviceId)
    {
        if (!config.ControlDeviceAuto || config.ControlDeviceId == controlDeviceId)
        {
            return;
        }
        config.ControlDeviceId = controlDeviceId;
        ConfigStore.Save(config);
        System.Diagnostics.Trace.WriteLine(
            $"Auto control elected {controlDeviceId[..Math.Min(8, controlDeviceId.Length)]} after physical mouse input.");
        UpdateInputCoordinator();
        SendInputConfig();
    }

    private void UpdateInputCoordinator(bool sendHello = false)
    {
        lock (inputCoordinatorLock)
        {
            inputCoordinator.Update(config, config.Mode, peerCount, DeviceEnabledMap(), DeviceDisplayNames());
        }
        UpdatePortForwardCoordinator();
        RaiseStateChanged();
        if (sendHello)
        {
            SendInputHello();
        }
    }

    private void SendInputHello()
    {
        if (transport is null)
        {
            return;
        }
        var deviceName = Environment.MachineName;
        var deviceAddress = NetworkAddress.LocalLanIPv4Address();
        InputMessage hello;
        lock (inputCoordinatorLock)
        {
            hello = inputCoordinator.MakeHello(deviceName, deviceAddress);
        }
        PublishInput(hello);
    }

    private void SendInputConfig()
    {
        if (transport is null)
        {
            return;
        }

        PublishInput(new InputMessage
        {
            Type = "input",
            Origin = config.DeviceId,
            Kind = "config",
            Role = config.Mode == SyncMode.Server ? "server" : "client",
            DeviceName = Environment.MachineName,
            DeviceAddress = NetworkAddress.LocalLanIPv4Address(),
            ControlDeviceId = EffectiveControlDeviceId,
            ControlDeviceAuto = config.ControlDeviceAuto,
            SentAt = DateTimeOffset.UtcNow.ToUnixTimeMilliseconds() / 1000.0
        });
    }

    private void SyncInputConfig()
    {
        pendingInputConfigSync = true;
        SendInputConfig();
        if (transport is not null)
        {
            pendingInputConfigSync = false;
        }
    }

    private void AddHistory(ClipboardContent content)
    {
        var signature = content.Signature;
        history.RemoveAll(item => item.Content.Signature == signature);
        history.Insert(0, new ClipboardHistoryEntry { Content = content });
        if (history.Count > ClipboardLimits.HistoryLimit)
        {
            history.RemoveRange(ClipboardLimits.HistoryLimit, history.Count - ClipboardLimits.HistoryLimit);
        }
        HistoryChanged?.Invoke();
    }

    private void RaiseStateChanged()
    {
        if (!disposed)
        {
            StateChanged?.Invoke();
        }
    }

    private void OnUi(Action action)
    {
        if (disposed)
        {
            return;
        }

        void Run()
        {
            if (disposed)
            {
                return;
            }
            try
            {
                action();
            }
            catch (Exception ex)
            {
                System.Diagnostics.Trace.WriteLine($"UI callback failed: {ex}");
            }
        }

        dispatchToUi(Run);
    }
}
