using System;
using System.Collections.Generic;
using System.Linq;
using System.Runtime.InteropServices;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Controls.Primitives;
using Avalonia.Controls.Shapes;
using Avalonia.Input;
using Avalonia.Layout;
using Avalonia.Media;
using Avalonia.Threading;

namespace ClipboardSyncWin.UI;

/// <summary>
/// Modern Fluent Windows 11-style floating tray menu window rendered in Avalonia, replacing the
/// legacy WinForms ContextMenuStrip. Automatically adapts to Light/Dark mode, positions cleanly
/// within the active monitor's working area, and dismisses on click-outside or Escape.
/// </summary>
internal sealed class TrayPopupWindow : Window
{
    [DllImport("user32.dll")]
    private static extern bool SetForegroundWindow(IntPtr hWnd);

    private readonly AppController controller;
    private readonly Action openWindow;
    private readonly Action openSettings;
    private readonly Action exitRequested;

    private readonly Ellipse statusDot;
    private readonly TextBlock statusLine;
    private readonly Border statusPill;
    private readonly TextBlock statusPillText;
    private readonly Button statusActionButton;
    private readonly StackPanel sendFilesContainer;
    private readonly ToggleSwitch inputSharingToggle;
    private readonly TextBlock inputStatusLabel;
    private readonly StackPanel controlDeviceContainer;
    private readonly Button pauseResumeButton;
    private readonly TextBlock pauseResumeLabel;
    private readonly Border cardBorder;

    private DateTime lastHiddenAtUtc = DateTime.MinValue;
    private bool updatingControls;
    private bool allowClose;

    public TrayPopupWindow(
        AppController controller,
        Action openWindow,
        Action openSettings,
        Action exitRequested)
    {
        this.controller = controller;
        this.openWindow = openWindow;
        this.openSettings = openSettings;
        this.exitRequested = exitRequested;

        Width = 316;
        SizeToContent = SizeToContent.Height;
        CanResize = false;
        ShowInTaskbar = false;
        Topmost = true;
        SystemDecorations = SystemDecorations.None;
        Background = Brushes.Transparent;
        TransparencyLevelHint = [WindowTransparencyLevel.Transparent];

        // Header: App Icon + Title + compact live status pill
        statusDot = new Ellipse
        {
            Width = 7,
            Height = 7,
            VerticalAlignment = VerticalAlignment.Center
        };
        statusPillText = new TextBlock
        {
            FontSize = 11,
            FontWeight = FontWeight.SemiBold,
            VerticalAlignment = VerticalAlignment.Center
        };
        statusPill = new Border
        {
            CornerRadius = new CornerRadius(10),
            Padding = new Thickness(7, 2.5),
            VerticalAlignment = VerticalAlignment.Center,
            Child = new StackPanel
            {
                Orientation = Orientation.Horizontal,
                Spacing = 5,
                Children = { statusDot, statusPillText }
            }
        };

        var titleStack = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            Spacing = 8,
            VerticalAlignment = VerticalAlignment.Center
        };
        if (UiHelpers.LoadAssetBitmap("Assets/clipboard-sync-icon-64.png") is { } iconBmp)
        {
            titleStack.Children.Add(new Image
            {
                Source = iconBmp,
                Width = 20,
                Height = 20,
                VerticalAlignment = VerticalAlignment.Center
            });
        }
        titleStack.Children.Add(new TextBlock
        {
            Text = AppText.Text("app.name"),
            FontSize = 13.5,
            FontWeight = FontWeight.SemiBold,
            VerticalAlignment = VerticalAlignment.Center
        });

        statusLine = UiHelpers.CreateMuted("", wrap: true);
        statusLine.FontSize = 11.5;

        statusActionButton = UiHelpers.CreatePrimaryButton(AppText.Text("menu.completeSetup"), () =>
        {
            Dismiss();
            if (controller.NeedsSetup)
            {
                openSettings();
            }
            else
            {
                controller.Reconnect();
            }
        });
        statusActionButton.HorizontalAlignment = HorizontalAlignment.Stretch;
        statusActionButton.HorizontalContentAlignment = HorizontalAlignment.Center;
        statusActionButton.Padding = new Thickness(10, 6);
        statusActionButton.FontSize = 12.5;
        statusActionButton.Margin = new Thickness(0, 4, 0, 0);

