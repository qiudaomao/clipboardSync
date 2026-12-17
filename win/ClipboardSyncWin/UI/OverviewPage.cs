using System;
using System.Collections.Generic;
using System.Linq;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Controls.Primitives;
using Avalonia.Layout;
using Avalonia.Media;
using Avalonia.Threading;

namespace ClipboardSyncWin.UI;

internal sealed class OverviewPage : UserControl
{
    private sealed record ControlDeviceOption(string? DeviceId, bool IsAuto, string Label)
    {
        public override string ToString() => Label;
    }

    private readonly AppController controller;
    private readonly Action<NavSection> navigateTo;

    private readonly Border statusBadge;
    private readonly TextBlock statusBadgeText;
    private readonly TextBlock modeSubtitle;
    private readonly Button copyLanButton;
    private readonly Button primaryStatusActionButton;
    private readonly Button pauseResumeButton;

    private readonly StackPanel devicesListPanel;
    private readonly TextBlock devicesEmptyText;

    private readonly TextBlock filesSummaryText;
    private readonly WrapPanel sendFileButtonsPanel;

    private readonly ToggleSwitch inputSharingToggle;
    private readonly TextBlock inputStatusText;
    private readonly ComboBox controlDeviceBox;

    private readonly TextBlock sleepStatusText;
    private readonly TextBlock sleepPauseNote;

    private readonly DispatcherTimer clipboardFilePollTimer;
    private bool updatingControls;

