#include "ScreenLayoutDialog.h"

#include <QContextMenuEvent>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

namespace {
constexpr double CanvasMargin = 28.0;

bool rectsOverlap(const QRectF &a, const QRectF &b)
{
    constexpr double epsilon = 0.5;
    return a.intersects(b.adjusted(epsilon, epsilon, -epsilon, -epsilon));
}

QList<QPointF> touchCandidates(const QRectF &rect, const QRectF &other)
{
    const double horizontalOverlap = std::min(rect.bottom(), other.bottom()) - std::max(rect.top(), other.top());
    const double verticalOverlap = std::min(rect.right(), other.right()) - std::max(rect.left(), other.left());
    QList<QPointF> candidates;
    if (horizontalOverlap > 0 && horizontalOverlap >= verticalOverlap) {
        candidates.append(QPointF(other.right(), rect.y()));
        candidates.append(QPointF(other.left() - rect.width(), rect.y()));
    } else if (verticalOverlap > 0) {
        candidates.append(QPointF(rect.x(), other.bottom()));
        candidates.append(QPointF(rect.x(), other.top() - rect.height()));
    }
    return candidates;
}

const QList<QColor> &devicePalette()
{
    static const QList<QColor> palette = {
        QColor(0, 122, 255), QColor(52, 199, 89), QColor(255, 149, 0),
        QColor(175, 82, 222), QColor(56, 189, 248), QColor(244, 63, 94),
        QColor(234, 179, 8), QColor(239, 68, 68), QColor(99, 102, 241),
        QColor(162, 132, 94)
    };
    return palette;
}
}

ScreenLayoutCanvas::ScreenLayoutCanvas(QWidget *parent) : QWidget(parent)
{
    setMinimumSize(360, 260);
    setMouseTracking(false);
}

void ScreenLayoutCanvas::updateLayout(const QList<ScreenLayoutEntry> &entries, const QString &localDeviceId,
    const QHash<QString, QString> &deviceNames, const QSet<QString> &onlineDeviceIds,
    const QHash<QString, bool> &deviceEnabled)
{
    if (!draggingDeviceId_.isEmpty())
        return;
    entries_ = entries;
    localDeviceId_ = localDeviceId;
    deviceNames_ = deviceNames;
    onlineDeviceIds_ = onlineDeviceIds;
    deviceEnabled_ = deviceEnabled;
    update();
}

void ScreenLayoutCanvas::setLocalCursor(const QString &screenId, double normalizedX, double normalizedY)
{
    localCursor_ = CursorDot{screenId, normalizedX, normalizedY};
    update();
}

void ScreenLayoutCanvas::updateRemoteCursor(const QString &deviceId, const QString &screenId,
    double normalizedX, double normalizedY)
{
    remoteCursors_.insert(deviceId, CursorDot{screenId, normalizedX, normalizedY});
    update();
}

void ScreenLayoutCanvas::autoArrange()
{
    QStringList deviceIds;
    for (const auto &entry : entries_) {
        if (!deviceIds.contains(entry.deviceId))
            deviceIds.append(entry.deviceId);
    }
    std::sort(deviceIds.begin(), deviceIds.end(), [this](const QString &a, const QString &b) {
        if (a == localDeviceId_) return true;
        if (b == localDeviceId_) return false;
        return deviceNames_.value(a, a).compare(deviceNames_.value(b, b), Qt::CaseInsensitive) < 0;
    });

    double nextX = 0.0;
    for (const QString &deviceId : deviceIds) {
        double minX = std::numeric_limits<double>::max();
        double minY = std::numeric_limits<double>::max();
        double maxX = std::numeric_limits<double>::lowest();
        bool found = false;
        for (const auto &entry : entries_) {
            if (entry.deviceId != deviceId)
                continue;
            found = true;
            minX = std::min(minX, entry.x);
            minY = std::min(minY, entry.y);
            maxX = std::max(maxX, entry.x + entry.width);
        }
        if (!found)
            continue;
        for (auto &entry : entries_) {
            if (entry.deviceId != deviceId)
                continue;
            entry.x = nextX + (entry.x - minX);
            entry.y -= minY;
        }
        nextX += (maxX - minX);
    }

    update();
    if (!entries_.isEmpty())
        emit layoutChanged(entries_);
}

QRectF ScreenLayoutCanvas::canvasBounds() const
{
    QRectF bounds;
    for (const auto &entry : entries_)
        bounds = bounds.isNull() ? entry.rect() : bounds.united(entry.rect());
    return bounds.isNull() ? QRectF(0, 0, 1, 1) : bounds;
}

