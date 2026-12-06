#include "MainWindow.h"
#include "ModuleNavigation.h"
#include "ModuleNavigationController.h"

#include "../authentication/AuthenticationWidgets.h"
#include "../authentication/ChangePasswordDialog.h"
#include "../buildtest/BuildTestPage.h"
#include "../databases/DatabasePage.h"
#include "../settings/SettingsWindow.h"
#include "../../application/authentication/AuthenticationService.h"
#include "../../application/authentication/SessionController.h"
#include "../../application/assistant/AssistantController.h"
#include "../../application/assistant/AssistantToolRuntime.h"
#include "../../application/github/GitHubService.h"
#include "../../application/github/GitHubMonitorService.h"
#include "../../application/settings/SettingsService.h"
#include "../../application/workspaces/WorkspaceContext.h"

#include <QFileDialog>
#include <QMessageBox>
#include <QStatusBar>
#include <QSettings>

namespace devhub::presentation::shell {

void MainWindow::selectQuickModule(int routeId)
{
    if (m_moduleNavigation) (void)m_moduleNavigation->select(routeId);
}

void MainWindow::activateQuickWorkspace(const QString& id) { activateWorkspace(id); }
void MainWindow::addQuickWorkspace() { addWorkspace(); }
void MainWindow::lockQuickSession()
{
    if (!m_archivingWorkspaceIds.isEmpty()) {
        m_workspaceActionMessage = tr("Finish or cancel workspace removal before locking DevHub.");
        m_workspaceActionTone = QStringLiteral("error");
        emit shellChanged();
        return;
    }
    emit manualLockRequested();
}

void MainWindow::openQuickTerminal()
{
    const auto active = m_workspaceContext.activeWorkspace();
    if (!active) { statusBar()->showMessage(tr("Select a workspace first."), 3500); return; }
    const auto result = m_terminalLauncher.openAt(active->path().canonicalPath());
    if (!result) QMessageBox::warning(this, tr("Could not open terminal"), result.error().userMessage +
        QStringLiteral("\n\n") + result.error().technicalMessage);
}

void MainWindow::restartQuickServices()
{
    const auto active = m_workspaceContext.activeWorkspace();
    if (!active) { statusBar()->showMessage(tr("Select a workspace first."), 3500); return; }
    int restarted = 0;
    for (const auto& state : m_serviceCoordinator.states()) {
        if (state.definition.workspaceId != active->id().toString()) continue;
        if (state.lifecycle != application::services::ServiceLifecycleState::Running
            && state.lifecycle != application::services::ServiceLifecycleState::Failed) continue;
        const auto result = m_serviceCoordinator.restart(state.definition.id, active->path().canonicalPath());
        if (!result) statusBar()->showMessage(result.error().userMessage, 5000);
        else ++restarted;
    }
    statusBar()->showMessage(restarted == 0 ? tr("No running services to restart.")
        : tr("Restarting %1 service(s)…").arg(restarted), 4000);
}

void MainWindow::runQuickBuild()
{
    selectQuickModule(moduleRouteId(ModuleRoute::BuildTest));
    if (m_buildTestPage) m_buildTestPage->runCurrentBuild();
}

void MainWindow::runQuickTests()
{
    selectQuickModule(moduleRouteId(ModuleRoute::BuildTest));
    if (m_buildTestPage) m_buildTestPage->runCurrentTests();
}

void MainWindow::cancelQuickBuild()
{
    const auto active = m_workspaceContext.activeWorkspace();
    if (!active || m_buildExecution.activeWorkspaceId() != active->id().toString()) {
        statusBar()->showMessage(tr("There is no build or test operation for the active workspace."), 3500);
        return;
    }
    m_buildExecution.cancel();
}

void MainWindow::showFailedTests()
{
    selectQuickModule(moduleRouteId(ModuleRoute::BuildTest));
    if (m_buildTestPage) m_buildTestPage->openFailedTests();
}

void MainWindow::openQuickFolder()
{
    const QString directory = QFileDialog::getExistingDirectory(this, tr("Open workspace folder"));
    if (directory.isEmpty()) return;
    const auto selected = m_workspaceManager.validator().validate(directory);
    if (selected) {
        const auto registered = m_workspaceManager.list();
        if (registered) for (const auto& workspace : registered.value())
            if (application::workspaces::WorkspaceValidator::pathsEqual(
                    workspace.path().canonicalPath(), selected.value().path.canonicalPath())) {
                activateWorkspace(workspace.id().toString()); return;
            }
    }
    addWorkspace(directory);
}

void MainWindow::openQuickSettings()
{
    const QString workspaceId = m_workspaceContext.activeWorkspace()
        ? m_workspaceContext.activeWorkspace()->id().toString() : QString{};
    devhub::presentation::settings::SettingsWindow dialog(m_settingsService, m_themeManager, workspaceId, this,
                                                           &m_assistantController, &m_assistantSetupProbe, m_githubService);
    connect(&dialog, &devhub::presentation::settings::SettingsWindow::settingsApplied, &m_assistantController, [this] {
        m_githubService->setClientId(m_settingsService.value(QStringLiteral("github/clientId")).toString());
        m_githubMonitor->configurationChanged();
        m_assistantController.applyConfiguration({m_settingsService.value(QStringLiteral("assistant/executable")).toString(), m_settingsService.value(QStringLiteral("assistant/model")).toString()});
        m_assistantToolRuntime.reloadSomethingTasksSettings();
        if (m_session.account()) m_assistantController.setPersistenceContext(m_session.account()->id().toString(),
            m_settingsService.value(QStringLiteral("assistant/restoreConversation")).toBool());
    });
    connect(&dialog, &devhub::presentation::settings::SettingsWindow::changePasswordRequested,
            &dialog, [this] {
        if (!m_session.account()) return;
        devhub::presentation::authentication::ChangePasswordDialog passwordDialog(
            m_session.account()->normalizedUsername(), m_authentication, this);
        passwordDialog.exec();
    });
    if (dialog.exec() == QDialog::Accepted && m_databasePage) {
        m_databasePage->setQueryHistoryPreferences(
            m_settingsService.value(QStringLiteral("database/queryHistoryEnabled")).toBool(),
            m_settingsService.value(QStringLiteral("database/queryHistoryLimit")).toInt());
    }
}


} // namespace devhub::presentation::shell
