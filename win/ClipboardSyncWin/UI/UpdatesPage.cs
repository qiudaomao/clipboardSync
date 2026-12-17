using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Threading.Tasks;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Layout;
using Avalonia.Media;

namespace ClipboardSyncWin.UI;

internal sealed class UpdatesPage : Grid
{
    private sealed record ReleaseRowItem(UpdateHistoryEntry Entry, string DisplayVersion, string DisplayDate);

    private readonly AppController controller;
    private readonly ListBox releasesList;
    private readonly TextBlock releaseTitle;
    private readonly TextBlock releaseDate;
    private readonly TextBlock releaseNotes;
    private readonly Button downloadButton;
    private readonly TextBlock statusBanner;
    private readonly Button refreshButton;

    private IReadOnlyList<UpdateHistoryEntry> entries = [];
    private Uri? selectedDownloadUri;
    private bool hasLoadedOnce;

    public UpdatesPage(AppController controller)
    {
        this.controller = controller;

        Margin = new Thickness(28, 24, 28, 24);
        RowDefinitions = new RowDefinitions("Auto,Auto,*,Auto");
        RowSpacing = 14;

        var header = new StackPanel
        {
            Spacing = 4,
            Children =
            {
                UiHelpers.CreatePageTitle(AppText.Text("nav.updates")),
                UiHelpers.CreateMuted(AppText.Format("updates.installedVersion", controller.AppVersion))
            }
        };
        Grid.SetRow(header, 0);

        var checkButton = UiHelpers.CreatePrimaryButton(AppText.Text("menu.checkForUpdates"), () => controller.CheckForUpdates());
        refreshButton = UiHelpers.CreateSecondaryButton(AppText.Text("updates.refresh"), () => _ = LoadHistoryAsync());

        var actionsCard = UiHelpers.CreateCard(new DockPanel
        {
            LastChildFill = false,
            Children =
            {
                SetDock(new StackPanel
                {
                    Orientation = Orientation.Horizontal,
                    Spacing = 10,
                    Children = { checkButton, refreshButton }
                }, Dock.Left)
            }
        }, padding: 14);
        Grid.SetRow(actionsCard, 1);

        // Update history master-detail card
        statusBanner = UiHelpers.CreateMuted(AppText.Text("updates.loadingHistory"));
        releasesList = new ListBox
        {
            MinWidth = 220,
            Background = Brushes.Transparent
        };
        releasesList.SelectionChanged += (_, _) => ShowSelectedRelease();

        releaseTitle = new TextBlock { FontSize = 16, FontWeight = FontWeight.SemiBold };
        releaseDate = UiHelpers.CreateMuted("", wrap: false);
        releaseNotes = new TextBlock { TextWrapping = TextWrapping.Wrap, LineHeight = 20 };
        downloadButton = UiHelpers.CreateSecondaryButton(AppText.Text("updates.downloadRelease"), () =>
        {
            if (selectedDownloadUri is not null)
            {
                AppController.OpenUri(selectedDownloadUri);
            }
        });
        downloadButton.IsVisible = false;

        var detailPanel = new ScrollViewer
        {
            Content = new StackPanel
            {
                Spacing = 10,
                Children =
                {
                    releaseTitle,
                    releaseDate,
                    releaseNotes,
                    new Border { Margin = new Thickness(0, 6, 0, 0), HorizontalAlignment = HorizontalAlignment.Left, Child = downloadButton }
                }
            }
        };

        var splitGrid = new Grid
        {
            ColumnDefinitions = new ColumnDefinitions("240,1,*"),
            ColumnSpacing = 14,
            Children =
            {
                SetCol(releasesList, 0),
                SetCol(new Border
                {
                    Width = 1,
                    VerticalAlignment = VerticalAlignment.Stretch
                }, 1),
                SetCol(detailPanel, 2)
            }
        };
        if (splitGrid.Children[1] is Border divider)
        {
            divider.Bind(Border.BackgroundProperty, divider.GetResourceObservable("DividerBrush"));
        }

        var historyGrid = new Grid
        {
            RowDefinitions = new RowDefinitions("Auto,Auto,*"),
            RowSpacing = 10,
            Children =
            {
                SetRow(UiHelpers.CreateCardTitle(AppText.Text("updates.historyTitle")), 0),
                SetRow(statusBanner, 1),
                SetRow(splitGrid, 2)
            }
        };
        var historyCard = UiHelpers.CreateCard(historyGrid, padding: 16);
        Grid.SetRow(historyCard, 2);

        // About card
        var homepageBtn = UiHelpers.CreateSecondaryButton(AppText.Text("menu.homepage"), AppController.OpenProjectHomepage);
        var feedbackBtn = UiHelpers.CreateSecondaryButton(AppText.Text("menu.feedback"), AppController.OpenFeedbackEmail);

        var aboutCard = UiHelpers.CreateCard(new DockPanel
        {
            LastChildFill = true,
            Children =
            {
                SetDock(new StackPanel
                {
                    Orientation = Orientation.Horizontal,
                    Spacing = 8,
                    VerticalAlignment = VerticalAlignment.Center,
                    Children = { homepageBtn, feedbackBtn }
                }, Dock.Right),
                new StackPanel
                {
                    Spacing = 3,
                    Margin = new Thickness(0, 0, 12, 0),
                    Children =
                    {
                        UiHelpers.CreateCardTitle(AppText.Text("updates.aboutCard")),
                        UiHelpers.CreateMuted($"{AppText.Text("app.name")} {controller.AppVersion} · © 2026 Zhuo Fu · {AppText.Text("updates.mitLicense")}")
                    }
                }
            }
        }, padding: 14);
        Grid.SetRow(aboutCard, 3);

        Children.Add(header);
        Children.Add(actionsCard);
        Children.Add(historyCard);
        Children.Add(aboutCard);
    }

