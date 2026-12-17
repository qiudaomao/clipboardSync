using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Layout;
using Avalonia.Media;
using Avalonia.Media.Imaging;
using Avalonia.Threading;

namespace ClipboardSyncWin.UI;

internal sealed class ClipboardHistoryPage : Grid
{
    private readonly AppController controller;
    private readonly TextBox searchBox;
    private readonly Button clearButton;
    private readonly StackPanel itemsPanel;
    private readonly Border emptyCard;
    private readonly TextBlock feedbackLabel;
    private readonly Dictionary<Guid, Bitmap> bitmapCache = [];

    public ClipboardHistoryPage(AppController controller)
    {
        this.controller = controller;

        Margin = new Thickness(28, 24, 28, 24);
        RowDefinitions = new RowDefinitions("Auto,Auto,*");
        RowSpacing = 14;

        var header = new StackPanel
        {
            Spacing = 4,
            Children =
            {
                UiHelpers.CreatePageTitle(AppText.Text("history.title")),
                UiHelpers.CreateMuted(AppText.Text("history.subtitle"))
            }
        };
        Grid.SetRow(header, 0);

        searchBox = new TextBox
        {
            Watermark = AppText.Text("history.searchPlaceholder"),
            HorizontalAlignment = HorizontalAlignment.Stretch
        };
        searchBox.TextChanged += (_, _) => RenderItems();

        feedbackLabel = UiHelpers.CreateMuted("", wrap: false);
        feedbackLabel.VerticalAlignment = VerticalAlignment.Center;
        clearButton = UiHelpers.CreateSecondaryButton(AppText.Text("menu.clearClipboardHistory"), () => controller.ClearHistory());

        var toolbar = new Grid
        {
            ColumnDefinitions = new ColumnDefinitions("*,Auto,Auto"),
            ColumnSpacing = 10,
            Children =
            {
                SetCol(searchBox, 0),
                SetCol(feedbackLabel, 1),
                SetCol(clearButton, 2)
            }
        };
        Grid.SetRow(toolbar, 1);

        itemsPanel = new StackPanel { Spacing = 10 };
        emptyCard = UiHelpers.CreateCard(new StackPanel
        {
            Spacing = 6,
            HorizontalAlignment = HorizontalAlignment.Center,
            Margin = new Thickness(0, 24, 0, 24),
            Children =
            {
                new TextBlock
                {
                    Text = AppText.Text("menu.noClipboardHistory"),
                    FontWeight = FontWeight.SemiBold,
                    HorizontalAlignment = HorizontalAlignment.Center
                },
                UiHelpers.CreateMuted(AppText.Text("history.emptyHint"))
            }
        });

        var listContainer = new StackPanel
        {
            Spacing = 10,
            Children = { itemsPanel, emptyCard }
        };

        var scroller = new ScrollViewer
        {
            Content = listContainer
        };
        Grid.SetRow(scroller, 2);

        Children.Add(header);
        Children.Add(toolbar);
        Children.Add(scroller);

        Refresh();
    }

    public void Refresh()
    {
        PruneBitmapCache();
        RenderItems();
    }

    public void DisposeResources()
    {
        foreach (var bmp in bitmapCache.Values)
        {
            bmp.Dispose();
        }
        bitmapCache.Clear();
    }

    private void RenderItems()
    {
        var query = searchBox.Text?.Trim() ?? "";
        var all = controller.History;
        clearButton.IsEnabled = all.Count > 0;

        var filtered = string.IsNullOrEmpty(query)
            ? all
            : all.Where(entry =>
                entry.Content.HistoryTitle.Contains(query, StringComparison.CurrentCultureIgnoreCase) ||
                entry.Content.Text.Contains(query, StringComparison.CurrentCultureIgnoreCase)).ToList();

        itemsPanel.Children.Clear();
        emptyCard.IsVisible = filtered.Count == 0;

        foreach (var entry in filtered)
        {
            itemsPanel.Children.Add(BuildEntryCard(entry));
        }
    }

