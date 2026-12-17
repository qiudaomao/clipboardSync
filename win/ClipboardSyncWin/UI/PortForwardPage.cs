using System;
using System.Collections.Generic;
using System.Linq;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Controls.Primitives;
using Avalonia.Controls.Shapes;
using Avalonia.Layout;
using Avalonia.Media;
using Avalonia.Threading;

namespace ClipboardSyncWin.UI;

internal sealed class PortForwardPage : Grid
{
    private readonly AppController controller;
    private readonly Action navigateOnSave;
    private readonly List<RuleRow> rows = [];
    private List<PortForwardDeviceOption> devices = [];
    private Dictionary<string, PortForwardRuleStatus> statuses = [];
    private string deviceSignature = "";
    private bool hasDraftChanges;

    private readonly Border conflictBanner;
    private readonly Border validationBanner;
    private readonly TextBlock validationText;
    private readonly StackPanel rowsPanel;
    private readonly Border emptyCard;
    private readonly TextBlock appliedLabel;

    public PortForwardPage(AppController controller, Action navigateOnSave)
    {
        this.controller = controller;
        this.navigateOnSave = navigateOnSave;

        Margin = new Thickness(28, 24, 28, 24);
        RowDefinitions = new RowDefinitions("Auto,Auto,Auto,*,Auto");
        RowSpacing = 12;

        var header = new StackPanel
        {
            Spacing = 4,
            Children =
            {
                UiHelpers.CreatePageTitle(AppText.Text("forward.title")),
                UiHelpers.CreateMuted(AppText.Text("forward.subtitle"))
            }
        };
        Grid.SetRow(header, 0);

        // Remote conflict banner (shown instead of silently discarding a local draft)
        var reloadRemoteBtn = UiHelpers.CreateSecondaryButton(AppText.Text("forward.reloadRemote"), ForceReloadFromStore);
        conflictBanner = new Border
        {
            IsVisible = false,
            CornerRadius = new CornerRadius(8),
            Padding = new Thickness(12, 10),
            BorderThickness = new Thickness(1),
            Child = new DockPanel
            {
                LastChildFill = true,
                Children =
                {
                    SetDock(reloadRemoteBtn, Dock.Right),
                    new TextBlock
                    {
                        Text = AppText.Text("forward.remoteConflict"),
                        TextWrapping = TextWrapping.Wrap,
                        VerticalAlignment = VerticalAlignment.Center,
                        Margin = new Thickness(0, 0, 12, 0)
                    }
                }
            }
        };
        conflictBanner.Bind(Border.BackgroundProperty, conflictBanner.GetResourceObservable("WarningSoftBrush"));
        conflictBanner.Bind(Border.BorderBrushProperty, conflictBanner.GetResourceObservable("WarningBrush"));
        Grid.SetRow(conflictBanner, 1);

        // Validation error banner
        validationText = new TextBlock { TextWrapping = TextWrapping.Wrap };
        validationBanner = new Border
        {
            IsVisible = false,
            CornerRadius = new CornerRadius(8),
            Padding = new Thickness(12, 10),
            BorderThickness = new Thickness(1),
            Child = validationText
        };
        validationBanner.Bind(Border.BackgroundProperty, validationBanner.GetResourceObservable("DangerSoftBrush"));
        validationBanner.Bind(Border.BorderBrushProperty, validationBanner.GetResourceObservable("DangerBrush"));
        validationText.Bind(TextBlock.ForegroundProperty, validationText.GetResourceObservable("DangerBrush"));
        Grid.SetRow(validationBanner, 2);

        rowsPanel = new StackPanel { Spacing = 10 };
        emptyCard = UiHelpers.CreateCard(new TextBlock
        {
            Text = AppText.Text("forward.empty"),
            HorizontalAlignment = HorizontalAlignment.Center,
            Margin = new Thickness(0, 20, 0, 20)
        });
        emptyCard.Classes.Add("muted");

        var scroller = new ScrollViewer
        {
            Content = new StackPanel
            {
                Spacing = 10,
                Children = { rowsPanel, emptyCard }
            }
        };
        Grid.SetRow(scroller, 3);

        var addButton = UiHelpers.CreateSecondaryButton(AppText.Text("forward.add"), AddRule);
        appliedLabel = UiHelpers.CreateMuted("", wrap: false);
        appliedLabel.VerticalAlignment = VerticalAlignment.Center;
        var applyButton = UiHelpers.CreateSecondaryButton(AppText.Text("forward.apply"), Apply);
        var saveButton = UiHelpers.CreatePrimaryButton(AppText.Text("settings.save"), Save);

        var footer = new DockPanel
        {
            LastChildFill = false,
            Children =
            {
                SetDock(addButton, Dock.Left),
                SetDock(new StackPanel
                {
                    Orientation = Orientation.Horizontal,
                    Spacing = 10,
                    VerticalAlignment = VerticalAlignment.Center,
                    Children = { appliedLabel, applyButton, saveButton }
                }, Dock.Right)
            }
        };
        Grid.SetRow(footer, 4);

        Children.Add(header);
        Children.Add(conflictBanner);
        Children.Add(validationBanner);
        Children.Add(scroller);
        Children.Add(footer);

        ForceReloadFromStore();
    }

