using System;
using System.Collections.Generic;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Layout;
using Avalonia.Threading;

namespace ClipboardSyncWin.UI;

internal sealed class ScreenLayoutPage : Grid
{
    private readonly AppController controller;
    private readonly Func<Window> ownerProvider;
    private readonly ScreenLayoutCanvasControl canvas = new();
    private readonly TextBlock savedLabel;

    public ScreenLayoutPage(AppController controller, Func<Window> ownerProvider)
    {
        this.controller = controller;
        this.ownerProvider = ownerProvider;

        Margin = new Thickness(28, 24, 28, 24);
        RowDefinitions = new RowDefinitions("Auto,*,Auto");
        RowSpacing = 14;

        var header = new StackPanel
        {
            Spacing = 4,
            Children =
            {
                UiHelpers.CreatePageTitle(AppText.Text("layout.title")),
                UiHelpers.CreateMuted(AppText.Text("layout.subtitle"))
            }
        };
        Grid.SetRow(header, 0);

        canvas.LayoutChanged += entries =>
        {
            if (savedLabel is not null)
            {
                savedLabel.Text = AppText.Text("layout.saved");
                DispatcherTimer.RunOnce(() => savedLabel.Text = "", TimeSpan.FromSeconds(2.5));
            }
            controller.ApplyLocalLayoutChange(entries);
        };
        canvas.ForgetDevice += async deviceId =>
        {
            var confirmed = await UiHelpers.ShowConfirmDialogAsync(
                ownerProvider(),
                AppText.Text("layout.forgetDevice"),
                AppText.Text("layout.forgetConfirm"),
                AppText.Text("layout.forgetDevice"),
                AppText.Text("settings.cancel"));
            if (confirmed)
            {
                controller.ForgetDevice(deviceId);
            }
        };

        var canvasBorder = new Border
        {
            CornerRadius = new CornerRadius(10),
            BorderThickness = new Thickness(1),
            ClipToBounds = true,
            Child = canvas
        };
        canvasBorder.Bind(Border.BorderBrushProperty, canvasBorder.GetResourceObservable("CardBorderBrush"));
        Grid.SetRow(canvasBorder, 1);

        savedLabel = UiHelpers.CreateMuted("", wrap: false);
        savedLabel.VerticalAlignment = VerticalAlignment.Center;

        var autoArrangeButton = UiHelpers.CreateSecondaryButton(AppText.Text("layout.autoArrange"), () => canvas.AutoArrange());

        var footer = new DockPanel
        {
            LastChildFill = false,
            Children =
            {
                SetDock(savedLabel, Dock.Left),
                SetDock(autoArrangeButton, Dock.Right)
            }
        };
        Grid.SetRow(footer, 2);

        Children.Add(header);
        Children.Add(canvasBorder);
        Children.Add(footer);

        RefreshLayout();
    }

    public void RefreshLayout()
    {
        canvas.LocalDeviceId = controller.LocalDeviceId;
        canvas.DeviceNames = controller.GetDeviceDisplayNames();
        canvas.OnlineDeviceIds = controller.GetOnlineDeviceIds();
        canvas.DeviceEnabledMap = controller.GetDeviceEnabledMap();
        canvas.Entries = controller.GetScreenLayoutSnapshot();
    }

    public void SetLocalCursor(string? screenId, double? normalizedX, double? normalizedY)
    {
        canvas.SetLocalCursor(screenId, normalizedX, normalizedY);
    }

    public void UpdateRemoteCursor(string deviceId, string screenId, double normalizedX, double normalizedY)
    {
        canvas.SetRemoteCursor(deviceId, screenId, normalizedX, normalizedY);
    }

    private static T SetDock<T>(T control, Dock dock) where T : Control
    {
        DockPanel.SetDock(control, dock);
        return control;
    }
}