    public void EnsureLoaded()
    {
        if (!hasLoadedOnce)
        {
            hasLoadedOnce = true;
            _ = LoadHistoryAsync();
        }
    }

    public async Task LoadHistoryAsync()
    {
        refreshButton.IsEnabled = false;
        statusBanner.IsVisible = true;
        statusBanner.Text = AppText.Text("updates.loadingHistory");

        var result = await controller.FetchUpdateHistoryAsync();

        refreshButton.IsEnabled = true;
        if (!string.IsNullOrEmpty(result.ErrorMessage))
        {
            entries = [];
            releasesList.ItemsSource = Array.Empty<Control>();
            statusBanner.IsVisible = true;
            statusBanner.Text = AppText.Format("updates.historyLoadFailed", result.ErrorMessage);
            releaseTitle.Text = "";
            releaseDate.Text = "";
            releaseNotes.Text = "";
            downloadButton.IsVisible = false;
            return;
        }

        entries = result.Entries;
        if (entries.Count == 0)
        {
            releasesList.ItemsSource = Array.Empty<Control>();
            statusBanner.IsVisible = true;
            statusBanner.Text = AppText.Text("updates.noHistory");
            return;
        }

        statusBanner.IsVisible = false;
        var currentVersion = NormalizeVersion(controller.AppVersion);
        var items = entries.Select(entry =>
        {
            var isCurrent = string.Equals(NormalizeVersion(entry.Version), currentVersion, StringComparison.OrdinalIgnoreCase);
            var versionLabel = isCurrent
                ? AppText.Format("updates.currentVersion", entry.Version)
                : entry.Version;
            var dateLabel = entry.PublishedAt?.ToLocalTime().ToString("yyyy-MM-dd", CultureInfo.CurrentCulture) ?? "—";
            return new ReleaseRowItem(entry, versionLabel, dateLabel);
        }).ToList();

        releasesList.ItemsSource = items.Select(BuildReleaseListItem).ToList();
        releasesList.SelectedIndex = 0;
        ShowSelectedRelease();
    }

    private static StackPanel BuildReleaseListItem(ReleaseRowItem item)
    {
        return new StackPanel
        {
            Tag = item,
            Spacing = 2,
            Margin = new Thickness(2, 4),
            Children =
            {
                new TextBlock { Text = item.DisplayVersion, FontWeight = FontWeight.SemiBold },
                UiHelpers.CreateMuted(item.DisplayDate, wrap: false)
            }
        };
    }

    private void ShowSelectedRelease()
    {
        if (releasesList.SelectedItem is not StackPanel panel || panel.Tag is not ReleaseRowItem item)
        {
            releaseTitle.Text = "";
            releaseDate.Text = "";
            releaseNotes.Text = "";
            selectedDownloadUri = null;
            downloadButton.IsVisible = false;
            return;
        }

        releaseTitle.Text = item.DisplayVersion;
        releaseDate.Text = item.Entry.PublishedAt?.ToLocalTime().ToString("f", CultureInfo.CurrentCulture) ?? "";
        releaseNotes.Text = string.IsNullOrWhiteSpace(item.Entry.Notes)
            ? AppText.Text("updates.noReleaseNotes")
            : item.Entry.Notes;
        selectedDownloadUri = item.Entry.DownloadUri;
        downloadButton.IsVisible = selectedDownloadUri is not null;
    }

    private static string NormalizeVersion(string version)
    {
        var plusIndex = version.IndexOf('+');
        var clean = plusIndex >= 0 ? version[..plusIndex] : version;
        return clean.Trim().TrimStart('v', 'V');
    }

    private static T SetCol<T>(T control, int col) where T : Control
    {
        Grid.SetColumn(control, col);
        return control;
    }

    private static T SetRow<T>(T control, int row) where T : Control
    {
        Grid.SetRow(control, row);
        return control;
    }

    private static T SetDock<T>(T control, Dock dock) where T : Control
    {
        DockPanel.SetDock(control, dock);
        return control;
    }
}
