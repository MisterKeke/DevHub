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

QVariantList PlannerController::linkedNotes(const QString& taskId)
{
    if (!hasWorkspace() || !m_taskNoteLinks) return {};
    const auto result = m_taskNoteLinks->linkedNotesForTask(m_workspaceId, taskId);
    if (!result) { setFailure(errorText(result)); return {}; }
    QVariantList values;
    for (const auto& note : result.value()) {
        values.append(QVariantMap{{QStringLiteral("noteId"), note.noteId},
            {QStringLiteral("title"), note.title}, {QStringLiteral("folderPath"), note.folderPath},
            {QStringLiteral("tags"), note.tags}, {QStringLiteral("trashed"), note.trashed},
            {QStringLiteral("available"), !note.trashed}});
    }
    return values;
}

QVariantList PlannerController::searchNotesForLink(const QString& taskId, const QString& query)
{
    if (!hasWorkspace() || !m_taskNoteLinks) return {};
    const auto result = m_taskNoteLinks->searchNotes(m_workspaceId, taskId, query);
    if (!result) { setFailure(errorText(result)); return {}; }
    QVariantList values;
    for (const auto& note : result.value()) {
        values.append(QVariantMap{{QStringLiteral("noteId"), note.noteId},
            {QStringLiteral("title"), note.title}, {QStringLiteral("folderPath"), note.folderPath},
            {QStringLiteral("tags"), note.tags}, {QStringLiteral("alreadyLinked"), note.alreadyLinked},
            {QStringLiteral("available"), true}});
    }
    return values;
}

bool PlannerController::linkNoteToTask(const QString& taskId, const QString& noteId)
{
    if (!hasWorkspace() || !m_taskNoteLinks || !taskById(taskId)) {
        setFailure(tr("Sign in and select the task's workspace before linking a note."));
        return false;
    }
    const auto result = m_taskNoteLinks->link(m_workspaceId, taskId, noteId);
    if (!result) { setFailure(errorText(result)); return false; }
    clearError();
    emit taskNoteLinksChanged(m_workspaceId, taskId, noteId);
    emit changed();
    return true;
}

bool PlannerController::unlinkNoteFromTask(const QString& taskId, const QString& noteId)
{
    if (!hasWorkspace() || !m_taskNoteLinks || !taskById(taskId)) {
        setFailure(tr("Sign in and select the task's workspace before unlinking a note."));
        return false;
    }
    const auto result = m_taskNoteLinks->unlink(m_workspaceId, taskId, noteId);
    if (!result) { setFailure(errorText(result)); return false; }
    clearError();
    emit taskNoteLinksChanged(m_workspaceId, taskId, noteId);
    emit changed();
    return true;
}

bool PlannerController::openLinkedNote(const QString& taskId, const QString& noteId)
{
    if (!hasWorkspace() || !m_taskNoteLinks || !taskById(taskId)) {
        setFailure(tr("Sign in and select the task's workspace before opening its note."));
        return false;
    }
    const auto linked = m_taskNoteLinks->linkedNotesForTask(m_workspaceId, taskId);
    if (!linked) { setFailure(errorText(linked)); return false; }
    const auto found = std::find_if(linked.value().cbegin(), linked.value().cend(),
        [&noteId](const application::planner::LinkedNote& note) { return note.noteId == noteId; });
    if (found == linked.value().cend()) {
        setFailure(tr("This note is no longer linked to the selected task."));
        return false;
    }
    if (found->trashed) {
        setFailure(tr("Restore this note from Notes trash before opening it."));
        return false;
    }
    clearError();
    emit openLinkedNoteRequested(m_workspaceId, taskId, noteId);
    return true;
}

void PlannerController::requestCreateAndLinkNote(const QString& taskId)
{
    if (!hasWorkspace() || !taskById(taskId)) {
        setFailure(tr("Sign in and select the task's workspace before creating a linked note."));
        return;
    }
    clearError();
    emit createAndLinkNoteRequested(m_workspaceId, taskId);
}

