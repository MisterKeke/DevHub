#include "MainWindow.h"

#include "../workspaces/AddWorkspaceDialog.h"
#include "../workspaces/WorkspaceListModel.h"
#include "../workspaces/WorkspaceListView.h"
#include "../../application/commands/CommandRegistry.h"
#include "../../application/commands/ICommandSearchProvider.h"
#include "../../application/notifications/NotificationService.h"
#include "../../application/tasks/TaskScheduler.h"
#include "../../application/workspaces/WorkspaceContext.h"
#include "../../application/workspaces/WorkspaceManager.h"
#include "../../application/workspaces/WorkspaceStateStore.h"

#include <QAbstractItemView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QUuid>
#include <utility>

namespace devhub::presentation::shell {

void MainWindow::restoreWorkspaceSelection()
{
    reloadWorkspaces();
}

void MainWindow::reloadWorkspaces(QString preferredId, bool chooseFallback)
{
    if (preferredId.isEmpty() && m_workspaceList->currentIndex().isValid())
        preferredId = m_workspaceList->currentIndex().data(devhub::presentation::workspaces::WorkspaceListModel::WorkspaceIdRole).toString();
    if (preferredId.isEmpty()) {
        const auto saved = m_workspaceState.selected(m_workspaceManager.accountId());
        if (saved) preferredId = saved->toString();
    }
    auto result = m_workspaceManager.list();
    if (!result) { statusBar()->showMessage(result.error().userMessage, 6000); return; }
    m_workspaceModel->setWorkspaces(result.value());
    QVector<application::commands::SearchCandidate> workspaceEntries;
    QStringList currentCommandIds;
    for (const auto& workspace : result.value()) {
        const QString id = workspace.id().toString();
        const QString commandId = QStringLiteral("workspace.open.%1").arg(id);
        currentCommandIds.append(commandId);
        workspaceEntries.push_back({workspace.displayName(), workspace.path().enteredPath(), commandId, tr("Workspaces")});
        if (!m_commandRegistry->contains(commandId)) {
            m_commandRegistry->addCommand(commandId, tr("Open workspace: %1").arg(workspace.displayName()),
                application::commands::CommandCategory::Workspace, [this, id] { activateWorkspace(id); }, {},
                workspace.path().enteredPath(), {workspace.displayName().toLower(), tr("workspace")});
        }
    }
    m_workspaceSearchProvider->setEntries(std::move(workspaceEntries));
    for (const QString& staleId : std::as_const(m_workspaceCommandIds))
        if (!currentCommandIds.contains(staleId)) m_commandRegistry->removeCommand(staleId);
    m_workspaceCommandIds = std::move(currentCommandIds);
    int selectedRow = m_workspaceModel->rowForId(preferredId);
    if (selectedRow < 0 && chooseFallback) {
        for (int row = 0; row < m_workspaceModel->rowCount(); ++row) {
            const auto* workspace = m_workspaceModel->workspaceAt(row);
            if (workspace && workspace->status() == domain::workspace::WorkspaceStatus::Ready) { selectedRow = row; break; }
        }
    }
    if (selectedRow >= 0) m_workspaceList->setCurrentIndex(m_workspaceModel->index(selectedRow, 0));
    else if (!chooseFallback) {
        const QSignalBlocker blocker(m_workspaceList->selectionModel());
        m_workspaceList->clearSelection();
        m_workspaceList->setCurrentIndex({});
    }
    else if (m_workspaceModel->rowCount() == 0) {
        m_workspaceContext.clear(); m_workspaceState.clearSelected(m_workspaceManager.accountId());
        m_workspacePath->setText(tr("No workspace selected"));
    }
}

void MainWindow::addWorkspace(QString initialPath)
{
    if (!m_archivingWorkspaceIds.isEmpty()) return;
    devhub::presentation::workspaces::AddWorkspaceDialog dialog(this);
    if (!initialPath.isEmpty()) {
        if (auto* path = dialog.findChild<QLineEdit*>(QStringLiteral("workspacePath"))) path->setText(initialPath);
    }
    if (dialog.exec() != QDialog::Accepted) return;
    QString restoredId;
    const auto candidatePath = m_workspaceManager.validator().validate(dialog.folderPath());
    if (candidatePath) {
        const auto archived = m_workspaceManager.listArchived();
        if (archived) for (const auto& workspace : archived.value())
            if (application::workspaces::WorkspaceValidator::pathsEqual(
                    workspace.path().canonicalPath(), candidatePath.value().path.canonicalPath())) {
                restoredId = workspace.id().toString(); break;
            }
    }
    auto result = m_workspaceManager.add(dialog.displayName(), dialog.folderPath());
    if (!result) { QMessageBox::warning(this, tr("Could not add workspace"), result.error().userMessage); return; }
    const QString id = result.value().id().toString();
    m_scheduler.setWorkspaceBlocked(QUuid(id), false);
    if (!restoredId.isEmpty() && restoredId == id)
        m_workspaceActionMessage = tr("Restored the existing workspace and its DevHub data.");
    reloadWorkspaces(id);
    activateWorkspace(id);
    emit shellChanged();
}

bool MainWindow::requestAssistantWorkspaceOpen(const QString& id,
    std::function<bool()> revalidate, std::function<void()> committed)
{
    return activateWorkspace(id, std::move(revalidate), std::move(committed));
}

bool MainWindow::activateWorkspace(const QString& id, std::function<bool()> revalidate,
    std::function<void()> committed)
{
    if (id.isEmpty() || !m_archivingWorkspaceIds.isEmpty() || (revalidate && !revalidate())) return false;
    const auto active = m_workspaceContext.activeWorkspace();
    if (active && active->id().toString() != id && !confirmDatabaseTransition()) {
        const QSignalBlocker blocker(m_workspaceList->selectionModel());
        m_workspaceList->setCurrentIndex(m_workspaceModel->index(m_workspaceModel->rowForId(active->id().toString()), 0));
        return false;
    }
    // Transition prompts may run a nested event loop. Recheck authorization,
    // target path and scope after those prompts, immediately before activation.
    if (revalidate && !revalidate()) return false;
    auto workspaceId = domain::workspace::WorkspaceId::fromString(id);
    if (!workspaceId) return false;
    auto result = m_workspaceManager.activate(workspaceId.value());
    if (!result) {
        statusBar()->showMessage(result.error().userMessage, 6000);
        application::notifications::NotificationDraft draft;
        draft.severity = application::notifications::NotificationSeverity::Warning;
        draft.category = application::notifications::NotificationCategory::Workspace;
        draft.title = tr("Workspace unavailable"); draft.message = result.error().userMessage;
        draft.deduplicationKey = QStringLiteral("workspace-unavailable:%1").arg(id);
        (void)m_notificationService.post(std::move(draft));
        return false;
    }
    if (committed) committed();
    m_workspaceContext.activate(result.value());
    m_workspaceState.setSelected(m_workspaceManager.accountId(), result.value().id());
    const int row = m_workspaceModel->rowForId(id);
    if (row >= 0 && m_workspaceList->currentIndex().row() != row) m_workspaceList->setCurrentIndex(m_workspaceModel->index(row, 0));
    return true;
}


} // namespace devhub::presentation::shell
