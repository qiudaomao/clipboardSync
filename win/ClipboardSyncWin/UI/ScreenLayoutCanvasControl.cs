using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Media;

namespace ClipboardSyncWin.UI;

internal sealed class ScreenLayoutCanvasControl : Control
{
    private readonly record struct Metrics(double Scale, double OriginX, double OriginY, double MarginX, double MarginY);

    private const double CursorDotRadius = 7.0;
    private const double CursorRedrawMinDelta = 1.5;
    private static readonly TimeSpan RemoteCursorTimeout = TimeSpan.FromSeconds(3);
    private static readonly TimeSpan RemoteCursorUpdateInterval = TimeSpan.FromMilliseconds(125);
    private static readonly TimeSpan RemoteCursorPruneInterval = TimeSpan.FromSeconds(1);

    private static readonly Color[] Palette =
    [
        Color.FromRgb(0, 122, 255), Color.FromRgb(52, 199, 89), Color.FromRgb(255, 149, 0),
        Color.FromRgb(175, 82, 222), Color.FromRgb(56, 189, 248), Color.FromRgb(244, 63, 94),
        Color.FromRgb(234, 179, 8), Color.FromRgb(239, 68, 68), Color.FromRgb(99, 102, 241),
        Color.FromRgb(162, 132, 94)
    ];

    public event Action<List<ScreenLayoutEntry>>? LayoutChanged;
    public event Action<string>? ForgetDevice;

    public string LocalDeviceId { get; set; } = "";
    public Dictionary<string, string> DeviceNames { get; set; } = [];
    public HashSet<string> OnlineDeviceIds { get; set; } = [];
    public Dictionary<string, bool> DeviceEnabledMap { get; set; } = [];

    private List<ScreenLayoutEntry> entries = [];
    public List<ScreenLayoutEntry> Entries
    {
        get => entries;
        set
        {
            entries = value.Select(item => item.Clone()).ToList();
            if (draggingDeviceId is null)
            {
                InvalidateVisual();
            }
        }
    }

    private string? draggingDeviceId;
    private Dictionary<string, Point> dragGroupOrigins = [];
    private Point dragAnchorCanvasPoint;
    private Metrics? dragMetrics;
    private bool didDragDuringGesture;

    private Point? localCursorPosition;
    private DateTime lastRemoteCursorPruneAt = DateTime.MinValue;
    private readonly Dictionary<string, (Point CanvasPoint, DateTime LastUpdated)> remoteCursorPositions = [];

    public ScreenLayoutCanvasControl()
    {
        ClipToBounds = true;
        ActualThemeVariantChanged += (_, _) => InvalidateVisual();
    }

    public void AutoArrange()
    {
        var deviceIds = entries
            .Select(item => item.DeviceId)
            .Distinct()
            .OrderBy(id => id == LocalDeviceId ? 0 : 1)
            .ThenBy(id => DeviceNames.TryGetValue(id, out var name) ? name : id, StringComparer.CurrentCultureIgnoreCase)
            .ToList();

        var nextX = 0d;
        foreach (var deviceId in deviceIds)
        {
            var group = entries.Where(item => item.DeviceId == deviceId).ToList();
            if (group.Count == 0)
            {
                continue;
            }
            var minX = group.Min(item => item.X);
            var minY = group.Min(item => item.Y);
            var maxX = group.Max(item => item.X + item.Width);
            foreach (var entry in group)
            {
                entry.X = nextX + entry.X - minX;
                entry.Y -= minY;
            }
            nextX += maxX - minX;
        }

        InvalidateVisual();
        LayoutChanged?.Invoke(entries.Select(item => item.Clone()).ToList());
    }

    public void SetLocalCursor(string? screenId, double? normalizedX, double? normalizedY)
    {
        var entry = screenId is null ? null : entries.FirstOrDefault(item => item.ScreenId == screenId);
        var nextPosition = entry is null || normalizedX is null || normalizedY is null
            ? (Point?)null
            : new Point(
                entry.X + normalizedX.Value * entry.Width,
                entry.Y + normalizedY.Value * entry.Height);

        var positionChanged = PointsDiffer(localCursorPosition, nextPosition, CursorRedrawMinDelta);
        localCursorPosition = nextPosition;

        if (PruneStaleRemoteCursors() || positionChanged)
        {
            InvalidateVisual();
        }
    }

