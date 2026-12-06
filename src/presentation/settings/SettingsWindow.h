#pragma once
#include <QDialog>
#include <QHash>
#include <QVariant>

class QWidget;
class QLabel;
class QPushButton;
namespace devhub::application::settings { class SettingsService; struct SettingDescriptor; }
namespace devhub::presentation::theme { class ThemeManager; }
namespace devhub::application::assistant { class AssistantController; class ICodexExecutableProbe; }
namespace devhub::application::github { class GitHubService; }
namespace devhub::presentation::settings {
class SettingsWindow final : public QDialog {
    Q_OBJECT
public:
    SettingsWindow(application::settings::SettingsService& settings,
                   presentation::theme::ThemeManager& theme, QString workspaceId = {}, QWidget* parent = nullptr,
                   application::assistant::AssistantController* assistant = nullptr,
                   application::assistant::ICodexExecutableProbe* probe = nullptr,
                   application::github::GitHubService* github = nullptr);
signals:
    void changePasswordRequested();
    void settingsApplied();
private:
    void saveSettings();
    void updateChangeState();
    [[nodiscard]] static QWidget* createSettingControl(const application::settings::SettingDescriptor& descriptor,
                                                       const QVariant& value, QWidget* page);
    [[nodiscard]] QVariant valueForControl(QWidget* control) const;
    application::settings::SettingsService& m_settings;
    presentation::theme::ThemeManager& m_theme;
    application::github::GitHubService* m_githubService = nullptr;
    QString m_workspaceId;
    QHash<QString, QWidget*> m_controls;
    QHash<QString, QVariant> m_initialValues;
    QHash<QString, QLabel*> m_valueStates;
    QLabel* m_changeState = nullptr;
    QPushButton* m_saveButton = nullptr;
};
} // namespace devhub::presentation::settings