    public void HandleStatusesOrPresenceChanged()
    {
        var nextOptions = controller.GetPortForwardDeviceOptions();
        var nextSignature = ComputeDeviceSignature(nextOptions);
        var nextStatuses = controller.GetPortForwardDisplayStatuses();

        if (nextSignature != deviceSignature)
        {
            if (hasDraftChanges)
            {
                statuses = nextStatuses;
                ApplyStatusesToRows();
                return;
            }
            RebuildRows(controller.GetPortForwardRules(), nextOptions, nextStatuses);
        }
        else
        {
            statuses = nextStatuses;
            ApplyStatusesToRows();
        }
    }

    public void HandleRemoteRulesChanged()
    {
        if (hasDraftChanges)
        {
            conflictBanner.IsVisible = true;
            return;
        }
        ForceReloadFromStore();
    }

    private void ForceReloadFromStore()
    {
        hasDraftChanges = false;
        conflictBanner.IsVisible = false;
        validationBanner.IsVisible = false;
        appliedLabel.Text = "";
        RebuildRows(
            controller.GetPortForwardRules(),
            controller.GetPortForwardDeviceOptions(),
            controller.GetPortForwardDisplayStatuses());
    }

    private void RebuildRows(
        List<PortForwardRule> rules,
        List<PortForwardDeviceOption> deviceOptions,
        Dictionary<string, PortForwardRuleStatus> nextStatuses)
    {
        devices = deviceOptions;
        deviceSignature = ComputeDeviceSignature(deviceOptions);
        statuses = nextStatuses;

        rows.Clear();
        rowsPanel.Children.Clear();
        foreach (var rule in rules)
        {
            AddRow(rule);
        }
        UpdateEmptyState();
    }

    private void AddRule()
    {
        var localId = devices.FirstOrDefault()?.Id ?? "";
        var peerId = devices.Skip(1).FirstOrDefault()?.Id ?? localId;
        AddRow(new PortForwardRule
        {
            Id = Guid.NewGuid().ToString(),
            InDeviceId = localId,
            InPort = 0,
            OutDeviceId = peerId,
            OutPort = 0,
            OutHost = "127.0.0.1",
            Note = "",
            Enabled = true
        });
        MarkDraftChanged();
        UpdateEmptyState();
    }

    private void AddRow(PortForwardRule rule)
    {
        var row = new RuleRow(rule, devices);
        row.Removed += () =>
        {
            rows.Remove(row);
            rowsPanel.Children.Remove(row.Root);
            MarkDraftChanged();
            UpdateEmptyState();
        };
        row.DraftChanged += MarkDraftChanged;
        row.ApplyStatus(statuses.TryGetValue(rule.Id, out var st) ? st : null);
        rows.Add(row);
        rowsPanel.Children.Add(row.Root);
    }

    private void MarkDraftChanged()
    {
        hasDraftChanges = true;
        validationBanner.IsVisible = false;
        appliedLabel.Text = AppText.Text("forward.unsavedChanges");
    }

    private void UpdateEmptyState()
    {
        emptyCard.IsVisible = rows.Count == 0;
    }

    private void ApplyStatusesToRows()
    {
        foreach (var row in rows)
        {
            row.ApplyStatus(statuses.TryGetValue(row.RuleId, out var st) ? st : null);
        }
    }

    private void Apply()
    {
        if (TryCommitRules())
        {
            appliedLabel.Text = AppText.Text("forward.applied");
            DispatcherTimer.RunOnce(() =>
            {
                if (!hasDraftChanges)
                {
                    appliedLabel.Text = "";
                }
            }, TimeSpan.FromSeconds(2.5));
        }
    }

    private void Save()
    {
        if (TryCommitRules())
        {
            navigateOnSave();
        }
    }

