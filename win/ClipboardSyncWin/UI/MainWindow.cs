using System;
using System.Collections.Generic;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Controls.Primitives;
using Avalonia.Controls.Shapes;
using Avalonia.Layout;
using Avalonia.Media;

namespace ClipboardSyncWin.UI;

internal enum NavSection
{
    Overview,
    ClipboardHistory,
    ScreenLayout,
    PortForward,
    SleepPrevention,
    Settings,
    Updates
}

internal sealed class MainWindow : Window
{
    private sealed record NavItemRefs(
        Button Button,
        Border ActivePill,
        Viewbox IconBox,
        Border CountBadge,
        TextBlock CountBadgeText,
        Ellipse StatusDot);

    private readonly AppController controller;
    private readonly Dictionary<NavSection, NavItemRefs> navItems = [];
    private readonly ContentControl pageHost = new();
    private readonly Ellipse sidebarStatusHalo;
    private readonly Ellipse sidebarStatusDot;
    private readonly TextBlock sidebarModeLabel;
    private readonly TextBlock sidebarStatusText;
    private readonly Button sidebarActionButton;

    private readonly OverviewPage overviewPage;
    private readonly ClipboardHistoryPage historyPage;
    private readonly ScreenLayoutPage screenLayoutPage;
    private readonly PortForwardPage portForwardPage;
    private readonly SleepPreventionPage sleepPage;
    private readonly SettingsPage settingsPage;
    private readonly UpdatesPage updatesPage;

    private NavSection activeSection = NavSection.Overview;

    public bool AllowClose { get; set; }

    public MainWindow(AppController controller)
    {
        this.controller = controller;

        Title = AppText.Text("app.name");
        Width = 1040;
        Height = 710;
        MinWidth = 860;
        MinHeight = 580;
        WindowStartupLocation = WindowStartupLocation.CenterScreen;
        if (UiHelpers.LoadWindowIcon() is { } windowIcon)
        {
            Icon = windowIcon;
        }

        overviewPage = new OverviewPage(controller, section => NavigateTo(section));
        historyPage = new ClipboardHistoryPage(controller);
        screenLayoutPage = new ScreenLayoutPage(controller, () => this);
        portForwardPage = new PortForwardPage(controller, () => NavigateTo(NavSection.Overview));
        sleepPage = new SleepPreventionPage(controller);
        settingsPage = new SettingsPage(controller, () => this, () => NavigateTo(NavSection.Overview));
        updatesPage = new UpdatesPage(controller);

        // Brand header
        var versionText = new TextBlock
        {
            Text = $"v{controller.AppVersion}",
            FontSize = 11,
            FontWeight = FontWeight.Medium
        };
        versionText.Bind(TextBlock.ForegroundProperty, versionText.GetResourceObservable("SecondaryTextBrush"));
        var versionChip = new Border
        {
            CornerRadius = new CornerRadius(6),
            Padding = new Thickness(6, 1.5),
            HorizontalAlignment = HorizontalAlignment.Left,
            Child = versionText
        };
        versionChip.Bind(Border.BackgroundProperty, versionChip.GetResourceObservable("NavBadgeBackgroundBrush"));

        var brandChildren = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            Spacing = 11,
            VerticalAlignment = VerticalAlignment.Center
        };
        if (UiHelpers.LoadAssetBitmap("Assets/clipboard-sync-icon-64.png") is { } logoBitmap)
        {
            brandChildren.Children.Add(new Image
            {
                Source = logoBitmap,
                Width = 34,
                Height = 34,
                VerticalAlignment = VerticalAlignment.Center
            });
        }
        brandChildren.Children.Add(new StackPanel
        {
            Spacing = 3,
            VerticalAlignment = VerticalAlignment.Center,
            Children =
            {
                new TextBlock
                {
                    Text = AppText.Text("app.name"),
                    FontSize = 15,
                    FontWeight = FontWeight.SemiBold
                },
                versionChip
            }
        });

        var brandHeader = new Border
        {
            Padding = new Thickness(16, 18, 16, 14),
            Child = brandChildren
        };