    public OverviewPage(AppController controller, Action<NavSection> navigateTo)
    {
        this.controller = controller;
        this.navigateTo = navigateTo;

        // Connection status card
        statusBadgeText = new TextBlock { FontSize = 12, FontWeight = FontWeight.SemiBold };
        statusBadge = new Border
        {
            CornerRadius = new CornerRadius(12),
            Padding = new Thickness(10, 4),
            VerticalAlignment = VerticalAlignment.Center,
            Child = statusBadgeText
        };
        modeSubtitle = UiHelpers.CreateMuted("");
        copyLanButton = UiHelpers.CreateSecondaryButton(AppText.Text("settings.copyAddress"), CopyLanAddress);
        primaryStatusActionButton = UiHelpers.CreatePrimaryButton(AppText.Text("menu.completeSetup"), HandlePrimaryStatusAction);
        pauseResumeButton = UiHelpers.CreateSecondaryButton(AppText.Text("menu.pauseSync"), () => controller.TogglePauseSync());

        var connectionCard = UiHelpers.CreateCard(new StackPanel
        {
            Spacing = 12,
            Children =
            {
                new DockPanel
                {
                    LastChildFill = false,
                    Children =
                    {
                        SetDock(UiHelpers.CreateCardTitle(AppText.Text("overview.connectionCard")), Dock.Left),
                        SetDock(statusBadge, Dock.Right)
                    }
                },
                modeSubtitle,
                new WrapPanel
                {
                    Orientation = Orientation.Horizontal,
                    ItemSpacing = 8,
                    LineSpacing = 8,
                    Children = { primaryStatusActionButton, pauseResumeButton, copyLanButton }
                }
            }
        });

        // Devices card
        devicesListPanel = new StackPanel { Spacing = 8 };
        devicesEmptyText = UiHelpers.CreateMuted(AppText.Text("overview.devicesEmpty"));
        var devicesCard = UiHelpers.CreateCard(new StackPanel
        {
            Spacing = 12,
            Children =
            {
                UiHelpers.CreateCardTitle(AppText.Text("overview.devicesCard")),
                devicesListPanel,
                devicesEmptyText
            }
        });

        // Clipboard file transfer card
        filesSummaryText = UiHelpers.CreateMuted(AppText.Text("overview.filesHint"));
        sendFileButtonsPanel = new WrapPanel { Orientation = Orientation.Horizontal, ItemSpacing = 8, LineSpacing = 8 };
        var filesCard = UiHelpers.CreateCard(new StackPanel
        {
            Spacing = 12,
            Children =
            {
                UiHelpers.CreateCardTitle(AppText.Text("overview.filesCard")),
                filesSummaryText,
                sendFileButtonsPanel
            }
        });

        // Input sharing card
        inputSharingToggle = new ToggleSwitch
        {
            OnContent = AppText.Text("state.enabled"),
            OffContent = AppText.Text("state.disabled")
        };
        inputSharingToggle.IsCheckedChanged += (_, _) =>
        {
            if (!updatingControls)
            {
                controller.SetInputSharingEnabled(inputSharingToggle.IsChecked == true);
            }
        };
        inputStatusText = UiHelpers.CreateMuted("");
        controlDeviceBox = new ComboBox { MinWidth = 260, HorizontalAlignment = HorizontalAlignment.Stretch };
        controlDeviceBox.SelectionChanged += (_, _) =>
        {
            if (updatingControls || controlDeviceBox.SelectedItem is not ControlDeviceOption option)
            {
                return;
            }
            if (option.IsAuto)
            {
                controller.SetAutoControlDevice();
            }
            else if (option.DeviceId is not null)
            {
                controller.SetControlDevice(option.DeviceId);
            }
        };

        var openLayoutBtn = UiHelpers.CreateSecondaryButton(AppText.Text("nav.layout"), () => navigateTo(NavSection.ScreenLayout));
        var inputCard = UiHelpers.CreateCard(new StackPanel
        {
            Spacing = 12,
            Children =
            {
                new DockPanel
                {
                    LastChildFill = false,
                    Children =
                    {
                        SetDock(UiHelpers.CreateCardTitle(AppText.Text("overview.inputCard")), Dock.Left),
                        SetDock(inputSharingToggle, Dock.Right)
                    }
                },
                inputStatusText,
                new StackPanel
                {
                    Spacing = 6,
                    Children =
                    {
                        new TextBlock { Text = AppText.Text("menu.controlDevice"), FontSize = 12.5, FontWeight = FontWeight.Medium },
                        new Grid
                        {
                            ColumnDefinitions = new ColumnDefinitions("*,Auto"),
                            ColumnSpacing = 10,
                            Children =
                            {
                                SetColumn(controlDeviceBox, 0),
                                SetColumn(openLayoutBtn, 1)
                            }
                        }
                    }
                }
            }
        });

        // Sleep prevention summary card
        sleepStatusText = new TextBlock { FontWeight = FontWeight.Medium, TextWrapping = TextWrapping.Wrap };
        sleepPauseNote = UiHelpers.CreateMuted("");
        var manageSleepBtn = UiHelpers.CreateSecondaryButton(AppText.Text("overview.manageSleep"), () => navigateTo(NavSection.SleepPrevention));
        var sleepCard = UiHelpers.CreateCard(new DockPanel
        {
            LastChildFill = true,
            Children =
            {
                SetDock(manageSleepBtn, Dock.Right),
                new StackPanel
                {
                    Spacing = 4,
                    Margin = new Thickness(0, 0, 12, 0),
                    Children =
                    {
                        UiHelpers.CreateCardTitle(AppText.Text("overview.sleepCard")),
                        sleepStatusText,
                        sleepPauseNote
                    }
                }
            }
        });

        Content = new ScrollViewer
        {
            HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled,
            VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
            Content = new StackPanel
            {
                Margin = new Thickness(28, 24, 28, 28),
                Spacing = 16,
                MaxWidth = 860,
                HorizontalAlignment = HorizontalAlignment.Stretch,
                Children =
                {
                    new StackPanel
                    {
                        Spacing = 4,
                        Children =
                        {
                            UiHelpers.CreatePageTitle(AppText.Text("overview.title")),
                            UiHelpers.CreateMuted(AppText.Text("overview.subtitle"))
                        }
                    },
                    connectionCard,
                    devicesCard,
                    filesCard,
                    inputCard,
                    sleepCard
                }
            }
        };

        clipboardFilePollTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(1.2) };
        clipboardFilePollTimer.Tick += (_, _) =>
        {
            if (IsVisible)
            {
                RefreshClipboardFilesSection();
            }
        };
        AttachedToVisualTree += (_, _) => clipboardFilePollTimer.Start();
        DetachedFromVisualTree += (_, _) => clipboardFilePollTimer.Stop();