double ScreenLayoutCanvas::canvasScale() const
{
    const QRectF bounds = canvasBounds();
    const double availableWidth = std::max(width() - 2 * CanvasMargin, 50.0);
    const double availableHeight = std::max(height() - 2 * CanvasMargin, 50.0);
    return std::min(availableWidth / bounds.width(), availableHeight / bounds.height());
}

QPointF ScreenLayoutCanvas::canvasOrigin() const
{
    const QRectF bounds = canvasBounds();
    const double scale = canvasScale();
    return QPointF((width() - bounds.width() * scale) / 2.0 - bounds.left() * scale,
        (height() - bounds.height() * scale) / 2.0 - bounds.top() * scale);
}

QRectF ScreenLayoutCanvas::widgetRectFor(const ScreenLayoutEntry &entry) const
{
    const double scale = canvasScale();
    const QPointF origin = canvasOrigin();
    return QRectF(origin.x() + entry.x * scale, origin.y() + entry.y * scale,
        entry.width * scale, entry.height * scale);
}

QString ScreenLayoutCanvas::deviceAt(const QPointF &widgetPoint) const
{
    for (int i = entries_.size() - 1; i >= 0; --i) {
        if (widgetRectFor(entries_.at(i)).contains(widgetPoint))
            return entries_.at(i).deviceId;
    }
    return QString();
}

QColor ScreenLayoutCanvas::deviceColor(const QString &deviceId) const
{
    const auto &pal = devicePalette();
    if (deviceId == localDeviceId_)
        return pal.at(0);
    const uint hash = qHash(deviceId);
    return pal.at(static_cast<int>(hash % static_cast<uint>(pal.size())));
}

QString ScreenLayoutCanvas::screenLabel(const ScreenLayoutEntry &entry) const
{
    const QString suffix = entry.deviceId.size() <= 4
        ? entry.deviceId.toUpper()
        : entry.deviceId.right(4).toUpper();
    QString name = deviceNames_.value(entry.deviceId, QStringLiteral("Unknown Device · %1").arg(suffix));
    if (entry.deviceId == localDeviceId_)
        name += QStringLiteral(" · This Device");

    int deviceScreenCount = 0;
    for (const auto &other : entries_) {
        if (other.deviceId == entry.deviceId)
            ++deviceScreenCount;
    }
    if (deviceScreenCount <= 1)
        return name;
    bool ok = false;
    const int idx = entry.screenId.section(u'#', -1).toInt(&ok);
    return ok ? QStringLiteral("%1 #%2").arg(name).arg(idx + 1) : name;
}