        // Primary & Tools navigation stack (top scrollable area)
        // Sleek 24x24 Lucide/Fluent outline icon paths for clean, uniform stroke weight.
        var topNavStack = new StackPanel
        {
            Spacing = 3,
            Margin = new Thickness(10, 4, 10, 8),
            Children =
            {
                CreateNavButton(
                    NavSection.Overview,
                    "nav.overview",
                    "M3 9.5L12 3l9 6.5V20a1 1 0 0 1-1 1h-5.5v-6.5h-5V21H4a1 1 0 0 1-1-1V9.5z"),
                CreateNavButton(
                    NavSection.ClipboardHistory,
                    "nav.history",
                    "M9 5H7a2 2 0 0 0-2 2v12a2 2 0 0 0 2 2h10a2 2 0 0 0 2-2V7a2 2 0 0 0-2-2h-2 M9 5a2 2 0 0 1 2-2h2a2 2 0 0 1 2 2v0a2 2 0 0 1-2 2h-2a2 2 0 0 1-2-2z M9 12h6 M9 16h4"),
                CreateNavButton(
                    NavSection.ScreenLayout,
                    "nav.layout",
                    "M3 5a2 2 0 0 1 2-2h14a2 2 0 0 1 2 2v10a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2V5z M8 21h8 M12 17v4"),
                BuildNavDivider(),
                CreateNavButton(
                    NavSection.PortForward,
                    "nav.portForward",
                    "M7 10l-4 4 4 4 M3 14h14 M17 14l4-4-4-4 M21 10H7"),
                CreateNavButton(
                    NavSection.SleepPrevention,
                    "nav.sleep",
                    "M21 12.79A9 9 0 1 1 11.21 3 7 7 0 0 0 21 12.79z")
            }
        };

        var topNavScroller = new ScrollViewer
        {
            HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled,
            VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
            Content = topNavStack
        };

        // Bottom-pinned System nav items (Settings + Updates & About)
        var bottomNavStack = new StackPanel
        {
            Spacing = 3,
            Margin = new Thickness(10, 6, 10, 10),
            Children =
            {
                BuildNavDivider(topMargin: 0, bottomMargin: 6),
                CreateNavButton(
                    NavSection.Settings,
                    "nav.settings",
                    "M12 15a3 3 0 1 0 0-6 3 3 0 0 0 0 6z M19.4 15a1.65 1.65 0 0 0 .33 1.82l.06.06a2 2 0 1 1-2.83 2.83l-.06-.06a1.65 1.65 0 0 0-1.82-.33 1.65 1.65 0 0 0-1 1.51V21a2 2 0 1 1-4 0v-.09a1.65 1.65 0 0 0-1-1.51 1.65 1.65 0 0 0-1.82.33l-.06.06a2 2 0 1 1-2.83-2.83l.06-.06a1.65 1.65 0 0 0 .33-1.82 1.65 1.65 0 0 0-1.51-1H3a2 2 0 1 1 0-4h.09a1.65 1.65 0 0 0 1.51-1 1.65 1.65 0 0 0-.33-1.82l-.06-.06a2 2 0 1 1 2.83-2.83l.06.06a1.65 1.65 0 0 0 1.82.33h.08a1.65 1.65 0 0 0 1-1.51V3a2 2 0 1 1 4 0v.09a1.65 1.65 0 0 0 1 1.51h.08a1.65 1.65 0 0 0 1.82-.33l.06-.06a2 2 0 1 1 2.83 2.83l-.06.06a1.65 1.65 0 0 0-.33 1.82v.08a1.65 1.65 0 0 0 1.51 1H21a2 2 0 1 1 0 4h-.09a1.65 1.65 0 0 0-1.51 1z"),
                CreateNavButton(
                    NavSection.Updates,
                    "nav.updates",
                    "M12 22a10 10 0 1 0 0-20 10 10 0 0 0 0 20z M12 16v-4 M12 8h.01")
            }
        };

        // Inset status card footer
        sidebarStatusHalo = new Ellipse
        {
            Width = 14,
            Height = 14,
            Opacity = 0.25,
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center
        };
        sidebarStatusDot = new Ellipse
        {
            Width = 8,
            Height = 8,
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center
        };
        var statusDotStack = new Grid
        {
            Width = 14,
            Height = 14,
            VerticalAlignment = VerticalAlignment.Center,
            Children = { sidebarStatusHalo, sidebarStatusDot }
        };

        sidebarModeLabel = new TextBlock
        {
            FontSize = 12.5,
            FontWeight = FontWeight.SemiBold,
            VerticalAlignment = VerticalAlignment.Center,
            TextTrimming = TextTrimming.CharacterEllipsis
        };
        sidebarStatusText = UiHelpers.CreateMuted("", wrap: false);
        sidebarStatusText.FontSize = 11.5;
        sidebarStatusText.TextTrimming = TextTrimming.CharacterEllipsis;