    private bool TryCommitRules()
    {
        validationBanner.IsVisible = false;
        var result = new List<PortForwardRule>();
        var listenKeys = new HashSet<string>();

        foreach (var row in rows)
        {
            var rule = row.CurrentRule();
            if (rule is null)
            {
                ShowValidationError(AppText.Text("forward.validationPort"));
                return false;
            }
            if (rule.InDeviceId == rule.OutDeviceId && rule.InPort == rule.OutPort)
            {
                ShowValidationError(AppText.Text("forward.validationSame"));
                return false;
            }
            if (!listenKeys.Add($"{rule.InDeviceId}#{rule.InPort}"))
            {
                ShowValidationError(AppText.Text("forward.validationDuplicate"));
                return false;
            }
            result.Add(rule);
        }

        hasDraftChanges = false;
        conflictBanner.IsVisible = false;
        controller.ApplyPortForwardRules(result);
        return true;
    }

    private void ShowValidationError(string message)
    {
        validationText.Text = message;
        validationBanner.IsVisible = true;
    }

    private static string ComputeDeviceSignature(List<PortForwardDeviceOption> options) =>
        string.Join("|", options.Select(o => $"{o.Id}:{o.Title}"));

    private static T SetDock<T>(T control, Dock dock) where T : Control
    {
        DockPanel.SetDock(control, dock);
        return control;
    }

    private sealed class RuleRow
    {
        public event Action? Removed;
        public event Action? DraftChanged;

        public string RuleId { get; }
        public Border Root { get; }

        private readonly Ellipse statusDot;
        private readonly TextBlock statusText;
        private readonly ToggleButton enabledToggle;
        private readonly ComboBox inDeviceBox;
        private readonly TextBox inPortBox;
        private readonly CheckBox lanBox;
        private readonly ComboBox outDeviceBox;
        private readonly TextBox outHostBox;
        private readonly TextBox outPortBox;
        private readonly TextBox noteBox;

        public RuleRow(PortForwardRule rule, List<PortForwardDeviceOption> devices)
        {
            RuleId = rule.Id;

            statusDot = new Ellipse
            {
                Width = 10,
                Height = 10,
                Fill = Brushes.Gray,
                VerticalAlignment = VerticalAlignment.Center
            };
            statusText = UiHelpers.CreateMuted("", wrap: true);

            enabledToggle = new ToggleButton
            {
                IsChecked = rule.Enabled,
                MinWidth = 48,
                HorizontalContentAlignment = HorizontalAlignment.Center,
                VerticalAlignment = VerticalAlignment.Center
            };
            ToolTip.SetTip(enabledToggle, AppText.Text("forward.enabledTooltip"));
            UpdateToggleLabel();
            enabledToggle.IsCheckedChanged += (_, _) =>
            {
                UpdateToggleLabel();
                DraftChanged?.Invoke();
            };

            inDeviceBox = BuildDeviceCombo(devices, rule.InDeviceId);
            inPortBox = new TextBox
            {
                Text = rule.InPort > 0 ? rule.InPort.ToString() : "",
                Watermark = "Port",
                Width = 76
            };
            lanBox = new CheckBox
            {
                Content = AppText.Text("forward.lan"),
                IsChecked = rule.InAllowLan,
                VerticalAlignment = VerticalAlignment.Center
            };
            ToolTip.SetTip(lanBox, AppText.Text("forward.lanTooltip"));

            outDeviceBox = BuildDeviceCombo(devices, rule.OutDeviceId);
            outHostBox = new TextBox
            {
                Text = rule.OutHost,
                Watermark = "127.0.0.1",
                Width = 120
            };
            ToolTip.SetTip(outHostBox, AppText.Text("forward.hostTooltip"));
            outPortBox = new TextBox
            {
                Text = rule.OutPort > 0 ? rule.OutPort.ToString() : "",
                Watermark = "Port",
                Width = 76
            };
            noteBox = new TextBox
            {
                Text = rule.Note,
                Watermark = AppText.Text("forward.notePlaceholder"),
                MinWidth = 140,
                HorizontalAlignment = HorizontalAlignment.Stretch
            };

            var removeBtn = UiHelpers.CreateSecondaryButton("✕", () => Removed?.Invoke());
            removeBtn.Padding = new Thickness(9, 5);
            removeBtn.VerticalAlignment = VerticalAlignment.Center;

            // Top line: [dot] [On/Off]  In: [Device] : [Port] [LAN]   ->   Out: [Device] [Host] : [Port]   [X]
            var inGroup = new StackPanel
            {
                Orientation = Orientation.Horizontal,
                Spacing = 6,
                Children =
                {
                    new TextBlock { Text = AppText.Text("forward.in"), VerticalAlignment = VerticalAlignment.Center, FontSize = 12, FontWeight = FontWeight.SemiBold },
                    inDeviceBox,
                    inPortBox,
                    lanBox
                }
            };

            var outGroup = new StackPanel
            {
                Orientation = Orientation.Horizontal,
                Spacing = 6,
                Children =
                {
                    new TextBlock { Text = "→", VerticalAlignment = VerticalAlignment.Center, FontWeight = FontWeight.Bold, Margin = new Thickness(2, 0) },
                    new TextBlock { Text = AppText.Text("forward.out"), VerticalAlignment = VerticalAlignment.Center, FontSize = 12, FontWeight = FontWeight.SemiBold },
                    outDeviceBox,
                    outHostBox,
                    outPortBox
                }
            };

            var controlsWrap = new WrapPanel
            {
                Orientation = Orientation.Horizontal,
                ItemSpacing = 8,
                LineSpacing = 8,
                Children = { inGroup, outGroup }
            };

            var headerLine = new DockPanel
            {
                LastChildFill = true,
                Children =
                {
                    SetDock(new StackPanel
                    {
                        Orientation = Orientation.Horizontal,
                        Spacing = 8,
                        Margin = new Thickness(0, 0, 10, 0),
                        VerticalAlignment = VerticalAlignment.Center,
                        Children = { statusDot, enabledToggle }
                    }, Dock.Left),
                    SetDock(removeBtn, Dock.Right),
                    controlsWrap
                }
            };

            var bottomLine = new Grid
            {
                ColumnDefinitions = new ColumnDefinitions("*,Auto"),
                ColumnSpacing = 12,
                Children =
                {
                    SetCol(statusText, 0),
                    SetCol(noteBox, 1)
                }
            };
            noteBox.Width = 220;

            Root = UiHelpers.CreateCard(new StackPanel
            {
                Spacing = 10,
                Children = { headerLine, bottomLine }
            }, padding: 14);

            inDeviceBox.SelectionChanged += (_, _) => DraftChanged?.Invoke();
            inPortBox.TextChanged += (_, _) => DraftChanged?.Invoke();
            lanBox.IsCheckedChanged += (_, _) => DraftChanged?.Invoke();
            outDeviceBox.SelectionChanged += (_, _) => DraftChanged?.Invoke();
            outHostBox.TextChanged += (_, _) => DraftChanged?.Invoke();
            outPortBox.TextChanged += (_, _) => DraftChanged?.Invoke();
            noteBox.TextChanged += (_, _) => DraftChanged?.Invoke();
        }

