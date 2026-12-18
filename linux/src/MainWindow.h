#pragma once

#include "AppConfig.h"
#include "InputModels.h"
#include "SleepPreventionController.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QMainWindow>
#include <QSet>
#include <QStringList>
#include <QUrl>

#include <optional>

class QCheckBox;
class QComboBox;
class QEvent;
class QFrame;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QTimer;
class QVBoxLayout;
class QWidget;
class ScreenLayoutCanvas;
class TimePlanGrid;

class MainWindow final : public QMainWindow {
    Q_OBJECT
public:
    enum class Section {
        Overview,
        ClipboardHistory,
        ScreenLayout,
        PortForward,
        SleepPrevention,
        Settings,
        Updates
    };

    struct DeviceInfo {
        QString id;
        QString name;
        QString address;
        QString role;
        bool isLocal = false;
        std::optional<bool> inputEnabled;

        QString baseTitle() const {
            const QString n = name.trimmed().isEmpty() ? QStringLiteral("Unknown Device") : name;
            return address.trimmed().isEmpty() ? n : QStringLiteral("%1 (%2)").arg(n, address);
        }

        QString titleWithStatus() const {
            const QString state = !inputEnabled.has_value()
                ? QStringLiteral("Unknown")
                : (*inputEnabled ? QStringLiteral("Enabled") : QStringLiteral("Disabled"));
            return QStringLiteral("%1 [%2]").arg(baseTitle(), state);
        }
    };

    struct UiState {
        AppConfig config;
        QString statusText;
        QString inputStatusText;
        QString localLanAddress;
        QString sessionSummary;
        QStringList capabilityLimitations;
        int peerCount = 0;
        bool needsSetup = false;
        bool isPaused = false;
        bool isTransportActive = false;
        bool launchAtLogin = false;
        QString effectiveControlDeviceId;
        QList<DeviceInfo> devices;
        QStringList clipboardFileNames;
        SleepPreventionDuration sleepSelection = SleepPreventionDuration::Disabled;
        QString sleepStatusText;
        std::optional<SleepPreventionSuspensionReason> sleepSuspension;
        bool lowBatteryGuard = false;
        SleepTimePlan sleepTimePlan;
        QString installSourceName;
    };

    explicit MainWindow(bool hideToTrayOnClose, QWidget *parent = nullptr);

    void setAllowQuit(bool allow) { allowQuit_ = allow; }
    void navigateTo(Section section, bool firstRunSetup = false);
    void showAndActivate();
    bool isLayoutViewActive() const;