        sidebarActionButton = UiHelpers.CreateSecondaryButton(AppText.Text("menu.pauseSync"), HandleSidebarFooterAction);
        sidebarActionButton.HorizontalAlignment = HorizontalAlignment.Stretch;
        sidebarActionButton.HorizontalContentAlignment = HorizontalAlignment.Center;
        sidebarActionButton.Padding = new Thickness(10, 6);
        sidebarActionButton.FontSize = 12.5;

        var statusCard = new Border
        {
            CornerRadius = new CornerRadius(10),
            BorderThickness = new Thickness(1),
            Padding = new Thickness(12, 11),
            Margin = new Thickness(10, 0, 10, 12),
            Child = new StackPanel
            {
                Spacing = 9,
                Children =
                {
                    new StackPanel
                    {
                        Spacing = 3,
                        Children =
                        {
                            new StackPanel
                            {
                                Orientation = Orientation.Horizontal,
                                Spacing = 7,
                                VerticalAlignment = VerticalAlignment.Center,
                                Children = { statusDotStack, sidebarModeLabel }
                            },
                            sidebarStatusText
                        }
                    },
                    sidebarActionButton
                }
            }
        };
        statusCard.Bind(Border.BackgroundProperty, statusCard.GetResourceObservable("CardBackgroundBrush"));
        statusCard.Bind(Border.BorderBrushProperty, statusCard.GetResourceObservable("CardBorderBrush"));

        var sidebarGrid = new Grid
        {
            RowDefinitions = new RowDefinitions("Auto,*,Auto,Auto"),
            Children =
            {
                SetRow(brandHeader, 0),
                SetRow(topNavScroller, 1),
                SetRow(bottomNavStack, 2),
                SetRow(statusCard, 3)
            }
        };

        var sidebarBorder = new Border
        {
            Width = 244,
            BorderThickness = new Thickness(0, 0, 1, 0),
            Child = sidebarGrid
        };
        sidebarBorder.Bind(Border.BackgroundProperty, sidebarBorder.GetResourceObservable("SidebarBackgroundBrush"));
        sidebarBorder.Bind(Border.BorderBrushProperty, sidebarBorder.GetResourceObservable("DividerBrush"));

        var rootGrid = new Grid
        {
            ColumnDefinitions = new ColumnDefinitions("Auto,*"),
            Children =
            {
                SetCol(sidebarBorder, 0),
                SetCol(pageHost, 1)
            }
        };

        Content = rootGrid;

        // Subscribe to controller events
        controller.StateChanged += HandleControllerStateChanged;
        controller.HistoryChanged += HandleHistoryChanged;
        controller.LayoutChanged += HandleLayoutChanged;
        controller.LocalCursorChanged += HandleLocalCursorChanged;
        controller.RemoteCursorChanged += HandleRemoteCursorChanged;
        controller.PortForwardRulesChanged += HandlePortForwardRulesChanged;
        controller.PortForwardStatusesChanged += HandlePortForwardStatusesChanged;

        // Hide to tray on close unless explicitly quitting
        Closing += (_, e) =>
        {
            if (!AllowClose)
            {
                e.Cancel = true;
                Hide();
                UpdateLayoutWatchState();
            }
        };
        Closed += (_, _) =>
        {
            controller.SetLayoutViewActive(false);
            controller.StateChanged -= HandleControllerStateChanged;
            controller.HistoryChanged -= HandleHistoryChanged;
            controller.LayoutChanged -= HandleLayoutChanged;
            controller.LocalCursorChanged -= HandleLocalCursorChanged;
            controller.RemoteCursorChanged -= HandleRemoteCursorChanged;
            controller.PortForwardRulesChanged -= HandlePortForwardRulesChanged;
            controller.PortForwardStatusesChanged -= HandlePortForwardStatusesChanged;
            historyPage.DisposeResources();
        };
        PropertyChanged += (_, e) =>
        {
            if (e.Property == IsVisibleProperty)
            {
                UpdateLayoutWatchState();
            }
        };