void PlannerController::setServiceOptions(QVariantList options)
{
    QVariantList safe;
    QSet<QString> ids;
    for (const QVariant& value : options) {
        const QVariantMap row = value.toMap();
        const QString id = row.value(QStringLiteral("id")).toString().trimmed();
        const QString name = row.value(QStringLiteral("name")).toString().trimmed();
        if (id.isEmpty() || QUuid::fromString(id).isNull() || name.isEmpty() || ids.contains(id)) continue;
        ids.insert(id);
        safe.append(QVariantMap{{QStringLiteral("id"), id}, {QStringLiteral("name"), name}});
        if (safe.size() >= 100) break;
    }
    m_serviceOptions = std::move(safe);
    emit changed();
}

void PlannerController::setBuildProfileOptions(QVariantList options)
{
    QVariantList safe;
    QSet<QString> ids;
    for (const QVariant& value : options) {
        const QVariantMap row = value.toMap();
        const QString id = row.value(QStringLiteral("id")).toString().trimmed();
        const QString name = row.value(QStringLiteral("name")).toString().trimmed();
        if (id.isEmpty() || QUuid::fromString(id).isNull() || name.isEmpty() || ids.contains(id)) continue;
        ids.insert(id);
        safe.append(QVariantMap{{QStringLiteral("id"), id}, {QStringLiteral("name"), name},
            {QStringLiteral("testAction"), row.value(QStringLiteral("testAction")).toBool()},
            {QStringLiteral("runner"), row.value(QStringLiteral("runner")).toInt()}});
        if (safe.size() >= 100) break;
    }
    m_buildProfileOptions = std::move(safe);
    emit changed();
}

void PlannerController::recordBuildTestActivity(const QString& workspaceId, const QString& taskId,
                                                const QString& runId, const QVariantMap& runMetadata)
{
    if (!m_activityService || workspaceId.isEmpty() || taskId.isEmpty() || runId.isEmpty()) return;
    const QString status = runMetadata.value(QStringLiteral("status")).toString();
    const QString profile = runMetadata.value(QStringLiteral("profileName")).toString();
    const QString summary = runMetadata.value(QStringLiteral("summary")).toString().left(1000);
    domain::planner::PlannerActivityEvent event;
    event.workspaceId = workspaceId;
    event.taskId = taskId;
    event.eventType = QStringLiteral("buildtest.completed");
    event.origin = QStringLiteral("buildtest");
    event.description = tr("%1 · %2").arg(profile, status).left(512);
    event.metadataJson = QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap({
        {QStringLiteral("profileName"), profile},
        {QStringLiteral("runner"), runMetadata.value(QStringLiteral("runner"))},
        {QStringLiteral("status"), status},
        {QStringLiteral("exitCode"), runMetadata.value(QStringLiteral("exitCode"))},
        {QStringLiteral("durationMilliseconds"), runMetadata.value(QStringLiteral("durationMilliseconds"))},
        {QStringLiteral("totalTests"), runMetadata.value(QStringLiteral("totalTests"))},
        {QStringLiteral("passedTests"), runMetadata.value(QStringLiteral("passedTests"))},
        {QStringLiteral("failedTests"), runMetadata.value(QStringLiteral("failedTests"))},
        {QStringLiteral("skippedTests"), runMetadata.value(QStringLiteral("skippedTests"))},
        {QStringLiteral("summary"), summary}})).toJson(QJsonDocument::Compact));
    event.externalRefType = QStringLiteral("buildtest-run");
    event.externalRefId = runId;
    const auto recorded = m_activityService->recordEvent(std::move(event));
    if (recorded && workspaceId == m_workspaceId)
        emit activityChanged(taskId);
}

void PlannerController::notifyTaskNoteLinkChanged(const QString& workspaceId,
    const QString& taskId, const QString& noteId)
{
    if (hasWorkspace() && workspaceId == m_workspaceId)
        emit taskNoteLinksChanged(workspaceId, taskId, noteId);
}

void PlannerController::notifyWorkspaceNotesChanged(const QString& workspaceId)
{
    if (hasWorkspace() && workspaceId == m_workspaceId)
        emit workspaceNoteMetadataChanged(workspaceId);
}


} // namespace devhub::presentation::overview::planner