    public void SetRemoteCursor(string deviceId, string screenId, double normalizedX, double normalizedY)
    {
        var entry = entries.FirstOrDefault(item => item.ScreenId == screenId);
        if (entry is null)
        {
            return;
        }
        var canvasPoint = new Point(
            entry.X + normalizedX * entry.Width,
            entry.Y + normalizedY * entry.Height);

        var now = DateTime.UtcNow;
        if (remoteCursorPositions.TryGetValue(deviceId, out var existing))
        {
            if (now - existing.LastUpdated < RemoteCursorUpdateInterval ||
                !PointsDiffer(existing.CanvasPoint, canvasPoint, CursorRedrawMinDelta))
            {
                return;
            }
        }

        remoteCursorPositions[deviceId] = (canvasPoint, now);
        InvalidateVisual();
    }

    public override void Render(DrawingContext context)
    {
        base.Render(context);

        var bounds = new Rect(Bounds.Size);
        var bgBrush = UiHelpers.DynamicBrush("CanvasBackgroundBrush");
        context.FillRectangle(bgBrush, bounds);

        // Subtle dot grid for spatial orientation.
        var gridColor = UiHelpers.DynamicColor("CardBorderBrush", Color.FromRgb(210, 214, 220));
        var dotBrush = new SolidColorBrush(Color.FromArgb(110, gridColor.R, gridColor.G, gridColor.B));
        const double gridSpacing = 24;
        for (var gx = gridSpacing; gx < bounds.Width; gx += gridSpacing)
        {
            for (var gy = gridSpacing; gy < bounds.Height; gy += gridSpacing)
            {
                context.FillRectangle(dotBrush, new Rect(gx - 0.75, gy - 0.75, 1.5, 1.5));
            }
        }

        var metrics = dragMetrics ?? ComputeMetrics();
        var primaryTextBrush = UiHelpers.DynamicBrush("PrimaryTextBrush");
        var mutedTextBrush = UiHelpers.DynamicBrush("SecondaryTextBrush");
        var typeface = new Typeface(FontFamily.Default, FontStyle.Normal, FontWeight.SemiBold);
        var subtitleTypeface = new Typeface(FontFamily.Default, FontStyle.Normal, FontWeight.Normal);

        foreach (var entry in entries.OrderBy(item => item.ScreenId, StringComparer.Ordinal))
        {
            var rect = ScreenRect(entry, metrics);
            var color = ColorFor(entry.DeviceId);
            var isOnline = OnlineDeviceIds.Contains(entry.DeviceId);
            var isInputEnabled = !DeviceEnabledMap.TryGetValue(entry.DeviceId, out var enabled) || enabled;
            var isInputDisabled = isOnline && !isInputEnabled;
            var isLocal = entry.DeviceId == LocalDeviceId;

            var fillAlpha = (byte)(isOnline ? (isInputDisabled ? 36 : 64) : 24);
            var borderAlpha = (byte)(isOnline ? (isInputDisabled ? 160 : 245) : 120);
            var fillBrush = new SolidColorBrush(Color.FromArgb(fillAlpha, color.R, color.G, color.B));
            var borderBrush = new SolidColorBrush(Color.FromArgb(borderAlpha, color.R, color.G, color.B));

            var dashStyle = (!isOnline || isInputDisabled) ? new DashStyle([5, 4], 0) : null;
            var pen = new Pen(borderBrush, isLocal ? 2.8 : 1.6, dashStyle);

            var cornerRadius = Math.Min(8, Math.Min(rect.Width, rect.Height) * 0.12);
            context.DrawRectangle(fillBrush, pen, rect, cornerRadius, cornerRadius);

            if (rect.Width <= 44 || rect.Height <= 30)
            {
                continue;
            }

            var labelText = ScreenLabel(entry);
            var subtitleText = !isOnline
                ? AppText.Text("layout.disconnected")
                : isInputDisabled
                    ? AppText.Text("layout.inputDisabled")
                    : $"{(int)entry.Width}×{(int)entry.Height}";

            var titleBrush = (isOnline && !isInputDisabled) ? primaryTextBrush : mutedTextBrush;
            var maxTextWidth = Math.Max(20, rect.Width - 14);

            var titleFormatted = new FormattedText(
                labelText,
                CultureInfo.CurrentUICulture,
                FlowDirection.LeftToRight,
                typeface,
                12.5,
                titleBrush)
            {
                MaxTextWidth = maxTextWidth,
                TextAlignment = TextAlignment.Center,
                MaxLineCount = 2,
                Trimming = TextTrimming.CharacterEllipsis
            };

            var subFormatted = new FormattedText(
                subtitleText,
                CultureInfo.CurrentUICulture,
                FlowDirection.LeftToRight,
                subtitleTypeface,
                11,
                mutedTextBrush)
            {
                MaxTextWidth = maxTextWidth,
                TextAlignment = TextAlignment.Center,
                MaxLineCount = 1,
                Trimming = TextTrimming.CharacterEllipsis
            };

            var totalHeight = titleFormatted.Height + 3 + subFormatted.Height;
            var textTop = rect.Y + (rect.Height - totalHeight) / 2;
            var textLeft = rect.X + 7;
            context.DrawText(titleFormatted, new Point(textLeft, textTop));
            context.DrawText(subFormatted, new Point(textLeft, textTop + titleFormatted.Height + 3));
        }

        DrawCursors(context, metrics);
    }

