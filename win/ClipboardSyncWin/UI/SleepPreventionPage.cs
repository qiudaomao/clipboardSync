using System;
using System.Collections.Generic;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Controls.Primitives;
using Avalonia.Layout;
using Avalonia.Media;
using Avalonia.Threading;

namespace ClipboardSyncWin.UI;

internal sealed class SleepPreventionPage : UserControl
{
    private readonly AppController controller;
    private readonly TextBlock statusHeadline;
    private readonly Border suspensionBanner;
    private readonly TextBlock suspensionText;
    private readonly Dictionary<SleepPreventionDuration, Button> durationButtons = [];
    private readonly ToggleSwitch lowBatteryToggle;
    private readonly Border emptyPlanHintBanner;
    private readonly TimePlanGridControl timePlanGrid = new();
    private readonly TextBlock selectedHoursLabel;
    private readonly TextBlock savedLabel;
    private bool updatingControls;

    public SleepPreventionPage(AppController controller)
    {
        this.controller = controller;

        statusHeadline = new TextBlock
        {
            FontSize = 15,
            FontWeight = FontWeight.SemiBold,
            TextWrapping = TextWrapping.Wrap
        };

        suspensionText = new TextBlock { TextWrapping = TextWrapping.Wrap, FontSize = 12.5 };
        suspensionBanner = new Border
        {
            IsVisible = false,
            CornerRadius = new CornerRadius(8),
            Padding = new Thickness(12, 8),
            BorderThickness = new Thickness(1),
            Child = suspensionText
        };
        suspensionBanner.Bind(Border.BackgroundProperty, suspensionBanner.GetResourceObservable("WarningSoftBrush"));
        suspensionBanner.Bind(Border.BorderBrushProperty, suspensionBanner.GetResourceObservable("WarningBrush"));
        suspensionText.Bind(TextBlock.ForegroundProperty, suspensionText.GetResourceObservable("WarningBrush"));

        var chipsPanel = new WrapPanel
        {
            Orientation = Orientation.Horizontal,
            ItemSpacing = 8,
            LineSpacing = 8
        };
        foreach (var duration in Enum.GetValues<SleepPreventionDuration>())
        {
            var captured = duration;
            var chip = new Button { Content = AppText.Text(duration.TitleKey()) };
            chip.Classes.Add("chip");
            chip.Click += (_, _) =>
            {
                var emptyTimePlan = controller.SetSleepPrevention(captured);
                Refresh();
                if (emptyTimePlan && emptyPlanHintBanner is not null)
                {
                    emptyPlanHintBanner.IsVisible = true;
                }
            };
            durationButtons[duration] = chip;
            chipsPanel.Children.Add(chip);
        }

        lowBatteryToggle = new ToggleSwitch
        {
            OnContent = AppText.Text("state.enabled"),
            OffContent = AppText.Text("state.disabled")
        };
        lowBatteryToggle.IsCheckedChanged += (_, _) =>
        {
            if (!updatingControls)
            {
                controller.SetLowBatterySleepGuard(lowBatteryToggle.IsChecked == true);
            }
        };

        var lowBatteryRow = new DockPanel
        {
            LastChildFill = true,
            Children =
            {
                SetDock(lowBatteryToggle, Dock.Right),
                new TextBlock
                {
                    Text = AppText.Text("sleep.disableBelow20OnBattery"),
                    VerticalAlignment = VerticalAlignment.Center,
                    TextWrapping = TextWrapping.Wrap,
                    Margin = new Thickness(0, 0, 12, 0)
                }
            }
        };

        var controlsCard = UiHelpers.CreateCard(new StackPanel
        {
            Spacing = 14,
            Children =
            {
                statusHeadline,
                suspensionBanner,
                new TextBlock { Text = AppText.Text("sleep.modeLabel"), FontSize = 12.5, FontWeight = FontWeight.Medium },
                chipsPanel,
                new Separator(),
                lowBatteryRow
            }
        });

        // Weekly Time Plan card
        emptyPlanHintBanner = new Border
        {
            IsVisible = false,
            CornerRadius = new CornerRadius(8),
            Padding = new Thickness(12, 8),
            BorderThickness = new Thickness(1),
            Child = new TextBlock
            {
                Text = AppText.Text("sleep.emptyPlanHint"),
                TextWrapping = TextWrapping.Wrap
            }
        };
        emptyPlanHintBanner.Bind(Border.BackgroundProperty, emptyPlanHintBanner.GetResourceObservable("AccentSoftBrush"));
        emptyPlanHintBanner.Bind(Border.BorderBrushProperty, emptyPlanHintBanner.GetResourceObservable("AccentBrush"));

        selectedHoursLabel = UiHelpers.CreateMuted("", wrap: false);
        savedLabel = UiHelpers.CreateMuted("", wrap: false);

        timePlanGrid.PlanChanged += plan =>
        {
            controller.ApplySleepTimePlan(plan);
            selectedHoursLabel.Text = AppText.Format("timeplan.selectedHours", plan.PreventedHourCount);
            emptyPlanHintBanner.IsVisible = false;
            savedLabel.Text = AppText.Text("timeplan.saved");
            DispatcherTimer.RunOnce(() => savedLabel.Text = "", TimeSpan.FromSeconds(2));
        };

        var legend = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            Spacing = 16,
            Children =
            {
                BuildLegendSwatch(new SolidColorBrush(TimePlanGridControl.PreventColor), AppText.Text("timeplan.legendPrevent")),
                BuildLegendSwatch(UiHelpers.DynamicBrush("CardBorderBrush"), AppText.Text("timeplan.legendAllow"))
            }
        };

