using System;
using System.IO;
using System.Threading.Tasks;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Controls.Shapes;
using Avalonia.Layout;
using Avalonia.Media;
using Avalonia.Media.Imaging;
using Avalonia.Platform;

namespace ClipboardSyncWin.UI;

internal static class UiHelpers
{
    public static IBrush DynamicBrush(string key)
    {
        if (Avalonia.Application.Current is { } app &&
            app.TryFindResource(key, app.ActualThemeVariant, out var value) &&
            value is IBrush brush)
        {
            return brush;
        }
        return Brushes.Gray;
    }

    public static Color DynamicColor(string key, Color fallback)
    {
        if (DynamicBrush(key) is ISolidColorBrush solid)
        {
            return solid.Color;
        }
        return fallback;
    }

    public static Avalonia.Controls.Shapes.Path CreateIcon(string pathData, double size = 16, IBrush? fill = null)
    {
        var path = new Avalonia.Controls.Shapes.Path
        {
            Data = StreamGeometry.Parse(pathData),
            Width = size,
            Height = size,
            Stretch = Stretch.Uniform,
            VerticalAlignment = VerticalAlignment.Center,
            HorizontalAlignment = HorizontalAlignment.Center
        };
        if (fill is not null)
        {
            path.Fill = fill;
        }
        else
        {
            path.Bind(Shape.FillProperty, new Avalonia.Data.Binding("Foreground")
            {
                RelativeSource = new Avalonia.Data.RelativeSource(Avalonia.Data.RelativeSourceMode.FindAncestor)
                {
                    AncestorType = typeof(Button)
                }
            });
        }
        return path;
    }

    public static Viewbox CreateOutlineIcon(string pathData, double size = 16, double strokeThickness = 1.85)
    {
        var path = new Avalonia.Controls.Shapes.Path
        {
            Data = StreamGeometry.Parse(pathData),
            Width = 24,
            Height = 24,
            StrokeThickness = strokeThickness,
            StrokeLineCap = PenLineCap.Round,
            StrokeJoin = PenLineJoin.Round
        };
        path.Bind(Shape.StrokeProperty, new Avalonia.Data.Binding("Foreground")
        {
            RelativeSource = new Avalonia.Data.RelativeSource(Avalonia.Data.RelativeSourceMode.FindAncestor)
            {
                AncestorType = typeof(Button)
            }
        });
        return new Viewbox
        {
            Width = size,
            Height = size,
            Stretch = Stretch.Uniform,
            VerticalAlignment = VerticalAlignment.Center,
            HorizontalAlignment = HorizontalAlignment.Center,
            Child = path
        };
    }

    public static Border CreateCard(Control child, double padding = 18)
    {
        var border = new Border
        {
            Padding = new Thickness(padding),
            Child = child
        };
        border.Classes.Add("card");
        return border;
    }

    public static Border CreateBadge(string text, string backgroundKey, string foregroundKey)
    {
        var label = new TextBlock
        {
            Text = text,
            FontSize = 11.5,
            FontWeight = FontWeight.SemiBold,
            VerticalAlignment = VerticalAlignment.Center
        };
        label.Bind(TextBlock.ForegroundProperty, label.GetResourceObservable(foregroundKey));

        var badge = new Border
        {
            CornerRadius = new CornerRadius(12),
            Padding = new Thickness(9, 3),
            VerticalAlignment = VerticalAlignment.Center,
            Child = label
        };
        badge.Bind(Border.BackgroundProperty, badge.GetResourceObservable(backgroundKey));
        return badge;
    }

    public static TextBlock CreatePageTitle(string text)
    {
        var tb = new TextBlock { Text = text };
        tb.Classes.Add("page-title");
        return tb;
    }

    public static TextBlock CreateCardTitle(string text)
    {
        var tb = new TextBlock { Text = text };
        tb.Classes.Add("card-title");
        return tb;
    }

    public static TextBlock CreateMuted(string text, bool wrap = true)
    {
        var tb = new TextBlock
        {
            Text = text,
            TextWrapping = wrap ? TextWrapping.Wrap : TextWrapping.NoWrap
        };
        tb.Classes.Add("muted");
        return tb;
    }

