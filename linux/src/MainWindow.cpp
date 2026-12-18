#include "MainWindow.h"

#include "ScreenLayoutDialog.h"
#include "TimePlanDialog.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QEvent>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>

#include <algorithm>

namespace {

enum class NavGlyph { Overview, History, Layout, PortForward, Sleep, Settings, Updates };

QFrame *makeCard(QWidget *parent = nullptr)
{
    auto *card = new QFrame(parent);
    card->setObjectName(QStringLiteral("card"));
    card->setFrameShape(QFrame::NoFrame);
    return card;
}

QFrame *makeSubtleCard(QWidget *parent = nullptr)
{
    auto *card = new QFrame(parent);
    card->setObjectName(QStringLiteral("subtleCard"));
    card->setFrameShape(QFrame::NoFrame);
    return card;
}

QLabel *makePageTitle(const QString &text, QWidget *parent = nullptr)
{
    auto *l = new QLabel(text, parent);
    l->setObjectName(QStringLiteral("pageTitle"));
    return l;
}

QLabel *makeCardTitle(const QString &text, QWidget *parent = nullptr)
{
    auto *l = new QLabel(text, parent);
    l->setObjectName(QStringLiteral("cardTitle"));
    return l;
}

QLabel *makeMuted(const QString &text, bool wrap = true, QWidget *parent = nullptr)
{
    auto *l = new QLabel(text, parent);
    l->setObjectName(QStringLiteral("mutedLabel"));
    l->setWordWrap(wrap);
    return l;
}

QPushButton *makePrimaryBtn(const QString &text, QWidget *parent = nullptr)
{
    auto *b = new QPushButton(text, parent);
    b->setObjectName(QStringLiteral("primaryBtn"));
    b->setCursor(Qt::PointingHandCursor);
    return b;
}

QPushButton *makeSecondaryBtn(const QString &text, QWidget *parent = nullptr)
{
    auto *b = new QPushButton(text, parent);
    b->setObjectName(QStringLiteral("secondaryBtn"));
    b->setCursor(Qt::PointingHandCursor);
    return b;
}

QScrollArea *wrapScrollable(QWidget *content, QWidget *parent = nullptr)
{
    auto *scroll = new QScrollArea(parent);
    scroll->setObjectName(QStringLiteral("pageScroll"));
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(content);
    return scroll;
}

void clearLayout(QLayout *layout)
{
    while (QLayoutItem *item = layout->takeAt(0)) {
        if (QWidget *w = item->widget())
            w->deleteLater();
        if (QLayout *sub = item->layout())
            clearLayout(sub);
        delete item;
    }
}

void drawNavGlyph(QPainter &p, const QRectF &rect, NavGlyph glyph, const QColor &color)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const double s = rect.width() / 24.0;
    p.translate(rect.topLeft());
    p.scale(s, s);

    QPen pen(color, 1.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);

    switch (glyph) {
    case NavGlyph::Overview: {
        QPainterPath house;
        house.moveTo(3, 10);
        house.lineTo(12, 3);
        house.lineTo(21, 10);
        house.lineTo(21, 20);
        house.lineTo(15, 20);
        house.lineTo(15, 14);
        house.lineTo(9, 14);
        house.lineTo(9, 20);
        house.lineTo(3, 20);
        house.closeSubpath();
        p.drawPath(house);
        break;
    }
    case NavGlyph::History:
        p.drawRoundedRect(QRectF(5, 5, 14, 16), 2.5, 2.5);
        p.drawRoundedRect(QRectF(9, 3, 6, 4), 1.5, 1.5);
        p.drawLine(QPointF(9, 12), QPointF(15, 12));
        p.drawLine(QPointF(9, 16), QPointF(13, 16));
        break;
    case NavGlyph::Layout:
        p.drawRoundedRect(QRectF(3, 4, 18, 13), 2.2, 2.2);
        p.drawLine(QPointF(8, 21), QPointF(16, 21));
        p.drawLine(QPointF(12, 17), QPointF(12, 21));
        break;
    case NavGlyph::PortForward:
        p.drawLine(QPointF(3, 14), QPointF(17, 14));
        p.drawLine(QPointF(7, 10), QPointF(3, 14));
        p.drawLine(QPointF(7, 18), QPointF(3, 14));
        p.drawLine(QPointF(21, 10), QPointF(7, 10));
        p.drawLine(QPointF(17, 6), QPointF(21, 10));
        p.drawLine(QPointF(17, 14), QPointF(21, 10));
        break;
    case NavGlyph::Sleep: {
        QPainterPath moon;
        moon.moveTo(19.5, 13.5);
        moon.arcTo(QRectF(4, 4, 16, 16), -15, -245);
        moon.quadTo(12, 14, 19.5, 13.5);
        p.drawPath(moon);
        break;
    }
    case NavGlyph::Settings:
        p.drawEllipse(QPointF(12, 12), 3.3, 3.3);
        p.drawEllipse(QPointF(12, 12), 7.5, 7.5);
        for (int i = 0; i < 4; ++i) {
            const double angle = i * 45.0;
            p.save();
            p.translate(12, 12);
            p.rotate(angle);
            p.drawLine(QPointF(0, -10.0), QPointF(0, -7.8));
            p.drawLine(QPointF(0, 7.8), QPointF(0, 10.0));
            p.restore();
        }
        break;
    case NavGlyph::Updates:
        p.drawEllipse(QPointF(12, 12), 9.0, 9.0);
        p.drawLine(QPointF(12, 11), QPointF(12, 16));
        p.drawPoint(QPointF(12, 8));
        break;
    }
    p.restore();
}

class HaloStatusDot final : public QWidget {
public:
    explicit HaloStatusDot(QWidget *parent = nullptr) : QWidget(parent) { setFixedSize(14, 14); }
    void setColor(const QColor &c) { color_ = c; update(); }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QColor halo = color_;
        halo.setAlpha(68);
        p.setPen(Qt::NoPen);
        p.setBrush(halo);
        p.drawEllipse(QPointF(7, 7), 7, 7);
        p.setBrush(color_);
        p.drawEllipse(QPointF(7, 7), 4, 4);
    }
private:
    QColor color_{0x9A, 0xA3, 0xB2};
};

} // namespace

// Custom polished Windows 11-style sidebar nav button with left 3x16 accent pill,
// crisp vector outline icon, label, and optional right-aligned badge/status dot.
class MainWindow::NavButton final : public QPushButton {
public:
    NavButton(const QString &label, NavGlyph glyph, QWidget *parent = nullptr)
        : QPushButton(parent), label_(label), glyph_(glyph)
    {
        setCursor(Qt::PointingHandCursor);
        setFixedHeight(38);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setCheckable(true);
    }

    void setDarkMode(bool dark) { dark_ = dark; update(); }
    void setBadgeText(const QString &text, bool accentGreen = false) {
        badgeText_ = text;
        badgeGreen_ = accentGreen;
        update();
    }
    void setIndicatorDot(const QColor &color) { dotColor_ = color; update(); }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);

        const bool active = isChecked();
        const bool hovered = underMouse();
        const QRectF r = rect().adjusted(0.5, 0.5, -0.5, -0.5);

        const QColor activeBg = dark_ ? QColor(0x28, 0x2E, 0x3C) : QColor(0xFF, 0xFF, 0xFF);
        const QColor activeBorder = dark_ ? QColor(0x38, 0x41, 0x54) : QColor(0xDC, 0xE2, 0xEC);
        const QColor hoverBg = dark_ ? QColor(0x25, 0x2A, 0x35) : QColor(0xE6, 0xEA, 0xF2);
        const QColor accent = dark_ ? QColor(0x3B, 0x82, 0xF6) : QColor(0x25, 0x63, 0xEB);
        const QColor primaryText = dark_ ? QColor(0xF3, 0xF4, 0xF6) : QColor(0x18, 0x1C, 0x24);
        const QColor mutedText = dark_ ? QColor(0x9A, 0xA3, 0xB2) : QColor(0x5F, 0x6A, 0x7D);

        if (active) {
            p.setBrush(activeBg);
            p.setPen(QPen(activeBorder, 1.0));
            p.drawRoundedRect(r, 8, 8);
            // Left 3x16 rounded accent indicator pill
            p.setPen(Qt::NoPen);
            p.setBrush(accent);
            p.drawRoundedRect(QRectF(4.5, (height() - 16.0) / 2.0, 3.0, 16.0), 1.5, 1.5);
        } else if (hovered) {
            p.setPen(Qt::NoPen);
            p.setBrush(hoverBg);
            p.drawRoundedRect(r, 8, 8);
        }

        const QColor iconColor = active ? accent : (hovered ? primaryText : mutedText);
        drawNavGlyph(p, QRectF(14.0, (height() - 16.0) / 2.0, 16.0, 16.0), glyph_, iconColor);

        QFont f = font();
        f.setPointSizeF(9.8);
        f.setWeight(active ? QFont::DemiBold : QFont::Medium);
        p.setFont(f);
        p.setPen(active || hovered ? primaryText : mutedText);

        int rightReserve = 10;
        if (!badgeText_.isEmpty()) {
            QFont bf = font();
            bf.setPointSizeF(8.2);
            bf.setWeight(QFont::DemiBold);
            const QFontMetrics fm(bf);
            const int bw = std::max(20, fm.horizontalAdvance(badgeText_) + 12);
            const QRectF badgeRect(width() - bw - 10, (height() - 18.0) / 2.0, bw, 18.0);
            const QColor bg = badgeGreen_
                ? (dark_ ? QColor(0x14, 0x33, 0x22) : QColor(0xDC, 0xFC, 0xE7))
                : (dark_ ? QColor(0x2D, 0x33, 0x42) : QColor(0xE5, 0xE9, 0xF1));
            const QColor fg = badgeGreen_
                ? (dark_ ? QColor(0x22, 0xC5, 0x5E) : QColor(0x16, 0xA3, 0x4A))
                : mutedText;
            p.setPen(Qt::NoPen);
            p.setBrush(bg);
            p.drawRoundedRect(badgeRect, 9, 9);
            p.setFont(bf);
            p.setPen(fg);
            p.drawText(badgeRect, Qt::AlignCenter, badgeText_);
            rightReserve = bw + 18;
        } else if (dotColor_.isValid()) {
            p.setPen(Qt::NoPen);
            p.setBrush(dotColor_);
            p.drawEllipse(QPointF(width() - 14.0, height() / 2.0), 3.5, 3.5);
            rightReserve = 24;
        }

        p.setFont(f);
        p.setPen(active || hovered ? primaryText : mutedText);
        const QRect textRect(40, 0, width() - 40 - rightReserve, height());
        p.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft,
            p.fontMetrics().elidedText(label_, Qt::ElideRight, textRect.width()));
    }

private:
    QString label_;
    NavGlyph glyph_;
    bool dark_ = false;
    QString badgeText_;
    bool badgeGreen_ = false;
    QColor dotColor_;
};

