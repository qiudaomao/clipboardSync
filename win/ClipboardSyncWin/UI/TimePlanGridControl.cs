using System;
using System.Globalization;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Media;

namespace ClipboardSyncWin.UI;

/// <summary>
/// Interactive 7 x 24 weekly sleep-prevention grid. Day 0 is Monday.
/// Clicking a block switches it; dragging switches a rectangle of blocks to the value opposite of
/// the pressed block, saving as soon as the gesture ends.
/// </summary>
internal sealed class TimePlanGridControl : Control
{
    public static readonly Color PreventColor = Color.FromRgb(0x25, 0x63, 0xEB);
    public static readonly Color AllowColorLight = Color.FromRgb(0xE2, 0xE6, 0xEE);
    public static readonly Color AllowColorDark = Color.FromRgb(0x32, 0x38, 0x46);

    private const double DayLabelWidth = 54;
    private const double HourLabelHeight = 24;

    public event Action<SleepTimePlan>? PlanChanged;

    private SleepTimePlan plan = new();
    private (int Day, int Hour)? anchorCell;
    private (int Day, int Hour)? currentCell;
    private bool paintValue;

    public TimePlanGridControl()
    {
        MinHeight = 228;
        ClipToBounds = true;
        ActualThemeVariantChanged += (_, _) => InvalidateVisual();
    }

    public SleepTimePlan Plan
    {
        get => plan;
        set
        {
            plan = value.Clone();
            if (anchorCell is null)
            {
                InvalidateVisual();
            }
        }
    }

    public void FillAll(bool prevented)
    {
        var next = new SleepTimePlan();
        for (var day = 0; day < SleepTimePlan.DayCount; day++)
        {
            for (var hour = 0; hour < SleepTimePlan.HourCount; hour++)
            {
                next.SetPrevented(prevented, day, hour);
            }
        }
        Commit(next);
    }

    public void ApplyWorkHours()
    {
        var next = new SleepTimePlan();
        for (var day = 0; day < 5; day++)
        {
            for (var hour = 9; hour < 18; hour++)
            {
                next.SetPrevented(true, day, hour);
            }
        }
        Commit(next);
    }

    public override void Render(DrawingContext context)
    {
        base.Render(context);

        var width = Bounds.Width;
        var height = Bounds.Height;
        if (width <= DayLabelWidth || height <= HourLabelHeight)
        {
            return;
        }

        var cellWidth = CellWidth;
        var cellHeight = CellHeight;
        var preview = PlanWithPreview();

        var isDark = Avalonia.Application.Current?.ActualThemeVariant == Avalonia.Styling.ThemeVariant.Dark;
        var preventBrush = new SolidColorBrush(PreventColor);
        var allowBrush = new SolidColorBrush(isDark ? AllowColorDark : AllowColorLight);
        var mutedBrush = UiHelpers.DynamicBrush("SecondaryTextBrush");
        var dayBrush = UiHelpers.DynamicBrush("PrimaryTextBrush");

        var hourTypeface = new Typeface(FontFamily.Default, FontStyle.Normal, FontWeight.Normal);
        var dayTypeface = new Typeface(FontFamily.Default, FontStyle.Normal, FontWeight.Medium);

        // Hour labels every 3 hours (00, 03, 06, ..., 21).
        for (var hour = 0; hour < SleepTimePlan.HourCount; hour += 3)
        {
            var ft = new FormattedText(
                hour.ToString("00", CultureInfo.InvariantCulture),
                CultureInfo.CurrentUICulture,
                FlowDirection.LeftToRight,
                hourTypeface,
                11,
                mutedBrush);
            var x = DayLabelWidth + hour * cellWidth + (cellWidth - ft.Width) / 2;
            var y = (HourLabelHeight - ft.Height) / 2;
            context.DrawText(ft, new Point(Math.Max(DayLabelWidth, x), y));
        }

        // Day rows and 24 hourly blocks.
        for (var day = 0; day < SleepTimePlan.DayCount; day++)
        {
            var rowTop = HourLabelHeight + day * cellHeight;
            var dayText = new FormattedText(
                AppText.Text($"timeplan.day.{day}"),
                CultureInfo.CurrentUICulture,
                FlowDirection.LeftToRight,
                dayTypeface,
                12,
                dayBrush);
            var dayX = Math.Max(0, DayLabelWidth - 10 - dayText.Width);
            var dayY = rowTop + (cellHeight - dayText.Height) / 2;
            context.DrawText(dayText, new Point(dayX, dayY));

            for (var hour = 0; hour < SleepTimePlan.HourCount; hour++)
            {
                var rect = new Rect(
                    DayLabelWidth + hour * cellWidth + 1.5,
                    rowTop + 1.5,
                    Math.Max(2, cellWidth - 3),
                    Math.Max(2, cellHeight - 3));
                var brush = preview.IsPrevented(day, hour) ? preventBrush : allowBrush;
                context.DrawRectangle(brush, null, rect, 4, 4);
            }
        }
    }