        var headerSection = new StackPanel
        {
            Spacing = 5,
            Margin = new Thickness(6, 4, 6, 4),
            Children =
            {
                new DockPanel
                {
                    LastChildFill = true,
                    Children =
                    {
                        SetDock(statusPill, Dock.Right),
                        titleStack
                    }
                },
                statusLine,
                statusActionButton
            }
        };

        // Open main window button
        var openButton = CreateMenuButton(
            AppText.Text("tray.openWindow"),
            "M4 5a2 2 0 0 1 2-2h12a2 2 0 0 1 2 2v14a2 2 0 0 1-2 2H6a2 2 0 0 1-2-2V5z M4 9h16",
            bold: true,
            onClick: () =>
            {
                Dismiss();
                openWindow();
            });

        // Dynamic clipboard files section
        sendFilesContainer = new StackPanel { Spacing = 2 };

        // Input Sharing toggle + live status + Control Device selector
        inputSharingToggle = new ToggleSwitch
        {
            OnContent = "",
            OffContent = "",
            MinWidth = 0,
            VerticalAlignment = VerticalAlignment.Center
        };
        inputSharingToggle.IsCheckedChanged += (_, _) =>
        {
            if (!updatingControls)
            {
                controller.SetInputSharingEnabled(inputSharingToggle.IsChecked == true);
                RefreshContent();
            }
        };

        inputStatusLabel = UiHelpers.CreateMuted("", wrap: true);
        inputStatusLabel.FontSize = 11;

        var inputHeaderRow = new DockPanel
        {
            LastChildFill = true,
            Margin = new Thickness(8, 2, 4, 0),
            Children =
            {
                SetDock(inputSharingToggle, Dock.Right),
                new StackPanel
                {
                    Spacing = 2,
                    VerticalAlignment = VerticalAlignment.Center,
                    Margin = new Thickness(0, 0, 8, 0),
                    Children =
                    {
                        new TextBlock
                        {
                            Text = AppText.Text("menu.enableInputSharing"),
                            FontSize = 13,
                            FontWeight = FontWeight.Medium
                        },
                        inputStatusLabel
                    }
                }
            }
        };

        controlDeviceContainer = new StackPanel { Spacing = 2 };

        // Pause / Resume Sync button
        pauseResumeLabel = new TextBlock
        {
            Text = AppText.Text("menu.pauseSync"),
            VerticalAlignment = VerticalAlignment.Center
        };
        pauseResumeButton = CreateCustomMenuButton(
            "M10 4H6v16h4V4z M18 4h-4v16h4V4z",
            pauseResumeLabel,
            onClick: () =>
            {
                Dismiss();
                controller.TogglePauseSync();
            });

        // Exit button
        var exitButton = CreateMenuButton(
            AppText.Text("menu.exit"),
            "M9 21H5a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2h4 M16 17l5-5-5-5 M21 12H9",
            bold: false,
            danger: true,
            onClick: () =>
            {
                Dismiss();
                exitRequested();
            });

        var menuBody = new StackPanel
        {
            Spacing = 3,
            Children =
            {
                headerSection,
                BuildDivider(),
                openButton,
                BuildDivider(),
                sendFilesContainer,
                BuildDivider(),
                inputHeaderRow,
                controlDeviceContainer,
                BuildDivider(),
                pauseResumeButton,
                BuildDivider(),
                exitButton
            }
        };

        var scrollHost = new ScrollViewer
        {
            MaxHeight = 580,
            HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled,
            VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
            Content = menuBody
        };

        cardBorder = new Border
        {
            CornerRadius = new CornerRadius(12),
            BorderThickness = new Thickness(1),
            Padding = new Thickness(8),
            Margin = new Thickness(10),
            BoxShadow = new BoxShadows(new BoxShadow
            {
                OffsetX = 0,
                OffsetY = 6,
                Blur = 20,
                Spread = 0,
                Color = Color.FromArgb(62, 0, 0, 0)
            }),
            Child = scrollHost
        };
        cardBorder.Bind(Border.BackgroundProperty, cardBorder.GetResourceObservable("CardBackgroundBrush"));
        cardBorder.Bind(Border.BorderBrushProperty, cardBorder.GetResourceObservable("CardBorderBrush"));

        Content = cardBorder;