        RefreshSidebar();
    }

    public void NavigateTo(NavSection section, bool firstRunSetup = false)
    {
        activeSection = section;
        foreach (var (nav, refs) in navItems)
        {
            var isActive = nav == section;
            refs.Button.Classes.Set("active", isActive);
            refs.ActivePill.Opacity = isActive ? 1.0 : 0.0;
            if (refs.IconBox.Child is Avalonia.Controls.Shapes.Path iconPath)
            {
                iconPath.Bind(
                    Shape.StrokeProperty,
                    iconPath.GetResourceObservable(isActive ? "AccentBrush" : "SecondaryTextBrush"));
            }
        }

        pageHost.Content = section switch
        {
            NavSection.Overview => overviewPage,
            NavSection.ClipboardHistory => historyPage,
            NavSection.ScreenLayout => screenLayoutPage,
            NavSection.PortForward => portForwardPage,
            NavSection.SleepPrevention => sleepPage,
            NavSection.Settings => settingsPage,
            NavSection.Updates => updatesPage,
            _ => overviewPage
        };

        switch (section)
        {
            case NavSection.Overview:
                overviewPage.Refresh();
                break;
            case NavSection.ClipboardHistory:
                historyPage.Refresh();
                break;
            case NavSection.ScreenLayout:
                screenLayoutPage.RefreshLayout();
                break;
            case NavSection.PortForward:
                portForwardPage.HandleStatusesOrPresenceChanged();
                break;
            case NavSection.SleepPrevention:
                sleepPage.Refresh();
                break;
            case NavSection.Settings:
                settingsPage.LoadFromController(firstRunSetup);
                break;
            case NavSection.Updates:
                updatesPage.EnsureLoaded();
                break;
        }

        UpdateLayoutWatchState();
    }

    private void UpdateLayoutWatchState()
    {
        controller.SetLayoutViewActive(IsVisible && activeSection == NavSection.ScreenLayout);
    }

    private void HandleControllerStateChanged()
    {
        RefreshSidebar();
        overviewPage.Refresh();
        sleepPage.Refresh();
        settingsPage.RefreshAppToggles();
    }

    private void HandleHistoryChanged()
    {
        RefreshSidebarBadges();
        historyPage.Refresh();
    }

    private void HandleLayoutChanged() => screenLayoutPage.RefreshLayout();
    private void HandleLocalCursorChanged(string? screenId, double? x, double? y) => screenLayoutPage.SetLocalCursor(screenId, x, y);
    private void HandleRemoteCursorChanged(string deviceId, string screenId, double x, double y) => screenLayoutPage.UpdateRemoteCursor(deviceId, screenId, x, y);
    private void HandlePortForwardRulesChanged() => portForwardPage.HandleRemoteRulesChanged();
    private void HandlePortForwardStatusesChanged() => portForwardPage.HandleStatusesOrPresenceChanged();

    private void HandleSidebarFooterAction()
    {
        if (controller.NeedsSetup)
        {
            NavigateTo(NavSection.Settings, firstRunSetup: true);
            return;
        }
        controller.TogglePauseSync();
    }

    private void RefreshSidebar()
    {
        var cfg = controller.ConfigSnapshot;
        sidebarModeLabel.Text = cfg.Mode == SyncMode.Server
            ? AppText.Text("settings.server")
            : AppText.Text("settings.client");

        sidebarStatusText.Text = controller.Status;
        ToolTip.SetTip(sidebarStatusText, controller.Status);

        string dotKey;
        if (controller.NeedsSetup)
        {
            dotKey = "WarningBrush";
        }
        else if (controller.PeerCount > 0)
        {
            dotKey = "SuccessBrush";
        }
        else if (controller.IsSyncPaused || !controller.IsTransportActive)
        {
            dotKey = "SecondaryTextBrush";
        }
        else
        {
            dotKey = "AccentBrush";
        }
        sidebarStatusDot.Bind(Shape.FillProperty, sidebarStatusDot.GetResourceObservable(dotKey));
        sidebarStatusHalo.Bind(Shape.FillProperty, sidebarStatusHalo.GetResourceObservable(dotKey));

        if (controller.NeedsSetup)
        {
            sidebarActionButton.Content = AppText.Text("menu.completeSetup");
        }
        else
        {
            sidebarActionButton.Content = AppText.Text(
                controller.IsSyncPaused || !controller.IsTransportActive ? "menu.resumeSync" : "menu.pauseSync");
        }

        RefreshSidebarBadges();
    }

    private void RefreshSidebarBadges()
    {
        // Overview: show green peer count when peers are connected
        if (navItems.TryGetValue(NavSection.Overview, out var overviewRefs))
        {
            var hasPeers = controller.PeerCount > 0;
            overviewRefs.CountBadge.IsVisible = hasPeers;
            overviewRefs.CountBadgeText.Text = controller.PeerCount.ToString();
            overviewRefs.CountBadge.Bind(
                Border.BackgroundProperty,
                overviewRefs.CountBadge.GetResourceObservable(hasPeers ? "SuccessSoftBrush" : "NavBadgeBackgroundBrush"));
            overviewRefs.CountBadgeText.Bind(
                TextBlock.ForegroundProperty,
                overviewRefs.CountBadgeText.GetResourceObservable(hasPeers ? "SuccessBrush" : "SecondaryTextBrush"));
        }

        // Clipboard: show subtle count badge when history has items
        if (navItems.TryGetValue(NavSection.ClipboardHistory, out var historyRefs))
        {
            var count = controller.History.Count;
            historyRefs.CountBadge.IsVisible = count > 0;
            historyRefs.CountBadgeText.Text = count.ToString();
        }

        // Prevent Sleep: show subtle accent dot when sleep prevention is active
        if (navItems.TryGetValue(NavSection.SleepPrevention, out var sleepRefs))
        {
            var sleep = controller.GetSleepStatus();
            var active = sleep.Selection != SleepPreventionDuration.Disabled;
            sleepRefs.StatusDot.IsVisible = active;
            sleepRefs.StatusDot.Bind(
                Shape.FillProperty,
                sleepRefs.StatusDot.GetResourceObservable(
                    sleep.SuspensionReason is not null ? "WarningBrush" : "AccentBrush"));
        }

        // Settings: show amber attention dot when setup is incomplete
        if (navItems.TryGetValue(NavSection.Settings, out var settingsRefs))
        {
            settingsRefs.StatusDot.IsVisible = controller.NeedsSetup;
            settingsRefs.StatusDot.Bind(
                Shape.FillProperty,
                settingsRefs.StatusDot.GetResourceObservable("WarningBrush"));
        }
    }

    private Button CreateNavButton(NavSection section, string textKey, string iconPathData)
    {
        var activePill = new Border
        {
            Width = 3,
            Height = 16,
            CornerRadius = new CornerRadius(2),
            Opacity = 0,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(0, 0, 7, 0)
        };
        activePill.Bind(Border.BackgroundProperty, activePill.GetResourceObservable("AccentBrush"));

        var iconBox = UiHelpers.CreateOutlineIcon(iconPathData, size: 16, strokeThickness: 1.85);
        var label = new TextBlock
        {
            Text = AppText.Text(textKey),
            VerticalAlignment = VerticalAlignment.Center,
            TextTrimming = TextTrimming.CharacterEllipsis
        };

        var countText = new TextBlock
        {
            FontSize = 11,
            FontWeight = FontWeight.SemiBold,
            VerticalAlignment = VerticalAlignment.Center
        };
        countText.Bind(TextBlock.ForegroundProperty, countText.GetResourceObservable("SecondaryTextBrush"));

        var countBadge = new Border
        {
            IsVisible = false,
            CornerRadius = new CornerRadius(9),
            Padding = new Thickness(7, 1.5),
            VerticalAlignment = VerticalAlignment.Center,
            Child = countText
        };
        countBadge.Bind(Border.BackgroundProperty, countBadge.GetResourceObservable("NavBadgeBackgroundBrush"));

        var statusDot = new Ellipse
        {
            IsVisible = false,
            Width = 7,
            Height = 7,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(4, 0, 2, 0)
        };

        var rowGrid = new Grid
        {
            ColumnDefinitions = new ColumnDefinitions("Auto,Auto,*,Auto"),
            Children =
            {
                SetCol(activePill, 0),
                SetCol(new Border { Margin = new Thickness(0, 0, 10, 0), Child = iconBox }, 1),
                SetCol(label, 2),
                SetCol(new StackPanel
                {
                    Orientation = Orientation.Horizontal,
                    Spacing = 4,
                    VerticalAlignment = VerticalAlignment.Center,
                    Children = { countBadge, statusDot }
                }, 3)
            }
        };

        var button = new Button { Content = rowGrid };
        button.Classes.Add("nav-item");
        button.Click += (_, _) => NavigateTo(section);
        navItems[section] = new NavItemRefs(button, activePill, iconBox, countBadge, countText, statusDot);
        return button;
    }

    private static Border BuildNavDivider(double topMargin = 6, double bottomMargin = 6)
    {
        var line = new Border
        {
            Height = 1,
            Margin = new Thickness(10, topMargin, 10, bottomMargin)
        };
        line.Bind(Border.BackgroundProperty, line.GetResourceObservable("DividerBrush"));
        return line;
    }

    private static T SetRow<T>(T control, int row) where T : Control
    {
        Grid.SetRow(control, row);
        return control;
    }

    private static T SetCol<T>(T control, int col) where T : Control
    {
        Grid.SetColumn(control, col);
        return control;
    }
}