    protected override void OnPointerPressed(PointerPressedEventArgs e)
    {
        base.OnPointerPressed(e);
        if (!e.GetCurrentPoint(this).Properties.IsLeftButtonPressed)
        {
            return;
        }
        var point = e.GetPosition(this);
        if (CellAt(point) is not (int day, int hour) cell)
        {
            anchorCell = null;
            currentCell = null;
            return;
        }

        anchorCell = cell;
        currentCell = cell;
        paintValue = !plan.IsPrevented(day, hour);
        e.Pointer.Capture(this);
        InvalidateVisual();
        e.Handled = true;
    }

    protected override void OnPointerMoved(PointerEventArgs e)
    {
        base.OnPointerMoved(e);
        if (anchorCell is null)
        {
            return;
        }
        var next = ClampedCellAt(e.GetPosition(this));
        if (next == currentCell)
        {
            return;
        }
        currentCell = next;
        InvalidateVisual();
    }

    protected override void OnPointerReleased(PointerReleasedEventArgs e)
    {
        base.OnPointerReleased(e);
        if (e.InitialPressMouseButton != MouseButton.Left || anchorCell is null)
        {
            return;
        }
        var next = PlanWithPreview();
        anchorCell = null;
        currentCell = null;
        e.Pointer.Capture(null);
        Commit(next);
    }

    private void Commit(SleepTimePlan next)
    {
        if (plan.Matches(next))
        {
            InvalidateVisual();
            return;
        }
        plan = next;
        InvalidateVisual();
        PlanChanged?.Invoke(plan.Clone());
    }

    private SleepTimePlan PlanWithPreview()
    {
        if (anchorCell is not (int anchorDay, int anchorHour) || currentCell is not (int liveDay, int liveHour))
        {
            return plan;
        }

        var preview = plan.Clone();
        for (var day = Math.Min(anchorDay, liveDay); day <= Math.Max(anchorDay, liveDay); day++)
        {
            for (var hour = Math.Min(anchorHour, liveHour); hour <= Math.Max(anchorHour, liveHour); hour++)
            {
                preview.SetPrevented(paintValue, day, hour);
            }
        }
        return preview;
    }

    private double CellWidth => Math.Max(1.0, (Bounds.Width - DayLabelWidth) / SleepTimePlan.HourCount);
    private double CellHeight => Math.Max(1.0, (Bounds.Height - HourLabelHeight) / SleepTimePlan.DayCount);

    private (int Day, int Hour)? CellAt(Point point)
    {
        if (point.X < DayLabelWidth || point.Y < HourLabelHeight)
        {
            return null;
        }
        var hour = (int)((point.X - DayLabelWidth) / CellWidth);
        var day = (int)((point.Y - HourLabelHeight) / CellHeight);
        if (hour < 0 || hour >= SleepTimePlan.HourCount || day < 0 || day >= SleepTimePlan.DayCount)
        {
            return null;
        }
        return (day, hour);
    }

    private (int Day, int Hour) ClampedCellAt(Point point)
    {
        var hour = (int)Math.Floor((point.X - DayLabelWidth) / CellWidth);
        var day = (int)Math.Floor((point.Y - HourLabelHeight) / CellHeight);
        return (
            Math.Clamp(day, 0, SleepTimePlan.DayCount - 1),
            Math.Clamp(hour, 0, SleepTimePlan.HourCount - 1));
    }
}
