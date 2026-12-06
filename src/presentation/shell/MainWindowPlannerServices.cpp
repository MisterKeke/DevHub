#include "MainWindow.h"
#include "../overview/planner/PlannerController.h"
#include "../../domain/planner/PlannerTypes.h"

#include <QStatusBar>
#include <QUuid>

#include <algorithm>
#include <utility>

namespace devhub::presentation::shell {

void MainWindow::startPlannerLinkedService(const QString& workspaceId, const QString& taskId,
                                            const QString& serviceId)
{
    if (!plannerWorkspaceAuthorized(workspaceId)) {
        statusBar()->showMessage(tr("Sign in and select the task's workspace before starting its service."), 5000);
        return;
    }
    const auto definitions = m_serviceRepository.list(workspaceId);
    if (!definitions) { statusBar()->showMessage(definitions.error().userMessage, 5000); return; }
    const auto found = std::find_if(definitions.value().cbegin(), definitions.value().cend(),
        [&serviceId, &workspaceId](const auto& item) {
            return item.id == serviceId && item.workspaceId == workspaceId;
        });
    if (found == definitions.value().cend()) {
        statusBar()->showMessage(tr("The linked service is no longer configured for this workspace."), 5000);
        return;
    }
    if (m_pendingPlannerServiceStarts.contains(serviceId)) {
        statusBar()->showMessage(tr("This task's service is already starting."), 4000);
        return;
    }
    for (const auto& state : m_serviceCoordinator.states()) {
        if (state.definition.id == serviceId && state.definition.workspaceId == workspaceId
            && (state.lifecycle == application::services::ServiceLifecycleState::Starting
                || state.lifecycle == application::services::ServiceLifecycleState::Running
                || state.lifecycle == application::services::ServiceLifecycleState::Stopping)) {
            statusBar()->showMessage(tr("The linked service is already active."), 4000);
            return;
        }
    }
    const QString logReference = QStringLiteral("service:%1:stdout").arg(serviceId);
    auto run = m_plannerController->beginLinkedServiceAction(taskId, serviceId, logReference);
    if (!run) { statusBar()->showMessage(m_plannerController->error(), 5000); return; }
    const quint64 actionIdentity = m_serviceCoordinator.nextActionIdentity();
    m_pendingPlannerServiceStarts.insert(serviceId, PendingPlannerServiceStart{
        workspaceId, taskId, serviceId, run->id, found->name, actionIdentity});
    const auto active = m_workspaceContext.activeWorkspace();
    const auto started = m_serviceCoordinator.start(*found, active->path().canonicalPath());
    if (!started) {
        auto state = application::services::ServiceRuntimeState{};
        state.definition = *found;
        state.actionIdentity = actionIdentity;
        state.lifecycle = application::services::ServiceLifecycleState::Failed;
        state.error = started.error().userMessage;
        handlePlannerServiceState(serviceId, state);
        return;
    }
    statusBar()->showMessage(tr("Starting %1 for the selected Planner task…").arg(found->name), 5000);
}

void MainWindow::cancelPlannerLinkedServiceStart(const QString& workspaceId, const QString& taskId,
                                                   const QString& serviceId)
{
    const auto it = m_pendingPlannerServiceStarts.find(serviceId);
    if (it == m_pendingPlannerServiceStarts.end() || it->workspaceId != workspaceId || it->taskId != taskId)
        return;
    const PendingPlannerServiceStart pending = it.value();
    m_pendingPlannerServiceStarts.erase(it);
    m_serviceCoordinator.cancelPendingRestart(serviceId, pending.actionIdentity);
    (void)m_serviceCoordinator.stop(serviceId);
    domain::planner::PlannerActionRun run;
    run.id = pending.runId;
    run.workspaceId = workspaceId;
    run.taskId = taskId;
    (void)m_plannerController->finishActionRun(run, false, tr("Service start was cancelled."));
    statusBar()->showMessage(tr("The linked service start was cancelled."), 4000);
}

void MainWindow::cancelPendingPlannerServiceStarts(const QString& workspaceId)
{
    const QStringList serviceIds = m_pendingPlannerServiceStarts.keys();
    for (const QString& serviceId : serviceIds) {
        const auto it = m_pendingPlannerServiceStarts.constFind(serviceId);
        if (it == m_pendingPlannerServiceStarts.cend()
            || (!workspaceId.isEmpty() && it->workspaceId != workspaceId)) continue;
        const PendingPlannerServiceStart pending = it.value();
        m_pendingPlannerServiceStarts.remove(serviceId);
        m_serviceCoordinator.cancelPendingRestart(serviceId, pending.actionIdentity);
        for (const auto& state : m_serviceCoordinator.states()) {
            if (state.definition.id == serviceId && state.actionIdentity == pending.actionIdentity
                && state.lifecycle == application::services::ServiceLifecycleState::Starting) {
                (void)m_serviceCoordinator.stop(serviceId);
                break;
            }
        }
        domain::planner::PlannerActionRun run;
        run.id = pending.runId; run.workspaceId = pending.workspaceId; run.taskId = pending.taskId;
        if (m_plannerController)
            (void)m_plannerController->finishActionRun(run, false,
                tr("Service start was cancelled because the workspace or account scope changed."));
    }
}

void MainWindow::handlePlannerServiceState(const QString& serviceId,
    const application::services::ServiceRuntimeState& state)
{
    auto it = m_pendingPlannerServiceStarts.find(serviceId);
    if (it == m_pendingPlannerServiceStarts.end() || it->actionIdentity != state.actionIdentity) return;
    if (state.lifecycle == application::services::ServiceLifecycleState::Starting
        || state.lifecycle == application::services::ServiceLifecycleState::Stopping) return;
    const PendingPlannerServiceStart pending = it.value();
    m_pendingPlannerServiceStarts.erase(it);
    domain::planner::PlannerActionRun run;
    run.id = pending.runId; run.workspaceId = pending.workspaceId; run.taskId = pending.taskId;
    if (state.lifecycle == application::services::ServiceLifecycleState::Running) {
        (void)m_plannerController->finishActionRun(run, true);
        statusBar()->showMessage(tr("%1 is running. Its bounded output is available in Logs.").arg(pending.serviceName), 6000);
        return;
    }
    const QString summary = m_redactor.redact(state.error.isEmpty()
        ? tr("The linked service stopped before it reported ready.") : state.error).left(512);
    (void)m_plannerController->finishActionRun(run, false, summary);
    application::notifications::NotificationDraft draft;
    draft.severity = application::notifications::NotificationSeverity::Error;
    draft.category = application::notifications::NotificationCategory::Service;
    draft.title = tr("Planner service action failed");
    draft.message = tr("%1 could not start for the selected task: %2").arg(pending.serviceName, summary);
    draft.deduplicationKey = QStringLiteral("planner-service-action-failed:%1").arg(serviceId);
    draft.workspaceId = QUuid::fromString(pending.workspaceId);
    (void)m_notificationService.post(std::move(draft));
    statusBar()->showMessage(tr("Could not start %1: %2").arg(pending.serviceName, summary), 8000);
}

} // namespace devhub::presentation::shell
