using System;
using System.Threading;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Controls.ApplicationLifetimes;
using Avalonia.Markup.Xaml;
using Avalonia.Threading;
using ClipboardSyncWin.UI;

namespace ClipboardSyncWin;

internal sealed partial class App : Avalonia.Application
{
    private AppController? controller;
    private MainWindow? mainWindow;
    private TrayIconHost? trayHost;
    private bool shuttingDown;

    public override void Initialize()
    {
        AvaloniaXamlLoader.Load(this);
    }

    public override void OnFrameworkInitializationCompleted()
    {
        if (ApplicationLifetime is IClassicDesktopStyleApplicationLifetime desktop)
        {
            desktop.ShutdownMode = ShutdownMode.OnExplicitShutdown;

            var uiContext = SynchronizationContext.Current ?? new AvaloniaSynchronizationContext();
            controller = new AppController(uiContext, action =>
            {
                if (Dispatcher.UIThread.CheckAccess())
                {
                    action();
                }
                else
                {
                    Dispatcher.UIThread.Post(action);
                }
            });

            mainWindow = new MainWindow(controller);
            trayHost = new TrayIconHost(
                controller,
                openWindow: ShowMainWindow,
                openSettings: () => ShowMainWindow(NavSection.Settings),
                exitRequested: () => ShutdownApplication(desktop));

            controller.NotificationRequested += (title, message) => trayHost?.ShowBalloonNotification(title, message);
            controller.ErrorRequested += (title, message) =>
            {
                if (mainWindow is { IsVisible: true })
                {
                    _ = UiHelpers.ShowInfoDialogAsync(mainWindow, title, message);
                }
                else
                {
                    System.Windows.Forms.MessageBox.Show(
                        message,
                        title,
                        System.Windows.Forms.MessageBoxButtons.OK,
                        System.Windows.Forms.MessageBoxIcon.Error);
                }
            };
            controller.ShutdownRequested += () => ShutdownApplication(desktop);

            desktop.ShutdownRequested += (_, _) => Cleanup();
            desktop.Exit += (_, _) => Cleanup();

            controller.Start();

            if (controller.InitialSetupPending)
            {
                mainWindow.NavigateTo(NavSection.Settings, firstRunSetup: true);
            }
            else
            {
                mainWindow.NavigateTo(NavSection.Overview);
            }

            desktop.MainWindow = mainWindow;
            ShowMainWindow();
        }

        base.OnFrameworkInitializationCompleted();
    }

    private void ShowMainWindow()
    {
        if (mainWindow is null)
        {
            return;
        }
        if (!mainWindow.IsVisible)
        {
            mainWindow.Show();
        }
        if (mainWindow.WindowState == WindowState.Minimized)
        {
            mainWindow.WindowState = WindowState.Normal;
        }
        mainWindow.Activate();
    }

    private void ShowMainWindow(NavSection section)
    {
        if (mainWindow is null)
        {
            return;
        }
        mainWindow.NavigateTo(section, firstRunSetup: section == NavSection.Settings && (controller?.NeedsSetup ?? false));
        ShowMainWindow();
    }

    private void ShutdownApplication(IClassicDesktopStyleApplicationLifetime desktop)
    {
        if (shuttingDown)
        {
            return;
        }
        shuttingDown = true;
        if (mainWindow is not null)
        {
            mainWindow.AllowClose = true;
            mainWindow.Close();
        }
        Cleanup();
        desktop.Shutdown();
    }

    private void Cleanup()
    {
        trayHost?.Dispose();
        trayHost = null;
        controller?.Dispose();
        controller = null;
    }
}
