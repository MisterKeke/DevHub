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

bool PlannerController::saveTask(const QVariantMap& values)
{
    if (!hasWorkspace()) { setFailure(tr("Select a workspace before editing Planner tasks.")); return false; }
    const QString id = values.value(QStringLiteral("taskId")).toString();
    const PlannerTask* existing = id.isEmpty() ? nullptr : taskById(id);
    if (!id.isEmpty() && !existing) { setFailure(tr("This task is no longer available. Reload the workspace and try again.")); return false; }
    QString conversionError;
    auto payload = PlannerTaskEditorPayload::convert(values, existing, m_serviceOptions,
        m_buildProfileOptions, [this](const QString& branch) { return branchExists(branch); }, conversionError);
    if (!payload) { setFailure(conversionError); return false; }
    const auto saved = m_service.saveTask(m_workspaceId, std::move(payload->task), payload->expectedRevision);
    if (!saved) { setFailure(errorText(saved)); return false; }
    reloadAfterMutation();
    emit activityChanged(saved.value().id);
    return true;
}

bool PlannerController::removeTask(const QString& id)
{
    const auto* task = taskById(id);
    if (!task || !hasWorkspace()) return false;
    auto result = m_service.removeTask(m_workspaceId, id, task->revision);
    if (!result) { setFailure(errorText(result)); reloadAfterMutation(); return false; }
    m_error.clear(); reloadAfterMutation(); return true;
}

bool PlannerController::setTaskCompleted(const QString& id, bool completed)
{
    const auto* task = taskById(id);
    if (!task || !hasWorkspace()) return false;
    auto result = m_service.setCompleted(m_workspaceId, id, task->revision, completed);
    if (!result) { setFailure(errorText(result)); reloadAfterMutation(); return false; }
    m_error.clear(); reloadAfterMutation(); return true;
}

bool PlannerController::reorderStatus(const QString& status, const QString& movedToEnd)
{
    const auto parsed = parseStatus(status); if (!parsed) return false;
    QVector<const PlannerTask*> group;
    for (const auto& task : m_tasks.tasks()) if (task.status == *parsed && task.id != movedToEnd) group.append(&task);
    std::sort(group.begin(), group.end(), [](const auto* a, const auto* b) { return a->boardPosition == b->boardPosition ? a->createdAtUtc < b->createdAtUtc : a->boardPosition < b->boardPosition; });
    QStringList ids; QVector<qint64> revisions;
    for (const auto* task : group) { ids.append(task->id); revisions.append(task->revision); }
    if (!movedToEnd.isEmpty()) {
        const auto* moved = taskById(movedToEnd); if (!moved || moved->status != *parsed) return false;
        ids.append(moved->id); revisions.append(moved->revision);
    }
    auto result = m_service.reorderTasks(m_workspaceId, ids, revisions, *parsed);
    if (!result) { setFailure(errorText(result)); reloadAfterMutation(); return false; }
    reloadAfterMutation(); return true;
}

bool PlannerController::moveTask(const QString& id, const QString& status)
{
    const auto* task = taskById(id); const auto parsed = parseStatus(status);
    if (!task || !parsed || !hasWorkspace()) return false;
    if (task->status == *parsed) return true;
    auto moved = m_service.moveTask(m_workspaceId, id, task->revision, *parsed);
    if (!moved) { setFailure(errorText(moved)); reloadAfterMutation(); return false; }
    reloadAfterMutation(); return reorderStatus(statusName(*parsed), id);
}

bool PlannerController::shiftTaskOrder(const QString& id, int direction)
{
    const auto* task = taskById(id); if (!task || !hasWorkspace() || direction == 0) return false;
    QVector<const PlannerTask*> group;
    for (const auto& item : m_tasks.tasks()) if (item.status == task->status) group.append(&item);
    std::sort(group.begin(), group.end(), [](const auto* a, const auto* b) { return a->boardPosition < b->boardPosition; });
    const auto it = std::find_if(group.begin(), group.end(), [&id](const auto* item) { return item->id == id; });
    if (it == group.end()) return false;
    const int index = static_cast<int>(std::distance(group.begin(), it)), next = index + (direction < 0 ? -1 : 1);
    if (next < 0 || next >= group.size()) return false;
    std::swap(group[index], group[next]);
    QStringList ids; QVector<qint64> revisions;
    for (const auto* item : group) { ids.append(item->id); revisions.append(item->revision); }
    auto result = m_service.reorderTasks(m_workspaceId, ids, revisions, task->status);
    if (!result) { setFailure(errorText(result)); reloadAfterMutation(); return false; }
    m_error.clear(); reloadAfterMutation(); return true;
}

bool PlannerController::createMilestone(const QString& title, const QString& dueDate)
{
    return saveMilestone({{QStringLiteral("title"), title}, {QStringLiteral("dueDate"), dueDate}});
}