void ScreenLayoutCanvas::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    const bool dark = palette().color(QPalette::Window).lightness() < 128;
    const QColor canvasBg = dark ? QColor(0x16, 0x19, 0x20) : QColor(0xF8, 0xFA, 0xFC);
    const QColor dotColor = dark ? QColor(0x32, 0x38, 0x46, 120) : QColor(0xCB, 0xD5, 0xE1, 140);
    const QColor primaryText = dark ? QColor(0xF3, 0xF4, 0xF6) : QColor(0x18, 0x1C, 0x24);
    const QColor mutedText = dark ? QColor(0x9A, 0xA3, 0xB2) : QColor(0x5F, 0x6A, 0x7D);

    painter.fillRect(rect(), canvasBg);

    // Subtle orientation dot grid matching Windows Avalonia canvas.
    painter.setPen(Qt::NoPen);
    painter.setBrush(dotColor);
    constexpr int gridStep = 24;
    for (int gx = gridStep; gx < width(); gx += gridStep) {
        for (int gy = gridStep; gy < height(); gy += gridStep)
            painter.drawRect(QRectF(gx - 0.75, gy - 0.75, 1.5, 1.5));
    }

    for (const auto &entry : entries_) {
        const QRectF rect = widgetRectFor(entry);
        const bool online = onlineDeviceIds_.contains(entry.deviceId);
        const bool enabled = deviceEnabled_.value(entry.deviceId, true);
        const bool inputDisabled = online && !enabled;
        const bool isLocal = entry.deviceId == localDeviceId_;
        const QColor base = deviceColor(entry.deviceId);

        QColor fill = base;
        fill.setAlpha(online ? (inputDisabled ? 36 : 64) : 24);
        QColor border = base;
        border.setAlpha(online ? (inputDisabled ? 160 : 245) : 120);

        QPen pen(border, isLocal ? 2.8 : 1.6);
        if (!online || inputDisabled)
            pen.setStyle(Qt::DashLine);

        const double radius = std::min(8.0, std::min(rect.width(), rect.height()) * 0.12);
        painter.setBrush(fill);
        painter.setPen(pen);
        painter.drawRoundedRect(rect, radius, radius);

        if (rect.width() <= 44 || rect.height() <= 30)
            continue;

        QString subtitle;
        if (!online)
            subtitle = QStringLiteral("Disconnected");
        else if (inputDisabled)
            subtitle = QStringLiteral("Input Sharing Off");
        else
            subtitle = QStringLiteral("%1×%2").arg(entry.width).arg(entry.height);

        const QString title = screenLabel(entry);
        QFont titleFont = font();
        titleFont.setPointSizeF(9.5);
        titleFont.setWeight(QFont::DemiBold);
        QFont subFont = font();
        subFont.setPointSizeF(8.5);

        const QRectF textArea = rect.adjusted(6, 4, -6, -4);
        const QRectF titleBox(textArea.left(), textArea.center().y() - 18, textArea.width(), 20);
        const QRectF subBox(textArea.left(), textArea.center().y() + 2, textArea.width(), 16);

        painter.setFont(titleFont);
        painter.setPen((online && !inputDisabled) ? primaryText : mutedText);
        painter.drawText(titleBox, Qt::AlignHCenter | Qt::AlignBottom,
            painter.fontMetrics().elidedText(title, Qt::ElideRight, static_cast<int>(titleBox.width())));

        painter.setFont(subFont);
        painter.setPen(mutedText);
        painter.drawText(subBox, Qt::AlignHCenter | Qt::AlignTop,
            painter.fontMetrics().elidedText(subtitle, Qt::ElideRight, static_cast<int>(subBox.width())));
    }

    const auto drawDot = [this, &painter](const CursorDot &dot, const QColor &fillColor) {
        for (const auto &entry : entries_) {
            if (entry.screenId != dot.screenId)
                continue;
            const QRectF rect = widgetRectFor(entry);
            const QPointF pt(rect.left() + dot.normalizedX * rect.width(),
                rect.top() + dot.normalizedY * rect.height());
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(0, 0, 0, 65));
            painter.drawEllipse(QPointF(pt.x(), pt.y() + 2.0), 6.5, 6.5);
            painter.setPen(QPen(QColor(0, 0, 0, 170), 1.5));
            painter.setBrush(fillColor);
            painter.drawEllipse(pt, 6.5, 6.5);
        }
    };
    for (auto it = remoteCursors_.cbegin(); it != remoteCursors_.cend(); ++it)
        drawDot(it.value(), deviceColor(it.key()));
    if (!localCursor_.screenId.isEmpty())
        drawDot(localCursor_, Qt::white);
}

void ScreenLayoutCanvas::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(event);
        return;
    }
    const QString deviceId = deviceAt(event->position());
    if (deviceId.isEmpty())
        return;
    draggingDeviceId_ = deviceId;
    dragStartWidgetPos_ = event->position();
    dragStartPositions_.clear();
    for (const auto &entry : entries_)
        if (entry.deviceId == deviceId)
            dragStartPositions_.insert(entry.screenId, QPointF(entry.x, entry.y));
}

void ScreenLayoutCanvas::mouseMoveEvent(QMouseEvent *event)
{
    if (draggingDeviceId_.isEmpty())
        return;
    const double scale = canvasScale();
    const QPointF deltaCanvas = (event->position() - dragStartWidgetPos_) / scale;
    for (auto &entry : entries_) {
        const auto start = dragStartPositions_.constFind(entry.screenId);
        if (start == dragStartPositions_.constEnd())
            continue;
        entry.x = start->x() + deltaCanvas.x();
        entry.y = start->y() + deltaCanvas.y();
    }
    update();
}

void ScreenLayoutCanvas::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || draggingDeviceId_.isEmpty()) {
        QWidget::mouseReleaseEvent(event);
        return;
    }
    const QString draggedId = draggingDeviceId_;
    draggingDeviceId_.clear();
    const QPointF snap = snapDeltaForGroup(entries_, draggedId);
    QList<ScreenLayoutEntry> moved;
    for (auto &entry : entries_) {
        if (entry.deviceId != draggedId)
            continue;
        entry.x += snap.x();
        entry.y += snap.y();
        moved.append(entry);
    }
    update();
    if (!moved.isEmpty())
        emit layoutChanged(moved);
}