        public void ApplyStatus(PortForwardRuleStatus? status)
        {
            if (status is not { } value)
            {
                statusDot.Fill = Brushes.Gray;
                ToolTip.SetTip(statusDot, null);
                statusText.Text = "";
                return;
            }
            statusDot.Fill = value.Light switch
            {
                PortForwardStatusLight.Green => new SolidColorBrush(Color.FromRgb(34, 197, 94)),
                PortForwardStatusLight.Red => new SolidColorBrush(Color.FromRgb(239, 68, 68)),
                _ => Brushes.Gray
            };
            ToolTip.SetTip(statusDot, value.Tooltip);
            statusText.Text = value.Tooltip;
        }

        public PortForwardRule? CurrentRule()
        {
            if (!int.TryParse(inPortBox.Text?.Trim(), out var inPort) || inPort is < 1 or > 65_535)
            {
                return null;
            }
            if (!int.TryParse(outPortBox.Text?.Trim(), out var outPort) || outPort is < 1 or > 65_535)
            {
                return null;
            }
            var host = outHostBox.Text?.Trim() ?? "";
            return new PortForwardRule
            {
                Id = RuleId,
                InDeviceId = (inDeviceBox.SelectedItem as DeviceChoice)?.Option.Id ?? "",
                InPort = inPort,
                InAllowLan = lanBox.IsChecked == true,
                OutDeviceId = (outDeviceBox.SelectedItem as DeviceChoice)?.Option.Id ?? "",
                OutHost = string.IsNullOrEmpty(host) ? "127.0.0.1" : host,
                OutPort = outPort,
                Note = noteBox.Text?.Trim() ?? "",
                Enabled = enabledToggle.IsChecked == true
            };
        }

        private void UpdateToggleLabel()
        {
            enabledToggle.Content = AppText.Text(enabledToggle.IsChecked == true ? "forward.toggleOn" : "forward.toggleOff");
        }

        private static ComboBox BuildDeviceCombo(List<PortForwardDeviceOption> devices, string selectedId)
        {
            var items = devices.Select(d => new DeviceChoice(d)).ToList();
            var combo = new ComboBox
            {
                Width = 175,
                ItemsSource = items
            };
            var match = items.FirstOrDefault(i => i.Option.Id == selectedId) ?? items.FirstOrDefault();
            combo.SelectedItem = match;
            return combo;
        }

        private sealed record DeviceChoice(PortForwardDeviceOption Option)
        {
            public override string ToString() => Option.Title;
        }

        private static T SetCol<T>(T control, int col) where T : Control
        {
            Grid.SetColumn(control, col);
            return control;
        }
    }
}