    protected override void OnPointerPressed(PointerPressedEventArgs e)
    {
        base.OnPointerPressed(e);

        var point = e.GetPosition(this);
        var props = e.GetCurrentPoint(this).Properties;

        if (props.IsRightButtonPressed)
        {
            ShowForgetContextMenu(point);
            e.Handled = true;
            return;
        }

        if (!props.IsLeftButtonPressed)
        {
            return;
        }

        var metrics = ComputeMetrics();
        dragMetrics = metrics;
        didDragDuringGesture = false;

        foreach (var entry in entries.OrderBy(item => item.ScreenId, StringComparer.Ordinal).Reverse())
        {
            var rect = ScreenRect(entry, metrics);
            if (!rect.Contains(point))
            {
                continue;
            }

            draggingDeviceId = entry.DeviceId;
            var group = entries.Where(item => item.DeviceId == entry.DeviceId).ToList();
            dragGroupOrigins = group.ToDictionary(item => item.ScreenId, item => new Point(item.X, item.Y));
            dragAnchorCanvasPoint = new Point(
                (point.X - metrics.MarginX) / metrics.Scale + metrics.OriginX,
                (point.Y - metrics.MarginY) / metrics.Scale + metrics.OriginY);
            e.Pointer.Capture(this);
            e.Handled = true;
            return;
        }

        draggingDeviceId = null;
    }

    protected override void OnPointerMoved(PointerEventArgs e)
    {
        base.OnPointerMoved(e);
        if (draggingDeviceId is null || dragMetrics is not { } metrics || dragGroupOrigins.Count == 0)
        {
            return;
        }

        var point = e.GetPosition(this);
        var currentCanvasPoint = new Point(
            (point.X - metrics.MarginX) / metrics.Scale + metrics.OriginX,
            (point.Y - metrics.MarginY) / metrics.Scale + metrics.OriginY);

        var dx = currentCanvasPoint.X - dragAnchorCanvasPoint.X;
        var dy = currentCanvasPoint.Y - dragAnchorCanvasPoint.Y;

        foreach (var (screenId, origin) in dragGroupOrigins)
        {
            var index = entries.FindIndex(item => item.ScreenId == screenId);
            if (index < 0)
            {
                continue;
            }
            entries[index].X = origin.X + dx;
            entries[index].Y = origin.Y + dy;
        }

        didDragDuringGesture = true;
        InvalidateVisual();
    }

    protected override void OnPointerReleased(PointerReleasedEventArgs e)
    {
        base.OnPointerReleased(e);
        if (e.InitialPressMouseButton != MouseButton.Left)
        {
            return;
        }

        var deviceId = draggingDeviceId;
        draggingDeviceId = null;
        dragGroupOrigins = [];
        dragMetrics = null;
        e.Pointer.Capture(null);

        if (!didDragDuringGesture || deviceId is null)
        {
            return;
        }

        SnapGroupToTouch(deviceId);
        InvalidateVisual();
        LayoutChanged?.Invoke(entries.Select(item => item.Clone()).ToList());
    }