MainWindow::MainWindow(bool hideToTrayOnClose, QWidget *parent)
    : QMainWindow(parent), hideToTray_(hideToTrayOnClose)
{
    setWindowTitle(QStringLiteral("Clipboard Sync"));
    resize(1040, 710);
    setMinimumSize(860, 580);

    auto *root = new QWidget(this);
    root->setObjectName(QStringLiteral("appRoot"));
    auto *rootLayout = new QHBoxLayout(root);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    pages_ = new QStackedWidget(root);
    pages_->setObjectName(QStringLiteral("pageHost"));
    pages_->addWidget(buildOverviewPage());
    pages_->addWidget(buildHistoryPage());
    pages_->addWidget(buildLayoutPage());
    pages_->addWidget(buildPortForwardPage());
    pages_->addWidget(buildSleepPage());
    pages_->addWidget(buildSettingsPage());
    pages_->addWidget(buildUpdatesPage());

    rootLayout->addWidget(buildSidebar());
    rootLayout->addWidget(pages_, 1);
    setCentralWidget(root);

    filesPollTimer_ = new QTimer(this);
    filesPollTimer_->setInterval(1200);
    connect(filesPollTimer_, &QTimer::timeout, this, [this] {
        if (isVisible() && activeSection_ == Section::Overview)
            emit clipboardFilesPollRequested();
    });
    filesPollTimer_->start();

    applyThemeStylesheet();
    navigateTo(Section::Overview);
}