        Deactivated += (_, _) => Dismiss();
        KeyDown += (_, e) =>
        {
            if (e.Key == Key.Escape)
            {
                Dismiss();
                e.Handled = true;
            }
        };
        Closing += (_, e) =>
        {
            if (!allowClose)
            {
                e.Cancel = true;
                Dismiss();
            }
        };
    }

    public void ToggleAtCursor(int cursorPixelX, int cursorPixelY)
    {
        if (IsVisible)
        {
            Dismiss();
            return;
        }
        // Prevent immediate reopen when the click that dismissed the menu was on the tray icon itself.
        if ((DateTime.UtcNow - lastHiddenAtUtc).TotalMilliseconds < 180)
        {
            return;
        }

        RefreshContent();

        // Position off-screen briefly or pre-measure, then place cleanly anchored to cursor inside working area.
        var cursorPoint = new PixelPoint(cursorPixelX, cursorPixelY);
        var screen = Screens.ScreenFromPoint(cursorPoint) ?? Screens.Primary;
        var scaling = screen?.Scaling ?? 1.0;

        Measure(new Size(Width, double.PositiveInfinity));
        var desiredHeight = Math.Max(160, DesiredSize.Height);
        var pixelWidth = (int)Math.Ceiling(Width * scaling);
        var pixelHeight = (int)Math.Ceiling(desiredHeight * scaling);

        var workArea = screen?.WorkingArea ?? new PixelRect(0, 0, 1920, 1080);

        // Anchor horizontally near cursor, vertically just above cursor (or below if taskbar is at top).
        var targetX = cursorPixelX - pixelWidth / 2;
        var targetY = cursorPixelY - pixelHeight + (int)(6 * scaling);
        if (targetY < workArea.Y)
        {
            targetY = cursorPixelY + (int)(6 * scaling);
        }

        var clampedX = Math.Clamp(targetX, workArea.X, Math.Max(workArea.X, workArea.Right - pixelWidth));
        var clampedY = Math.Clamp(targetY, workArea.Y, Math.Max(workArea.Y, workArea.Bottom - pixelHeight));

        Position = new PixelPoint(clampedX, clampedY);
        Show();
        Activate();

        // Ensure Windows gives foreground activation so clicking outside reliably fires Deactivated.
        if (TryGetPlatformHandle() is { Handle: var hwnd } && hwnd != IntPtr.Zero)
        {
            SetForegroundWindow(hwnd);
        }

        // Re-clamp once final layout height is measured on first show.
        Dispatcher.UIThread.Post(() =>
        {
            if (!IsVisible || screen is null)
            {
                return;
            }
            var actualH = (int)Math.Ceiling(Bounds.Height * screen.Scaling);
            var actualW = (int)Math.Ceiling(Bounds.Width * screen.Scaling);
            if (actualH <= 0 || actualW <= 0)
            {
                return;
            }
            var adjustedY = cursorPixelY - actualH + (int)(6 * screen.Scaling);
            if (adjustedY < workArea.Y)
            {
                adjustedY = cursorPixelY + (int)(6 * screen.Scaling);
            }
            Position = new PixelPoint(
                Math.Clamp(cursorPixelX - actualW / 2, workArea.X, Math.Max(workArea.X, workArea.Right - actualW)),
                Math.Clamp(adjustedY, workArea.Y, Math.Max(workArea.Y, workArea.Bottom - actualH)));
        }, DispatcherPriority.Loaded);
    }

    public void Dismiss()
    {
        if (!IsVisible)
        {
            return;
        }
        lastHiddenAtUtc = DateTime.UtcNow;
        Hide();
    }

    public void ForceClose()
    {
        allowClose = true;
        Close();
    }

    private void RefreshContent()
    {
        updatingControls = true;
        try
        {
            var cfg = controller.ConfigSnapshot;
            var needsSetup = controller.NeedsSetup;
            var isConnected = controller.PeerCount > 0;
            var isPaused = controller.IsSyncPaused;

            statusLine.Text = controller.Status;

            string bgKey, fgKey, pillLabel;
            if (needsSetup)
            {
                bgKey = "WarningSoftBrush";
                fgKey = "WarningBrush";
                pillLabel = AppText.Text("nav.settings");
            }
            else if (isConnected)
            {
                bgKey = "SuccessSoftBrush";
                fgKey = "SuccessBrush";
                pillLabel = $"{controller.PeerCount} {AppText.Text("overview.onlineBadge")}";
            }
            else if (isPaused || !controller.IsTransportActive)
            {
                bgKey = "SubtleSurfaceBrush";
                fgKey = "SecondaryTextBrush";
                pillLabel = AppText.Text("status.syncPaused");
            }
            else
            {
                bgKey = "AccentSoftBrush";
                fgKey = "AccentBrush";
                pillLabel = cfg.Mode == SyncMode.Server
                    ? AppText.Text("settings.server")
                    : AppText.Text("settings.client");
            }

            statusPill.Bind(Border.BackgroundProperty, statusPill.GetResourceObservable(bgKey));
            statusDot.Bind(Shape.FillProperty, statusDot.GetResourceObservable(fgKey));
            statusPillText.Bind(TextBlock.ForegroundProperty, statusPillText.GetResourceObservable(fgKey));
            statusPillText.Text = pillLabel;

            statusActionButton.IsVisible = !isPaused && (needsSetup || !controller.IsTransportActive);
            statusActionButton.Content = AppText.Text(needsSetup ? "menu.completeSetup" : "menu.reconnect");

            inputSharingToggle.IsChecked = cfg.InputSharingEnabled;
            inputStatusLabel.Text = controller.InputStatus;

            pauseResumeButton.IsVisible = !needsSetup;
            pauseResumeLabel.Text = AppText.Text(
                isPaused || !controller.IsTransportActive ? "menu.resumeSync" : "menu.pauseSync");

            RefreshSendFilesSection();
            RefreshControlDeviceSection(cfg);
        }
        finally
        {
            updatingControls = false;
        }
    }

    private void RefreshControlDeviceSection(AppConfig cfg)
    {
        controlDeviceContainer.Children.Clear();

        var sectionHeader = UiHelpers.CreateMuted(AppText.Text("menu.controlDevice"), wrap: false);
        sectionHeader.FontSize = 11.5;
        sectionHeader.FontWeight = FontWeight.SemiBold;
        sectionHeader.Margin = new Thickness(10, 4, 10, 2);
        controlDeviceContainer.Children.Add(sectionHeader);

        var selectedId = controller.EffectiveControlDeviceId;
        var devices = controller.GetDevices().ToList();
        if (devices.All(d => d.Id != selectedId))
        {
            devices.Add(new DeviceSummary(
                selectedId,
                AppText.Text("device.unknown"),
                null,
                null,
                IsLocal: false,
                InputEnabled: null));
        }

        var selectedTitle = devices.FirstOrDefault(d => d.Id == selectedId)?.Title ?? AppText.Text("device.unknown");
        var autoTitle = AppText.Format("menu.controlDeviceAuto", selectedTitle);

        controlDeviceContainer.Children.Add(CreateSelectableRow(
            autoTitle,
            isSelected: cfg.ControlDeviceAuto,
            onClick: () =>
            {
                controller.SetAutoControlDevice();
                Dismiss();
            }));

        foreach (var device in devices)
        {
            var deviceId = device.Id;
            controlDeviceContainer.Children.Add(CreateSelectableRow(
                device.Title,
                isSelected: !cfg.ControlDeviceAuto && device.Id == selectedId,
                onClick: () =>
                {
                    controller.SetControlDevice(deviceId);
                    Dismiss();
                }));
        }
    }

    private static Button CreateSelectableRow(string text, bool isSelected, Action onClick)
    {
        var checkBox = new Border
        {
            Width = 16,
            Height = 16,
            Margin = new Thickness(0, 0, 8, 0),
            VerticalAlignment = VerticalAlignment.Center
        };
        if (isSelected)
        {
            var checkIcon = UiHelpers.CreateOutlineIcon("M20 6L9 17l-5-5", size: 14, strokeThickness: 2.2);
            if (checkIcon.Child is Avalonia.Controls.Shapes.Path path)
            {
                path.Bind(Shape.StrokeProperty, path.GetResourceObservable("AccentBrush"));
            }
            checkBox.Child = checkIcon;
        }

        var label = new TextBlock
        {
            Text = text,
            FontSize = 12.5,
            FontWeight = isSelected ? FontWeight.SemiBold : FontWeight.Normal,
            VerticalAlignment = VerticalAlignment.Center,
            TextTrimming = TextTrimming.CharacterEllipsis
        };
        if (isSelected)
        {
            label.Bind(TextBlock.ForegroundProperty, label.GetResourceObservable("AccentBrush"));
        }
        ToolTip.SetTip(label, text);

        var button = new Button
        {
            Padding = new Thickness(10, 6),
            Content = new Grid
            {
                ColumnDefinitions = new ColumnDefinitions("Auto,*"),
                Children =
                {
                    SetCol(checkBox, 0),
                    SetCol(label, 1)
                }
            }
        };
        button.Classes.Add("tray-item");
        button.Click += (_, _) => onClick();
        return button;
    }

    private void RefreshSendFilesSection()
    {
        sendFilesContainer.Children.Clear();

        var fileNames = controller.PeekClipboardFileNames();
        if (fileNames is null || fileNames.Count == 0)
        {
            var disabledBtn = CreateMenuButton(
                AppText.Text("menu.sendFilesNoFile"),
                "M14 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V8z M14 2v6h6 M12 18v-6 M9 15l3-3 3 3",
                bold: false,
                onClick: () => { });
            disabledBtn.IsEnabled = false;
            sendFilesContainer.Children.Add(disabledBtn);
            return;
        }

        var summary = fileNames.Count > 1
            ? $"{fileNames[0]} +{fileNames.Count - 1}"
            : fileNames[0];

        var fileHeader = new TextBlock
        {
            Text = AppText.Format("menu.sendFilesWithName", summary),
            FontSize = 11.5,
            FontWeight = FontWeight.SemiBold,
            TextTrimming = TextTrimming.CharacterEllipsis,
            Margin = new Thickness(10, 4, 10, 2)
        };
        fileHeader.Bind(TextBlock.ForegroundProperty, fileHeader.GetResourceObservable("AccentBrush"));
        sendFilesContainer.Children.Add(fileHeader);

        var peers = controller.GetOnlinePeers();
        if (peers.Count == 0)
        {
            var noPeers = UiHelpers.CreateMuted(AppText.Text("menu.noPeers"), wrap: false);
            noPeers.Margin = new Thickness(10, 2, 10, 4);
            sendFilesContainer.Children.Add(noPeers);
            return;
        }

        foreach (var peer in peers)
        {
            var targetId = peer.Id;
            var targetName = peer.BaseTitle;
            sendFilesContainer.Children.Add(CreateMenuButton(
                AppText.Format("overview.sendTo", targetName),
                "M22 2L11 13 M22 2l-7 20-4-9-9-4 20-7z",
                bold: false,
                onClick: () =>
                {
                    Dismiss();
                    controller.SendFilesToDevice(targetId, targetName);
                }));
        }
    }

    private static Button CreateMenuButton(
        string text,
        string iconPathData,
        bool bold,
        Action onClick,
        bool danger = false)
    {
        var label = new TextBlock
        {
            Text = text,
            FontWeight = bold ? FontWeight.SemiBold : FontWeight.Normal,
            VerticalAlignment = VerticalAlignment.Center,
            TextTrimming = TextTrimming.CharacterEllipsis
        };
        return CreateCustomMenuButton(iconPathData, label, onClick, danger);
    }

    private static Button CreateCustomMenuButton(
        string iconPathData,
        Control label,
        Action onClick,
        bool danger = false)
    {
        var icon = UiHelpers.CreateOutlineIcon(iconPathData, size: 15, strokeThickness: 1.8);
        var grid = new Grid
        {
            ColumnDefinitions = new ColumnDefinitions("Auto,*"),
            Children =
            {
                SetCol(new Border { Margin = new Thickness(0, 0, 10, 0), Child = icon }, 0),
                SetCol(label, 1)
            }
        };

        var button = new Button { Content = grid };
        button.Classes.Add("tray-item");
        if (danger)
        {
            button.Classes.Add("danger");
        }
        button.Click += (_, _) => onClick();
        return button;
    }

    private static Border BuildDivider()
    {
        var line = new Border
        {
            Height = 1,
            Margin = new Thickness(6, 3)
        };
        line.Bind(Border.BackgroundProperty, line.GetResourceObservable("DividerBrush"));
        return line;
    }

    private static T SetDock<T>(T control, Dock dock) where T : Control
    {
        DockPanel.SetDock(control, dock);
        return control;
    }

    private static T SetCol<T>(T control, int col) where T : Control
    {
        Grid.SetColumn(control, col);
        return control;
    }
}
