using System;
using System.Windows.Forms;
using ClipboardSyncWin.UI;

namespace ClipboardSyncWin;

/// <summary>
/// Minimal Windows system tray host. Left-click / double-click opens the main application window;
/// right-click opens our modern Avalonia Fluent floating tray menu instead of a legacy WinForms menu.
/// </summary>
internal sealed class TrayIconHost : IDisposable
{
    private readonly AppController controller;
    private readonly NotifyIcon notifyIcon;
    private readonly TrayPopupWindow popupMenu;
    private bool disposed;

    public TrayIconHost(
        AppController controller,
        Action openWindow,
        Action openSettings,
        Action exitRequested)
    {
        this.controller = controller;
        popupMenu = new TrayPopupWindow(controller, openWindow, openSettings, exitRequested);

        notifyIcon = new NotifyIcon
        {
            Icon = controller.TrayIcon,
            Text = AppText.Text("app.name"),
            Visible = true
        };
        notifyIcon.MouseUp += (_, e) =>
        {
            if (e.Button == MouseButtons.Left)
            {
                popupMenu.Dismiss();
                openWindow();
            }
            else if (e.Button == MouseButtons.Right)
            {
                var pos = Cursor.Position;
                popupMenu.ToggleAtCursor(pos.X, pos.Y);
            }
        };
        notifyIcon.DoubleClick += (_, _) =>
        {
            popupMenu.Dismiss();
            openWindow();
        };

        controller.StateChanged += RefreshTooltip;
        RefreshTooltip();
    }

    public void ShowBalloonNotification(string title, string message)
    {
        if (disposed)
        {
            return;
        }
        notifyIcon.ShowBalloonTip(5000, title, message, ToolTipIcon.Info);
    }

    public void Dispose()
    {
        if (disposed)
        {
            return;
        }
        disposed = true;
        controller.StateChanged -= RefreshTooltip;
        popupMenu.ForceClose();
        notifyIcon.Visible = false;
        notifyIcon.Dispose();
    }

    private void RefreshTooltip()
    {
        if (disposed)
        {
            return;
        }
        var tooltip = $"{AppText.Text("app.name")}: {controller.Status}";
        notifyIcon.Text = tooltip.Length <= 63 ? tooltip : tooltip[..63];
    }
}