    void refreshState(const UiState &state);
    void refreshClipboardFiles(const QStringList &fileNames);
    void refreshHistory(const QList<QJsonObject> &history);
    void refreshLayout(const QList<ScreenLayoutEntry> &entries, const QString &localDeviceId,
        const QHash<QString, QString> &deviceNames, const QSet<QString> &onlineDeviceIds,
        const QHash<QString, bool> &deviceEnabled);
    void setLocalCursor(const QString &screenId, double normalizedX, double normalizedY);
    void updateRemoteCursor(const QString &deviceId, const QString &screenId,
        double normalizedX, double normalizedY);
    void refreshPortForwardRules(const QJsonArray &rules, const QList<DeviceInfo> &devices, bool fromRemote);
    void setUpdateStatus(const QString &status, const QUrl &releaseUrl = {}, const QString &actionText = {});

signals:
    void togglePauseRequested();
    void reconnectRequested();
    void inputSharingToggled(bool enabled);
    void controlDeviceSelected(const QString &deviceId);
    void autoControlSelected();
    void sendFilesRequested(const QString &targetId, const QString &targetName);
    void useHistoryEntryRequested(const QJsonObject &entry);
    void clearHistoryRequested();
    void layoutViewActiveChanged(bool active);
    void layoutChanged(const QList<ScreenLayoutEntry> &entries);
    void forgetDeviceRequested(const QString &deviceId);
    void portForwardRulesCommitted(const QJsonArray &rules);
    void sleepDurationSelected(SleepPreventionDuration duration);
    void sleepTimePlanChanged(const SleepTimePlan &plan);
    void lowBatteryGuardToggled(bool enabled);
    void settingsSaved(const AppConfig &nextConfig);
    void launchAtLoginToggled(bool enabled);
    void checkUpdatesRequested();
    void installUpdateRequested(const QUrl &releaseUrl);
    void clipboardFilesPollRequested();

protected:
    void closeEvent(QCloseEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    class NavButton;

    struct PortForwardRowWidgets {
        QFrame *card = nullptr;
        QString ruleId;
        QCheckBox *enabledBox = nullptr;
        QComboBox *inDeviceBox = nullptr;
        QLineEdit *inPortEdit = nullptr;
        QCheckBox *lanBox = nullptr;
        QComboBox *outDeviceBox = nullptr;
        QLineEdit *outHostEdit = nullptr;
        QLineEdit *outPortEdit = nullptr;
        QLineEdit *noteEdit = nullptr;
    };

    void applyThemeStylesheet();
    QWidget *buildSidebar();
    QWidget *buildOverviewPage();
    QWidget *buildHistoryPage();
    QWidget *buildLayoutPage();
    QWidget *buildPortForwardPage();
    QWidget *buildSleepPage();
    QWidget *buildSettingsPage();
    QWidget *buildUpdatesPage();

    void updateLayoutActiveState();
    void refreshSidebar();
    void refreshOverviewDevicesAndFiles();
    void refreshOverviewFiles();
    void rebuildHistoryCards();
    void rebuildPortForwardRows(const QJsonArray &rules, const QList<DeviceInfo> &devices);
    void addPortForwardRow(const QJsonObject &rule);
    bool commitPortForwardDraft(bool navigateOverview);
    void loadSettingsFromState(bool firstRunBanner);
    void updateSettingsModeUi();
    void updateSettingsInputUi();
    void saveSettings();

    bool hideToTray_ = true;
    bool allowQuit_ = false;
    bool updatingUi_ = false;
    bool applyingTheme_ = false;
    std::optional<bool> appliedDarkTheme_;
    bool layoutViewActive_ = false;
    Section activeSection_ = Section::Overview;
    UiState state_;
    QList<QJsonObject> history_;

    // Sidebar widgets
    QHash<Section, NavButton *> navButtons_;
    QWidget *statusHaloDot_ = nullptr;
    QLabel *sidebarModeLabel_ = nullptr;
    QLabel *sidebarStatusLabel_ = nullptr;
    QPushButton *sidebarActionBtn_ = nullptr;
    QStackedWidget *pages_ = nullptr;

    // Overview page
    QLabel *ovStatusPill_ = nullptr;
    QLabel *ovModeSubtitle_ = nullptr;
    QPushButton *ovPrimaryActionBtn_ = nullptr;
    QPushButton *ovPauseBtn_ = nullptr;
    QPushButton *ovCopyLanBtn_ = nullptr;
    QVBoxLayout *ovDevicesLayout_ = nullptr;
    QLabel *ovDevicesEmpty_ = nullptr;
    QLabel *ovFilesSummary_ = nullptr;
    QVBoxLayout *ovFileButtonsLayout_ = nullptr;
    QCheckBox *ovInputCheck_ = nullptr;
    QLabel *ovInputStatus_ = nullptr;
    QComboBox *ovControlDeviceBox_ = nullptr;
    QLabel *ovSleepStatus_ = nullptr;
    QLabel *ovSleepNote_ = nullptr;
    QLabel *ovEnvLabel_ = nullptr;
    QTimer *filesPollTimer_ = nullptr;

    // History page
    QLineEdit *histSearchEdit_ = nullptr;
    QLabel *histFeedbackLabel_ = nullptr;
    QPushButton *histClearBtn_ = nullptr;
    QVBoxLayout *histCardsLayout_ = nullptr;
    QFrame *histEmptyCard_ = nullptr;

    // Screen Layout page
    ScreenLayoutCanvas *layoutCanvas_ = nullptr;
    QLabel *layoutSavedLabel_ = nullptr;

    // Port Forward page
    QFrame *pfConflictBanner_ = nullptr;
    QFrame *pfValidationBanner_ = nullptr;
    QLabel *pfValidationText_ = nullptr;
    QVBoxLayout *pfRowsLayout_ = nullptr;
    QFrame *pfEmptyCard_ = nullptr;
    QLabel *pfStatusLabel_ = nullptr;
    QList<PortForwardRowWidgets> pfRows_;
    QList<DeviceInfo> pfDevices_;
    QJsonArray pfCanonicalRules_;
    bool pfHasDraft_ = false;

    // Sleep Prevention page
    QLabel *sleepStatusHeadline_ = nullptr;
    QFrame *sleepSuspensionBanner_ = nullptr;
    QLabel *sleepSuspensionText_ = nullptr;
    QHash<int, QPushButton *> sleepModeButtons_;
    QCheckBox *sleepLowBatteryCheck_ = nullptr;
    QFrame *sleepEmptyPlanHint_ = nullptr;
    TimePlanGrid *timePlanGrid_ = nullptr;
    QLabel *sleepSelectedHoursLabel_ = nullptr;
    QLabel *sleepSavedLabel_ = nullptr;

    // Settings page
    QFrame *setFirstRunBanner_ = nullptr;
    QFrame *setValidationBanner_ = nullptr;
    QLabel *setValidationText_ = nullptr;
    QComboBox *setModeBox_ = nullptr;
    QLineEdit *setHostEdit_ = nullptr;
    QLabel *setHostHint_ = nullptr;
    QPushButton *setCopyHostBtn_ = nullptr;
    QSpinBox *setPortSpin_ = nullptr;
    QLineEdit *setPasswordEdit_ = nullptr;
    QPushButton *setTogglePwdBtn_ = nullptr;
    QPushButton *setCopyPwdBtn_ = nullptr;
    QCheckBox *setEncryptCheck_ = nullptr;
    QCheckBox *setInputSharingCheck_ = nullptr;
    QCheckBox *setReverseScrollCheck_ = nullptr;
    QComboBox *setShiftBox_ = nullptr;
    QComboBox *setControlBox_ = nullptr;
    QComboBox *setAltBox_ = nullptr;
    QComboBox *setMetaBox_ = nullptr;
    QCheckBox *setLaunchAtLoginCheck_ = nullptr;
    QLabel *setSavedLabel_ = nullptr;
    QString setClientHostDraft_;
    bool setPasswordVisible_ = false;

    // Updates & About page
    QLabel *updVersionSubtitle_ = nullptr;
    QLabel *updStatusLabel_ = nullptr;
    QPushButton *updInstallBtn_ = nullptr;
    QUrl pendingUpdateUrl_;
};
