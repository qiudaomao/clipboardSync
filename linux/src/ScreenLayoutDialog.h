#pragma once

#include "InputModels.h"

#include <QDialog>
#include <QHash>
#include <QSet>
#include <QWidget>

class QLabel;

// Reusable HiDPI interactive screen-layout canvas embedded both in the main window's
// Screen Layout page and inside ScreenLayoutDialog (for tests / standalone usage).
class ScreenLayoutCanvas final : public QWidget {
    Q_OBJECT
public:
    explicit ScreenLayoutCanvas(QWidget *parent = nullptr);

    void updateLayout(const QList<ScreenLayoutEntry> &entries, const QString &localDeviceId,
        const QHash<QString, QString> &deviceNames, const QSet<QString> &onlineDeviceIds,
        const QHash<QString, bool> &deviceEnabled);
    void setLocalCursor(const QString &screenId, double normalizedX, double normalizedY);
    void updateRemoteCursor(const QString &deviceId, const QString &screenId,
        double normalizedX, double normalizedY);
    void autoArrange();

    static QPointF snapDeltaForGroup(const QList<ScreenLayoutEntry> &entries, const QString &deviceId);

    QSize sizeHint() const override { return {680, 420}; }

signals:
    void layoutChanged(const QList<ScreenLayoutEntry> &entries);
    void forgetDeviceRequested(const QString &deviceId);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;

private:
    struct CursorDot {
        QString screenId;
        double normalizedX = 0;
        double normalizedY = 0;
    };

    QRectF canvasBounds() const;
    double canvasScale() const;
    QPointF canvasOrigin() const;
    QRectF widgetRectFor(const ScreenLayoutEntry &entry) const;
    QString deviceAt(const QPointF &widgetPoint) const;
    QColor deviceColor(const QString &deviceId) const;
    QString screenLabel(const ScreenLayoutEntry &entry) const;

    QList<ScreenLayoutEntry> entries_;
    QString localDeviceId_;
    QHash<QString, QString> deviceNames_;
    QSet<QString> onlineDeviceIds_;
    QHash<QString, bool> deviceEnabled_;
    CursorDot localCursor_;
    QHash<QString, CursorDot> remoteCursors_;

    QString draggingDeviceId_;
    QPointF dragStartWidgetPos_;
    QHash<QString, QPointF> dragStartPositions_;
};

// Standalone dialog wrapper kept for unit tests and legacy call sites.
class ScreenLayoutDialog final : public QDialog {
    Q_OBJECT
public:
    explicit ScreenLayoutDialog(QWidget *parent = nullptr);

    void updateLayout(const QList<ScreenLayoutEntry> &entries, const QString &localDeviceId,
        const QHash<QString, QString> &deviceNames, const QSet<QString> &onlineDeviceIds,
        const QHash<QString, bool> &deviceEnabled);
    void setLocalCursor(const QString &screenId, double normalizedX, double normalizedY);
    void updateRemoteCursor(const QString &deviceId, const QString &screenId,
        double normalizedX, double normalizedY);

    static QPointF snapDeltaForGroup(const QList<ScreenLayoutEntry> &entries, const QString &deviceId);

signals:
    void layoutChanged(const QList<ScreenLayoutEntry> &entries);
    void forgetDeviceRequested(const QString &deviceId);

private:
    ScreenLayoutCanvas *canvas_ = nullptr;
    QLabel *hint_ = nullptr;
};
