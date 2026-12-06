#include "MainWindow.h"
#include "../buildtest/BuildTestPage.h"
#include "../git/GitPage.h"
#include "../logs/LogsPage.h"
#include "../notes/NotesPage.h"
#include "../overview/planner/PlannerController.h"
#include "../services/ServicePage.h"
#include "../../application/services/ServiceCoordinator.h"

#include <QDesktopServices>
#include <QDir>
#include <QStatusBar>
#include <QUrl>

#include <algorithm>

namespace devhub::presentation::shell {

void MainWindow::connectPlannerGitActions(devhub::presentation::git::GitPage* gitPage)
{
    connect(m_plannerController,
        &devhub::presentation::overview::planner::PlannerController::openGitCommitRequested,
        this, [this, gitPage](const QString& sha) {
            gitPage->focusCommit(sha);
            selectQuickModule(moduleRouteId(ModuleRoute::Git));
        });
    connect(m_plannerController,
        &devhub::presentation::overview::planner::PlannerController::openGitBranchRequested,
        this, [this, gitPage](const QString& branch) {
            gitPage->focusBranch(branch);
            selectQuickModule(moduleRouteId(ModuleRoute::Git));
        });
}

void MainWindow::connectPlannerWorkspaceActions(devhub::presentation::services::ServicePage* servicePage,
    devhub::presentation::logs::LogsPage* logsPage)
{
    connect(m_plannerController, &devhub::presentation::overview::planner::PlannerController::openWorkspaceFolderRequested,
            this, [this](const QString& workspaceId) {
        if (!plannerWorkspaceAuthorized(workspaceId)) return;
        const auto active = m_workspaceContext.activeWorkspace();
        const QString path = active->path().canonicalPath();
        if (!QDir(path).exists() || !QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
            statusBar()->showMessage(tr("The workspace folder could not be opened."), 5000);
    });
    connect(m_plannerController, &devhub::presentation::overview::planner::PlannerController::openWorkspaceNotesRequested,
            this, [this](const QString& workspaceId) {
        if (plannerWorkspaceAuthorized(workspaceId)) selectQuickModule(moduleRouteId(ModuleRoute::Notes));
    });
    connect(m_plannerController, &devhub::presentation::overview::planner::PlannerController::openLinkedNoteRequested,
            this, [this](const QString& workspaceId, const QString& taskId, const QString& noteId) {
        if (!plannerWorkspaceAuthorized(workspaceId) || !m_notesPage
            || m_notesPage->workspaceId() != workspaceId) {
            statusBar()->showMessage(tr("Sign in and select the linked note's workspace before opening it."), 5000);
            return;
        }
        const auto task = m_plannerController->taskDetails(taskId);
        if (task.value(QStringLiteral("taskId")).toString() != taskId
            || !m_notesPage->openNoteById(noteId)) {
            statusBar()->showMessage(tr("The note could not be opened. Resolve any pending Notes editor change and try again."), 6000);
            return;
        }
        selectQuickModule(moduleRouteId(ModuleRoute::Notes));
    });
    connect(m_plannerController, &devhub::presentation::overview::planner::PlannerController::createAndLinkNoteRequested,
            this, [this](const QString& workspaceId, const QString& taskId) {
        if (!plannerWorkspaceAuthorized(workspaceId) || !m_notesPage
            || m_notesPage->workspaceId() != workspaceId
            || m_plannerController->taskDetails(taskId).isEmpty()) {
            statusBar()->showMessage(tr("Sign in and select the task's workspace before creating a linked note."), 5000);
            return;
        }
        selectQuickModule(moduleRouteId(ModuleRoute::Notes));
        m_notesPage->createNoteForPlannerTask(workspaceId, taskId);
    });
    connect(m_plannerController, &devhub::presentation::overview::planner::PlannerController::openGitModuleRequested,
            this, [this](const QString& workspaceId) {
        if (plannerWorkspaceAuthorized(workspaceId)) selectQuickModule(moduleRouteId(ModuleRoute::Git));
    });
    connect(m_plannerController, &devhub::presentation::overview::planner::PlannerController::openLinkedServiceRequested,
            this, [this, servicePage](const QString& workspaceId, const QString& serviceId) {
        if (!plannerWorkspaceAuthorized(workspaceId)) return;
        const auto definitions = m_serviceRepository.list(workspaceId);
        if (!definitions) { statusBar()->showMessage(definitions.error().userMessage, 5000); return; }
        const auto found = std::find_if(definitions.value().cbegin(), definitions.value().cend(),
            [&serviceId](const auto& item) { return item.id == serviceId; });
        if (found == definitions.value().cend()) { statusBar()->showMessage(tr("The linked service is no longer configured."), 5000); return; }
        selectQuickModule(moduleRouteId(ModuleRoute::Services)); servicePage->focusService(serviceId);
    });
    connect(m_plannerController, &devhub::presentation::overview::planner::PlannerController::openLinkedServiceLogsRequested,
            this, [this, logsPage](const QString& workspaceId, const QString& serviceId) {
        if (!plannerWorkspaceAuthorized(workspaceId)) return;
        const auto definitions = m_serviceRepository.list(workspaceId);
        if (!definitions) { statusBar()->showMessage(definitions.error().userMessage, 5000); return; }
        const bool configured = std::any_of(definitions.value().cbegin(), definitions.value().cend(),
            [&serviceId](const auto& item) { return item.id == serviceId; });
        if (!configured) { statusBar()->showMessage(tr("The linked service is no longer configured."), 5000); return; }
        selectQuickModule(moduleRouteId(ModuleRoute::Logs)); logsPage->focusService(serviceId);
    });
    connect(m_plannerController, &devhub::presentation::overview::planner::PlannerController::runLinkedBuildProfileRequested,
            this, [this](const QString& workspaceId, const QString& taskId, const QString& profileId, bool testAction) {
        if (!plannerWorkspaceAuthorized(workspaceId) || !m_buildTestPage) return;
        const auto profiles = m_buildHistory.profiles(workspaceId);
        if (!profiles) { statusBar()->showMessage(profiles.error().userMessage, 5000); return; }
        const auto availableProfiles = profiles.value();
        const auto it = std::find_if(availableProfiles.cbegin(), availableProfiles.cend(),
            [&profileId, testAction](const auto& profile) { return profile.id == profileId && profile.testAction == testAction; });
        if (it == availableProfiles.cend()) { statusBar()->showMessage(tr("The linked profile is unavailable in the active workspace."), 5000); return; }
        selectQuickModule(moduleRouteId(ModuleRoute::BuildTest));
        m_buildTestPage->runAssociatedProfile(profileId, taskId, testAction);
    });
    connect(m_plannerController, &devhub::presentation::overview::planner::PlannerController::viewLastBuildTestResultRequested,
            this, [this](const QString& workspaceId, const QString& taskId) {
        if (!plannerWorkspaceAuthorized(workspaceId) || !m_buildTestPage) return;
        selectQuickModule(moduleRouteId(ModuleRoute::BuildTest));
        m_buildTestPage->viewLastTaskResult(taskId);
    });
    connect(m_plannerController, &devhub::presentation::overview::planner::PlannerController::startLinkedServiceRequested,
            this, &MainWindow::startPlannerLinkedService);
    connect(m_plannerController, &devhub::presentation::overview::planner::PlannerController::cancelLinkedServiceStartRequested,
            this, &MainWindow::cancelPlannerLinkedServiceStart);
}

void MainWindow::connectPlannerNoteActions()
{
    connect(m_notesPage, &devhub::presentation::notes::NotesPage::noteCreatedForPlannerTask,
            this, [this](const QString& workspaceId, const QString& taskId, const QString& noteId) {
        if (!plannerWorkspaceAuthorized(workspaceId)) {
            statusBar()->showMessage(tr("The note was created, but the task's workspace is no longer available to link it."), 6000);
            return;
        }
        if (!m_plannerController->linkNoteToTask(taskId, noteId))
            statusBar()->showMessage(m_plannerController->error(), 6000);
        else
            statusBar()->showMessage(tr("Note created and linked to the Planner task."), 4000);
    });
    connect(m_notesPage, &devhub::presentation::notes::NotesPage::openPlannerTaskRequested,
            this, [this](const QString& workspaceId, const QString& taskId) {
        if (!plannerWorkspaceAuthorized(workspaceId)) {
            statusBar()->showMessage(tr("Sign in and select the task's workspace before opening it."), 5000);
            return;
        }
        selectQuickModule(moduleRouteId(ModuleRoute::Overview));
        m_plannerController->setCollapsed(false);
        m_plannerController->requestOpenTask(taskId);
    });
    connect(m_notesPage, &devhub::presentation::notes::NotesPage::taskNoteLinkChanged,
            this, [this](const QString& workspaceId, const QString& taskId, const QString& noteId) {
        m_plannerController->notifyTaskNoteLinkChanged(workspaceId, taskId, noteId);
        if (plannerWorkspaceAuthorized(workspaceId)) m_plannerController->refresh();
    });
    connect(m_plannerController, &devhub::presentation::overview::planner::PlannerController::taskNoteLinksChanged,
            m_notesPage, [this](const QString& workspaceId, const QString&, const QString& noteId) {
        if (m_notesPage && workspaceId == m_notesPage->workspaceId())
            m_notesPage->refreshLinkedTaskLinks(noteId);
    });
    connect(m_notesPage, &devhub::presentation::notes::NotesPage::workspaceNotesChanged,
            m_plannerController, &devhub::presentation::overview::planner::PlannerController::notifyWorkspaceNotesChanged);
}

} // namespace devhub::presentation::shell
