#include "PlannerController.h"

#include "PlannerGitActivityCoordinator.h"
#include "PlannerTaskEditorPayload.h"
#include "../../../application/git/GitExecutableLocator.h"
#include "../../../application/git/GitService.h"
#include "../../../application/settings/SettingsService.h"
#include "../../../application/workspaces/WorkspaceContext.h"
#include "../../../domain/planner/PlannerRules.h"

#include <QDate>
#include <QDesktopServices>
#include <QQmlEngine>
#include <QUrl>
#include <QSet>
#include <QRegularExpression>
#include <QUuid>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>

#include "PlannerControllerPrivate.h"

namespace devhub::presentation::overview::planner {
using domain::planner::PlannerStatus;
using domain::planner::PlannerTask;
using domain::planner::PlannerTaskFilter;
using namespace planner_controller_detail;

QVariantList PlannerController::actionRuns(const QString& taskId) const
{
    if (!hasWorkspace() || taskId.isEmpty()) return {};
    const auto runs = m_service.listActionRuns(m_workspaceId, taskId, 20);
    if (!runs) return {};
    QVariantList rows;
    for (const auto& run : runs.value()) {
        const QString status = !run.finishedAtUtc.isValid() ? tr("Starting")
            : run.succeeded.value_or(false) ? tr("Started") : tr("Failed");
        rows.append(QVariantMap{{QStringLiteral("id"), run.id},
            {QStringLiteral("actionId"), run.actionId}, {QStringLiteral("status"), status},
            {QStringLiteral("succeeded"), run.succeeded.value_or(false)},
            {QStringLiteral("finished"), run.finishedAtUtc.isValid()},
            {QStringLiteral("startedAt"), run.startedAtUtc.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))},
            {QStringLiteral("durationMs"), run.durationMilliseconds},
            {QStringLiteral("errorSummary"), run.errorSummary},
            {QStringLiteral("logReference"), run.logReference}});
    }
    return rows;
}

void PlannerController::openWorkspaceFolder()
{ if (hasWorkspace()) emit openWorkspaceFolderRequested(m_workspaceId); }
void PlannerController::openWorkspaceNotes()
{ if (hasWorkspace()) emit openWorkspaceNotesRequested(m_workspaceId); }
void PlannerController::openGitModule()
{ if (hasWorkspace()) emit openGitModuleRequested(m_workspaceId); }

void PlannerController::openLinkedService(const QString& taskId)
{
    const auto* task = hasWorkspace() ? taskById(taskId) : nullptr;
    if (!task || task->workspaceId != m_workspaceId || task->linkedServiceId.isEmpty()) return;
    for (const QVariant& value : m_serviceOptions)
        if (value.toMap().value(QStringLiteral("id")).toString() == task->linkedServiceId) {
            emit openLinkedServiceRequested(m_workspaceId, task->linkedServiceId); return;
        }
    setFailure(tr("The linked service is unavailable in this workspace. Choose a configured service in task details."));
}

void PlannerController::openLinkedServiceLogs(const QString& taskId)
{
    const auto* task = hasWorkspace() ? taskById(taskId) : nullptr;
    if (!task || task->workspaceId != m_workspaceId || task->linkedServiceId.isEmpty()) return;
    for (const QVariant& value : m_serviceOptions)
        if (value.toMap().value(QStringLiteral("id")).toString() == task->linkedServiceId) {
            emit openLinkedServiceLogsRequested(m_workspaceId, task->linkedServiceId); return;
        }
    setFailure(tr("The linked service is unavailable in this workspace."));
}

void PlannerController::startLinkedService(const QString& taskId)
{
    const auto* task = hasWorkspace() ? taskById(taskId) : nullptr;
    if (!task || task->workspaceId != m_workspaceId || task->linkedServiceId.isEmpty()) {
        setFailure(tr("This task has no available configured service.")); return;
    }
    const QString serviceId = task->linkedServiceId;
    const bool configured = std::any_of(m_serviceOptions.cbegin(), m_serviceOptions.cend(), [&serviceId](const QVariant& value) {
        return value.toMap().value(QStringLiteral("id")).toString() == serviceId;
    });
    if (!configured) { setFailure(tr("The linked service is unavailable in this workspace.")); return; }
    emit startLinkedServiceRequested(m_workspaceId, taskId, serviceId);
}

