using System;
using System.Collections.Generic;
using System.Linq;
using System.Threading.Tasks;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Controls.Primitives;
using Avalonia.Layout;
using Avalonia.Media;
using Avalonia.Threading;

namespace ClipboardSyncWin.UI;

internal sealed class SettingsPage : UserControl
{
    private sealed record ModifierChoice(KeyboardModifier Value)
    {
        public override string ToString() => AppText.ModifierTitle(Value);
    }

    private readonly AppController controller;
    private readonly Func<Window> ownerProvider;
    private readonly Action onSaved;

    private readonly Border firstRunBanner;
    private readonly Border validationBanner;
    private readonly TextBlock validationText;

    private readonly ComboBox modeBox;
    private readonly TextBox hostBox;
    private readonly TextBlock hostHint;
    private readonly Button copyHostButton;
    private readonly NumericUpDown portBox;
    private readonly TextBox passwordBox;
    private readonly Button togglePasswordButton;
    private readonly Button copyPasswordButton;
    private readonly CheckBox encryptTransportBox;

    private readonly CheckBox inputSharingBox;
    private readonly CheckBox reverseScrollBox;
    private readonly ComboBox shiftModifierBox;
    private readonly ComboBox controlModifierBox;
    private readonly ComboBox altModifierBox;
    private readonly ComboBox metaModifierBox;

    private readonly ToggleSwitch launchAtLoginToggle;
    private readonly ToggleSwitch keyEventHudToggle;

    private readonly TextBlock savedLabel;

    private AppConfig loadedConfig = new();
    private string clientHostDraft = "";
    private bool updatingControls;
    private bool passwordRevealed;