QWidget *MainWindow::buildSidebar()
{
    auto *sidebar = new QFrame(this);
    sidebar->setObjectName(QStringLiteral("sidebar"));
    sidebar->setFixedWidth(244);

    auto *col = new QVBoxLayout(sidebar);
    col->setContentsMargins(10, 16, 10, 12);
    col->setSpacing(4);

    // Brand header
    auto *brandRow = new QHBoxLayout;
    brandRow->setContentsMargins(6, 0, 6, 10);
    brandRow->setSpacing(10);
    auto *logo = new QLabel(sidebar);
    const QPixmap logoPix(QStringLiteral(":/icons/app-icon.png"));
    if (!logoPix.isNull())
        logo->setPixmap(logoPix.scaled(34, 34, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    logo->setFixedSize(34, 34);

    auto *brandTextCol = new QVBoxLayout;
    brandTextCol->setContentsMargins(0, 0, 0, 0);
    brandTextCol->setSpacing(2);
    auto *appName = new QLabel(QStringLiteral("Clipboard Sync"), sidebar);
    appName->setObjectName(QStringLiteral("brandTitle"));
    auto *verChip = new QLabel(QStringLiteral("v%1").arg(QCoreApplication::applicationVersion()), sidebar);
    verChip->setObjectName(QStringLiteral("versionChip"));
    verChip->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    brandTextCol->addWidget(appName);
    brandTextCol->addWidget(verChip);

    brandRow->addWidget(logo);
    brandRow->addLayout(brandTextCol, 1);
    col->addLayout(brandRow);

    auto addNav = [&](Section section, const QString &title, NavGlyph glyph) {
        auto *btn = new NavButton(title, glyph, sidebar);
        connect(btn, &QPushButton::clicked, this, [this, section] { navigateTo(section); });
        navButtons_.insert(section, btn);
        col->addWidget(btn);
    };

    auto addDivider = [&]() {
        auto *line = new QFrame(sidebar);
        line->setObjectName(QStringLiteral("navDivider"));
        line->setFixedHeight(1);
        auto *wrap = new QWidget(sidebar);
        auto *wl = new QVBoxLayout(wrap);
        wl->setContentsMargins(10, 6, 10, 6);
        wl->addWidget(line);
        col->addWidget(wrap);
    };

    addNav(Section::Overview, QStringLiteral("Overview"), NavGlyph::Overview);
    addNav(Section::ClipboardHistory, QStringLiteral("Clipboard"), NavGlyph::History);
    addNav(Section::ScreenLayout, QStringLiteral("Screen Layout"), NavGlyph::Layout);
    addDivider();
    addNav(Section::PortForward, QStringLiteral("Port Forward"), NavGlyph::PortForward);
    addNav(Section::SleepPrevention, QStringLiteral("Prevent Sleep"), NavGlyph::Sleep);

    col->addStretch(1);

    addDivider();
    addNav(Section::Settings, QStringLiteral("Settings"), NavGlyph::Settings);
    addNav(Section::Updates, QStringLiteral("Updates & About"), NavGlyph::Updates);

    col->addSpacing(6);

    // Inset Sync Status Card
    auto *statusCard = makeCard(sidebar);
    auto *scLayout = new QVBoxLayout(statusCard);
    scLayout->setContentsMargins(12, 10, 12, 10);
    scLayout->setSpacing(8);

    auto *modeRow = new QHBoxLayout;
    modeRow->setContentsMargins(0, 0, 0, 0);
    modeRow->setSpacing(7);
    statusHaloDot_ = new HaloStatusDot(statusCard);
    sidebarModeLabel_ = new QLabel(QStringLiteral("Server"), statusCard);
    sidebarModeLabel_->setObjectName(QStringLiteral("statusCardMode"));
    modeRow->addWidget(statusHaloDot_);
    modeRow->addWidget(sidebarModeLabel_, 1);

    sidebarStatusLabel_ = makeMuted(QStringLiteral("Stopped"), false, statusCard);
    sidebarActionBtn_ = makeSecondaryBtn(QStringLiteral("Pause Sync"), statusCard);
    connect(sidebarActionBtn_, &QPushButton::clicked, this, [this] {
        if (state_.needsSetup)
            navigateTo(Section::Settings, true);
        else
            emit togglePauseRequested();
    });

    scLayout->addLayout(modeRow);
    scLayout->addWidget(sidebarStatusLabel_);
    scLayout->addWidget(sidebarActionBtn_);
    col->addWidget(statusCard);

    return sidebar;
}

QWidget *MainWindow::buildOverviewPage()
{
    auto *content = new QWidget;
    content->setObjectName(QStringLiteral("scrollContent"));
    auto *col = new QVBoxLayout(content);
    col->setContentsMargins(28, 24, 28, 28);
    col->setSpacing(16);

    col->addWidget(makePageTitle(QStringLiteral("Overview"), content));
    col->addWidget(makeMuted(
        QStringLiteral("Monitor sync status, connected devices, clipboard file transfer, and input sharing."),
        true, content));

    // Connection card
    auto *connCard = makeCard(content);
    auto *connLayout = new QVBoxLayout(connCard);
    connLayout->setContentsMargins(18, 16, 18, 16);
    connLayout->setSpacing(10);
    auto *connTop = new QHBoxLayout;
    connTop->addWidget(makeCardTitle(QStringLiteral("Connection"), connCard));
    connTop->addStretch();
    ovStatusPill_ = new QLabel(QStringLiteral("Stopped"), connCard);
    ovStatusPill_->setObjectName(QStringLiteral("statusPill"));
    connTop->addWidget(ovStatusPill_);
    connLayout->addLayout(connTop);

    ovModeSubtitle_ = makeMuted(QString(), true, connCard);
    connLayout->addWidget(ovModeSubtitle_);

    auto *connBtns = new QHBoxLayout;
    connBtns->setSpacing(8);
    ovPrimaryActionBtn_ = makePrimaryBtn(QStringLiteral("Complete Setup..."), connCard);
    connect(ovPrimaryActionBtn_, &QPushButton::clicked, this, [this] {
        if (state_.needsSetup)
            navigateTo(Section::Settings, true);
        else
            emit reconnectRequested();
    });
    ovPauseBtn_ = makeSecondaryBtn(QStringLiteral("Pause Sync"), connCard);
    connect(ovPauseBtn_, &QPushButton::clicked, this, &MainWindow::togglePauseRequested);
    ovCopyLanBtn_ = makeSecondaryBtn(QStringLiteral("Copy Address"), connCard);
    connect(ovCopyLanBtn_, &QPushButton::clicked, this, [this] {
        if (auto *cb = QApplication::clipboard())
            cb->setText(state_.localLanAddress);
        ovCopyLanBtn_->setText(QStringLiteral("Copied"));
        QTimer::singleShot(1500, this, [this] { ovCopyLanBtn_->setText(QStringLiteral("Copy Address")); });
    });
    connBtns->addWidget(ovPrimaryActionBtn_);
    connBtns->addWidget(ovPauseBtn_);
    connBtns->addWidget(ovCopyLanBtn_);
    connBtns->addStretch();
    connLayout->addLayout(connBtns);
    col->addWidget(connCard);

    // Connected Devices card
    auto *devCard = makeCard(content);
    auto *devLayout = new QVBoxLayout(devCard);
    devLayout->setContentsMargins(18, 16, 18, 16);
    devLayout->setSpacing(10);
    devLayout->addWidget(makeCardTitle(QStringLiteral("Connected Devices"), devCard));
    ovDevicesLayout_ = new QVBoxLayout;
    ovDevicesLayout_->setSpacing(8);
    devLayout->addLayout(ovDevicesLayout_);
    ovDevicesEmpty_ = makeMuted(
        QStringLiteral("No other devices connected yet. Make sure your other devices use the same LAN address, port, and password."),
        true, devCard);
    devLayout->addWidget(ovDevicesEmpty_);
    col->addWidget(devCard);

    // Clipboard File Transfer card
    auto *filesCard = makeCard(content);
    auto *filesLayout = new QVBoxLayout(filesCard);
    filesLayout->setContentsMargins(18, 16, 18, 16);
    filesLayout->setSpacing(10);
    filesLayout->addWidget(makeCardTitle(QStringLiteral("Clipboard File Transfer"), filesCard));
    ovFilesSummary_ = makeMuted(
        QStringLiteral("Copy one or more files in your file manager, then choose a target device to send them."),
        true, filesCard);
    filesLayout->addWidget(ovFilesSummary_);
    ovFileButtonsLayout_ = new QVBoxLayout;
    ovFileButtonsLayout_->setSpacing(6);
    filesLayout->addLayout(ovFileButtonsLayout_);
    col->addWidget(filesCard);

    // Input Sharing card
    auto *inputCard = makeCard(content);
    auto *inputLayout = new QVBoxLayout(inputCard);
    inputLayout->setContentsMargins(18, 16, 18, 16);
    inputLayout->setSpacing(10);
    auto *inputTop = new QHBoxLayout;
    inputTop->addWidget(makeCardTitle(QStringLiteral("Input Sharing"), inputCard));
    inputTop->addStretch();
    ovInputCheck_ = new QCheckBox(QStringLiteral("Enable Input Sharing"), inputCard);
    connect(ovInputCheck_, &QCheckBox::toggled, this, [this](bool checked) {
        if (!updatingUi_)
            emit inputSharingToggled(checked);
    });
    inputTop->addWidget(ovInputCheck_);
    inputLayout->addLayout(inputTop);

    ovInputStatus_ = makeMuted(QStringLiteral("Input sharing is off"), true, inputCard);
    inputLayout->addWidget(ovInputStatus_);

    auto *ctrlRow = new QHBoxLayout;
    ctrlRow->setSpacing(10);
    auto *ctrlLabel = new QLabel(QStringLiteral("Control Device"), inputCard);
    ovControlDeviceBox_ = new QComboBox(inputCard);
    connect(ovControlDeviceBox_, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (updatingUi_ || index < 0)
            return;
        const QString data = ovControlDeviceBox_->itemData(index).toString();
        if (data == QStringLiteral("__auto__"))
            emit autoControlSelected();
        else if (!data.isEmpty())
            emit controlDeviceSelected(data);
    });
    auto *openLayoutBtn = makeSecondaryBtn(QStringLiteral("Screen Layout"), inputCard);
    connect(openLayoutBtn, &QPushButton::clicked, this, [this] { navigateTo(Section::ScreenLayout); });
    ctrlRow->addWidget(ctrlLabel);
    ctrlRow->addWidget(ovControlDeviceBox_, 1);
    ctrlRow->addWidget(openLayoutBtn);
    inputLayout->addLayout(ctrlRow);
    col->addWidget(inputCard);

    // Prevent Sleep summary card
    auto *sleepCard = makeCard(content);
    auto *sleepRow = new QHBoxLayout(sleepCard);
    sleepRow->setContentsMargins(18, 16, 18, 16);
    sleepRow->setSpacing(12);
    auto *sleepInfo = new QVBoxLayout;
    sleepInfo->setSpacing(4);
    sleepInfo->addWidget(makeCardTitle(QStringLiteral("Prevent System Sleep"), sleepCard));
    ovSleepStatus_ = new QLabel(QStringLiteral("Status: Off"), sleepCard);
    ovSleepNote_ = makeMuted(QString(), true, sleepCard);
    ovSleepNote_->setVisible(false);
    sleepInfo->addWidget(ovSleepStatus_);
    sleepInfo->addWidget(ovSleepNote_);
    auto *manageSleepBtn = makeSecondaryBtn(QStringLiteral("Configure Schedule"), sleepCard);
    connect(manageSleepBtn, &QPushButton::clicked, this, [this] { navigateTo(Section::SleepPrevention); });
    sleepRow->addLayout(sleepInfo, 1);
    sleepRow->addWidget(manageSleepBtn, 0, Qt::AlignVCenter);
    col->addWidget(sleepCard);

    // Environment / Linux capabilities note (never hides missing Wayland support)
    auto *envCard = makeSubtleCard(content);
    auto *envLayout = new QVBoxLayout(envCard);
    envLayout->setContentsMargins(14, 12, 14, 12);
    ovEnvLabel_ = makeMuted(QString(), true, envCard);
    envLayout->addWidget(ovEnvLabel_);
    col->addWidget(envCard);

    col->addStretch(1);
    return wrapScrollable(content);
}

QWidget *MainWindow::buildHistoryPage()
{
    auto *page = new QWidget;
    auto *col = new QVBoxLayout(page);
    col->setContentsMargins(28, 24, 28, 24);
    col->setSpacing(14);

    col->addWidget(makePageTitle(QStringLiteral("Clipboard History"), page));
    col->addWidget(makeMuted(
        QStringLiteral("Click Copy to place any recent text or image back on your clipboard and sync it to connected devices."),
        true, page));

    auto *toolbar = new QHBoxLayout;
    toolbar->setSpacing(10);
    histSearchEdit_ = new QLineEdit(page);
    histSearchEdit_->setPlaceholderText(QStringLiteral("Search clipboard history..."));
    connect(histSearchEdit_, &QLineEdit::textChanged, this, [this] { rebuildHistoryCards(); });
    histFeedbackLabel_ = makeMuted(QString(), false, page);
    histClearBtn_ = makeSecondaryBtn(QStringLiteral("Clear Clipboard History"), page);
    connect(histClearBtn_, &QPushButton::clicked, this, &MainWindow::clearHistoryRequested);
    toolbar->addWidget(histSearchEdit_, 1);
    toolbar->addWidget(histFeedbackLabel_);
    toolbar->addWidget(histClearBtn_);
    col->addLayout(toolbar);

    auto *listContent = new QWidget;
    listContent->setObjectName(QStringLiteral("scrollContent"));
    auto *listOuter = new QVBoxLayout(listContent);
    listOuter->setContentsMargins(0, 0, 4, 0);
    listOuter->setSpacing(10);

    histCardsLayout_ = new QVBoxLayout;
    histCardsLayout_->setSpacing(10);
    listOuter->addLayout(histCardsLayout_);

    histEmptyCard_ = makeCard(listContent);
    auto *emptyLayout = new QVBoxLayout(histEmptyCard_);
    emptyLayout->setContentsMargins(20, 28, 20, 28);
    auto *emptyTitle = makeCardTitle(QStringLiteral("No clipboard history"), histEmptyCard_);
    emptyTitle->setAlignment(Qt::AlignCenter);
    auto *emptySub = makeMuted(QStringLiteral("Items you copy or receive from other devices will appear here."), true, histEmptyCard_);
    emptySub->setAlignment(Qt::AlignCenter);
    emptyLayout->addWidget(emptyTitle);
    emptyLayout->addWidget(emptySub);
    listOuter->addWidget(histEmptyCard_);
    listOuter->addStretch(1);

    col->addWidget(wrapScrollable(listContent, page), 1);
    return page;
}

QWidget *MainWindow::buildLayoutPage()
{
    auto *page = new QWidget;
    auto *col = new QVBoxLayout(page);
    col->setContentsMargins(28, 24, 28, 24);
    col->setSpacing(14);

    col->addWidget(makePageTitle(QStringLiteral("Screen Layout"), page));
    col->addWidget(makeMuted(
        QStringLiteral("Drag screens to match your desk. Right-click an offline device to forget it."),
        true, page));

    auto *canvasFrame = makeCard(page);
    auto *cfLayout = new QVBoxLayout(canvasFrame);
    cfLayout->setContentsMargins(2, 2, 2, 2);
    layoutCanvas_ = new ScreenLayoutCanvas(canvasFrame);
    connect(layoutCanvas_, &ScreenLayoutCanvas::layoutChanged, this, [this](const QList<ScreenLayoutEntry> &entries) {
        layoutSavedLabel_->setText(QStringLiteral("Layout saved"));
        QTimer::singleShot(2500, this, [this] { layoutSavedLabel_->clear(); });
        emit layoutChanged(entries);
    });
    connect(layoutCanvas_, &ScreenLayoutCanvas::forgetDeviceRequested, this, &MainWindow::forgetDeviceRequested);
    cfLayout->addWidget(layoutCanvas_);
    col->addWidget(canvasFrame, 1);

    auto *footer = new QHBoxLayout;
    layoutSavedLabel_ = makeMuted(QString(), false, page);
    auto *autoBtn = makeSecondaryBtn(QStringLiteral("Auto Arrange"), page);
    connect(autoBtn, &QPushButton::clicked, layoutCanvas_, &ScreenLayoutCanvas::autoArrange);
    footer->addWidget(layoutSavedLabel_);
    footer->addStretch();
    footer->addWidget(autoBtn);
    col->addLayout(footer);

    return page;
}

QWidget *MainWindow::buildPortForwardPage()
{
    auto *page = new QWidget;
    auto *col = new QVBoxLayout(page);
    col->setContentsMargins(28, 24, 28, 24);
    col->setSpacing(12);

    col->addWidget(makePageTitle(QStringLiteral("Port Forward"), page));
    col->addWidget(makeMuted(
        QStringLiteral("Forward a TCP port on one device to a port on another. Connections to In are tunneled over the encrypted sync connection and delivered to Out."),
        true, page));

    // Remote conflict banner (preserves local draft)
    pfConflictBanner_ = new QFrame(page);
    pfConflictBanner_->setObjectName(QStringLiteral("warningBanner"));
    pfConflictBanner_->setVisible(false);
    auto *cbLayout = new QHBoxLayout(pfConflictBanner_);
    cbLayout->setContentsMargins(12, 10, 12, 10);
    auto *cbText = new QLabel(
        QStringLiteral("Rules changed on another device. Your local draft is preserved."), pfConflictBanner_);
    cbText->setWordWrap(true);
    auto *reloadBtn = makeSecondaryBtn(QStringLiteral("Load Remote Rules"), pfConflictBanner_);
    connect(reloadBtn, &QPushButton::clicked, this, [this] {
        pfHasDraft_ = false;
        pfConflictBanner_->setVisible(false);
        rebuildPortForwardRows(pfCanonicalRules_, pfDevices_);
    });
    cbLayout->addWidget(cbText, 1);
    cbLayout->addWidget(reloadBtn);
    col->addWidget(pfConflictBanner_);

    // Validation banner
    pfValidationBanner_ = new QFrame(page);
    pfValidationBanner_->setObjectName(QStringLiteral("dangerBanner"));
    pfValidationBanner_->setVisible(false);
    auto *vbLayout = new QHBoxLayout(pfValidationBanner_);
    vbLayout->setContentsMargins(12, 10, 12, 10);
    pfValidationText_ = new QLabel(pfValidationBanner_);
    pfValidationText_->setWordWrap(true);
    vbLayout->addWidget(pfValidationText_);
    col->addWidget(pfValidationBanner_);

    auto *rowsContent = new QWidget;
    rowsContent->setObjectName(QStringLiteral("scrollContent"));
    auto *rowsOuter = new QVBoxLayout(rowsContent);
    rowsOuter->setContentsMargins(0, 0, 4, 0);
    rowsOuter->setSpacing(10);

    pfRowsLayout_ = new QVBoxLayout;
    pfRowsLayout_->setSpacing(10);
    rowsOuter->addLayout(pfRowsLayout_);

    pfEmptyCard_ = makeCard(rowsContent);
    auto *ecLayout = new QVBoxLayout(pfEmptyCard_);
    ecLayout->setContentsMargins(20, 24, 20, 24);
    auto *ecLabel = makeMuted(QStringLiteral("No port forwards yet. Click Add Forward to create one."), true, pfEmptyCard_);
    ecLabel->setAlignment(Qt::AlignCenter);
    ecLayout->addWidget(ecLabel);
    rowsOuter->addWidget(pfEmptyCard_);
    rowsOuter->addStretch(1);

    col->addWidget(wrapScrollable(rowsContent, page), 1);

    auto *footer = new QHBoxLayout;
    footer->setSpacing(10);
    auto *addBtn = makeSecondaryBtn(QStringLiteral("Add Forward"), page);
    connect(addBtn, &QPushButton::clicked, this, [this] {
        const QString localId = pfDevices_.isEmpty() ? state_.config.deviceId : pfDevices_.first().id;
        const QString peerId = pfDevices_.size() > 1 ? pfDevices_.at(1).id : localId;
        addPortForwardRow(QJsonObject{
            {QStringLiteral("id"), QUuid::createUuid().toString(QUuid::WithoutBraces)},
            {QStringLiteral("inDeviceId"), localId},
            {QStringLiteral("inPort"), 8788},
            {QStringLiteral("inAllowLan"), false},
            {QStringLiteral("outDeviceId"), peerId},
            {QStringLiteral("outHost"), QStringLiteral("127.0.0.1")},
            {QStringLiteral("outPort"), 80},
            {QStringLiteral("note"), QString()},
            {QStringLiteral("enabled"), true}
        });
        pfHasDraft_ = true;
        pfStatusLabel_->setText(QStringLiteral("Unsaved changes"));
        pfEmptyCard_->setVisible(pfRows_.isEmpty());
    });
    pfStatusLabel_ = makeMuted(QString(), false, page);
    auto *applyBtn = makeSecondaryBtn(QStringLiteral("Apply"), page);
    connect(applyBtn, &QPushButton::clicked, this, [this] { commitPortForwardDraft(false); });
    auto *saveBtn = makePrimaryBtn(QStringLiteral("Save"), page);
    connect(saveBtn, &QPushButton::clicked, this, [this] { commitPortForwardDraft(true); });
    footer->addWidget(addBtn);
    footer->addStretch();
    footer->addWidget(pfStatusLabel_);
    footer->addWidget(applyBtn);
    footer->addWidget(saveBtn);
    col->addLayout(footer);

    return page;
}

QWidget *MainWindow::buildSleepPage()
{
    auto *content = new QWidget;
    content->setObjectName(QStringLiteral("scrollContent"));
    auto *col = new QVBoxLayout(content);
    col->setContentsMargins(28, 24, 28, 28);
    col->setSpacing(16);

    col->addWidget(makePageTitle(QStringLiteral("Prevent System Sleep"), content));
    col->addWidget(makeMuted(
        QStringLiteral("Keep your PC and display awake on demand or on a weekly schedule."),
        true, content));

    auto *ctrlCard = makeCard(content);
    auto *cl = new QVBoxLayout(ctrlCard);
    cl->setContentsMargins(18, 16, 18, 16);
    cl->setSpacing(12);

    sleepStatusHeadline_ = makeCardTitle(QStringLiteral("Status: Off"), ctrlCard);
    cl->addWidget(sleepStatusHeadline_);

    sleepSuspensionBanner_ = new QFrame(ctrlCard);
    sleepSuspensionBanner_->setObjectName(QStringLiteral("warningBanner"));
    sleepSuspensionBanner_->setVisible(false);
    auto *sbLayout = new QHBoxLayout(sleepSuspensionBanner_);
    sbLayout->setContentsMargins(12, 8, 12, 8);
    sleepSuspensionText_ = new QLabel(sleepSuspensionBanner_);
    sleepSuspensionText_->setWordWrap(true);
    sbLayout->addWidget(sleepSuspensionText_);
    cl->addWidget(sleepSuspensionBanner_);

    auto *chipsGrid = new QGridLayout;
    chipsGrid->setSpacing(8);
    const auto choices = SleepPreventionController::choices();
    for (int i = 0; i < choices.size(); ++i) {
        const auto &choice = choices.at(i);
        auto *chip = new QPushButton(choice.title, ctrlCard);
        chip->setObjectName(QStringLiteral("modeChip"));
        chip->setCheckable(true);
        chip->setCursor(Qt::PointingHandCursor);
        connect(chip, &QPushButton::clicked, this, [this, dur = choice.duration] {
            emit sleepDurationSelected(dur);
            if (dur == SleepPreventionDuration::TimePlan && state_.sleepTimePlan.isEmpty())
                sleepEmptyPlanHint_->setVisible(true);
        });
        sleepModeButtons_.insert(static_cast<int>(choice.duration), chip);
        chipsGrid->addWidget(chip, i / 4, i % 4);
    }
    cl->addLayout(chipsGrid);

    sleepLowBatteryCheck_ = new QCheckBox(QStringLiteral("Disable below 20% battery (on battery power)"), ctrlCard);
    connect(sleepLowBatteryCheck_, &QCheckBox::toggled, this, [this](bool checked) {
        if (!updatingUi_)
            emit lowBatteryGuardToggled(checked);
    });
    cl->addWidget(sleepLowBatteryCheck_);
    col->addWidget(ctrlCard);

    // Embedded 7x24 Time Plan card
    auto *planCard = makeCard(content);
    auto *pl = new QVBoxLayout(planCard);
    pl->setContentsMargins(18, 16, 18, 16);
    pl->setSpacing(12);

    auto *planTop = new QHBoxLayout;
    planTop->addWidget(makeCardTitle(QStringLiteral("Sleep Prevention Time Plan"), planCard));
    planTop->addStretch();
    sleepSelectedHoursLabel_ = makeMuted(QStringLiteral("0 of 168 hours prevent sleep"), false, planCard);
    planTop->addWidget(sleepSelectedHoursLabel_);
    pl->addLayout(planTop);

    pl->addWidget(makeMuted(
        QStringLiteral("Each block is one hour of the week in this device's local time. Click a block to switch it, or drag to switch a rectangle of blocks. Changes save immediately."),
        true, planCard));

    sleepEmptyPlanHint_ = new QFrame(planCard);
    sleepEmptyPlanHint_->setObjectName(QStringLiteral("accentBanner"));
    sleepEmptyPlanHint_->setVisible(false);
    auto *ehLayout = new QHBoxLayout(sleepEmptyPlanHint_);
    ehLayout->setContentsMargins(12, 8, 12, 8);
    ehLayout->addWidget(new QLabel(QStringLiteral("Select at least one hour below to activate Time Plan."), sleepEmptyPlanHint_));
    pl->addWidget(sleepEmptyPlanHint_);

    timePlanGrid_ = new TimePlanGrid(planCard);
    timePlanGrid_->setMinimumHeight(230);
    connect(timePlanGrid_, &TimePlanGrid::planChanged, this, [this](const SleepTimePlan &plan) {
        sleepSelectedHoursLabel_->setText(
            QStringLiteral("%1 of 168 hours prevent sleep").arg(plan.preventedHourCount()));
        sleepEmptyPlanHint_->setVisible(false);
        sleepSavedLabel_->setText(QStringLiteral("Saved"));
        QTimer::singleShot(2000, this, [this] { sleepSavedLabel_->clear(); });
        emit sleepTimePlanChanged(plan);
    });
    pl->addWidget(timePlanGrid_);

    auto *planBottom = new QHBoxLayout;
    planBottom->setSpacing(8);
    auto *workBtn = makeSecondaryBtn(QStringLiteral("Workdays 9-18"), planCard);
    connect(workBtn, &QPushButton::clicked, timePlanGrid_, &TimePlanGrid::applyWorkHours);
    auto *allBtn = makeSecondaryBtn(QStringLiteral("Select All"), planCard);
    connect(allBtn, &QPushButton::clicked, timePlanGrid_, [this] { timePlanGrid_->fillAll(true); });
    auto *clearBtn = makeSecondaryBtn(QStringLiteral("Clear All"), planCard);
    connect(clearBtn, &QPushButton::clicked, timePlanGrid_, [this] { timePlanGrid_->fillAll(false); });
    sleepSavedLabel_ = makeMuted(QString(), false, planCard);
    planBottom->addWidget(workBtn);
    planBottom->addWidget(allBtn);
    planBottom->addWidget(clearBtn);
    planBottom->addStretch();
    planBottom->addWidget(sleepSavedLabel_);
    pl->addLayout(planBottom);
    col->addWidget(planCard);

    col->addStretch(1);
    return wrapScrollable(content);
}

QWidget *MainWindow::buildSettingsPage()
{
    auto *content = new QWidget;
    content->setObjectName(QStringLiteral("scrollContent"));
    auto *col = new QVBoxLayout(content);
    col->setContentsMargins(28, 24, 28, 28);
    col->setSpacing(16);

    col->addWidget(makePageTitle(QStringLiteral("Settings"), content));

    setFirstRunBanner_ = new QFrame(content);
    setFirstRunBanner_->setObjectName(QStringLiteral("accentBanner"));
    setFirstRunBanner_->setVisible(false);
    auto *frLayout = new QVBoxLayout(setFirstRunBanner_);
    frLayout->setContentsMargins(16, 12, 16, 12);
    frLayout->setSpacing(4);
    frLayout->addWidget(makeCardTitle(QStringLiteral("Connect your devices"), setFirstRunBanner_));
    frLayout->addWidget(makeMuted(
        QStringLiteral("Set one device as the Server, then configure the others as Child Devices using the same LAN address and password."),
        true, setFirstRunBanner_));
    col->addWidget(setFirstRunBanner_);

    setValidationBanner_ = new QFrame(content);
    setValidationBanner_->setObjectName(QStringLiteral("dangerBanner"));
    setValidationBanner_->setVisible(false);
    auto *svLayout = new QHBoxLayout(setValidationBanner_);
    svLayout->setContentsMargins(12, 10, 12, 10);
    setValidationText_ = new QLabel(setValidationBanner_);
    setValidationText_->setWordWrap(true);
    svLayout->addWidget(setValidationText_);
    col->addWidget(setValidationBanner_);

    // Connection card (Server shown first, then Child Device)
    auto *connCard = makeCard(content);
    auto *cg = new QGridLayout(connCard);
    cg->setContentsMargins(18, 16, 18, 16);
    cg->setHorizontalSpacing(14);
    cg->setVerticalSpacing(12);
    cg->setColumnMinimumWidth(0, 150);
    cg->setColumnStretch(1, 1);

    cg->addWidget(makeCardTitle(QStringLiteral("Connection"), connCard), 0, 0, 1, 2);

    setModeBox_ = new QComboBox(connCard);
    setModeBox_->addItems({QStringLiteral("Server"), QStringLiteral("Child Device")});
    connect(setModeBox_, &QComboBox::currentIndexChanged, this, [this] {
        if (!updatingUi_)
            updateSettingsModeUi();
    });
    cg->addWidget(new QLabel(QStringLiteral("Mode"), connCard), 1, 0);
    cg->addWidget(setModeBox_, 1, 1);

    auto *hostCol = new QVBoxLayout;
    hostCol->setSpacing(4);
    auto *hostRow = new QHBoxLayout;
    hostRow->setSpacing(8);
    setHostEdit_ = new QLineEdit(connCard);
    setCopyHostBtn_ = makeSecondaryBtn(QStringLiteral("Copy Address"), connCard);
    connect(setCopyHostBtn_, &QPushButton::clicked, this, [this] {
        if (auto *cb = QApplication::clipboard())
            cb->setText(setHostEdit_->text());
        setCopyHostBtn_->setText(QStringLiteral("Copied"));
        QTimer::singleShot(1500, this, [this] { setCopyHostBtn_->setText(QStringLiteral("Copy Address")); });
    });
    hostRow->addWidget(setHostEdit_, 1);
    hostRow->addWidget(setCopyHostBtn_);
    setHostHint_ = makeMuted(QString(), true, connCard);
    hostCol->addLayout(hostRow);
    hostCol->addWidget(setHostHint_);
    cg->addWidget(new QLabel(QStringLiteral("Host"), connCard), 2, 0, Qt::AlignTop);
    cg->addLayout(hostCol, 2, 1);

    setPortSpin_ = new QSpinBox(connCard);
    setPortSpin_->setRange(1, 65535);
    setPortSpin_->setMaximumWidth(140);
    cg->addWidget(new QLabel(QStringLiteral("Port"), connCard), 3, 0);
    cg->addWidget(setPortSpin_, 3, 1, Qt::AlignLeft);

    auto *pwdRow = new QHBoxLayout;
    pwdRow->setSpacing(8);
    setPasswordEdit_ = new QLineEdit(connCard);
    setPasswordEdit_->setEchoMode(QLineEdit::Password);
    setTogglePwdBtn_ = makeSecondaryBtn(QStringLiteral("Show"), connCard);
    connect(setTogglePwdBtn_, &QPushButton::clicked, this, [this] {
        setPasswordVisible_ = !setPasswordVisible_;
        setPasswordEdit_->setEchoMode(setPasswordVisible_ ? QLineEdit::Normal : QLineEdit::Password);
        setTogglePwdBtn_->setText(setPasswordVisible_ ? QStringLiteral("Hide") : QStringLiteral("Show"));
    });
    setCopyPwdBtn_ = makeSecondaryBtn(QStringLiteral("Copy Password"), connCard);
    connect(setCopyPwdBtn_, &QPushButton::clicked, this, [this] {
        if (auto *cb = QApplication::clipboard())
            cb->setText(setPasswordEdit_->text());
        setCopyPwdBtn_->setText(QStringLiteral("Copied"));
        QTimer::singleShot(1500, this, [this] { setCopyPwdBtn_->setText(QStringLiteral("Copy Password")); });
    });
    pwdRow->addWidget(setPasswordEdit_, 1);
    pwdRow->addWidget(setTogglePwdBtn_);
    pwdRow->addWidget(setCopyPwdBtn_);
    cg->addWidget(new QLabel(QStringLiteral("Password"), connCard), 4, 0);
    cg->addLayout(pwdRow, 4, 1);

    setEncryptCheck_ = new QCheckBox(
        QStringLiteral("Encrypt transport (uncheck on trusted networks to save CPU)"), connCard);
    cg->addWidget(new QLabel(QStringLiteral("Security"), connCard), 5, 0);
    cg->addWidget(setEncryptCheck_, 5, 1);
    col->addWidget(connCard);

    // Input Sharing card (with Receive Key Mapping label)
    auto *inputCard = makeCard(content);
    auto *ig = new QGridLayout(inputCard);
    ig->setContentsMargins(18, 16, 18, 16);
    ig->setHorizontalSpacing(14);
    ig->setVerticalSpacing(12);
    ig->setColumnMinimumWidth(0, 150);
    ig->setColumnStretch(1, 1);

    ig->addWidget(makeCardTitle(QStringLiteral("Input Sharing"), inputCard), 0, 0, 1, 2);

    setInputSharingCheck_ = new QCheckBox(QStringLiteral("Enable Input Sharing"), inputCard);
    connect(setInputSharingCheck_, &QCheckBox::toggled, this, [this] { updateSettingsInputUi(); });
    ig->addWidget(new QLabel(QStringLiteral("Input"), inputCard), 1, 0);
    ig->addWidget(setInputSharingCheck_, 1, 1);

    setReverseScrollCheck_ = new QCheckBox(QStringLiteral("Reverse Vertical Scroll"), inputCard);
    ig->addWidget(new QLabel(QStringLiteral("Scroll"), inputCard), 2, 0);
    ig->addWidget(setReverseScrollCheck_, 2, 1);

    auto *modGrid = new QGridLayout;
    modGrid->setHorizontalSpacing(10);
    modGrid->setVerticalSpacing(8);
    const QStringList modifiers{QStringLiteral("Shift"), QStringLiteral("Control"),
        QStringLiteral("Alt"), QStringLiteral("Meta")};
    auto makeModBox = [&]() {
        auto *box = new QComboBox(inputCard);
        box->addItems(modifiers);
        return box;
    };
    setShiftBox_ = makeModBox();
    setControlBox_ = makeModBox();
    setAltBox_ = makeModBox();
    setMetaBox_ = makeModBox();
    modGrid->addWidget(new QLabel(QStringLiteral("Shift"), inputCard), 0, 0);
    modGrid->addWidget(setShiftBox_, 0, 1);
    modGrid->addWidget(new QLabel(QStringLiteral("Control"), inputCard), 0, 2);
    modGrid->addWidget(setControlBox_, 0, 3);
    modGrid->addWidget(new QLabel(QStringLiteral("Alt"), inputCard), 1, 0);
    modGrid->addWidget(setAltBox_, 1, 1);
    modGrid->addWidget(new QLabel(QStringLiteral("Meta"), inputCard), 1, 2);
    modGrid->addWidget(setMetaBox_, 1, 3);
    modGrid->setColumnStretch(1, 1);
    modGrid->setColumnStretch(3, 1);
    ig->addWidget(new QLabel(QStringLiteral("Receive Key Mapping"), inputCard), 3, 0, Qt::AlignTop);
    ig->addLayout(modGrid, 3, 1);
    col->addWidget(inputCard);

    // Application card
    auto *appCard = makeCard(content);
    auto *al = new QVBoxLayout(appCard);
    al->setContentsMargins(18, 16, 18, 16);
    al->setSpacing(10);
    al->addWidget(makeCardTitle(QStringLiteral("Application"), appCard));
    setLaunchAtLoginCheck_ = new QCheckBox(QStringLiteral("Launch at Login"), appCard);
    connect(setLaunchAtLoginCheck_, &QCheckBox::toggled, this, [this](bool checked) {
        if (!updatingUi_)
            emit launchAtLoginToggled(checked);
    });
    al->addWidget(setLaunchAtLoginCheck_);
    col->addWidget(appCard);

    // Save / Reset footer
    auto *actions = new QHBoxLayout;
    actions->setSpacing(10);
    setSavedLabel_ = makeMuted(QString(), false, content);
    auto *resetBtn = makeSecondaryBtn(QStringLiteral("Reset"), content);
    connect(resetBtn, &QPushButton::clicked, this, [this] { loadSettingsFromState(setFirstRunBanner_->isVisible()); });
    auto *saveBtn = makePrimaryBtn(QStringLiteral("Save"), content);
    connect(saveBtn, &QPushButton::clicked, this, &MainWindow::saveSettings);
    actions->addWidget(setSavedLabel_);
    actions->addStretch();
    actions->addWidget(resetBtn);
    actions->addWidget(saveBtn);
    col->addLayout(actions);

    col->addStretch(1);
    return wrapScrollable(content);
}

QWidget *MainWindow::buildUpdatesPage()
{
    auto *content = new QWidget;
    content->setObjectName(QStringLiteral("scrollContent"));
    auto *col = new QVBoxLayout(content);
    col->setContentsMargins(28, 24, 28, 28);
    col->setSpacing(16);

    col->addWidget(makePageTitle(QStringLiteral("Updates & About"), content));
    updVersionSubtitle_ = makeMuted(
        QStringLiteral("Installed version: %1").arg(QCoreApplication::applicationVersion()),
        true, content);
    col->addWidget(updVersionSubtitle_);

    auto *updCard = makeCard(content);
    auto *ul = new QVBoxLayout(updCard);
    ul->setContentsMargins(18, 16, 18, 16);
    ul->setSpacing(12);
    ul->addWidget(makeCardTitle(QStringLiteral("Software Updates"), updCard));
    updStatusLabel_ = makeMuted(QStringLiteral("Click Check for Updates to check GitHub Releases."), true, updCard);
    ul->addWidget(updStatusLabel_);

    auto *updBtns = new QHBoxLayout;
    updBtns->setSpacing(10);
    auto *checkBtn = makePrimaryBtn(QStringLiteral("Check for Updates"), updCard);
    connect(checkBtn, &QPushButton::clicked, this, &MainWindow::checkUpdatesRequested);
    updInstallBtn_ = makeSecondaryBtn(QStringLiteral("Open Download Page"), updCard);
    updInstallBtn_->setVisible(false);
    connect(updInstallBtn_, &QPushButton::clicked, this, [this] { emit installUpdateRequested(pendingUpdateUrl_); });
    auto *releasesBtn = makeSecondaryBtn(QStringLiteral("View Releases on GitHub"), updCard);
    connect(releasesBtn, &QPushButton::clicked, this, [] {
        QDesktopServices::openUrl(QUrl(QStringLiteral("https://github.com/qiudaomao/clipboardSync/releases")));
    });
    updBtns->addWidget(checkBtn);
    updBtns->addWidget(updInstallBtn_);
    updBtns->addWidget(releasesBtn);
    updBtns->addStretch();
    ul->addLayout(updBtns);
    col->addWidget(updCard);

    auto *aboutCard = makeCard(content);
    auto *abLayout = new QHBoxLayout(aboutCard);
    abLayout->setContentsMargins(18, 16, 18, 16);
    abLayout->setSpacing(12);
    auto *abInfo = new QVBoxLayout;
    abInfo->setSpacing(4);
    abInfo->addWidget(makeCardTitle(QStringLiteral("About Clipboard Sync"), aboutCard));
    abInfo->addWidget(makeMuted(
        QStringLiteral("Clipboard Sync %1 · © 2026 Zhuo Fu · Open-source under the MIT License.")
            .arg(QCoreApplication::applicationVersion()),
        true, aboutCard));
    auto *homeBtn = makeSecondaryBtn(QStringLiteral("Project Homepage"), aboutCard);
    connect(homeBtn, &QPushButton::clicked, this, [] {
        QDesktopServices::openUrl(QUrl(QStringLiteral("https://clipboardsync.fuzhuo.me")));
    });
    auto *fbBtn = makeSecondaryBtn(QStringLiteral("Send Feedback"), aboutCard);
    connect(fbBtn, &QPushButton::clicked, this, [] {
        QDesktopServices::openUrl(QUrl(QStringLiteral("mailto:qiudaomao@gmail.com?subject=Clipboard%20Sync%20Feedback")));
    });
    abLayout->addLayout(abInfo, 1);
    abLayout->addWidget(homeBtn, 0, Qt::AlignVCenter);
    abLayout->addWidget(fbBtn, 0, Qt::AlignVCenter);
    col->addWidget(aboutCard);

    col->addStretch(1);
    return wrapScrollable(content);
}

void MainWindow::navigateTo(Section section, bool firstRunSetup)
{
    activeSection_ = section;
    for (auto it = navButtons_.cbegin(); it != navButtons_.cend(); ++it)
        it.value()->setChecked(it.key() == section);

    pages_->setCurrentIndex(static_cast<int>(section));

    if (section == Section::Overview)
        emit clipboardFilesPollRequested();
    else if (section == Section::Settings)
        loadSettingsFromState(firstRunSetup);

    updateLayoutActiveState();
}

void MainWindow::showAndActivate()
{
    show();
    if (isMinimized())
        showNormal();
    raise();
    activateWindow();
    updateLayoutActiveState();
}

bool MainWindow::isLayoutViewActive() const
{
    return isVisible() && activeSection_ == Section::ScreenLayout;
}

void MainWindow::updateLayoutActiveState()
{
    const bool active = isLayoutViewActive();
    if (active == layoutViewActive_)
        return;
    layoutViewActive_ = active;
    emit layoutViewActiveChanged(active);
}

void MainWindow::refreshState(const UiState &state)
{
    state_ = state;
    updatingUi_ = true;

    refreshSidebar();

    // Overview connection card
    ovStatusPill_->setText(state_.statusText);
    const QString pillState = state_.needsSetup
        ? QStringLiteral("warning")
        : (state_.peerCount > 0
            ? QStringLiteral("success")
            : ((state_.isPaused || !state_.isTransportActive) ? QStringLiteral("muted") : QStringLiteral("accent")));
    ovStatusPill_->setProperty("pillState", pillState);
    ovStatusPill_->style()->unpolish(ovStatusPill_);
    ovStatusPill_->style()->polish(ovStatusPill_);

    const QString modeLine = state_.config.mode == AppConfig::Mode::Server
        ? QStringLiteral("Server · %1:%2").arg(state_.localLanAddress).arg(state_.config.port)
        : QStringLiteral("Child Device · %1:%2")
              .arg(state_.config.host.isEmpty() ? QStringLiteral("—") : state_.config.host)
              .arg(state_.config.port);
    ovModeSubtitle_->setText(modeLine);
    ovCopyLanBtn_->setVisible(state_.config.mode == AppConfig::Mode::Server);

    if (state_.needsSetup) {
        ovPrimaryActionBtn_->setVisible(true);
        ovPrimaryActionBtn_->setText(QStringLiteral("Complete Setup..."));
    } else if (!state_.isPaused && !state_.isTransportActive) {
        ovPrimaryActionBtn_->setVisible(true);
        ovPrimaryActionBtn_->setText(QStringLiteral("Reconnect"));
    } else {
        ovPrimaryActionBtn_->setVisible(false);
    }
    ovPauseBtn_->setVisible(!state_.needsSetup);
    ovPauseBtn_->setText((state_.isPaused || !state_.isTransportActive)
        ? QStringLiteral("Resume Sync")
        : QStringLiteral("Pause Sync"));

    refreshOverviewDevicesAndFiles();

    // Overview Input Sharing
    ovInputCheck_->setChecked(state_.config.inputSharingEnabled);
    ovInputStatus_->setText(state_.inputStatusText);

    ovControlDeviceBox_->clear();
    QString selectedTitle;
    for (const auto &d : state_.devices) {
        if (d.id == state_.effectiveControlDeviceId) {
            selectedTitle = d.isLocal
                ? QStringLiteral("%1 (this device)").arg(d.baseTitle())
                : d.baseTitle();
            break;
        }
    }
    if (selectedTitle.isEmpty())
        selectedTitle = QStringLiteral("Offline Device");
    ovControlDeviceBox_->addItem(
        QStringLiteral("Auto (mouse; current: %1)").arg(selectedTitle),
        QStringLiteral("__auto__"));
    int targetIdx = 0;
    for (const auto &d : state_.devices) {
        ovControlDeviceBox_->addItem(d.titleWithStatus(), d.id);
        if (!state_.config.controlDeviceAuto && d.id == state_.effectiveControlDeviceId)
            targetIdx = ovControlDeviceBox_->count() - 1;
    }
    ovControlDeviceBox_->setCurrentIndex(targetIdx);

    // Overview Sleep summary + Sleep page
    ovSleepStatus_->setText(state_.sleepStatusText);
    sleepStatusHeadline_->setText(state_.sleepStatusText);
    QString pauseMsg;
    if (state_.sleepSuspension.has_value()) {
        pauseMsg = (*state_.sleepSuspension == SleepPreventionSuspensionReason::LowBattery)
            ? QStringLiteral("Prevent System Sleep (paused: battery below 20%)")
            : QStringLiteral("Prevent System Sleep (paused: battery status unavailable)");
    }
    ovSleepNote_->setVisible(!pauseMsg.isEmpty());
    ovSleepNote_->setText(pauseMsg);
    sleepSuspensionBanner_->setVisible(!pauseMsg.isEmpty());
    sleepSuspensionText_->setText(pauseMsg);

    for (auto it = sleepModeButtons_.cbegin(); it != sleepModeButtons_.cend(); ++it)
        it.value()->setChecked(it.key() == static_cast<int>(state_.sleepSelection));
    sleepLowBatteryCheck_->setChecked(state_.lowBatteryGuard);
    timePlanGrid_->setPlan(state_.sleepTimePlan);
    sleepSelectedHoursLabel_->setText(
        QStringLiteral("%1 of 168 hours prevent sleep").arg(state_.sleepTimePlan.preventedHourCount()));
    if (!state_.sleepTimePlan.isEmpty() || state_.sleepSelection != SleepPreventionDuration::TimePlan)
        sleepEmptyPlanHint_->setVisible(false);

    // Environment capabilities summary
    QString envText = state_.sessionSummary;
    if (!state_.capabilityLimitations.isEmpty())
        envText += QStringLiteral("\n") + state_.capabilityLimitations.join(QStringLiteral("\n"));
    ovEnvLabel_->setText(envText);

    // Settings Launch at Login toggle & Updates subtitle
    setLaunchAtLoginCheck_->setChecked(state_.launchAtLogin);
    if (!state_.installSourceName.isEmpty()) {
        updVersionSubtitle_->setText(QStringLiteral("Installed version: %1 (%2)")
            .arg(QCoreApplication::applicationVersion(), state_.installSourceName));
    }

    updatingUi_ = false;
}

void MainWindow::refreshClipboardFiles(const QStringList &fileNames)
{
    if (state_.clipboardFileNames == fileNames)
        return;
    state_.clipboardFileNames = fileNames;
    refreshOverviewFiles();
}

void MainWindow::refreshOverviewDevicesAndFiles()
{
    clearLayout(ovDevicesLayout_);
    for (const auto &dev : state_.devices) {
        auto *row = makeSubtleCard();
        auto *rl = new QHBoxLayout(row);
        rl->setContentsMargins(12, 9, 12, 9);
        auto *info = new QVBoxLayout;
        info->setSpacing(2);
        auto *nameLbl = new QLabel(dev.name.isEmpty() ? QStringLiteral("Unknown Device") : dev.name, row);
        QFont nf = nameLbl->font();
        nf.setWeight(QFont::DemiBold);
        nameLbl->setFont(nf);
        info->addWidget(nameLbl);
        info->addWidget(makeMuted(dev.address.isEmpty() ? QStringLiteral("—") : dev.address, false, row));
        rl->addLayout(info, 1);

        auto *badge = new QLabel(dev.isLocal ? QStringLiteral("This Device") : QStringLiteral("Online"), row);
        badge->setObjectName(QStringLiteral("statusPill"));
        badge->setProperty("pillState", dev.isLocal ? QStringLiteral("accent") : QStringLiteral("success"));
        rl->addWidget(badge);

        if (dev.inputEnabled.has_value()) {
            auto *ib = new QLabel(*dev.inputEnabled ? QStringLiteral("Input On") : QStringLiteral("Input Off"), row);
            ib->setObjectName(QStringLiteral("statusPill"));
            ib->setProperty("pillState", *dev.inputEnabled ? QStringLiteral("muted") : QStringLiteral("warning"));
            rl->addWidget(ib);
        }
        ovDevicesLayout_->addWidget(row);
    }
    ovDevicesEmpty_->setVisible(state_.devices.size() <= 1);
    refreshOverviewFiles();
}

void MainWindow::refreshOverviewFiles()
{
    // Clipboard file transfer buttons
    clearLayout(ovFileButtonsLayout_);
    if (state_.clipboardFileNames.isEmpty()) {
        ovFilesSummary_->setText(
            QStringLiteral("Copy one or more files in your file manager, then choose a target device to send them."));
        return;
    }

    const QString summary = state_.clipboardFileNames.size() > 1
        ? QStringLiteral("%1 +%2").arg(state_.clipboardFileNames.first()).arg(state_.clipboardFileNames.size() - 1)
        : state_.clipboardFileNames.first();
    ovFilesSummary_->setText(QStringLiteral("Ready to send: %1").arg(summary));

    QList<DeviceInfo> peers;
    for (const auto &d : state_.devices) {
        if (!d.isLocal)
            peers.append(d);
    }
    if (peers.isEmpty()) {
        ovFileButtonsLayout_->addWidget(makeMuted(QStringLiteral("No Connected Devices")));
        return;
    }

    auto *btnWrap = new QWidget;
    auto *btnRow = new QHBoxLayout(btnWrap);
    btnRow->setContentsMargins(0, 0, 0, 0);
    btnRow->setSpacing(8);
    for (const auto &peer : peers) {
        auto *btn = makePrimaryBtn(QStringLiteral("Send to %1").arg(peer.baseTitle()), btnWrap);
        connect(btn, &QPushButton::clicked, this, [this, id = peer.id, title = peer.baseTitle()] {
            emit sendFilesRequested(id, title);
        });
        btnRow->addWidget(btn);
    }
    btnRow->addStretch();
    ovFileButtonsLayout_->addWidget(btnWrap);
}

void MainWindow::refreshSidebar()
{
    const bool dark = appliedDarkTheme_.value_or(
        QApplication::palette().color(QPalette::Window).lightness() < 128);
    sidebarModeLabel_->setText(state_.config.mode == AppConfig::Mode::Server
        ? QStringLiteral("Server")
        : QStringLiteral("Child Device"));
    sidebarStatusLabel_->setText(state_.statusText);
    sidebarStatusLabel_->setToolTip(state_.statusText);

    QColor dotColor;
    if (state_.needsSetup)
        dotColor = dark ? QColor(0xF5, 0x9E, 0x0B) : QColor(0xD9, 0x77, 0x06);
    else if (state_.peerCount > 0)
        dotColor = dark ? QColor(0x22, 0xC5, 0x5E) : QColor(0x16, 0xA3, 0x4A);
    else if (state_.isPaused || !state_.isTransportActive)
        dotColor = dark ? QColor(0x9A, 0xA3, 0xB2) : QColor(0x5F, 0x6A, 0x7D);
    else
        dotColor = dark ? QColor(0x3B, 0x82, 0xF6) : QColor(0x25, 0x63, 0xEB);

    static_cast<HaloStatusDot *>(statusHaloDot_)->setColor(dotColor);

    if (state_.needsSetup) {
        sidebarActionBtn_->setText(QStringLiteral("Complete Setup..."));
    } else {
        sidebarActionBtn_->setText((state_.isPaused || !state_.isTransportActive)
            ? QStringLiteral("Resume Sync")
            : QStringLiteral("Pause Sync"));
    }

    // Live nav micro-badges
    if (auto *ov = navButtons_.value(Section::Overview))
        ov->setBadgeText(state_.peerCount > 0 ? QString::number(state_.peerCount) : QString(), true);
    if (auto *hist = navButtons_.value(Section::ClipboardHistory))
        hist->setBadgeText(history_.isEmpty() ? QString() : QString::number(history_.size()), false);
    if (auto *slp = navButtons_.value(Section::SleepPrevention)) {
        if (state_.sleepSelection != SleepPreventionDuration::Disabled) {
            slp->setIndicatorDot(state_.sleepSuspension.has_value()
                ? (dark ? QColor(0xF5, 0x9E, 0x0B) : QColor(0xD9, 0x77, 0x06))
                : (dark ? QColor(0x3B, 0x82, 0xF6) : QColor(0x25, 0x63, 0xEB)));
        } else {
            slp->setIndicatorDot(QColor());
        }
    }
    if (auto *set = navButtons_.value(Section::Settings)) {
        set->setIndicatorDot(state_.needsSetup
            ? (dark ? QColor(0xF5, 0x9E, 0x0B) : QColor(0xD9, 0x77, 0x06))
            : QColor());
    }
}

void MainWindow::refreshHistory(const QList<QJsonObject> &history)
{
    history_ = history;
    refreshSidebar();
    rebuildHistoryCards();
}

void MainWindow::rebuildHistoryCards()
{
    clearLayout(histCardsLayout_);
    histClearBtn_->setEnabled(!history_.isEmpty());

    const QString query = histSearchEdit_->text().trimmed();
    int shown = 0;

    for (const QJsonObject &entry : history_) {
        const QString kind = entry.value(QStringLiteral("kind")).toString();
        const QString text = entry.value(QStringLiteral("text")).toString();
        if (!query.isEmpty() && !text.contains(query, Qt::CaseInsensitive) && kind != QStringLiteral("image"))
            continue;

        ++shown;
        auto *card = makeCard();
        auto *row = new QHBoxLayout(card);
        row->setContentsMargins(14, 12, 14, 12);
        row->setSpacing(12);

        const QString ts = QDateTime::fromMSecsSinceEpoch(
            static_cast<qint64>(entry.value(QStringLiteral("sentAt")).toDouble() * 1000))
            .toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm"));

        if (kind == QStringLiteral("image")) {
            const QJsonObject imgObj = entry.value(QStringLiteral("image")).toObject();
            const QByteArray raw = QByteArray::fromBase64(
                imgObj.value(QStringLiteral("dataBase64")).toString().toLatin1());
            QImage img;
            if (img.loadFromData(raw, "PNG")) {
                auto *thumb = new QLabel(card);
                thumb->setPixmap(QPixmap::fromImage(
                    img.scaled(96, 64, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
                row->addWidget(thumb);
            }
            const int size = imgObj.value(QStringLiteral("size")).toInt();
            const QString sz = size >= 1024 * 1024
                ? QStringLiteral("%1 MB").arg(size / 1024.0 / 1024.0, 0, 'f', 1)
                : QStringLiteral("%1 KB").arg(std::max(1, size / 1024));
            auto *info = new QVBoxLayout;
            info->setSpacing(3);
            info->addWidget(new QLabel(QStringLiteral("Image (%1)").arg(sz), card));
            info->addWidget(makeMuted(ts, false, card));
            row->addLayout(info, 1);
        } else {
            QString preview = text.trimmed();
            if (preview.size() > 260)
                preview = preview.left(260) + QStringLiteral("…");
            auto *info = new QVBoxLayout;
            info->setSpacing(4);
            info->addWidget(makeMuted(QStringLiteral("Text · %1").arg(ts), false, card));
            auto *body = new QLabel(preview, card);
            body->setWordWrap(true);
            info->addWidget(body);
            row->addLayout(info, 1);
        }

        auto *copyBtn = makeSecondaryBtn(QStringLiteral("Copy"), card);
        connect(copyBtn, &QPushButton::clicked, this, [this, entry] {
            emit useHistoryEntryRequested(entry);
            histFeedbackLabel_->setText(QStringLiteral("Copied to clipboard"));
            QTimer::singleShot(1800, this, [this] { histFeedbackLabel_->clear(); });
        });
        row->addWidget(copyBtn, 0, Qt::AlignVCenter);
        histCardsLayout_->addWidget(card);
    }

    histEmptyCard_->setVisible(shown == 0);
}

void MainWindow::refreshLayout(const QList<ScreenLayoutEntry> &entries, const QString &localDeviceId,
    const QHash<QString, QString> &deviceNames, const QSet<QString> &onlineDeviceIds,
    const QHash<QString, bool> &deviceEnabled)
{
    layoutCanvas_->updateLayout(entries, localDeviceId, deviceNames, onlineDeviceIds, deviceEnabled);
}

void MainWindow::setLocalCursor(const QString &screenId, double normalizedX, double normalizedY)
{
    layoutCanvas_->setLocalCursor(screenId, normalizedX, normalizedY);
}

void MainWindow::updateRemoteCursor(const QString &deviceId, const QString &screenId,
    double normalizedX, double normalizedY)
{
    layoutCanvas_->updateRemoteCursor(deviceId, screenId, normalizedX, normalizedY);
}

void MainWindow::refreshPortForwardRules(const QJsonArray &rules, const QList<DeviceInfo> &devices, bool fromRemote)
{
    pfCanonicalRules_ = rules;
    pfDevices_ = devices;
    if (pfHasDraft_) {
        if (fromRemote)
            pfConflictBanner_->setVisible(true);
        return;
    }
    pfConflictBanner_->setVisible(false);
    rebuildPortForwardRows(rules, devices);
}

void MainWindow::rebuildPortForwardRows(const QJsonArray &rules, const QList<DeviceInfo> &devices)
{
    pfRows_.clear();
    clearLayout(pfRowsLayout_);
    pfDevices_ = devices;

    // Ensure offline devices referenced by existing rules remain selectable.
    QSet<QString> known;
    for (const auto &d : pfDevices_)
        known.insert(d.id);
    for (const QJsonValue &val : rules) {
        const QJsonObject obj = val.toObject();
        for (const QString &k : {QStringLiteral("inDeviceId"), QStringLiteral("outDeviceId")}) {
            const QString id = obj.value(k).toString();
            if (!id.isEmpty() && !known.contains(id)) {
                known.insert(id);
                pfDevices_.append(DeviceInfo{id, QStringLiteral("Offline Device (%1)").arg(id.left(8)), {}, {}, false, std::nullopt});
            }
        }
    }

    for (const QJsonValue &val : rules)
        addPortForwardRow(val.toObject());
    pfEmptyCard_->setVisible(pfRows_.isEmpty());
}

void MainWindow::addPortForwardRow(const QJsonObject &rule)
{
    PortForwardRowWidgets w;
    w.ruleId = rule.value(QStringLiteral("id")).toString();
    if (w.ruleId.isEmpty())
        w.ruleId = QUuid::createUuid().toString(QUuid::WithoutBraces);

    w.card = makeCard();
    auto *outer = new QVBoxLayout(w.card);
    outer->setContentsMargins(14, 12, 14, 12);
    outer->setSpacing(8);

    auto markDraft = [this] {
        pfHasDraft_ = true;
        pfValidationBanner_->setVisible(false);
        pfStatusLabel_->setText(QStringLiteral("Unsaved changes"));
    };

    auto buildDeviceCombo = [&](const QString &selectedId) {
        auto *box = new QComboBox(w.card);
        box->setMinimumWidth(145);
        for (const auto &d : pfDevices_)
            box->addItem(d.baseTitle(), d.id);
        const int idx = box->findData(selectedId);
        if (idx >= 0)
            box->setCurrentIndex(idx);
        connect(box, &QComboBox::currentIndexChanged, this, markDraft);
        return box;
    };

    auto *topRow = new QHBoxLayout;
    topRow->setSpacing(6);
    w.enabledBox = new QCheckBox(QStringLiteral("On"), w.card);
    w.enabledBox->setChecked(rule.value(QStringLiteral("enabled")).toBool(true));
    connect(w.enabledBox, &QCheckBox::toggled, this, markDraft);

    w.inDeviceBox = buildDeviceCombo(rule.value(QStringLiteral("inDeviceId")).toString());
    w.inPortEdit = new QLineEdit(QString::number(rule.value(QStringLiteral("inPort")).toInt(8788)), w.card);
    w.inPortEdit->setMaximumWidth(72);
    w.inPortEdit->setPlaceholderText(QStringLiteral("Port"));
    connect(w.inPortEdit, &QLineEdit::textChanged, this, markDraft);

    w.lanBox = new QCheckBox(QStringLiteral("LAN"), w.card);
    w.lanBox->setChecked(rule.value(QStringLiteral("inAllowLan")).toBool(false));
    connect(w.lanBox, &QCheckBox::toggled, this, markDraft);

    auto *arrow = new QLabel(QStringLiteral("→"), w.card);
    w.outDeviceBox = buildDeviceCombo(rule.value(QStringLiteral("outDeviceId")).toString());
    w.outHostEdit = new QLineEdit(rule.value(QStringLiteral("outHost")).toString(QStringLiteral("127.0.0.1")), w.card);
    w.outHostEdit->setMaximumWidth(118);
    w.outHostEdit->setPlaceholderText(QStringLiteral("127.0.0.1"));
    connect(w.outHostEdit, &QLineEdit::textChanged, this, markDraft);

    w.outPortEdit = new QLineEdit(QString::number(rule.value(QStringLiteral("outPort")).toInt(80)), w.card);
    w.outPortEdit->setMaximumWidth(72);
    w.outPortEdit->setPlaceholderText(QStringLiteral("Port"));
    connect(w.outPortEdit, &QLineEdit::textChanged, this, markDraft);

    auto *removeBtn = makeSecondaryBtn(QStringLiteral("✕"), w.card);
    removeBtn->setMaximumWidth(34);

    topRow->addWidget(w.enabledBox);
    topRow->addWidget(w.inDeviceBox, 1);
    topRow->addWidget(w.inPortEdit);
    topRow->addWidget(w.lanBox);
    topRow->addWidget(arrow);
    topRow->addWidget(w.outDeviceBox, 1);
    topRow->addWidget(w.outHostEdit);
    topRow->addWidget(w.outPortEdit);
    topRow->addWidget(removeBtn);

    w.noteEdit = new QLineEdit(rule.value(QStringLiteral("note")).toString(), w.card);
    w.noteEdit->setPlaceholderText(QStringLiteral("Optional note"));
    connect(w.noteEdit, &QLineEdit::textChanged, this, markDraft);

    outer->addLayout(topRow);
    outer->addWidget(w.noteEdit);

    QFrame *cardPtr = w.card;
    connect(removeBtn, &QPushButton::clicked, this, [this, cardPtr, markDraft] {
        for (int i = 0; i < pfRows_.size(); ++i) {
            if (pfRows_.at(i).card == cardPtr) {
                pfRows_.removeAt(i);
                break;
            }
        }
        pfRowsLayout_->removeWidget(cardPtr);
        cardPtr->deleteLater();
        markDraft();
        pfEmptyCard_->setVisible(pfRows_.isEmpty());
    });

    pfRows_.append(w);
    pfRowsLayout_->addWidget(w.card);
}

bool MainWindow::commitPortForwardDraft(bool navigateOverview)
{
    pfValidationBanner_->setVisible(false);
    QJsonArray candidate;
    QSet<QString> listenKeys;

    for (const auto &row : pfRows_) {
        bool inOk = false, outOk = false;
        const int inPort = row.inPortEdit->text().trimmed().toInt(&inOk);
        const int outPort = row.outPortEdit->text().trimmed().toInt(&outOk);
        const QString host = row.outHostEdit->text().trimmed().isEmpty()
            ? QStringLiteral("127.0.0.1")
            : row.outHostEdit->text().trimmed();
        const QString inDev = row.inDeviceBox->currentData().toString();
        const QString outDev = row.outDeviceBox->currentData().toString();

        if (!inOk || !outOk || inPort < 1 || inPort > 65535 || outPort < 1 || outPort > 65535) {
            pfValidationText_->setText(QStringLiteral("Ports must be numbers from 1 to 65535."));
            pfValidationBanner_->setVisible(true);
            return false;
        }
        if (inDev == outDev && inPort == outPort) {
            pfValidationText_->setText(QStringLiteral("In and Out cannot be the same port on the same device."));
            pfValidationBanner_->setVisible(true);
            return false;
        }
        const QString listenKey = inDev + u'#' + QString::number(inPort);
        if (listenKeys.contains(listenKey)) {
            pfValidationText_->setText(QStringLiteral("Two rules listen on the same port of the same device."));
            pfValidationBanner_->setVisible(true);
            return false;
        }
        listenKeys.insert(listenKey);

        candidate.append(QJsonObject{
            {QStringLiteral("id"), row.ruleId},
            {QStringLiteral("inDeviceId"), inDev},
            {QStringLiteral("inPort"), inPort},
            {QStringLiteral("inAllowLan"), row.lanBox->isChecked()},
            {QStringLiteral("outDeviceId"), outDev},
            {QStringLiteral("outHost"), host},
            {QStringLiteral("outPort"), outPort},
            {QStringLiteral("note"), row.noteEdit->text().trimmed()},
            {QStringLiteral("enabled"), row.enabledBox->isChecked()}
        });
    }

    pfHasDraft_ = false;
    pfConflictBanner_->setVisible(false);
    pfCanonicalRules_ = candidate;
    emit portForwardRulesCommitted(candidate);

    if (navigateOverview) {
        navigateTo(Section::Overview);
    } else {
        pfStatusLabel_->setText(QStringLiteral("Rules applied"));
        QTimer::singleShot(2500, this, [this] {
            if (!pfHasDraft_)
                pfStatusLabel_->clear();
        });
    }
    return true;
}

void MainWindow::loadSettingsFromState(bool firstRunBanner)
{
    updatingUi_ = true;
    setFirstRunBanner_->setVisible(firstRunBanner || state_.needsSetup);
    setValidationBanner_->setVisible(false);

    setClientHostDraft_ = state_.config.host;
    setModeBox_->setCurrentIndex(state_.config.mode == AppConfig::Mode::Server ? 0 : 1);
    setPortSpin_->setValue(state_.config.port);
    setPasswordEdit_->setText(state_.config.password);
    setEncryptCheck_->setChecked(state_.config.encryptTransport);
    setInputSharingCheck_->setChecked(state_.config.inputSharingEnabled);
    setReverseScrollCheck_->setChecked(state_.config.reverseMouseVerticalScroll);
    setShiftBox_->setCurrentText(state_.config.keyboardModifierMap.shift);
    setControlBox_->setCurrentText(state_.config.keyboardModifierMap.control);
    setAltBox_->setCurrentText(state_.config.keyboardModifierMap.alt);
    setMetaBox_->setCurrentText(state_.config.keyboardModifierMap.meta);
    setLaunchAtLoginCheck_->setChecked(state_.launchAtLogin);

    updateSettingsModeUi();
    updateSettingsInputUi();
    updatingUi_ = false;
}

void MainWindow::updateSettingsModeUi()
{
    const bool isClient = setModeBox_->currentIndex() == 1;
    if (isClient) {
        setHostEdit_->setReadOnly(false);
        setHostEdit_->setText(setClientHostDraft_);
        setHostHint_->setText(QStringLiteral("Enter the LAN IP shown on the server."));
    } else {
        if (!setHostEdit_->isReadOnly())
            setClientHostDraft_ = setHostEdit_->text().trimmed();
        setHostEdit_->setReadOnly(true);
        setHostEdit_->setText(state_.localLanAddress);
        if (setPasswordEdit_->text().isEmpty())
            setPasswordEdit_->setText(QUuid::createUuid().toString(QUuid::WithoutBraces).remove(u'-').left(20));
        setHostHint_->setText(QStringLiteral("Share this address with child devices on the same LAN."));
    }
    setCopyHostBtn_->setVisible(!isClient);
    setCopyPwdBtn_->setVisible(!isClient);
}

void MainWindow::updateSettingsInputUi()
{
    const bool enabled = setInputSharingCheck_->isChecked();
    setReverseScrollCheck_->setEnabled(enabled);
    setShiftBox_->setEnabled(enabled);
    setControlBox_->setEnabled(enabled);
    setAltBox_->setEnabled(enabled);
    setMetaBox_->setEnabled(enabled);
}

void MainWindow::saveSettings()
{
    setValidationBanner_->setVisible(false);
    const AppConfig::Mode mode = setModeBox_->currentIndex() == 0
        ? AppConfig::Mode::Server
        : AppConfig::Mode::ChildDevice;
    const QString host = mode == AppConfig::Mode::ChildDevice ? setHostEdit_->text().trimmed() : state_.config.host;
    const QString password = setPasswordEdit_->text();

    if (mode == AppConfig::Mode::ChildDevice && host.isEmpty()) {
        setValidationText_->setText(QStringLiteral("Enter the server LAN address for this child device."));
        setValidationBanner_->setVisible(true);
        setHostEdit_->setFocus();
        return;
    }
    if (mode == AppConfig::Mode::ChildDevice
        && (host == QStringLiteral("127.0.0.1") || host.compare(QStringLiteral("localhost"), Qt::CaseInsensitive) == 0)) {
        setValidationText_->setText(QStringLiteral("Use the server machine's LAN IP, not 127.0.0.1."));
        setValidationBanner_->setVisible(true);
        setHostEdit_->setFocus();
        return;
    }
    if (password.isEmpty()) {
        setValidationText_->setText(QStringLiteral("Enter the same sync password on every device."));
        setValidationBanner_->setVisible(true);
        setPasswordEdit_->setFocus();
        return;
    }

    if (!setEncryptCheck_->isChecked() && state_.config.encryptTransport
        && QMessageBox::question(this, QStringLiteral("Disable Transport Encryption"),
               QStringLiteral("Clipboard and input data will travel unencrypted, authenticated by the sync password. "
                              "Only do this on a trusted network. Continue?"))
            != QMessageBox::Yes) {
        setEncryptCheck_->setChecked(true);
        return;
    }

    AppConfig next = state_.config;
    next.mode = mode;
    next.host = host;
    next.port = static_cast<quint16>(setPortSpin_->value());
    next.password = password;
    next.encryptTransport = setEncryptCheck_->isChecked();
    next.paused = false;
    next.inputSharingEnabled = setInputSharingCheck_->isChecked();
    next.reverseMouseVerticalScroll = setReverseScrollCheck_->isChecked();
    next.keyboardModifierMap.shift = setShiftBox_->currentText();
    next.keyboardModifierMap.control = setControlBox_->currentText();
    next.keyboardModifierMap.alt = setAltBox_->currentText();
    next.keyboardModifierMap.meta = setMetaBox_->currentText();

    const bool wasFirstRun = setFirstRunBanner_->isVisible();
    emit settingsSaved(next);
    setSavedLabel_->setText(QStringLiteral("Settings saved"));
    QTimer::singleShot(2500, this, [this] { setSavedLabel_->clear(); });

    if (wasFirstRun && next.isComplete())
        navigateTo(Section::Overview);
}

void MainWindow::setUpdateStatus(const QString &status, const QUrl &releaseUrl, const QString &actionText)
{
    updStatusLabel_->setText(status);
    pendingUpdateUrl_ = releaseUrl;
    if (releaseUrl.isValid() && !actionText.isEmpty()) {
        updInstallBtn_->setText(actionText);
        updInstallBtn_->setVisible(true);
    } else {
        updInstallBtn_->setVisible(false);
    }
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (!allowQuit_ && hideToTray_) {
        event->ignore();
        hide();
        updateLayoutActiveState();
        return;
    }
    QMainWindow::closeEvent(event);
}

void MainWindow::showEvent(QShowEvent *event)
{
    QMainWindow::showEvent(event);
    updateLayoutActiveState();
}

void MainWindow::hideEvent(QHideEvent *event)
{
    QMainWindow::hideEvent(event);
    updateLayoutActiveState();
}

void MainWindow::changeEvent(QEvent *event)
{
    QMainWindow::changeEvent(event);
    if (!applyingTheme_
        && (event->type() == QEvent::ApplicationPaletteChange || event->type() == QEvent::PaletteChange)) {
        applyThemeStylesheet();
    }
}

void MainWindow::applyThemeStylesheet()
{
    const bool dark = QApplication::palette().color(QPalette::Window).lightness() < 128;
    if (appliedDarkTheme_.has_value() && *appliedDarkTheme_ == dark)
        return;
    appliedDarkTheme_ = dark;
    applyingTheme_ = true;
    for (auto *btn : std::as_const(navButtons_))
        btn->setDarkMode(dark);

    const QString appBg = dark ? QStringLiteral("#17191F") : QStringLiteral("#F7F8FA");
    const QString sideBg = dark ? QStringLiteral("#1C1F27") : QStringLiteral("#F0F2F6");
    const QString cardBg = dark ? QStringLiteral("#232731") : QStringLiteral("#FFFFFF");
    const QString subtleBg = dark ? QStringLiteral("#2A2F3C") : QStringLiteral("#F3F5F8");
    const QString border = dark ? QStringLiteral("#323846") : QStringLiteral("#E2E6ED");
    const QString divider = dark ? QStringLiteral("#2B313E") : QStringLiteral("#E3E7EF");
    const QString text = dark ? QStringLiteral("#F3F4F6") : QStringLiteral("#181C24");
    const QString muted = dark ? QStringLiteral("#9AA3B2") : QStringLiteral("#5F6A7D");
    const QString accent = dark ? QStringLiteral("#3B82F6") : QStringLiteral("#2563EB");
    const QString accentHover = dark ? QStringLiteral("#60A5FA") : QStringLiteral("#1D4ED8");
    const QString accentSoft = dark ? QStringLiteral("#1E3A5F") : QStringLiteral("#EBF2FF");
    const QString success = dark ? QStringLiteral("#22C55E") : QStringLiteral("#16A34A");
    const QString successSoft = dark ? QStringLiteral("#143322") : QStringLiteral("#DCFCE7");
    const QString warning = dark ? QStringLiteral("#F59E0B") : QColor(0xD9, 0x77, 0x06).name();
    const QString warningSoft = dark ? QStringLiteral("#3B2B12") : QStringLiteral("#FEF3C7");
    const QString danger = dark ? QStringLiteral("#EF4444") : QStringLiteral("#DC2626");
    const QString dangerSoft = dark ? QStringLiteral("#3B181A") : QStringLiteral("#FEE2E2");
    const QString badgeBg = dark ? QStringLiteral("#2D3342") : QStringLiteral("#E5E9F1");

    const QString qss = QStringLiteral(
        "#appRoot, #pageHost, #pageScroll, #scrollContent { background: %1; color: %7; }"
        "#sidebar { background: %2; border-right: 1px solid %6; }"
        "#navDivider { background: %6; }"
        "#brandTitle { font-size: 14px; font-weight: 600; color: %7; }"
        "#versionChip { background: %18; color: %8; border-radius: 6px; padding: 1px 6px; font-size: 11px; font-weight: 600; }"
        "#statusCardMode { font-size: 12px; font-weight: 600; color: %7; }"
        "#card { background: %3; border: 1px solid %5; border-radius: 10px; }"
        "#subtleCard { background: %4; border: 1px solid %5; border-radius: 8px; }"
        "#pageTitle { font-size: 21px; font-weight: 600; color: %7; }"
        "#cardTitle { font-size: 14px; font-weight: 600; color: %7; }"
        "#mutedLabel { font-size: 12px; color: %8; }"
        "#primaryBtn { background: %9; color: #FFFFFF; border: none; border-radius: 7px; padding: 7px 14px; font-weight: 600; }"
        "#primaryBtn:hover { background: %10; }"
        "#secondaryBtn { background: %4; color: %7; border: 1px solid %5; border-radius: 7px; padding: 6px 12px; }"
        "#secondaryBtn:hover { border-color: %9; }"
        "#modeChip { background: %4; color: %7; border: 1px solid %5; border-radius: 15px; padding: 6px 12px; font-size: 12px; }"
        "#modeChip:checked { background: %9; color: #FFFFFF; border-color: %9; font-weight: 600; }"
        "#statusPill { border-radius: 11px; padding: 3px 10px; font-size: 11px; font-weight: 600; background: %4; color: %8; }"
        "#statusPill[pillState=\"success\"] { background: %13; color: %12; }"
        "#statusPill[pillState=\"warning\"] { background: %15; color: %14; }"
        "#statusPill[pillState=\"accent\"] { background: %11; color: %9; }"
        "#warningBanner { background: %15; border: 1px solid %14; border-radius: 8px; color: %14; }"
        "#dangerBanner { background: %17; border: 1px solid %16; border-radius: 8px; color: %16; }"
        "#accentBanner { background: %11; border: 1px solid %9; border-radius: 8px; }"
        "QLineEdit, QSpinBox, QComboBox { background: %4; color: %7; border: 1px solid %5; border-radius: 6px; padding: 5px 8px; }"
        "QLineEdit:focus, QSpinBox:focus, QComboBox:focus { border-color: %9; }"
        "QCheckBox { color: %7; spacing: 7px; }"
    ).arg(appBg, sideBg, cardBg, subtleBg, border, divider, text, muted, accent)
     .arg(accentHover, accentSoft, success, successSoft, warning, warningSoft, danger, dangerSoft, badgeBg);

    setStyleSheet(qss);
    applyingTheme_ = false;
    refreshSidebar();
}