    private void ShowForgetContextMenu(Point location)
    {
        var metrics = dragMetrics ?? ComputeMetrics();
        var entry = entries
            .OrderBy(item => item.ScreenId, StringComparer.Ordinal)
            .Reverse()
            .FirstOrDefault(item => ScreenRect(item, metrics).Contains(location));

        if (entry is null || entry.DeviceId == LocalDeviceId || OnlineDeviceIds.Contains(entry.DeviceId))
        {
            return;
        }

        var deviceId = entry.DeviceId;
        var forgetItem = new MenuItem { Header = AppText.Text("layout.forgetDevice") };
        forgetItem.Click += (_, _) => ForgetDevice?.Invoke(deviceId);
        var menu = new ContextMenu
        {
            ItemsSource = new[] { forgetItem }
        };
        menu.Open(this);
    }

    private void DrawCursors(DrawingContext context, Metrics metrics)
    {
        foreach (var (deviceId, remote) in remoteCursorPositions)
        {
            DrawCursorDot(context, remote.CanvasPoint, metrics, ColorFor(deviceId));
        }
        if (localCursorPosition is { } canvasPos)
        {
            DrawCursorDot(context, canvasPos, metrics, Colors.White);
        }
    }

    private static void DrawCursorDot(DrawingContext context, Point canvasPos, Metrics metrics, Color fillColor)
    {
        var center = new Point(
            (canvasPos.X - metrics.OriginX) * metrics.Scale + metrics.MarginX,
            (canvasPos.Y - metrics.OriginY) * metrics.Scale + metrics.MarginY);

        var shadowBrush = new SolidColorBrush(Color.FromArgb(65, 0, 0, 0));
        context.DrawEllipse(shadowBrush, null, new Point(center.X, center.Y + 2), CursorDotRadius, CursorDotRadius);

        var fillBrush = new SolidColorBrush(fillColor);
        var outlinePen = new Pen(new SolidColorBrush(Color.FromArgb(170, 0, 0, 0)), 1.6);
        context.DrawEllipse(fillBrush, outlinePen, center, CursorDotRadius, CursorDotRadius);
    }

    private bool PruneStaleRemoteCursors()
    {
        var now = DateTime.UtcNow;
        if (now - lastRemoteCursorPruneAt < RemoteCursorPruneInterval)
        {
            return false;
        }
        lastRemoteCursorPruneAt = now;

        var cutoff = now - RemoteCursorTimeout;
        var removed = false;
        foreach (var staleId in remoteCursorPositions.Where(pair => pair.Value.LastUpdated < cutoff).Select(pair => pair.Key).ToList())
        {
            remoteCursorPositions.Remove(staleId);
            removed = true;
        }
        return removed;
    }

    private static bool PointsDiffer(Point? previous, Point? next, double minDelta)
    {
        if (previous is null || next is null)
        {
            return previous != next;
        }
        return Math.Abs(previous.Value.X - next.Value.X) >= minDelta ||
               Math.Abs(previous.Value.Y - next.Value.Y) >= minDelta;
    }

    private string ScreenLabel(ScreenLayoutEntry entry)
    {
        var suffix = entry.DeviceId.Length <= 4 ? entry.DeviceId.ToUpperInvariant() : entry.DeviceId[^4..].ToUpperInvariant();
        var resolvedName = DeviceNames.TryGetValue(entry.DeviceId, out var deviceName)
            ? deviceName
            : AppText.Format("device.unknownWithSuffix", suffix);
        var name = entry.DeviceId == LocalDeviceId
            ? $"{resolvedName} · {AppText.Text("layout.thisDevice")}"
            : resolvedName;
        if (entries.Count(item => item.DeviceId == entry.DeviceId) <= 1)
        {
            return name;
        }
        var index = ScreenIndex(entry.ScreenId);
        return index is null ? name : $"{name} #{index + 1}";
    }

    private static int? ScreenIndex(string screenId)
    {
        var hashIndex = screenId.LastIndexOf('#');
        if (hashIndex < 0)
        {
            return null;
        }
        return int.TryParse(screenId.AsSpan(hashIndex + 1), out var index) ? index : null;
    }

    private static bool RectsOverlap(Rect a, Rect b)
    {
        const double epsilon = 0.5;
        var shrunk = b.Deflate(epsilon);
        return a.Intersects(shrunk);
    }