void PlannerController::cancelLinkedServiceStart(const QString& taskId)
{
    const auto* task = hasWorkspace() ? taskById(taskId) : nullptr;
    if (task && task->workspaceId == m_workspaceId && !task->linkedServiceId.isEmpty())
        emit cancelLinkedServiceStartRequested(m_workspaceId, taskId, task->linkedServiceId);
}

void PlannerController::runLinkedBuildProfile(const QString& taskId)
{
    const auto* task = hasWorkspace() ? taskById(taskId) : nullptr;
    if (!task || task->workspaceId != m_workspaceId || task->linkedBuildProfileId.isEmpty()) {
        setFailure(tr("This task has no linked build profile.")); return;
    }
    for (const QVariant& value : m_buildProfileOptions) {
        const QVariantMap profile = value.toMap();
        if (profile.value(QStringLiteral("id")).toString() != task->linkedBuildProfileId) continue;
        if (profile.value(QStringLiteral("testAction")).toBool()) {
            setFailure(tr("The linked profile is a test profile. Use Run Associated Tests.")); return;
        }
        emit runLinkedBuildProfileRequested(m_workspaceId, taskId, task->linkedBuildProfileId, false);
        return;
    }
    setFailure(tr("The linked build profile is unavailable in the active workspace."));
}

void PlannerController::runLinkedTestProfile(const QString& taskId)
{
    const auto* task = hasWorkspace() ? taskById(taskId) : nullptr;
    if (!task || task->workspaceId != m_workspaceId || task->linkedTestProfileId.isEmpty()) {
        setFailure(tr("This task has no linked test profile.")); return;
    }
    for (const QVariant& value : m_buildProfileOptions) {
        const QVariantMap profile = value.toMap();
        if (profile.value(QStringLiteral("id")).toString() != task->linkedTestProfileId) continue;
        if (!profile.value(QStringLiteral("testAction")).toBool()) {
            setFailure(tr("The linked profile is a build profile. Choose a test profile in the task editor.")); return;
        }
        emit runLinkedBuildProfileRequested(m_workspaceId, taskId, task->linkedTestProfileId, true);
        return;
    }
    setFailure(tr("The linked test profile is unavailable in the active workspace."));
}

void PlannerController::viewLastBuildTestResult(const QString& taskId)
{
    const auto* task = hasWorkspace() ? taskById(taskId) : nullptr;
    if (!task || task->workspaceId != m_workspaceId
        || (task->linkedBuildProfileId.isEmpty() && task->linkedTestProfileId.isEmpty())) {
        setFailure(tr("This task has no linked build or test profile.")); return;
    }
    emit viewLastBuildTestResultRequested(m_workspaceId, taskId);
}

std::optional<domain::planner::PlannerActionRun> PlannerController::beginLinkedServiceAction(
    const QString& taskId, const QString& serviceId, const QString& logReference)
{
    if (!hasWorkspace()) { setFailure(tr("Sign in and select a workspace before starting a Planner service.")); return std::nullopt; }
    const auto* task = taskById(taskId);
    if (!task || task->workspaceId != m_workspaceId || task->linkedServiceId != serviceId) {
        setFailure(tr("The task or linked service changed. Reload task details and try again.")); return std::nullopt;
    }
    const bool configured = std::any_of(m_serviceOptions.cbegin(), m_serviceOptions.cend(), [&serviceId](const QVariant& value) {
        return value.toMap().value(QStringLiteral("id")).toString() == serviceId;
    });
    if (!configured) { setFailure(tr("The linked service is unavailable in this workspace.")); return std::nullopt; }
    auto result = m_service.beginActionRun(m_workspaceId, taskId,
        QStringLiteral("service.start:%1").arg(serviceId), logReference);
    if (!result) { setFailure(errorText(result)); return std::nullopt; }
    return std::move(result).value();
}

bool PlannerController::finishActionRun(const domain::planner::PlannerActionRun& run, bool succeeded,
                                        const QString& errorSummary)
{
    const auto result = m_service.finishActionRun(run.workspaceId, run.taskId, run.id, succeeded, errorSummary);
    if (!result) { setFailure(errorText(result)); return false; }
    emit actionRunsChanged(run.taskId);
    if (run.workspaceId == m_workspaceId) emit changed();
    return true;
}


} // namespace devhub::presentation::overview::planner