    public SettingsPage(AppController controller, Func<Window> ownerProvider, Action onSaved)
    {
        this.controller = controller;
        this.ownerProvider = ownerProvider;
        this.onSaved = onSaved;

        firstRunBanner = new Border
        {
            IsVisible = false,
            CornerRadius = new CornerRadius(10),
            Padding = new Thickness(16, 14),
            BorderThickness = new Thickness(1),
            Child = new StackPanel
            {
                Spacing = 4,
                Children =
                {
                    new TextBlock { Text = AppText.Text("settings.firstRunHeader"), FontSize = 15, FontWeight = FontWeight.SemiBold },
                    UiHelpers.CreateMuted(AppText.Text("settings.firstRunSubtitle"))
                }
            }
        };
        firstRunBanner.Bind(Border.BackgroundProperty, firstRunBanner.GetResourceObservable("AccentSoftBrush"));
        firstRunBanner.Bind(Border.BorderBrushProperty, firstRunBanner.GetResourceObservable("AccentBrush"));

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

        // Mode: Server shown first, then Child Device (AGENTS.md invariant).
        modeBox = new ComboBox
        {
            HorizontalAlignment = HorizontalAlignment.Stretch,
            ItemsSource = new[] { AppText.Text("settings.server"), AppText.Text("settings.client") }
        };
        modeBox.SelectionChanged += (_, _) =>
        {
            if (!updatingControls)
            {
                UpdateModeState();
            }
        };

        hostBox = new TextBox { HorizontalAlignment = HorizontalAlignment.Stretch };
        hostHint = UiHelpers.CreateMuted("");
        copyHostButton = UiHelpers.CreateSecondaryButton(AppText.Text("settings.copyAddress"), () =>
            CopyText(hostBox.Text ?? "", copyHostButton!, "settings.copyAddress"));

        portBox = new NumericUpDown
        {
            Minimum = 1,
            Maximum = 65_535,
            Increment = 1,
            FormatString = "0",
            HorizontalAlignment = HorizontalAlignment.Left,
            Width = 150
        };

        passwordBox = new TextBox
        {
            PasswordChar = '•',
            HorizontalAlignment = HorizontalAlignment.Stretch
        };
        togglePasswordButton = UiHelpers.CreateSecondaryButton(AppText.Text("settings.showPassword"), TogglePasswordVisibility);
        copyPasswordButton = UiHelpers.CreateSecondaryButton(AppText.Text("settings.copyPassword"), () =>
            CopyText(passwordBox.Text ?? "", copyPasswordButton!, "settings.copyPassword"));

        encryptTransportBox = new CheckBox
        {
            Content = AppText.Text("settings.encryptTransport")
        };

        var connectionCard = UiHelpers.CreateCard(new StackPanel
        {
            Spacing = 14,
            Children =
            {
                UiHelpers.CreateCardTitle(AppText.Text("settings.sectionConnection")),
                BuildFormRow(AppText.Text("settings.mode"), modeBox),
                BuildFormRow(AppText.Text("settings.host"), new StackPanel
                {
                    Spacing = 6,
                    Children =
                    {
                        new Grid
                        {
                            ColumnDefinitions = new ColumnDefinitions("*,Auto"),
                            ColumnSpacing = 8,
                            Children =
                            {
                                SetCol(hostBox, 0),
                                SetCol(copyHostButton, 1)
                            }
                        },
                        hostHint
                    }
                }),
                BuildFormRow(AppText.Text("settings.port"), portBox),
                BuildFormRow(AppText.Text("settings.password"), new Grid
                {
                    ColumnDefinitions = new ColumnDefinitions("*,Auto,Auto"),
                    ColumnSpacing = 8,
                    Children =
                    {
                        SetCol(passwordBox, 0),
                        SetCol(togglePasswordButton, 1),
                        SetCol(copyPasswordButton, 2)
                    }
                }),
                BuildFormRow(AppText.Text("settings.encryption"), encryptTransportBox)
            }
        });

        // Input sharing card
        inputSharingBox = new CheckBox { Content = AppText.Text("settings.enableInputSharing") };
        inputSharingBox.IsCheckedChanged += (_, _) => UpdateInputSharingEnabledState();

        reverseScrollBox = new CheckBox { Content = AppText.Text("settings.reverseVerticalScroll") };

        shiftModifierBox = BuildModifierCombo();
        controlModifierBox = BuildModifierCombo();
        altModifierBox = BuildModifierCombo();
        metaModifierBox = BuildModifierCombo();

        var modifierGrid = new Grid
        {
            ColumnDefinitions = new ColumnDefinitions("100,*,24,100,*"),
            RowDefinitions = new RowDefinitions("Auto,Auto"),
            RowSpacing = 10,
            ColumnSpacing = 10,
            Children =
            {
                SetCell(new TextBlock { Text = AppText.Text("settings.mapShift"), VerticalAlignment = VerticalAlignment.Center }, 0, 0),
                SetCell(shiftModifierBox, 0, 1),
                SetCell(new TextBlock { Text = AppText.Text("settings.mapControl"), VerticalAlignment = VerticalAlignment.Center }, 0, 3),
                SetCell(controlModifierBox, 0, 4),
                SetCell(new TextBlock { Text = AppText.Text("settings.mapAlt"), VerticalAlignment = VerticalAlignment.Center }, 1, 0),
                SetCell(altModifierBox, 1, 1),
                SetCell(new TextBlock { Text = AppText.Text("settings.mapMeta"), VerticalAlignment = VerticalAlignment.Center }, 1, 3),
                SetCell(metaModifierBox, 1, 4)
            }
        };

        var inputCard = UiHelpers.CreateCard(new StackPanel
        {
            Spacing = 14,
            Children =
            {
                UiHelpers.CreateCardTitle(AppText.Text("settings.sectionInput")),
                BuildFormRow(AppText.Text("settings.input"), inputSharingBox),
                BuildFormRow(AppText.Text("settings.scroll"), reverseScrollBox),
                BuildFormRow(AppText.Text("settings.modifierKeys"), modifierGrid)
            }
        });

        // Application preferences card
        launchAtLoginToggle = new ToggleSwitch
        {
            OnContent = AppText.Text("state.enabled"),
            OffContent = AppText.Text("state.disabled")
        };
        launchAtLoginToggle.IsCheckedChanged += (_, _) =>
        {
            if (!updatingControls)
            {
                controller.SetLaunchAtLogin(launchAtLoginToggle.IsChecked == true);
            }
        };

        keyEventHudToggle = new ToggleSwitch
        {
            OnContent = AppText.Text("state.enabled"),
            OffContent = AppText.Text("state.disabled")
        };
        keyEventHudToggle.IsCheckedChanged += (_, _) =>
        {
            if (!updatingControls)
            {
                controller.SetKeyEventHudVisible(keyEventHudToggle.IsChecked == true);
            }
        };

        var generalCard = UiHelpers.CreateCard(new StackPanel
        {
            Spacing = 12,
            Children =
            {
                UiHelpers.CreateCardTitle(AppText.Text("settings.sectionGeneral")),
                new DockPanel
                {
                    LastChildFill = true,
                    Children =
                    {
                        SetDock(launchAtLoginToggle, Dock.Right),
                        new TextBlock { Text = AppText.Text("menu.launchAtLogin"), VerticalAlignment = VerticalAlignment.Center }
                    }
                },
                new Separator(),
                new DockPanel
                {
                    LastChildFill = true,
                    Children =
                    {
                        SetDock(keyEventHudToggle, Dock.Right),
                        new TextBlock { Text = AppText.Text("menu.keyEventHUD"), VerticalAlignment = VerticalAlignment.Center }
                    }
                }
            }
        });

        // Action bar
        savedLabel = UiHelpers.CreateMuted("", wrap: false);
        savedLabel.VerticalAlignment = VerticalAlignment.Center;
        var resetButton = UiHelpers.CreateSecondaryButton(AppText.Text("settings.reset"), () => LoadFromController(firstRunSetup: firstRunBanner.IsVisible));
        var saveButton = UiHelpers.CreatePrimaryButton(AppText.Text("settings.save"), () => _ = SaveAsync());

        var actionBar = new DockPanel
        {
            LastChildFill = false,
            Children =
            {
                SetDock(savedLabel, Dock.Left),
                SetDock(new StackPanel
                {
                    Orientation = Orientation.Horizontal,
                    Spacing = 10,
                    Children = { resetButton, saveButton }
                }, Dock.Right)
            }
        };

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
                    UiHelpers.CreatePageTitle(AppText.Text("nav.settings")),
                    firstRunBanner,
                    validationBanner,
                    connectionCard,
                    inputCard,
                    generalCard,
                    actionBar
                }
            }
        };

        LoadFromController(firstRunSetup: controller.NeedsSetup);
    }

    public void LoadFromController(bool firstRunSetup = false)
    {
        updatingControls = true;
        try
        {
            loadedConfig = controller.ConfigSnapshot;
            clientHostDraft = loadedConfig.Host;
            firstRunBanner.IsVisible = firstRunSetup || controller.NeedsSetup;
            validationBanner.IsVisible = false;

            modeBox.SelectedIndex = loadedConfig.Mode == SyncMode.Server ? 0 : 1;
            portBox.Value = Math.Clamp(loadedConfig.Port, 1, 65_535);
            passwordBox.Text = loadedConfig.Password;
            encryptTransportBox.IsChecked = loadedConfig.EncryptTransport;

            inputSharingBox.IsChecked = loadedConfig.InputSharingEnabled;
            reverseScrollBox.IsChecked = loadedConfig.ReverseMouseVerticalScroll;
            var map = loadedConfig.KeyboardModifierMap ?? KeyboardModifierMap.Identity();
            SelectModifier(shiftModifierBox, map.Shift);
            SelectModifier(controlModifierBox, map.Control);
            SelectModifier(altModifierBox, map.Alt);
            SelectModifier(metaModifierBox, map.Meta);

            launchAtLoginToggle.IsChecked = controller.IsLaunchAtLoginEnabled();
            keyEventHudToggle.IsChecked = controller.IsKeyEventHudVisible;

            UpdateModeState();
            UpdateInputSharingEnabledState();
        }
        finally
        {
            updatingControls = false;
        }
    }

    public void RefreshAppToggles()
    {
        updatingControls = true;
        try
        {
            launchAtLoginToggle.IsChecked = controller.IsLaunchAtLoginEnabled();
            keyEventHudToggle.IsChecked = controller.IsKeyEventHudVisible;
        }
        finally
        {
            updatingControls = false;
        }
    }

    private void UpdateModeState()
    {
        var isClient = modeBox.SelectedIndex == 1;
        if (isClient)
        {
            hostBox.IsReadOnly = false;
            hostBox.Text = clientHostDraft;
        }
        else
        {
            if (!hostBox.IsReadOnly)
            {
                clientHostDraft = hostBox.Text?.Trim() ?? "";
            }
            hostBox.IsReadOnly = true;
            hostBox.Text = NetworkAddress.HostAddress();
            if (string.IsNullOrEmpty(passwordBox.Text))
            {
                passwordBox.Text = Guid.NewGuid().ToString("N")[..20];
            }
        }

        hostHint.Text = isClient
            ? AppText.Text("settings.hostClientHint")
            : AppText.Text("settings.hostServerHint");
        copyHostButton.IsVisible = !isClient;
        copyPasswordButton.IsVisible = !isClient;
    }

    private void UpdateInputSharingEnabledState()
    {
        var enabled = inputSharingBox.IsChecked == true;
        reverseScrollBox.IsEnabled = enabled;
        shiftModifierBox.IsEnabled = enabled;
        controlModifierBox.IsEnabled = enabled;
        altModifierBox.IsEnabled = enabled;
        metaModifierBox.IsEnabled = enabled;
    }

    private void TogglePasswordVisibility()
    {
        passwordRevealed = !passwordRevealed;
        passwordBox.PasswordChar = passwordRevealed ? '\0' : '•';
        togglePasswordButton.Content = AppText.Text(passwordRevealed ? "settings.hidePassword" : "settings.showPassword");
    }

    private async Task SaveAsync()
    {
        validationBanner.IsVisible = false;
        var mode = modeBox.SelectedIndex == 0 ? SyncMode.Server : SyncMode.Client;
        var host = mode == SyncMode.Client ? (hostBox.Text?.Trim() ?? "") : loadedConfig.Host;
        var password = passwordBox.Text ?? "";

        if (mode == SyncMode.Client && string.IsNullOrWhiteSpace(host))
        {
            ShowValidation(AppText.Text("settings.validationHost"));
            hostBox.Focus();
            return;
        }

        if (mode == SyncMode.Client && NetworkAddress.IsLoopbackHost(host))
        {
            ShowValidation(AppText.Text("settings.validationLoopback"));
            hostBox.Focus();
            return;
        }

        if (string.IsNullOrEmpty(password))
        {
            ShowValidation(AppText.Text("settings.validationPassword"));
            passwordBox.Focus();
            return;
        }

        var encryptTransport = encryptTransportBox.IsChecked == true;
        if (!encryptTransport && loadedConfig.EncryptTransport)
        {
            var confirmed = await UiHelpers.ShowConfirmDialogAsync(
                ownerProvider(),
                AppText.Text("settings.confirmNoEncryptionTitle"),
                AppText.Text("settings.confirmNoEncryption"),
                AppText.Text("settings.confirmContinue"),
                AppText.Text("settings.cancel"));
            if (!confirmed)
            {
                encryptTransportBox.IsChecked = true;
                return;
            }
        }

        var next = loadedConfig.Clone();
        next.Mode = mode;
        next.Host = host;
        next.Port = (int)Math.Clamp(portBox.Value ?? 8787, 1, 65_535);
        next.Password = password;
        next.EncryptTransport = encryptTransport;
        next.InputSharingEnabled = inputSharingBox.IsChecked == true;
        next.ReverseMouseVerticalScroll = reverseScrollBox.IsChecked == true;
        next.KeyboardModifierMap = new KeyboardModifierMap
        {
            Shift = SelectedModifier(shiftModifierBox, KeyboardModifier.Shift),
            Control = SelectedModifier(controlModifierBox, KeyboardModifier.Control),
            Alt = SelectedModifier(altModifierBox, KeyboardModifier.Alt),
            Meta = SelectedModifier(metaModifierBox, KeyboardModifier.Meta)
        };

        var wasFirstRun = firstRunBanner.IsVisible;
        controller.ApplyConfig(next);
        loadedConfig = controller.ConfigSnapshot;
        firstRunBanner.IsVisible = controller.NeedsSetup;

        savedLabel.Text = AppText.Text("settings.saved");
        DispatcherTimer.RunOnce(() => savedLabel.Text = "", TimeSpan.FromSeconds(2.5));

        if (wasFirstRun && !controller.NeedsSetup)
        {
            onSaved();
        }
    }

    private void ShowValidation(string message)
    {
        validationText.Text = message;
        validationBanner.IsVisible = true;
    }

    private static void CopyText(string value, Button button, string defaultKey)
    {
        if (string.IsNullOrEmpty(value))
        {
            return;
        }
        try
        {
            System.Windows.Forms.Clipboard.SetText(value);
            button.Content = AppText.Text("overview.copied");
            DispatcherTimer.RunOnce(() => button.Content = AppText.Text(defaultKey), TimeSpan.FromSeconds(1.5));
        }
        catch
        {
            // Clipboard may be momentarily locked.
        }
    }

    private static Grid BuildFormRow(string label, Control field)
    {
        var labelControl = new TextBlock
        {
            Text = label,
            VerticalAlignment = VerticalAlignment.Center,
            FontWeight = FontWeight.Medium
        };
        return new Grid
        {
            ColumnDefinitions = new ColumnDefinitions("155,*"),
            ColumnSpacing = 14,
            Children =
            {
                SetCol(labelControl, 0),
                SetCol(field, 1)
            }
        };
    }

    private static ComboBox BuildModifierCombo()
    {
        return new ComboBox
        {
            HorizontalAlignment = HorizontalAlignment.Stretch,
            ItemsSource = Enum.GetValues<KeyboardModifier>().Select(m => new ModifierChoice(m)).ToList()
        };
    }

    private static void SelectModifier(ComboBox box, KeyboardModifier value)
    {
        if (box.ItemsSource is IEnumerable<ModifierChoice> items)
        {
            box.SelectedItem = items.FirstOrDefault(item => item.Value == value);
        }
    }

    private static KeyboardModifier SelectedModifier(ComboBox box, KeyboardModifier fallback)
    {
        return box.SelectedItem is ModifierChoice choice ? choice.Value : fallback;
    }

    private static T SetCol<T>(T control, int col) where T : Control
    {
        Grid.SetColumn(control, col);
        return control;
    }

    private static T SetCell<T>(T control, int row, int col) where T : Control
    {
        Grid.SetRow(control, row);
        Grid.SetColumn(control, col);
        return control;
    }

    private static T SetDock<T>(T control, Dock dock) where T : Control
    {
        DockPanel.SetDock(control, dock);
        return control;
    }
}