    private void SnapGroupToTouch(string deviceId)
    {
        var memberIndices = Enumerable.Range(0, entries.Count).Where(i => entries[i].DeviceId == deviceId).ToList();
        if (memberIndices.Count == 0)
        {
            return;
        }
        var memberRects = memberIndices.Select(i => new Rect(entries[i].X, entries[i].Y, entries[i].Width, entries[i].Height)).ToList();
        var groupBounds = memberRects.Skip(1).Aggregate(memberRects[0], (acc, r) => acc.Union(r));
        var others = entries.Where(item => item.DeviceId != deviceId).Select(item => new Rect(item.X, item.Y, item.Width, item.Height)).ToList();
        if (others.Count == 0)
        {
            return;
        }

        const double touchEpsilon = 1.0;
        var overlapping = others.Any(other => memberRects.Any(rect => RectsOverlap(rect, other)));
        var touching = others.Any(other => other.Inflate(touchEpsilon).Intersects(groupBounds));
        if (touching && !overlapping)
        {
            return;
        }

        Point? bestDelta = null;
        var bestDistance = double.MaxValue;

        foreach (var other in others)
        {
            foreach (var candidateOrigin in TouchCandidates(groupBounds, other))
            {
                var delta = new Point(candidateOrigin.X - groupBounds.X, candidateOrigin.Y - groupBounds.Y);
                var distance = Math.Sqrt(delta.X * delta.X + delta.Y * delta.Y);
                if (distance >= bestDistance)
                {
                    continue;
                }
                var movedMemberRects = memberRects
                    .Select(rect => new Rect(rect.X + delta.X, rect.Y + delta.Y, rect.Width, rect.Height))
                    .ToList();
                if (others.Any(other2 => movedMemberRects.Any(rect => RectsOverlap(rect, other2))))
                {
                    continue;
                }
                bestDistance = distance;
                bestDelta = delta;
            }
        }

        if (bestDelta is not { } bestDeltaValue)
        {
            return;
        }
        foreach (var index in memberIndices)
        {
            entries[index].X += bestDeltaValue.X;
            entries[index].Y += bestDeltaValue.Y;
        }
    }

    private static IEnumerable<Point> TouchCandidates(Rect rect, Rect other)
    {
        var horizontalOverlap = Math.Min(rect.Bottom, other.Bottom) - Math.Max(rect.Top, other.Top);
        var verticalOverlap = Math.Min(rect.Right, other.Right) - Math.Max(rect.Left, other.Left);

        if (horizontalOverlap > 0 && horizontalOverlap >= verticalOverlap)
        {
            yield return new Point(other.Right, rect.Y);
            yield return new Point(other.Left - rect.Width, rect.Y);
        }
        else if (verticalOverlap > 0)
        {
            yield return new Point(rect.X, other.Bottom);
            yield return new Point(rect.X, other.Top - rect.Height);
        }
    }

    private Metrics ComputeMetrics()
    {
        if (entries.Count == 0)
        {
            return new Metrics(1, 0, 0, 0, 0);
        }

        var minX = entries.Min(item => item.X);
        var minY = entries.Min(item => item.Y);
        var maxX = entries.Max(item => item.X + item.Width);
        var maxY = entries.Max(item => item.Y + item.Height);
        var boundingWidth = Math.Max(maxX - minX, 1);
        var boundingHeight = Math.Max(maxY - minY, 1);

        const double padding = 28;
        var availableWidth = Math.Max(Bounds.Width - padding * 2, 1);
        var availableHeight = Math.Max(Bounds.Height - padding * 2, 1);
        var scale = Math.Min(availableWidth / boundingWidth, availableHeight / boundingHeight);

        var marginX = padding + Math.Max(availableWidth - boundingWidth * scale, 0) / 2;
        var marginY = padding + Math.Max(availableHeight - boundingHeight * scale, 0) / 2;
        return new Metrics(scale, minX, minY, marginX, marginY);
    }

    private static Rect ScreenRect(ScreenLayoutEntry entry, Metrics metrics)
    {
        var x = (entry.X - metrics.OriginX) * metrics.Scale + metrics.MarginX;
        var y = (entry.Y - metrics.OriginY) * metrics.Scale + metrics.MarginY;
        return new Rect(x, y, entry.Width * metrics.Scale, entry.Height * metrics.Scale);
    }

    private static Color ColorFor(string deviceId)
    {
        unchecked
        {
            var hash = 17;
            foreach (var ch in deviceId)
            {
                hash = hash * 31 + ch;
            }
            return Palette[(uint)hash % (uint)Palette.Length];
        }
    }
}