bool PlannerController::saveMilestone(const QVariantMap& values)
{
    if (!hasWorkspace()) { setFailure(tr("Select a workspace before editing milestones.")); return false; }
    const QString id = values.value(QStringLiteral("id")).toString();
    const QString title = values.value(QStringLiteral("title")).toString().trimmed();
    const QString startText = values.value(QStringLiteral("startDate")).toString().trimmed();
    const QString dueText = values.value(QStringLiteral("dueDate")).toString().trimmed();
    const QDate startDate = parseDate(startText);
    const QDate dueDate = parseDate(dueText);
    if (title.isEmpty() || (!startText.isEmpty() && !startDate.isValid()) ||
        (!dueText.isEmpty() && !dueDate.isValid())) {
        setFailure(tr("Enter a milestone title and valid YYYY-MM-DD dates."));
        return false;
    }
    domain::planner::PlannerMilestone milestone;
    milestone.id = id;
    milestone.workspaceId = m_workspaceId;
    milestone.title = title;
    milestone.description = values.value(QStringLiteral("description")).toString();
    milestone.startDate = startDate;
    milestone.dueDate = dueDate;
    milestone.completed = values.value(QStringLiteral("completed")).toBool();
    if (id.isEmpty()) {
        auto result = m_service.createMilestone(m_workspaceId, milestone);
        if (!result) { setFailure(errorText(result)); return false; }
    } else {
        const auto existing = std::find_if(m_milestones.cbegin(), m_milestones.cend(),
            [&id](const QVariant& value) { return value.toMap().value(QStringLiteral("id")).toString() == id; });
        if (existing == m_milestones.cend()) {
            setFailure(tr("This milestone is no longer available in the active workspace."));
            return false;
        }
        const qint64 revision = existing->toMap().value(QStringLiteral("revision")).toLongLong();
        auto result = m_service.updateMilestone(milestone, revision);
        if (!result) { setFailure(errorText(result)); loadMilestones(); return false; }
    }
    loadMilestones();
    m_error.clear();
    emit changed();
    return true;
}

bool PlannerController::removeMilestone(const QString& milestoneId)
{
    if (!hasWorkspace()) return false;
    const auto existing = std::find_if(m_milestones.cbegin(), m_milestones.cend(),
        [&milestoneId](const QVariant& value) { return value.toMap().value(QStringLiteral("id")).toString() == milestoneId; });
    if (existing == m_milestones.cend()) return false;
    const qint64 revision = existing->toMap().value(QStringLiteral("revision")).toLongLong();
    auto result = m_service.removeMilestone(m_workspaceId, milestoneId, revision);
    if (!result) { setFailure(errorText(result)); return false; }
    if (m_milestoneFilter == milestoneId) m_milestoneFilter.clear();
    reloadAfterMutation();
    m_error.clear();
    return true;
}

QVariantList PlannerController::timeEntries(const QString& taskId)
{
    QVariantList entries;
    if (!hasWorkspace() || !taskById(taskId)) return entries;
    const auto result = m_service.listTimeEntries(m_workspaceId, taskId);
    if (!result) { setFailure(errorText(result)); return entries; }
    for (const auto& entry : result.value())
        entries.append(QVariantMap{{QStringLiteral("id"), entry.id},
            {QStringLiteral("durationMinutes"), entry.durationMinutes},
            {QStringLiteral("note"), entry.note},
            {QStringLiteral("recordedAt"), entry.recordedAtUtc.toLocalTime().toString(Qt::ISODate)}});
    return entries;
}

bool PlannerController::addTimeEntry(const QString& taskId, const QString& minutes, const QString& note)
{
    const auto* task = taskById(taskId);
    if (!hasWorkspace() || !task) return false;
    bool ok = false;
    const qint64 duration = minutes.trimmed().toLongLong(&ok);
    if (!ok || duration <= 0) { setFailure(tr("Enter a time entry duration greater than zero minutes.")); return false; }
    auto result = m_service.addTimeEntry(m_workspaceId, taskId, duration, note.trimmed(), task->revision);
    if (!result) { setFailure(errorText(result)); reloadAfterMutation(); return false; }
    m_error.clear();
    reloadAfterMutation();
    return true;
}

bool PlannerController::removeTimeEntry(const QString& taskId, const QString& entryId)
{
    const auto* task = taskById(taskId);
    if (!hasWorkspace() || !task) return false;
    auto result = m_service.removeTimeEntry(m_workspaceId, taskId, entryId, task->revision);
    if (!result) { setFailure(errorText(result)); reloadAfterMutation(); return false; }
    m_error.clear();
    reloadAfterMutation();
    return true;
}


} // namespace devhub::presentation::overview::planner