    private Border BuildEntryCard(ClipboardHistoryEntry entry)
    {
        var entryId = entry.Id;
        var copyButton = UiHelpers.CreateSecondaryButton(AppText.Text("history.copy"), () =>
        {
            if (controller.UseHistoryItem(entryId))
            {
                feedbackLabel.Text = AppText.Text("history.copied");
                DispatcherTimer.RunOnce(() => feedbackLabel.Text = "", TimeSpan.FromSeconds(1.8));
            }
        });
        copyButton.VerticalAlignment = VerticalAlignment.Center;

        var timeText = entry.CreatedAt.ToLocalTime().ToString("g");
        var kindBadge = UiHelpers.CreateBadge(
            entry.Content.Kind == "image"
                ? "Image"
                : entry.Content.Kind == "files" ? "Files" : AppText.Text("history.text"),
            entry.Content.Kind == "image" ? "AccentSoftBrush" : "SubtleSurfaceBrush",
            entry.Content.Kind == "image" ? "AccentBrush" : "SecondaryTextBrush");

        Control body;
        if (entry.Content.Kind == "image" && GetOrCreateBitmap(entry) is { } bitmap)
        {
            body = new StackPanel
            {
                Orientation = Orientation.Horizontal,
                Spacing = 12,
                Children =
                {
                    new Border
                    {
                        CornerRadius = new CornerRadius(6),
                        ClipToBounds = true,
                        BorderThickness = new Thickness(1),
                        BorderBrush = UiHelpers.DynamicBrush("CardBorderBrush"),
                        Child = new Image
                        {
                            Source = bitmap,
                            MaxWidth = 96,
                            MaxHeight = 64,
                            Stretch = Stretch.Uniform
                        }
                    },
                    new StackPanel
                    {
                        Spacing = 4,
                        VerticalAlignment = VerticalAlignment.Center,
                        Children =
                        {
                            new TextBlock
                            {
                                Text = entry.Content.HistoryTitle,
                                FontWeight = FontWeight.Medium,
                                TextTrimming = TextTrimming.CharacterEllipsis
                            },
                            UiHelpers.CreateMuted(timeText, wrap: false)
                        }
                    }
                }
            };
        }
        else
        {
            var preview = entry.Content.Kind == "text"
                ? entry.Content.Text.Trim()
                : entry.Content.HistoryTitle;
            if (preview.Length > 280)
            {
                preview = preview[..280] + "…";
            }

            body = new StackPanel
            {
                Spacing = 6,
                Children =
                {
                    new StackPanel
                    {
                        Orientation = Orientation.Horizontal,
                        Spacing = 8,
                        Children =
                        {
                            kindBadge,
                            UiHelpers.CreateMuted(timeText, wrap: false)
                        }
                    },
                    new TextBlock
                    {
                        Text = preview,
                        TextWrapping = TextWrapping.Wrap,
                        MaxLines = 3,
                        TextTrimming = TextTrimming.CharacterEllipsis
                    }
                }
            };
        }

        var dock = new DockPanel
        {
            LastChildFill = true,
            Children =
            {
                SetDock(copyButton, Dock.Right),
                new Border { Margin = new Thickness(0, 0, 14, 0), Child = body }
            }
        };

        return UiHelpers.CreateCard(dock, padding: 14);
    }

    private Bitmap? GetOrCreateBitmap(ClipboardHistoryEntry entry)
    {
        if (entry.Content.Kind != "image" || entry.Content.Image is null)
        {
            return null;
        }
        if (bitmapCache.TryGetValue(entry.Id, out var cached))
        {
            return cached;
        }
        try
        {
            var bytes = Convert.FromBase64String(entry.Content.Image.DataBase64);
            using var stream = new MemoryStream(bytes);
            var bitmap = Bitmap.DecodeToWidth(stream, 192);
            bitmapCache[entry.Id] = bitmap;
            return bitmap;
        }
        catch
        {
            return null;
        }
    }

    private void PruneBitmapCache()
    {
        var liveIds = controller.History.Select(item => item.Id).ToHashSet();
        foreach (var staleId in bitmapCache.Keys.Where(id => !liveIds.Contains(id)).ToList())
        {
            bitmapCache[staleId].Dispose();
            bitmapCache.Remove(staleId);
        }
    }

    private static T SetCol<T>(T control, int col) where T : Control
    {
        Grid.SetColumn(control, col);
        return control;
    }

    private static T SetDock<T>(T control, Dock dock) where T : Control
    {
        DockPanel.SetDock(control, dock);
        return control;
    }
}