    public static Button CreatePrimaryButton(string text, Action onClick)
    {
        var button = new Button { Content = text };
        button.Classes.Add("primary");
        button.Click += (_, _) => onClick();
        return button;
    }

    public static Button CreateSecondaryButton(string text, Action onClick)
    {
        var button = new Button { Content = text };
        button.Classes.Add("secondary");
        button.Click += (_, _) => onClick();
        return button;
    }

    public static Bitmap? LoadAssetBitmap(string assetRelativePath)
    {
        try
        {
            var uri = new Uri($"avares://ClipboardSync/{assetRelativePath}");
            if (AssetLoader.Exists(uri))
            {
                using var stream = AssetLoader.Open(uri);
                return new Bitmap(stream);
            }
        }
        catch
        {
            // Fall through to disk check.
        }

        var fullPath = System.IO.Path.Combine(AppContext.BaseDirectory, assetRelativePath.Replace('/', System.IO.Path.DirectorySeparatorChar));
        if (File.Exists(fullPath))
        {
            return new Bitmap(fullPath);
        }
        return null;
    }

    public static WindowIcon? LoadWindowIcon()
    {
        try
        {
            var uri = new Uri("avares://ClipboardSync/Assets/clipboard-sync-icon.ico");
            if (AssetLoader.Exists(uri))
            {
                using var stream = AssetLoader.Open(uri);
                return new WindowIcon(stream);
            }
        }
        catch
        {
            // Fall through to disk check.
        }

        var fullPath = System.IO.Path.Combine(AppContext.BaseDirectory, "Assets", "clipboard-sync-icon.ico");
        return File.Exists(fullPath) ? new WindowIcon(fullPath) : null;
    }

    public static async Task<bool> ShowConfirmDialogAsync(
        Window owner,
        string title,
        string message,
        string confirmText,
        string cancelText)
    {
        var confirmed = false;
        var dialog = new Window
        {
            Title = title,
            Width = 430,
            SizeToContent = SizeToContent.Height,
            CanResize = false,
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            ShowInTaskbar = false
        };

        var confirmBtn = CreatePrimaryButton(confirmText, () =>
        {
            confirmed = true;
            dialog.Close();
        });
        var cancelBtn = CreateSecondaryButton(cancelText, () => dialog.Close());

        var buttons = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            HorizontalAlignment = HorizontalAlignment.Right,
            Spacing = 8,
            Margin = new Thickness(0, 18, 0, 0),
            Children = { cancelBtn, confirmBtn }
        };

        dialog.Content = new StackPanel
        {
            Margin = new Thickness(20),
            Spacing = 10,
            Children =
            {
                new TextBlock
                {
                    Text = title,
                    FontSize = 16,
                    FontWeight = FontWeight.SemiBold,
                    TextWrapping = TextWrapping.Wrap
                },
                new TextBlock
                {
                    Text = message,
                    TextWrapping = TextWrapping.Wrap,
                    LineHeight = 20
                },
                buttons
            }
        };

        await dialog.ShowDialog(owner);
        return confirmed;
    }

    public static async Task ShowInfoDialogAsync(Window owner, string title, string message)
    {
        var dialog = new Window
        {
            Title = title,
            Width = 430,
            SizeToContent = SizeToContent.Height,
            CanResize = false,
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            ShowInTaskbar = false
        };

        var okBtn = CreatePrimaryButton(AppText.Text("updates.close"), () => dialog.Close());

        dialog.Content = new StackPanel
        {
            Margin = new Thickness(20),
            Spacing = 12,
            Children =
            {
                new TextBlock
                {
                    Text = title,
                    FontSize = 16,
                    FontWeight = FontWeight.SemiBold,
                    TextWrapping = TextWrapping.Wrap
                },
                new TextBlock
                {
                    Text = message,
                    TextWrapping = TextWrapping.Wrap,
                    LineHeight = 20
                },
                new StackPanel
                {
                    Orientation = Orientation.Horizontal,
                    HorizontalAlignment = HorizontalAlignment.Right,
                    Margin = new Thickness(0, 8, 0, 0),
                    Children = { okBtn }
                }
            }
        };

        await dialog.ShowDialog(owner);
    }
}