QPointF ScreenLayoutCanvas::snapDeltaForGroup(const QList<ScreenLayoutEntry> &entries, const QString &deviceId)
{
    QList<QRectF> memberRects;
    QList<QRectF> others;
    QRectF groupBounds;
    for (const auto &entry : entries) {
        if (entry.deviceId == deviceId) {
            memberRects.append(entry.rect());
            groupBounds = groupBounds.isNull() ? entry.rect() : groupBounds.united(entry.rect());
        } else {
            others.append(entry.rect());
        }
    }
    if (memberRects.isEmpty() || others.isEmpty())
        return QPointF(0, 0);

    const bool overlapping = std::any_of(others.cbegin(), others.cend(), [&memberRects](const QRectF &other) {
        return std::any_of(memberRects.cbegin(), memberRects.cend(),
            [&other](const QRectF &rect) { return rectsOverlap(rect, other); });
    });
    constexpr double touchEpsilon = 1.0;
    const bool touching = std::any_of(others.cbegin(), others.cend(), [&groupBounds](const QRectF &other) {
        return other.adjusted(-touchEpsilon, -touchEpsilon, touchEpsilon, touchEpsilon).intersects(groupBounds);
    });
    if (touching && !overlapping)
        return QPointF(0, 0);

    std::optional<QPointF> bestDelta;
    double bestDistance = std::numeric_limits<double>::max();
    for (const QRectF &other : others) {
        for (const QPointF &candidateOrigin : touchCandidates(groupBounds, other)) {
            const QPointF delta = candidateOrigin - groupBounds.topLeft();
            const double distance = std::hypot(delta.x(), delta.y());
            if (distance >= bestDistance)
                continue;
            const bool collides = std::any_of(others.cbegin(), others.cend(), [&](const QRectF &other2) {
                return std::any_of(memberRects.cbegin(), memberRects.cend(), [&](const QRectF &rect) {
                    return rectsOverlap(rect.translated(delta), other2);
                });
            });
            if (collides)
                continue;
            bestDistance = distance;
            bestDelta = delta;
        }
    }
    return bestDelta.value_or(QPointF(0, 0));
}

void ScreenLayoutCanvas::contextMenuEvent(QContextMenuEvent *event)
{
    const QString deviceId = deviceAt(event->pos());
    // Only offer Forget for offline peer devices (consistent with macOS & Windows).
    if (deviceId.isEmpty() || deviceId == localDeviceId_ || onlineDeviceIds_.contains(deviceId))
        return;
    const QString name = deviceNames_.value(deviceId, QStringLiteral("Offline Device"));
    QMenu menu(this);
    QAction *forget = menu.addAction(QStringLiteral("Forget This Device"));
    if (menu.exec(event->globalPos()) != forget)
        return;
    if (QMessageBox::question(this, QStringLiteral("Forget This Device"),
            QStringLiteral("Forget %1 and remove its saved screens from the shared layout?").arg(name))
        != QMessageBox::Yes)
        return;
    emit forgetDeviceRequested(deviceId);
}

// Standalone dialog wrapper
ScreenLayoutDialog::ScreenLayoutDialog(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(QStringLiteral("Screen Layout"));
    resize(640, 440);
    setMinimumSize(420, 320);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(8);
    canvas_ = new ScreenLayoutCanvas(this);
    connect(canvas_, &ScreenLayoutCanvas::layoutChanged, this, &ScreenLayoutDialog::layoutChanged);
    connect(canvas_, &ScreenLayoutCanvas::forgetDeviceRequested, this, &ScreenLayoutDialog::forgetDeviceRequested);
    layout->addWidget(canvas_, 1);
    hint_ = new QLabel(QStringLiteral(
        "Drag screens to match your desk. Right-click an offline device to forget it."));
    hint_->setWordWrap(true);
    hint_->setAlignment(Qt::AlignHCenter);
    layout->addWidget(hint_);
}

void ScreenLayoutDialog::updateLayout(const QList<ScreenLayoutEntry> &entries, const QString &localDeviceId,
    const QHash<QString, QString> &deviceNames, const QSet<QString> &onlineDeviceIds,
    const QHash<QString, bool> &deviceEnabled)
{
    canvas_->updateLayout(entries, localDeviceId, deviceNames, onlineDeviceIds, deviceEnabled);
}

void ScreenLayoutDialog::setLocalCursor(const QString &screenId, double normalizedX, double normalizedY)
{
    canvas_->setLocalCursor(screenId, normalizedX, normalizedY);
}

void ScreenLayoutDialog::updateRemoteCursor(const QString &deviceId, const QString &screenId,
    double normalizedX, double normalizedY)
{
    canvas_->updateRemoteCursor(deviceId, screenId, normalizedX, normalizedY);
}

QPointF ScreenLayoutDialog::snapDeltaForGroup(const QList<ScreenLayoutEntry> &entries, const QString &deviceId)
{
    return ScreenLayoutCanvas::snapDeltaForGroup(entries, deviceId);
}