        var presets = new WrapPanel
        {
            Orientation = Orientation.Horizontal,
            ItemSpacing = 8,
            LineSpacing = 8,
            Children =
            {
                UiHelpers.CreateSecondaryButton(AppText.Text("timeplan.workHours"), () => timePlanGrid.ApplyWorkHours()),
                UiHelpers.CreateSecondaryButton(AppText.Text("timeplan.selectAll"), () => timePlanGrid.FillAll(true)),
                UiHelpers.CreateSecondaryButton(AppText.Text("timeplan.clearAll"), () => timePlanGrid.FillAll(false))
            }
        };

        var timePlanCard = UiHelpers.CreateCard(new StackPanel
        {
            Spacing = 12,
            Children =
            {
                new DockPanel
                {
                    LastChildFill = false,
                    Children =
                    {
                        SetDock(UiHelpers.CreateCardTitle(AppText.Text("timeplan.title")), Dock.Left),
                        SetDock(selectedHoursLabel, Dock.Right)
                    }
                },
                UiHelpers.CreateMuted(AppText.Text("timeplan.subtitle")),
                emptyPlanHintBanner,
                timePlanGrid,
                new DockPanel
                {
                    LastChildFill = false,
                    Children =
                    {
                        SetDock(legend, Dock.Left),
                        SetDock(savedLabel, Dock.Right)
                    }
                },
                presets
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
                Children =
                {
                    new StackPanel
                    {
                        Spacing = 4,
                        Children =
                        {
                            UiHelpers.CreatePageTitle(AppText.Text("menu.preventSystemSleep")),
                            UiHelpers.CreateMuted(AppText.Text("sleep.subtitle"))
                        }
                    },
                    controlsCard,
                    timePlanCard
                }
            }
        };

        Refresh();
    }

    public void Refresh()
    {
        updatingControls = true;
        try
        {
            var snap = controller.GetSleepStatus();
            statusHeadline.Text = snap.StatusText;

            suspensionBanner.IsVisible = snap.SuspensionReason is not null;
            suspensionText.Text = snap.SuspensionReason switch
            {
                SleepPreventionSuspensionReason.LowBattery => AppText.Text("menu.preventSystemSleepPausedLowBattery"),
                SleepPreventionSuspensionReason.BatteryStatusUnavailable => AppText.Text("menu.preventSystemSleepPausedBatteryUnavailable"),
                _ => ""
            };

            foreach (var (duration, button) in durationButtons)
            {
                button.Classes.Set("selected", snap.Selection == duration);
            }

            lowBatteryToggle.IsChecked = snap.LowBatteryGuardEnabled;
            timePlanGrid.Plan = snap.TimePlan;
            selectedHoursLabel.Text = AppText.Format("timeplan.selectedHours", snap.TimePlan.PreventedHourCount);
            if (!snap.TimePlan.IsEmpty || snap.Selection != SleepPreventionDuration.TimePlan)
            {
                emptyPlanHintBanner.IsVisible = false;
            }
        }
        finally
        {
            updatingControls = false;
        }
    }

    private static StackPanel BuildLegendSwatch(IBrush brush, string label)
    {
        return new StackPanel
        {
            Orientation = Orientation.Horizontal,
            Spacing = 6,
            VerticalAlignment = VerticalAlignment.Center,
            Children =
            {
                new Border
                {
                    Width = 14,
                    Height = 14,
                    CornerRadius = new CornerRadius(3),
                    Background = brush,
                    VerticalAlignment = VerticalAlignment.Center
                },
                UiHelpers.CreateMuted(label, wrap: false)
            }
        };
    }

    private static T SetDock<T>(T control, Dock dock) where T : Control
    {
        DockPanel.SetDock(control, dock);
        return control;
    }
}