        Refresh();
    }

    public void Refresh()
    {
        updatingControls = true;
        try
        {
            var cfg = controller.ConfigSnapshot;
            var needsSetup = controller.NeedsSetup;
            var isConnected = controller.PeerCount > 0;
            var isPaused = controller.IsSyncPaused;

            statusBadgeText.Text = controller.Status;
            string bgKey, fgKey;
            if (needsSetup)
            {
                bgKey = "WarningSoftBrush";
                fgKey = "WarningBrush";
            }
            else if (isConnected)
            {
                bgKey = "SuccessSoftBrush";
                fgKey = "SuccessBrush";
            }
            else if (isPaused || !controller.IsTransportActive)
            {
                bgKey = "SubtleSurfaceBrush";
                fgKey = "SecondaryTextBrush";
            }
            else
            {
                bgKey = "AccentSoftBrush";
                fgKey = "AccentBrush";
            }
            statusBadge.Bind(Border.BackgroundProperty, statusBadge.GetResourceObservable(bgKey));
            statusBadgeText.Bind(TextBlock.ForegroundProperty, statusBadgeText.GetResourceObservable(fgKey));

            var modeLabel = cfg.Mode == SyncMode.Server
                ? $"{AppText.Text("settings.server")} · {NetworkAddress.HostAddress()}:{cfg.Port}"
                : $"{AppText.Text("settings.client")} · {(string.IsNullOrWhiteSpace(cfg.Host) ? "—" : $"{cfg.Host}:{cfg.Port}")}";
            modeSubtitle.Text = modeLabel;
            copyLanButton.IsVisible = cfg.Mode == SyncMode.Server;

            if (needsSetup)
            {
                primaryStatusActionButton.IsVisible = true;
                primaryStatusActionButton.Content = AppText.Text("menu.completeSetup");
            }
            else if (!isPaused && !controller.IsTransportActive)
            {
                primaryStatusActionButton.IsVisible = true;
                primaryStatusActionButton.Content = AppText.Text("menu.reconnect");
            }
            else
            {
                primaryStatusActionButton.IsVisible = false;
            }

            pauseResumeButton.IsVisible = !needsSetup;
            pauseResumeButton.Content = AppText.Text(
                isPaused || !controller.IsTransportActive ? "menu.resumeSync" : "menu.pauseSync");

            // Devices
            var devices = controller.GetDevices();
            devicesListPanel.Children.Clear();
            foreach (var device in devices)
            {
                devicesListPanel.Children.Add(BuildDeviceRow(device));
            }
            devicesEmptyText.IsVisible = devices.Count <= 1;

            // Input sharing & Control Device
            inputSharingToggle.IsChecked = cfg.InputSharingEnabled;
            inputStatusText.Text = controller.InputStatus;

            var selectedId = controller.EffectiveControlDeviceId;
            var controlDevices = devices.ToList();
            if (controlDevices.All(d => d.Id != selectedId))
            {
                controlDevices.Add(new DeviceSummary(
                    selectedId,
                    AppText.Text("device.unknown"),
                    null,
                    null,
                    IsLocal: false,
                    InputEnabled: null));
            }
            var electedTitle = controlDevices.FirstOrDefault(d => d.Id == selectedId)?.Title ?? AppText.Text("device.unknown");
            var options = new List<ControlDeviceOption>
            {
                new(null, true, AppText.Format("menu.controlDeviceAuto", electedTitle))
            };
            options.AddRange(controlDevices.Select(d => new ControlDeviceOption(d.Id, false, d.Title)));

            controlDeviceBox.ItemsSource = options;
            var selectedOption = cfg.ControlDeviceAuto
                ? options[0]
                : options.FirstOrDefault(o => !o.IsAuto && o.DeviceId == selectedId) ?? options[0];
            controlDeviceBox.SelectedItem = selectedOption;

            // Sleep prevention summary
            var sleep = controller.GetSleepStatus();
            sleepStatusText.Text = sleep.StatusText;
            sleepPauseNote.IsVisible = sleep.SuspensionReason is not null;
            sleepPauseNote.Text = sleep.SuspensionReason switch
            {
                SleepPreventionSuspensionReason.LowBattery => AppText.Text("menu.preventSystemSleepPausedLowBattery"),
                SleepPreventionSuspensionReason.BatteryStatusUnavailable => AppText.Text("menu.preventSystemSleepPausedBatteryUnavailable"),
                _ => ""
            };

            RefreshClipboardFilesSection();
        }
        finally
        {
            updatingControls = false;
        }
    }

    private void RefreshClipboardFilesSection()
    {
        var fileNames = controller.PeekClipboardFileNames();
        var peers = controller.GetOnlinePeers();
        sendFileButtonsPanel.Children.Clear();

        if (fileNames is null || fileNames.Count == 0)
        {
            filesSummaryText.Text = AppText.Text("overview.filesHint");
            return;
        }

        var summary = fileNames.Count > 1 ? $"{fileNames[0]} +{fileNames.Count - 1}" : fileNames[0];
        filesSummaryText.Text = AppText.Format("overview.filesReady", summary);

        if (peers.Count == 0)
        {
            sendFileButtonsPanel.Children.Add(UiHelpers.CreateBadge(
                AppText.Text("menu.noPeers"),
                "SubtleSurfaceBrush",
                "SecondaryTextBrush"));
            return;
        }

        foreach (var peer in peers)
        {
            var targetId = peer.Id;
            var targetName = peer.BaseTitle;
            sendFileButtonsPanel.Children.Add(
                UiHelpers.CreatePrimaryButton(
                    AppText.Format("overview.sendTo", peer.BaseTitle),
                    () => controller.SendFilesToDevice(targetId, targetName)));
        }
    }

    private Border BuildDeviceRow(DeviceSummary device)
    {
        var badges = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6, VerticalAlignment = VerticalAlignment.Center };
        if (device.IsLocal)
        {
            badges.Children.Add(UiHelpers.CreateBadge(AppText.Text("overview.localBadge"), "AccentSoftBrush", "AccentBrush"));
        }
        else
        {
            badges.Children.Add(UiHelpers.CreateBadge(AppText.Text("overview.onlineBadge"), "SuccessSoftBrush", "SuccessBrush"));
        }
        if (device.InputEnabled is bool enabled)
        {
            badges.Children.Add(UiHelpers.CreateBadge(
                enabled ? AppText.Text("state.enabled") : AppText.Text("state.disabled"),
                enabled ? "SubtleSurfaceBrush" : "WarningSoftBrush",
                enabled ? "SecondaryTextBrush" : "WarningBrush"));
        }

        var row = new Border
        {
            Padding = new Thickness(12, 10),
            Child = new DockPanel
            {
                LastChildFill = true,
                Children =
                {
                    SetDock(badges, Dock.Right),
                    new StackPanel
                    {
                        Spacing = 2,
                        VerticalAlignment = VerticalAlignment.Center,
                        Children =
                        {
                            new TextBlock { Text = device.Name, FontWeight = FontWeight.SemiBold },
                            UiHelpers.CreateMuted(string.IsNullOrWhiteSpace(device.Address) ? "—" : device.Address!)
                        }
                    }
                }
            }
        };
        row.Classes.Add("subtle-card");
        return row;
    }

    private void HandlePrimaryStatusAction()
    {
        if (controller.NeedsSetup)
        {
            navigateTo(NavSection.Settings);
            return;
        }
        controller.Reconnect();
    }

    private void CopyLanAddress()
    {
        try
        {
            System.Windows.Forms.Clipboard.SetText(NetworkAddress.HostAddress());
            copyLanButton.Content = AppText.Text("overview.copied");
            DispatcherTimer.RunOnce(() => copyLanButton.Content = AppText.Text("settings.copyAddress"), TimeSpan.FromSeconds(1.5));
        }
        catch
        {
            // Clipboard may be locked momentarily by another process.
        }
    }

    private static T SetDock<T>(T control, Dock dock) where T : Control
    {
        DockPanel.SetDock(control, dock);
        return control;
    }

    private static T SetColumn<T>(T control, int col) where T : Control
    {
        Grid.SetColumn(control, col);
        return control;
    }
}
