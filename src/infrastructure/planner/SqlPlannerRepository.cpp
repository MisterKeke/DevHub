#include "SqlPlannerRepository.h"

#include "../../domain/planner/PlannerRules.h"
#include "../database/SqlErrorMapper.h"
#include "../database/SqlTransactionGuard.h"

#include <QSet>
#include <QHash>
#include <QDate>
#include <QSqlQuery>
#include <QThread>
#include <QUuid>
#include <QVariant>
#include <QJsonDocument>
#include <QJsonObject>

#include <limits>

namespace devhub::infrastructure::planner
{
using domain::errors::AppError;
using domain::errors::ErrorCategory;
using domain::errors::ErrorCode;
using domain::planner::PlannerMilestone;
using domain::planner::PlannerActionRun;
using domain::planner::PlannerStatus;
using domain::planner::PlannerSubtask;
using domain::planner::PlannerTask;
using domain::planner::PlannerTaskFilter;
using shared::common::Result;

namespace
{

template <typename T> Result<T> missing(const QString &operation)
{
    return Result<T>::failure(AppError::failure(
        ErrorCode::InvalidArgument, ErrorCategory::Workspace,
        QStringLiteral("The requested Planner record was not found in this workspace."),
        QStringLiteral("The record did not match the requested workspace, account, or revision."),
        operation));
}

template <typename T> Result<T> threadFailure(const QString &operation)
{
    return Result<T>::failure(AppError::failure(
        ErrorCode::DatabaseQueryFailed, ErrorCategory::Database,
        QStringLiteral("Planner data is unavailable right now."),
        QStringLiteral("Qt SQL access was requested outside the database manager's owning thread."),
        operation));
}

template <typename T> Result<T> sqlFailure(const QSqlQuery &query, const QString &operation)
{
    return Result<T>::failure(database::SqlErrorMapper::fromSqlError(query.lastError(), operation));
}

template <typename T> Result<T> conflict(const QString &operation)
{
    return Result<T>::failure(AppError::failure(
        ErrorCode::RevisionConflict, ErrorCategory::Persistence,
        QStringLiteral("This Planner record changed since it was opened. Reload it and try again."),
        QStringLiteral("Optimistic revision check failed for %1.").arg(operation), operation));
}

Result<void> advanceTaskRevision(QSqlDatabase database, const domain::account::AccountId &accountId,
                                 const QString &workspaceId, const QString &taskId,
                                 qint64 expectedRevision, const QString &operation)
{
    QSqlQuery query(database);
    query.prepare(
        QStringLiteral("UPDATE planner_tasks SET "
                       "revision=revision+1,updated_at_utc=strftime('%Y-%m-%dT%H:%M:%fZ','now') "
                       "WHERE id=? AND workspace_id=? AND revision=? AND workspace_id IN(SELECT id "
                       "FROM workspaces WHERE account_id=?)"));
    query.addBindValue(taskId);
    query.addBindValue(workspaceId);
    query.addBindValue(expectedRevision);
    query.addBindValue(accountId.toString());
    if (!query.exec())
        return sqlFailure<void>(query, operation);
    return query.numRowsAffected() == 1 ? Result<void>::success() : conflict<void>(operation);
}

Result<void> recordTaskActivity(QSqlDatabase database, const QString &workspaceId, const QString &taskId,
                                const QString &eventType, const QString &description,
                                const QJsonObject &metadata)
{
    QSqlQuery query(database);
    query.prepare(QStringLiteral(
        "INSERT INTO planner_activity_events(id,workspace_id,task_id,event_type,occurred_at_utc,observed_at_utc,"
        "origin,description,metadata_json) VALUES(?,?,?, ?,strftime('%Y-%m-%dT%H:%M:%fZ','now'),"
        "strftime('%Y-%m-%dT%H:%M:%fZ','now'),'planner',?,?)"));
    query.addBindValue(QUuid::createUuid().toString(QUuid::WithoutBraces));
    query.addBindValue(workspaceId);
    query.addBindValue(taskId);
    query.addBindValue(eventType);
    query.addBindValue(description);
    query.addBindValue(QString::fromUtf8(QJsonDocument(metadata).toJson(QJsonDocument::Compact)));
    if (!query.exec()) return sqlFailure<void>(query, QStringLiteral("record Planner task activity"));
    return Result<void>::success();
}

QVariant dateValue(const QDate &date)
{
    return date.isValid() ? QVariant(date.toString(Qt::ISODate)) : QVariant();
}

QDate readDate(const QVariant &value)
{
    return value.isNull() ? QDate() : QDate::fromString(value.toString(), Qt::ISODate);
}

QString timestamp(const QDateTime &value)
{
    return value.toUTC().toString(Qt::ISODateWithMs);
}

QString textValue(const QString &value)
{
    return value.isNull() ? QStringLiteral("") : value;
}

QDateTime readTimestamp(const QVariant &value)
{
    QDateTime parsed = QDateTime::fromString(value.toString(), Qt::ISODateWithMs);
    if (!parsed.isValid())
        parsed = QDateTime::fromString(value.toString(), Qt::ISODate);
    return parsed.toUTC();
}

bool uniqueIds(const QStringList &ids)
{
    QSet<QString> unique;
    for (const QString &id : ids)
    {
        if (id.isEmpty() || unique.contains(id))
            return false;
        unique.insert(id);
    }
    return true;
}

QVariant optionalMinutes(const std::optional<qint64> &minutes)
{
    return minutes ? QVariant(*minutes) : QVariant();
}

template <typename T, typename Write>
Result<T> inTransaction(QSqlDatabase database, Write write)
{
    database::SqlTransactionGuard transaction(database);
    if (!transaction.active())
        return Result<T>::failure(*transaction.error());
    auto result = write();
    if (!result) return result;
    const auto committed = transaction.commit();
    if (!committed) return Result<T>::failure(committed.error());
    return result;
}

template <typename Write>
Result<void> mutateTaskRelation(QSqlDatabase database, const domain::account::AccountId& accountId,
                                const QString& workspaceId, const QString& taskId,
                                qint64 expectedRevision, const QString& operation, Write write)
{
    return inTransaction<void>(database, [&] {
        auto advanced = advanceTaskRevision(database, accountId, workspaceId, taskId,
                                            expectedRevision, operation);
        return advanced ? write() : advanced;
    });
}

} // namespace

SqlPlannerRepository::SqlPlannerRepository(database::InternalDatabaseManager &database,
                                           domain::account::AccountId accountId)
    : m_database(database), m_accountId(std::move(accountId))
{
}

bool SqlPlannerRepository::onOwnerThread() const
{
    return QThread::currentThread() == m_database.thread();
}

Result<PlannerTask> SqlPlannerRepository::createTask(PlannerTask task)
{
    return createTaskImpl(task, false);
}

Result<PlannerTask> SqlPlannerRepository::saveTask(PlannerTask task,
                                                  std::optional<qint64> expectedRevision)
{
    const auto operation = QStringLiteral("save Planner task");
    if (!onOwnerThread()) return threadFailure<PlannerTask>(operation);
    QStringList subtaskIds;
    for (const auto& subtask : task.subtasks) subtaskIds.append(subtask.id);
    if (!uniqueIds(subtaskIds)) return missing<PlannerTask>(operation);

    return inTransaction<PlannerTask>(m_database.database(), [&]() -> Result<PlannerTask> {
        PlannerTask previous;
        const auto& workspaceId = task.workspaceId;
        const auto& taskId = task.id;
        if (expectedRevision) {
            auto loaded = getTask(workspaceId, taskId);
            if (!loaded) return loaded;
            previous = std::move(loaded).value();
            if (previous.revision != *expectedRevision) return conflict<PlannerTask>(operation);
            task.boardPosition = previous.boardPosition;
            const auto written = writeTaskFields(task, *expectedRevision);
            if (!written) return Result<PlannerTask>::failure(written.error());

            if (previous.tags != task.tags) {
                const auto tags = writeTags(workspaceId, taskId, task.tags);
                if (!tags) return Result<PlannerTask>::failure(tags.error());
            }
            QHash<QString, PlannerSubtask> oldSubtasks;
            for (const auto& subtask : previous.subtasks) oldSubtasks.insert(subtask.id, subtask);
            for (const auto& subtask : task.subtasks) {
                const auto old = oldSubtasks.take(subtask.id);
                if (old.id.isEmpty()) {
                    const auto added = insertSubtask(workspaceId, taskId, subtask);
                    if (!added) return Result<PlannerTask>::failure(added.error());
                } else if (old.title != subtask.title || old.completed != subtask.completed
                           || old.position != subtask.position) {
                    const auto updated = writeSubtask(workspaceId, taskId, subtask);
                    if (!updated) return Result<PlannerTask>::failure(updated.error());
                }
            }
            for (const auto& subtask : previous.subtasks) {
                if (!oldSubtasks.contains(subtask.id)) continue;
                const auto removed = deleteSubtask(workspaceId, taskId, subtask.id);
                if (!removed) return Result<PlannerTask>::failure(removed.error());
            }
        } else {
            // Keep the existing creation and status activity for tasks that start outside Todo.
            const auto initial = domain::planner::PlannerRules::withStatus(task, PlannerStatus::Todo);
            const auto inserted = insertTask(initial, false);
            if (!inserted) return Result<PlannerTask>::failure(inserted.error());
            if (task.status != initial.status) {
                const auto written = writeTaskFields(task, initial.revision);
                if (!written) return Result<PlannerTask>::failure(written.error());
            }
        }

        const auto valid = validateDependencies(workspaceId, taskId, task.dependencyIds);
        if (!valid) return Result<PlannerTask>::failure(valid.error());
        for (const auto& id : previous.dependencyIds) {
            if (task.dependencyIds.contains(id)) continue;
            const auto removed = deleteDependency(workspaceId, taskId, id);
            if (!removed) return Result<PlannerTask>::failure(removed.error());
        }
        for (const auto& id : task.dependencyIds) {
            if (previous.dependencyIds.contains(id)) continue;
            const auto added = insertDependency(workspaceId, taskId, id);
            if (!added) return Result<PlannerTask>::failure(added.error());
        }
        return getTask(workspaceId, taskId);
    });
}

Result<PlannerTask> SqlPlannerRepository::createImportedTask(PlannerTask task,
                                                              bool allowAdditionalCopy)
{
    if (task.sourceType != QStringLiteral("somethingqt"))
        return Result<PlannerTask>::failure(AppError::failure(
            ErrorCode::InvalidArgument, ErrorCategory::Workspace,
            QStringLiteral("Only SomethingQt tasks can be imported."),
            QStringLiteral("The imported task source type was not somethingqt."),
            QStringLiteral("create Planner import")));
    return createTaskImpl(task, allowAdditionalCopy);
}

Result<QHash<QString, int>> SqlPlannerRepository::importedSourceTaskCounts(
    const QString& workspaceId, const QString& sourceProfileIdentity)
{
    if (!onOwnerThread())
        return threadFailure<QHash<QString, int>>(QStringLiteral("read Planner import records"));
    QHash<QString, int> counts;
    QSqlQuery query(m_database.database());
    query.prepare(QStringLiteral(
        "SELECT i.source_task_id,COUNT(*) FROM planner_import_records i JOIN workspaces w "
        "ON w.id=i.workspace_id WHERE i.workspace_id=? AND w.account_id=? AND w.archived_at_utc IS NULL "
        "AND i.source_type='somethingqt' AND i.source_profile_identity=? GROUP BY i.source_task_id"));
    query.addBindValue(workspaceId);
    query.addBindValue(m_accountId.toString());
    query.addBindValue(sourceProfileIdentity);
    if (!query.exec())
        return sqlFailure<QHash<QString, int>>(query, QStringLiteral("read Planner import records"));
    while (query.next()) counts.insert(query.value(0).toString(), query.value(1).toInt());
    return Result<QHash<QString, int>>::success(std::move(counts));
}

Result<PlannerTask> SqlPlannerRepository::createTaskImpl(const PlannerTask& task, bool allowAdditionalCopy)
{
    if (!onOwnerThread())
        return threadFailure<PlannerTask>(QStringLiteral("create Planner task"));
    return inTransaction<PlannerTask>(m_database.database(), [&] {
        const auto inserted = insertTask(task, allowAdditionalCopy);
        if (!inserted) return Result<PlannerTask>::failure(inserted.error());
        return getTask(task.workspaceId, task.id);
    });
}

Result<void> SqlPlannerRepository::insertTask(const PlannerTask& task, bool allowAdditionalCopy)
{
    QSqlQuery query(m_database.database());
    query.prepare(QStringLiteral(
        "INSERT INTO "
        "planner_tasks(id,workspace_id,title,description,is_completed,status,board_position,"
        "created_at_utc,updated_at_utc,"
        "due_date,start_date,priority,difficulty,revision,estimated_minutes,actual_tracked_minutes,"
        "milestone_id,git_branch,"
        "github_issue_url,github_pull_request_url,planner_notes,blocked_reason,source_type,linked_service_id,"
        "linked_build_profile_id,linked_test_profile_id) SELECT ?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,NULLIF(?,''),NULLIF(?,'' ) "
        "WHERE EXISTS(SELECT 1 FROM workspaces WHERE id=? AND account_id=? AND archived_at_utc IS NULL) "
        "AND (?='' OR EXISTS(SELECT 1 FROM build_profiles bp WHERE bp.id=? AND bp.workspace_id=? AND bp.account_id=?)) "
        "AND (?='' OR EXISTS(SELECT 1 FROM build_profiles bp WHERE bp.id=? AND bp.workspace_id=? AND bp.account_id=?))"));
    query.addBindValue(task.id);
    query.addBindValue(task.workspaceId);
    query.addBindValue(task.title);
    query.addBindValue(textValue(task.description));
    query.addBindValue(task.completed ? 1 : 0);
    query.addBindValue(domain::planner::plannerStatusName(task.status));
    query.addBindValue(task.boardPosition);
    query.addBindValue(timestamp(task.createdAtUtc));
    query.addBindValue(timestamp(task.updatedAtUtc));
    query.addBindValue(dateValue(task.dueDate));
    query.addBindValue(dateValue(task.startDate));
    query.addBindValue(task.priority);
    query.addBindValue(textValue(task.difficulty));
    query.addBindValue(task.revision);
    query.addBindValue(optionalMinutes(task.estimatedMinutes));
    query.addBindValue(task.actualTrackedMinutes);
    query.addBindValue(task.milestoneId.isEmpty() ? QVariant() : QVariant(task.milestoneId));
    query.addBindValue(textValue(task.gitBranch));
    query.addBindValue(textValue(task.githubIssueUrl));
    query.addBindValue(textValue(task.githubPullRequestUrl));
    query.addBindValue(textValue(task.notes));
    query.addBindValue(textValue(task.blockedReason));
    query.addBindValue(textValue(task.sourceType));
    query.addBindValue(textValue(task.linkedServiceId));
    query.addBindValue(textValue(task.linkedBuildProfileId));
    query.addBindValue(textValue(task.linkedTestProfileId));
    query.addBindValue(task.workspaceId);
    query.addBindValue(m_accountId.toString());
    query.addBindValue(textValue(task.linkedBuildProfileId));
    query.addBindValue(textValue(task.linkedBuildProfileId));
    query.addBindValue(task.workspaceId);
    query.addBindValue(m_accountId.toString());
    query.addBindValue(textValue(task.linkedTestProfileId));
    query.addBindValue(textValue(task.linkedTestProfileId));
    query.addBindValue(task.workspaceId);
    query.addBindValue(m_accountId.toString());
    if (!query.exec())
        return sqlFailure<void>(query, QStringLiteral("create Planner task"));
    if (query.numRowsAffected() != 1)
        return missing<void>(QStringLiteral("create Planner task"));
    query.finish();

    if (task.sourceType == QStringLiteral("somethingqt"))
    {
        QSqlQuery existing(m_database.database());
        existing.prepare(QStringLiteral(
            "SELECT COALESCE(MAX(copy_number),0) FROM planner_import_records WHERE workspace_id=? "
            "AND source_type='somethingqt' AND source_profile_identity=? AND source_task_id=?"));
        existing.addBindValue(task.workspaceId);
        existing.addBindValue(task.sourceProfileIdentity);
        existing.addBindValue(task.sourceTaskId);
        if (!existing.exec() || !existing.next())
            return sqlFailure<void>(existing, QStringLiteral("check Planner import duplicates"));
        const int previousCopy = existing.value(0).toInt();
        if (previousCopy > 0 && !allowAdditionalCopy)
            return Result<void>::failure(AppError::failure(
                ErrorCode::InvalidArgument, ErrorCategory::Workspace,
                QStringLiteral("This SomethingQt task has already been imported into this workspace."),
                QStringLiteral("Default import policy skips a source task already recorded for this workspace."),
                QStringLiteral("create Planner import")));
        const int copyNumber = previousCopy + 1;
        QSqlQuery provenance(m_database.database());
        provenance.prepare(
            QStringLiteral("INSERT INTO "
                           "planner_import_records(task_id,workspace_id,source_type,source_profile_"
                           "identity,source_task_id,"
                           "source_revision,source_created_at,source_updated_at,imported_at_utc,copy_number) "
                           "VALUES(?,?,'somethingqt',?,?,?,?,?,?,?)"));
        provenance.addBindValue(task.id);
        provenance.addBindValue(task.workspaceId);
        provenance.addBindValue(task.sourceProfileIdentity);
        provenance.addBindValue(task.sourceTaskId);
        provenance.addBindValue(task.sourceRevision.isEmpty() ? QVariant()
                                                              : QVariant(task.sourceRevision));
        provenance.addBindValue(task.sourceCreatedAt.isEmpty() ? QVariant()
                                                               : QVariant(task.sourceCreatedAt));
        provenance.addBindValue(task.sourceUpdatedAt.isEmpty() ? QVariant()
                                                               : QVariant(task.sourceUpdatedAt));
        provenance.addBindValue(timestamp(task.importedAtUtc));
        provenance.addBindValue(copyNumber);
        if (!provenance.exec())
            return sqlFailure<void>(provenance,
                                           QStringLiteral("record Planner import provenance"));
    }
    QSet<QString> tagNames;
    for (const QString &original : task.tags)
    {
        const QString name = original.trimmed();
        const QString normalized = name.toCaseFolded();
        if (name.isEmpty() || tagNames.contains(normalized))
            continue;
        tagNames.insert(normalized);
        QSqlQuery tag(m_database.database());
        tag.prepare(QStringLiteral(
            "INSERT OR IGNORE INTO planner_tags(id,workspace_id,name,name_normalized) SELECT "
            "?,?,?,? WHERE EXISTS(SELECT 1 FROM workspaces WHERE id=? AND account_id=?)"));
        tag.addBindValue(QUuid::createUuid().toString(QUuid::WithoutBraces));
        tag.addBindValue(task.workspaceId);
        tag.addBindValue(name);
        tag.addBindValue(normalized);
        tag.addBindValue(task.workspaceId);
        tag.addBindValue(m_accountId.toString());
        if (!tag.exec())
            return sqlFailure<void>(tag, QStringLiteral("create Planner task tag"));
        tag.finish();
        QSqlQuery link(m_database.database());
        link.prepare(
            QStringLiteral("INSERT INTO planner_task_tags(workspace_id,task_id,tag_id) SELECT "
                           "?,?,id FROM planner_tags WHERE workspace_id=? AND name_normalized=?"));
        link.addBindValue(task.workspaceId);
        link.addBindValue(task.id);
        link.addBindValue(task.workspaceId);
        link.addBindValue(normalized);
        if (!link.exec())
            return sqlFailure<void>(link, QStringLiteral("link Planner task tag"));
    }
    for (const PlannerSubtask &subtask : task.subtasks)
    {
        QSqlQuery insertSubtask(m_database.database());
        insertSubtask.prepare(QStringLiteral(
            "INSERT INTO "
            "planner_subtasks(id,workspace_id,task_id,source_subtask_id,title,is_completed,"
            "position,created_at_utc,updated_at_utc) VALUES(?,?,?,?,?,?,?,?,?)"));
        insertSubtask.addBindValue(subtask.id);
        insertSubtask.addBindValue(task.workspaceId);
        insertSubtask.addBindValue(task.id);
        insertSubtask.addBindValue(
            subtask.sourceSubtaskId.isEmpty() ? QVariant() : QVariant(subtask.sourceSubtaskId));
        insertSubtask.addBindValue(subtask.title);
        insertSubtask.addBindValue(subtask.completed ? 1 : 0);
        insertSubtask.addBindValue(subtask.position);
        insertSubtask.addBindValue(timestamp(task.createdAtUtc));
        insertSubtask.addBindValue(timestamp(task.updatedAtUtc));
        if (!insertSubtask.exec())
            return sqlFailure<void>(insertSubtask,
                                           QStringLiteral("create Planner task subtask"));
    }
    return Result<void>::success();
}

Result<PlannerTask> SqlPlannerRepository::getTask(const QString &workspaceId, const QString &taskId)
{
    if (!onOwnerThread())
        return threadFailure<PlannerTask>(QStringLiteral("read Planner task"));
    QSqlQuery query(m_database.database());
    query.prepare(QStringLiteral(
        "SELECT "
        "t.id,t.workspace_id,t.title,t.description,t.is_completed,t.status,t.board_position,t."
        "created_at_utc,t.updated_at_utc,"
        "t.due_date,t.start_date,t.priority,t.difficulty,t.revision,t.estimated_minutes,t.actual_"
        "tracked_minutes,"
        "COALESCE(t.milestone_id,''),COALESCE(t.git_branch,''),COALESCE(t.github_issue_url,''),"
        "COALESCE(t.github_pull_request_url,''),"
        "t.planner_notes,t.blocked_reason,t.source_type,COALESCE(i.source_profile_identity,''),"
        "COALESCE(i.source_task_id,''),"
        "COALESCE(i.source_revision,''),i.source_created_at,i.source_updated_at,i.imported_at_utc,"
        "COALESCE(t.linked_service_id,''),COALESCE(t.linked_build_profile_id,''),COALESCE(t.linked_test_profile_id,'') "
        "FROM planner_tasks t JOIN workspaces w ON w.id=t.workspace_id LEFT JOIN "
        "planner_import_records i ON i.task_id=t.id "
        "WHERE t.workspace_id=? AND t.id=? AND w.account_id=?"));
    query.addBindValue(workspaceId);
    query.addBindValue(taskId);
    query.addBindValue(m_accountId.toString());
    if (!query.exec())
        return sqlFailure<PlannerTask>(query, QStringLiteral("read Planner task"));
    if (!query.next())
        return missing<PlannerTask>(QStringLiteral("read Planner task"));
    PlannerTask task;
    task.id = query.value(0).toString();
    task.workspaceId = query.value(1).toString();
    task.title = query.value(2).toString();
    task.description = query.value(3).toString();
    task.completed = query.value(4).toBool();
    task.status = domain::planner::plannerStatusFromName(query.value(5).toString())
                      .value_or(PlannerStatus::Todo);
    task.boardPosition = query.value(6).toLongLong();
    task.createdAtUtc = readTimestamp(query.value(7));
    task.updatedAtUtc = readTimestamp(query.value(8));
    task.dueDate = readDate(query.value(9));
    task.startDate = readDate(query.value(10));
    task.priority = query.value(11).toString();
    task.difficulty = query.value(12).toString();
    task.revision = query.value(13).toLongLong();
    if (!query.value(14).isNull())
        task.estimatedMinutes = query.value(14).toLongLong();
    task.actualTrackedMinutes = query.value(15).toLongLong();
    task.milestoneId = query.value(16).toString();
    task.gitBranch = query.value(17).toString();
    task.githubIssueUrl = query.value(18).toString();
    task.githubPullRequestUrl = query.value(19).toString();
    task.notes = query.value(20).toString();
    task.blockedReason = query.value(21).toString();
    task.sourceType = query.value(22).toString();
    task.sourceProfileIdentity = query.value(23).toString();
    task.sourceTaskId = query.value(24).toString();
    task.sourceRevision = query.value(25).toString();
    task.sourceCreatedAt = query.value(26).toString();
    task.sourceUpdatedAt = query.value(27).toString();
    if (!query.value(28).isNull())
        task.importedAtUtc = readTimestamp(query.value(28));
    task.linkedServiceId = query.value(29).toString();
    task.linkedBuildProfileId = query.value(30).toString();
    task.linkedTestProfileId = query.value(31).toString();
    query.finish();

    QSqlQuery details(m_database.database());
    details.prepare(QStringLiteral(
        "SELECT t.name FROM planner_task_tags l JOIN planner_tags t ON t.id=l.tag_id "
        "WHERE l.workspace_id=? AND l.task_id=? ORDER BY t.name COLLATE NOCASE"));
    details.addBindValue(workspaceId);
    details.addBindValue(taskId);
    if (!details.exec())
        return sqlFailure<PlannerTask>(details, QStringLiteral("read Planner task tags"));
    while (details.next())
        task.tags.append(details.value(0).toString());
    details.finish();
    details.prepare(
        QStringLiteral("SELECT id,COALESCE(source_subtask_id,''),title,is_completed,position FROM "
                       "planner_subtasks "
                       "WHERE workspace_id=? AND task_id=? ORDER BY position,id"));
    details.addBindValue(workspaceId);
    details.addBindValue(taskId);
    if (!details.exec())
        return sqlFailure<PlannerTask>(details, QStringLiteral("read Planner subtasks"));
    while (details.next())
        task.subtasks.append({details.value(0).toString(), details.value(1).toString(),
                              details.value(2).toString(), details.value(3).toBool(),
                              details.value(4).toInt()});
    details.finish();
    details.prepare(QStringLiteral("SELECT depends_on_task_id FROM planner_task_dependencies WHERE "
                                   "workspace_id=? AND task_id=? ORDER BY depends_on_task_id"));
    details.addBindValue(workspaceId);
    details.addBindValue(taskId);
    if (!details.exec())
        return sqlFailure<PlannerTask>(details, QStringLiteral("read Planner task dependencies"));
    while (details.next())
        task.dependencyIds.append(details.value(0).toString());
    details.finish();
    details.prepare(QStringLiteral(
        "SELECT p.id,p.title,p.is_completed FROM planner_task_dependencies d JOIN planner_tasks p "
        "ON p.workspace_id=d.workspace_id AND p.id=d.depends_on_task_id "
        "WHERE d.workspace_id=? AND d.task_id=? ORDER BY p.title COLLATE NOCASE,p.id"));
    details.addBindValue(workspaceId);
    details.addBindValue(taskId);
    if (!details.exec())
        return sqlFailure<PlannerTask>(details, QStringLiteral("read Planner task prerequisites"));
    while (details.next()) {
        task.prerequisiteTitles.append(details.value(1).toString());
        if (!details.value(2).toBool()) {
            task.blockedByDependency = true;
            task.incompletePrerequisiteTitles.append(details.value(1).toString());
        }
    }
    details.finish();
    details.prepare(QStringLiteral(
        "SELECT t.id,t.title FROM planner_task_dependencies d JOIN planner_tasks t "
        "ON t.workspace_id=d.workspace_id AND t.id=d.task_id "
        "WHERE d.workspace_id=? AND d.depends_on_task_id=? ORDER BY t.title COLLATE NOCASE,t.id"));
    details.addBindValue(workspaceId);
    details.addBindValue(taskId);
    if (!details.exec())
        return sqlFailure<PlannerTask>(details, QStringLiteral("read Planner dependent tasks"));
    while (details.next()) {
        task.dependentTaskIds.append(details.value(0).toString());
        task.dependentTaskTitles.append(details.value(1).toString());
    }
    return Result<PlannerTask>::success(std::move(task));
}

Result<QVector<PlannerTask>> SqlPlannerRepository::listTasks(const QString &workspaceId,
                                                             const PlannerTaskFilter &filter)
{
    if (!onOwnerThread())
        return threadFailure<QVector<PlannerTask>>(QStringLiteral("list Planner tasks"));
    QString sql = QStringLiteral("SELECT t.id FROM planner_tasks t JOIN workspaces w ON "
                                 "w.id=t.workspace_id WHERE t.workspace_id=? AND w.account_id=?");
    if (!filter.searchText.isEmpty())
        sql += QStringLiteral(
            " AND (t.title LIKE ? ESCAPE '!' OR t.description LIKE ? ESCAPE '!' OR t.git_branch LIKE ? ESCAPE '!' "
            "OR EXISTS(SELECT 1 FROM planner_task_tags sl JOIN planner_tags sg ON sg.id=sl.tag_id "
            "WHERE sl.workspace_id=t.workspace_id AND sl.task_id=t.id AND sg.name LIKE ? ESCAPE '!'))");
    if (filter.status)
        sql += QStringLiteral(" AND t.status=?");
    if (filter.completed)
        sql += QStringLiteral(" AND t.is_completed=?");
    if (filter.priority)
        sql += QStringLiteral(" AND t.priority=?");
    if (!filter.milestoneId.isEmpty())
        sql += QStringLiteral(" AND t.milestone_id=?");
    if (!filter.gitBranch.isEmpty())
        sql += QStringLiteral(" AND t.git_branch=?");
    if (!filter.tag.isEmpty())
        sql += QStringLiteral(
            " AND EXISTS(SELECT 1 FROM planner_task_tags l JOIN planner_tags g ON g.id=l.tag_id "
            "WHERE l.workspace_id=t.workspace_id AND l.task_id=t.id AND g.name_normalized LIKE ? ESCAPE '!')");
    if (!filter.sourceType.isEmpty())
        sql += QStringLiteral(" AND t.source_type=?");
    const QString blockedExpression = QStringLiteral(
        "(t.blocked_reason<>'' OR EXISTS(SELECT 1 FROM planner_task_dependencies d "
        "JOIN planner_tasks p ON p.workspace_id=d.workspace_id AND p.id=d.depends_on_task_id "
        "WHERE d.workspace_id=t.workspace_id AND d.task_id=t.id AND p.is_completed=0))");
    if (filter.blocked)
        sql += *filter.blocked ? QStringLiteral(" AND %1").arg(blockedExpression)
                               : QStringLiteral(" AND NOT %1").arg(blockedExpression);
    if (filter.overdue)
        sql += *filter.overdue ? QStringLiteral(" AND t.is_completed=0 AND t.due_date IS NOT NULL AND t.due_date<?")
                               : QStringLiteral(" AND (t.is_completed=1 OR t.due_date IS NULL OR t.due_date>=?)");
    QString order;
    switch (filter.sort)
    {
    case domain::planner::PlannerSortField::BoardPosition:
        order = QStringLiteral("t.status,t.board_position,t.created_at_utc,t.id");
        break;
    case domain::planner::PlannerSortField::CreatedAt:
        order = QStringLiteral("t.created_at_utc,t.id");
        break;
    case domain::planner::PlannerSortField::UpdatedAt:
        order = QStringLiteral("t.updated_at_utc,t.id");
        break;
    case domain::planner::PlannerSortField::DueDate:
        order = QStringLiteral("t.due_date,t.id");
        break;
    case domain::planner::PlannerSortField::Priority:
        order = QStringLiteral("CASE t.priority WHEN 'high' THEN 0 WHEN 'medium' THEN 1 ELSE 2 "
                               "END,t.created_at_utc,t.id");
        break;
    case domain::planner::PlannerSortField::Title:
        order = QStringLiteral("t.title COLLATE NOCASE,t.id");
        break;
    }
    sql += QStringLiteral(" ORDER BY %1 %2 LIMIT ? OFFSET ?")
               .arg(order, filter.descending ? QStringLiteral("DESC") : QStringLiteral("ASC"));
    QSqlQuery query(m_database.database());
    query.prepare(sql);
    query.addBindValue(workspaceId);
    query.addBindValue(m_accountId.toString());
    if (!filter.searchText.isEmpty())
    {
        QString escaped = filter.searchText;
        escaped.replace(QLatin1Char('!'), QStringLiteral("!!"));
        escaped.replace(QLatin1Char('%'), QStringLiteral("!%"));
        escaped.replace(QLatin1Char('_'), QStringLiteral("!_"));
        const QString term = QStringLiteral("%") + escaped + QStringLiteral("%");
        query.addBindValue(term);
        query.addBindValue(term);
        query.addBindValue(term);
        query.addBindValue(term);
    }
    if (filter.status)
        query.addBindValue(domain::planner::plannerStatusName(*filter.status));
    if (filter.completed)
        query.addBindValue(*filter.completed ? 1 : 0);
    if (filter.priority)
        query.addBindValue(*filter.priority);
    if (!filter.milestoneId.isEmpty())
        query.addBindValue(filter.milestoneId);
    if (!filter.gitBranch.isEmpty())
        query.addBindValue(filter.gitBranch);
    if (!filter.tag.isEmpty()) {
        QString escaped = filter.tag.trimmed().toCaseFolded();
        escaped.replace(QLatin1Char('!'), QStringLiteral("!!"));
        escaped.replace(QLatin1Char('%'), QStringLiteral("!%"));
        escaped.replace(QLatin1Char('_'), QStringLiteral("!_"));
        query.addBindValue(QStringLiteral("%") + escaped + QStringLiteral("%"));
    }
    if (!filter.sourceType.isEmpty())
        query.addBindValue(filter.sourceType);
    if (filter.overdue)
        query.addBindValue(QDate::currentDate().toString(Qt::ISODate));
    query.addBindValue(filter.limit);
    query.addBindValue(filter.offset);
    if (!query.exec())
        return sqlFailure<QVector<PlannerTask>>(query, QStringLiteral("list Planner tasks"));
    QStringList ids;
    while (query.next())
        ids.append(query.value(0).toString());
    query.finish();

    QHash<QString, PlannerTask> tasksById;
    tasksById.reserve(ids.size());
    const auto placeholdersFor = [](qsizetype count) {
        QStringList placeholders;
        placeholders.reserve(count);
        for (qsizetype i = 0; i < count; ++i)
            placeholders.append(QStringLiteral("?"));
        return placeholders.join(QLatin1Char(','));
    };
    const auto prepareBatch = [&workspaceId, &placeholdersFor](QSqlQuery& batch,
                                                               const QString& sql,
                                                               const QStringList& taskIds) {
        batch.prepare(sql.arg(placeholdersFor(taskIds.size())));
        batch.addBindValue(workspaceId);
        for (const auto& taskId : taskIds)
            batch.addBindValue(taskId);
    };

    // Keep each IN list well below SQLite's historical 999-parameter limit.
    constexpr qsizetype BatchSize = 300;
    for (qsizetype start = 0; start < ids.size(); start += BatchSize)
    {
        const QStringList batchIds = ids.mid(start, BatchSize);
        const QString inClause = placeholdersFor(batchIds.size());
        QSqlQuery rows(m_database.database());
        rows.prepare(QStringLiteral(
            "SELECT t.id,t.workspace_id,t.title,t.description,t.is_completed,t.status,t.board_position,t."
            "created_at_utc,t.updated_at_utc,t.due_date,t.start_date,t.priority,t.difficulty,t.revision,"
            "t.estimated_minutes,t.actual_tracked_minutes,COALESCE(t.milestone_id,''),"
            "COALESCE(t.git_branch,''),COALESCE(t.github_issue_url,''),"
            "COALESCE(t.github_pull_request_url,''),t.planner_notes,t.blocked_reason,t.source_type,"
            "COALESCE(i.source_profile_identity,''),COALESCE(i.source_task_id,''),"
            "COALESCE(i.source_revision,''),i.source_created_at,i.source_updated_at,i.imported_at_utc,"
            "COALESCE(t.linked_service_id,''),COALESCE(t.linked_build_profile_id,''),COALESCE(t.linked_test_profile_id,'') FROM planner_tasks t JOIN workspaces w ON w.id=t.workspace_id "
            "LEFT JOIN planner_import_records i ON i.task_id=t.id WHERE t.workspace_id=? AND t.id IN (%1) "
            "AND w.account_id=?").arg(inClause));
        rows.addBindValue(workspaceId);
        for (const auto& taskId : batchIds)
            rows.addBindValue(taskId);
        rows.addBindValue(m_accountId.toString());
        if (!rows.exec())
            return sqlFailure<QVector<PlannerTask>>(rows, QStringLiteral("list Planner tasks"));
        while (rows.next())
        {
            PlannerTask task;
            task.id = rows.value(0).toString();
            task.workspaceId = rows.value(1).toString();
            task.title = rows.value(2).toString();
            task.description = rows.value(3).toString();
            task.completed = rows.value(4).toBool();
            task.status = domain::planner::plannerStatusFromName(rows.value(5).toString())
                              .value_or(PlannerStatus::Todo);
            task.boardPosition = rows.value(6).toLongLong();
            task.createdAtUtc = readTimestamp(rows.value(7));
            task.updatedAtUtc = readTimestamp(rows.value(8));
            task.dueDate = readDate(rows.value(9));
            task.startDate = readDate(rows.value(10));
            task.priority = rows.value(11).toString();
            task.difficulty = rows.value(12).toString();
            task.revision = rows.value(13).toLongLong();
            if (!rows.value(14).isNull())
                task.estimatedMinutes = rows.value(14).toLongLong();
            task.actualTrackedMinutes = rows.value(15).toLongLong();
            task.milestoneId = rows.value(16).toString();
            task.gitBranch = rows.value(17).toString();
            task.githubIssueUrl = rows.value(18).toString();
            task.githubPullRequestUrl = rows.value(19).toString();
            task.notes = rows.value(20).toString();
            task.blockedReason = rows.value(21).toString();
            task.sourceType = rows.value(22).toString();
            task.sourceProfileIdentity = rows.value(23).toString();
            task.sourceTaskId = rows.value(24).toString();
            task.sourceRevision = rows.value(25).toString();
            task.sourceCreatedAt = rows.value(26).toString();
            task.sourceUpdatedAt = rows.value(27).toString();
            if (!rows.value(28).isNull())
                task.importedAtUtc = readTimestamp(rows.value(28));
            task.linkedServiceId = rows.value(29).toString();
            task.linkedBuildProfileId = rows.value(30).toString();
            task.linkedTestProfileId = rows.value(31).toString();
            tasksById.insert(task.id, std::move(task));
        }
        rows.finish();

        QSqlQuery tags(m_database.database());
        prepareBatch(tags, QStringLiteral(
            "SELECT l.task_id,t.name FROM planner_task_tags l JOIN planner_tags t ON t.id=l.tag_id "
            "WHERE l.workspace_id=? AND l.task_id IN (%1) ORDER BY l.task_id,t.name COLLATE NOCASE"), batchIds);
        if (!tags.exec())
            return sqlFailure<QVector<PlannerTask>>(tags, QStringLiteral("list Planner task tags"));
        while (tags.next())
            tasksById[tags.value(0).toString()].tags.append(tags.value(1).toString());
        tags.finish();

        QSqlQuery subtasks(m_database.database());
        prepareBatch(subtasks, QStringLiteral(
            "SELECT task_id,id,COALESCE(source_subtask_id,''),title,is_completed,position FROM planner_subtasks "
            "WHERE workspace_id=? AND task_id IN (%1) ORDER BY task_id,position,id"), batchIds);
        if (!subtasks.exec())
            return sqlFailure<QVector<PlannerTask>>(subtasks, QStringLiteral("list Planner subtasks"));
        while (subtasks.next())
            tasksById[subtasks.value(0).toString()].subtasks.append(
                {subtasks.value(1).toString(), subtasks.value(2).toString(), subtasks.value(3).toString(),
                 subtasks.value(4).toBool(), subtasks.value(5).toInt()});
        subtasks.finish();

        QSqlQuery dependencies(m_database.database());
        prepareBatch(dependencies, QStringLiteral(
            "SELECT task_id,depends_on_task_id FROM planner_task_dependencies WHERE workspace_id=? "
            "AND task_id IN (%1) ORDER BY task_id,depends_on_task_id"), batchIds);
        if (!dependencies.exec())
            return sqlFailure<QVector<PlannerTask>>(dependencies, QStringLiteral("list Planner dependencies"));
        while (dependencies.next())
            tasksById[dependencies.value(0).toString()].dependencyIds.append(dependencies.value(1).toString());
        dependencies.finish();

        QSqlQuery prerequisites(m_database.database());
        prepareBatch(prerequisites, QStringLiteral(
            "SELECT d.task_id,p.title,p.is_completed FROM planner_task_dependencies d JOIN planner_tasks p "
            "ON p.workspace_id=d.workspace_id AND p.id=d.depends_on_task_id WHERE d.workspace_id=? "
            "AND d.task_id IN (%1) ORDER BY d.task_id,p.title COLLATE NOCASE,p.id"), batchIds);
        if (!prerequisites.exec())
            return sqlFailure<QVector<PlannerTask>>(prerequisites, QStringLiteral("list Planner prerequisites"));
        while (prerequisites.next())
        {
            auto& task = tasksById[prerequisites.value(0).toString()];
            const auto title = prerequisites.value(1).toString();
            task.prerequisiteTitles.append(title);
            if (!prerequisites.value(2).toBool())
            {
                task.blockedByDependency = true;
                task.incompletePrerequisiteTitles.append(title);
            }
        }
        prerequisites.finish();

        QSqlQuery dependents(m_database.database());
        prepareBatch(dependents, QStringLiteral(
            "SELECT d.depends_on_task_id,t.id,t.title FROM planner_task_dependencies d JOIN planner_tasks t "
            "ON t.workspace_id=d.workspace_id AND t.id=d.task_id WHERE d.workspace_id=? "
            "AND d.depends_on_task_id IN (%1) ORDER BY d.depends_on_task_id,t.title COLLATE NOCASE,t.id"), batchIds);
        if (!dependents.exec())
            return sqlFailure<QVector<PlannerTask>>(dependents, QStringLiteral("list Planner dependents"));
        while (dependents.next())
        {
            auto& task = tasksById[dependents.value(0).toString()];
            task.dependentTaskIds.append(dependents.value(1).toString());
            task.dependentTaskTitles.append(dependents.value(2).toString());
        }
    }
    if (tasksById.size() != ids.size())
        return missing<QVector<PlannerTask>>(QStringLiteral("list Planner tasks"));

    QVector<PlannerTask> tasks;
    tasks.reserve(ids.size());
    for (const auto& id : ids)
        tasks.append(tasksById.take(id));
    return Result<QVector<PlannerTask>>::success(std::move(tasks));
}

Result<PlannerTask> SqlPlannerRepository::updateTask(PlannerTask task, qint64 expectedRevision)
{
    if (!onOwnerThread())
        return threadFailure<PlannerTask>(QStringLiteral("update Planner task"));
    const auto written = writeTaskFields(task, expectedRevision);
    if (!written) return Result<PlannerTask>::failure(written.error());
    return getTask(task.workspaceId, task.id);
}

Result<void> SqlPlannerRepository::writeTaskFields(const PlannerTask& task, qint64 expectedRevision)
{
    QSqlQuery query(m_database.database());
    query.prepare(
        QStringLiteral("UPDATE planner_tasks SET "
                       "title=?,description=?,is_completed=?,status=?,board_position=?,updated_at_"
                       "utc=?,due_date=?,start_date=?,"
                       "priority=?,difficulty=?,revision=revision+1,estimated_minutes=?,actual_"
                       "tracked_minutes=?,milestone_id=?,git_branch=?,"
                       "github_issue_url=?,github_pull_request_url=?,planner_notes=?,blocked_"
                       "reason=?,linked_service_id=?,linked_build_profile_id=?,linked_test_profile_id=? WHERE id=? AND workspace_id=? AND revision=? "
                       "AND workspace_id IN(SELECT id FROM workspaces WHERE account_id=?) "
                       "AND (?='' OR EXISTS(SELECT 1 FROM build_profiles bp WHERE bp.id=? AND bp.workspace_id=? AND bp.account_id=?)) "
                       "AND (?='' OR EXISTS(SELECT 1 FROM build_profiles bp WHERE bp.id=? AND bp.workspace_id=? AND bp.account_id=?))"));
    query.addBindValue(task.title);
    query.addBindValue(textValue(task.description));
    query.addBindValue(task.completed ? 1 : 0);
    query.addBindValue(domain::planner::plannerStatusName(task.status));
    query.addBindValue(task.boardPosition);
    query.addBindValue(timestamp(task.updatedAtUtc));
    query.addBindValue(dateValue(task.dueDate));
    query.addBindValue(dateValue(task.startDate));
    query.addBindValue(task.priority);
    query.addBindValue(textValue(task.difficulty));
    query.addBindValue(optionalMinutes(task.estimatedMinutes));
    query.addBindValue(task.actualTrackedMinutes);
    query.addBindValue(task.milestoneId.isEmpty() ? QVariant() : QVariant(task.milestoneId));
    query.addBindValue(textValue(task.gitBranch));
    query.addBindValue(textValue(task.githubIssueUrl));
    query.addBindValue(textValue(task.githubPullRequestUrl));
    query.addBindValue(textValue(task.notes));
    query.addBindValue(textValue(task.blockedReason));
    query.addBindValue(textValue(task.linkedServiceId));
    query.addBindValue(textValue(task.linkedBuildProfileId));
    query.addBindValue(textValue(task.linkedTestProfileId));
    query.addBindValue(task.id);
    query.addBindValue(task.workspaceId);
    query.addBindValue(expectedRevision);
    query.addBindValue(m_accountId.toString());
    query.addBindValue(textValue(task.linkedBuildProfileId));
    query.addBindValue(textValue(task.linkedBuildProfileId));
    query.addBindValue(task.workspaceId);
    query.addBindValue(m_accountId.toString());
    query.addBindValue(textValue(task.linkedTestProfileId));
    query.addBindValue(textValue(task.linkedTestProfileId));
    query.addBindValue(task.workspaceId);
    query.addBindValue(m_accountId.toString());
    if (!query.exec())
        return sqlFailure<void>(query, QStringLiteral("update Planner task"));
    if (query.numRowsAffected() != 1)
        return conflict<void>(QStringLiteral("update Planner task"));
    return Result<void>::success();
}

Result<void> SqlPlannerRepository::removeTask(const QString &workspaceId, const QString &taskId,
                                              qint64 expectedRevision)
{
    if (!onOwnerThread())
        return threadFailure<void>(QStringLiteral("delete Planner task"));
    QSqlQuery query(m_database.database());
    query.prepare(
        QStringLiteral("DELETE FROM planner_tasks WHERE id=? AND workspace_id=? AND revision=? AND "
                       "workspace_id IN(SELECT id FROM workspaces WHERE account_id=?)"));
    query.addBindValue(taskId);
    query.addBindValue(workspaceId);
    query.addBindValue(expectedRevision);
    query.addBindValue(m_accountId.toString());
    if (!query.exec())
        return sqlFailure<void>(query, QStringLiteral("delete Planner task"));
    return query.numRowsAffected() == 1 ? Result<void>::success()
                                        : conflict<void>(QStringLiteral("delete Planner task"));
}

Result<void> SqlPlannerRepository::reorderTasks(const QString &workspaceId,
                                                const QStringList &taskIds,
                                                const QVector<qint64> &expectedRevisions,
                                                PlannerStatus status)
{
    if (!onOwnerThread())
        return threadFailure<void>(QStringLiteral("reorder Planner tasks"));
    if (!uniqueIds(taskIds) || taskIds.size() != expectedRevisions.size())
        return missing<void>(QStringLiteral("reorder Planner tasks"));
    database::SqlTransactionGuard transaction(m_database.database());
    if (!transaction.active())
        return Result<void>::failure(*transaction.error());
    QSqlQuery count(m_database.database());
    count.prepare(QStringLiteral(
        "SELECT COUNT(*) FROM planner_tasks t JOIN workspaces w ON w.id=t.workspace_id WHERE "
        "t.workspace_id=? AND t.status=? AND w.account_id=?"));
    count.addBindValue(workspaceId);
    count.addBindValue(domain::planner::plannerStatusName(status));
    count.addBindValue(m_accountId.toString());
    if (!count.exec() || !count.next())
        return sqlFailure<void>(count, QStringLiteral("validate Planner board order"));
    if (count.value(0).toInt() != taskIds.size())
        return missing<void>(QStringLiteral("reorder Planner tasks"));
    count.finish();
    QSqlQuery update(m_database.database());
    update.prepare(
        QStringLiteral("UPDATE planner_tasks SET "
                       "board_position=?,revision=revision+1,updated_at_utc=strftime('%Y-%m-%dT%H:%"
                       "M:%fZ','now') WHERE id=? AND workspace_id=? AND status=? AND revision=? "
                       "AND workspace_id IN(SELECT id FROM workspaces WHERE account_id=?)"));
    for (qsizetype i = 0; i < taskIds.size(); ++i)
    {
        update.bindValue(0, static_cast<qint64>(i));
        update.bindValue(1, taskIds.at(i));
        update.bindValue(2, workspaceId);
        update.bindValue(3, domain::planner::plannerStatusName(status));
        update.bindValue(4, expectedRevisions.at(i));
        update.bindValue(5, m_accountId.toString());
        if (!update.exec())
            return sqlFailure<void>(update, QStringLiteral("reorder Planner tasks"));
        if (update.numRowsAffected() != 1)
            return conflict<void>(QStringLiteral("reorder Planner tasks"));
        update.finish();
    }
    return transaction.commit();
}

Result<void> SqlPlannerRepository::setTags(const QString& workspaceId, const QString& taskId,
                                           const QStringList& tags, qint64 expectedRevision)
{
    const auto operation = QStringLiteral("set Planner task tags");
    if (!onOwnerThread()) return threadFailure<void>(operation);
    return mutateTaskRelation(m_database.database(), m_accountId, workspaceId, taskId,
                              expectedRevision, operation, [&] { return writeTags(workspaceId, taskId, tags); });
}

Result<void> SqlPlannerRepository::writeTags(const QString& workspaceId, const QString& taskId,
                                             const QStringList& tags)
{
    QHash<QString, QString> previousTags;
    QSqlQuery readTags(m_database.database());
    readTags.prepare(QStringLiteral(
        "SELECT t.name,t.name_normalized FROM planner_task_tags l JOIN planner_tags t "
        "ON t.workspace_id=l.workspace_id AND t.id=l.tag_id WHERE l.workspace_id=? AND l.task_id=?"));
    readTags.addBindValue(workspaceId);
    readTags.addBindValue(taskId);
    if (!readTags.exec()) return sqlFailure<void>(readTags, QStringLiteral("read Planner task tags"));
    while (readTags.next()) previousTags.insert(readTags.value(1).toString(), readTags.value(0).toString());
    readTags.finish();
    QSqlQuery clear(m_database.database());
    clear.prepare(
        QStringLiteral("DELETE FROM planner_task_tags WHERE workspace_id=? AND task_id=?"));
    clear.addBindValue(workspaceId);
    clear.addBindValue(taskId);
    if (!clear.exec())
        return sqlFailure<void>(clear, QStringLiteral("clear Planner task tags"));
    QSet<QString> seen;
    QHash<QString, QString> nextTags;
    for (const QString &original : tags)
    {
        const QString name = original.trimmed();
        const QString normalized = name.toCaseFolded();
        if (name.isEmpty() || seen.contains(normalized))
            continue;
        seen.insert(normalized);
        nextTags.insert(normalized, name);
        QSqlQuery insertTag(m_database.database());
        insertTag.prepare(QStringLiteral(
            "INSERT OR IGNORE INTO planner_tags(id,workspace_id,name,name_normalized) SELECT "
            "?,?,?,? WHERE EXISTS(SELECT 1 FROM workspaces WHERE id=? AND account_id=?)"));
        insertTag.addBindValue(QUuid::createUuid().toString(QUuid::WithoutBraces));
        insertTag.addBindValue(workspaceId);
        insertTag.addBindValue(name);
        insertTag.addBindValue(normalized);
        insertTag.addBindValue(workspaceId);
        insertTag.addBindValue(m_accountId.toString());
        if (!insertTag.exec())
            return sqlFailure<void>(insertTag, QStringLiteral("create Planner tag"));
        insertTag.finish();
        QSqlQuery link(m_database.database());
        link.prepare(
            QStringLiteral("INSERT INTO planner_task_tags(workspace_id,task_id,tag_id) SELECT "
                           "?,?,id FROM planner_tags WHERE workspace_id=? AND name_normalized=?"));
        link.addBindValue(workspaceId);
        link.addBindValue(taskId);
        link.addBindValue(workspaceId);
        link.addBindValue(normalized);
        if (!link.exec())
            return sqlFailure<void>(link, QStringLiteral("link Planner tag"));
    }
    for (auto it = nextTags.cbegin(); it != nextTags.cend(); ++it)
    {
        if (previousTags.contains(it.key())) continue;
        auto activity = recordTaskActivity(m_database.database(), workspaceId, taskId,
            QStringLiteral("task.relationship"), QStringLiteral("Tag added"),
            QJsonObject{{QStringLiteral("relation"), QStringLiteral("tag")},
                        {QStringLiteral("name"), it.value()}});
        if (!activity) return activity;
    }
    for (auto it = previousTags.cbegin(); it != previousTags.cend(); ++it)
    {
        if (nextTags.contains(it.key())) continue;
        auto activity = recordTaskActivity(m_database.database(), workspaceId, taskId,
            QStringLiteral("task.relationship"), QStringLiteral("Tag removed"),
            QJsonObject{{QStringLiteral("relation"), QStringLiteral("tag")},
                        {QStringLiteral("name"), it.value()}});
        if (!activity) return activity;
    }
    return Result<void>::success();
}

Result<PlannerSubtask> SqlPlannerRepository::addSubtask(const QString &workspaceId,
                                                        const QString &taskId,
                                                        PlannerSubtask subtask,
                                                        qint64 expectedRevision)
{
    const auto operation = QStringLiteral("add Planner subtask");
    if (!onOwnerThread()) return threadFailure<PlannerSubtask>(operation);
    if (subtask.title.trimmed().isEmpty() || subtask.position < 0)
        return missing<PlannerSubtask>(operation);
    const auto written = mutateTaskRelation(m_database.database(), m_accountId, workspaceId, taskId,
                                            expectedRevision, operation, [&] {
        return insertSubtask(workspaceId, taskId, subtask);
    });
    if (!written) return Result<PlannerSubtask>::failure(written.error());
    return Result<PlannerSubtask>::success(std::move(subtask));
}

Result<void> SqlPlannerRepository::insertSubtask(const QString& workspaceId, const QString& taskId,
                                            const PlannerSubtask& subtask)
{
    QSqlQuery query(m_database.database());
    query.prepare(QStringLiteral(
        "INSERT INTO "
        "planner_subtasks(id,workspace_id,task_id,source_subtask_id,title,is_completed,position,"
        "created_at_utc,updated_at_utc) SELECT "
        "?,?,?,NULL,?,?,?,strftime('%Y-%m-%dT%H:%M:%fZ','now'),strftime('%Y-%m-%dT%H:%M:%fZ','now')"
        " WHERE EXISTS(SELECT 1 FROM planner_tasks t JOIN workspaces w ON w.id=t.workspace_id "
        "WHERE t.id=? AND t.workspace_id=? AND w.account_id=?)"));
    query.addBindValue(subtask.id);
    query.addBindValue(workspaceId);
    query.addBindValue(taskId);
    query.addBindValue(subtask.title);
    query.addBindValue(subtask.completed ? 1 : 0);
    query.addBindValue(subtask.position);
    query.addBindValue(taskId);
    query.addBindValue(workspaceId);
    query.addBindValue(m_accountId.toString());
    if (!query.exec())
        return sqlFailure<void>(query, QStringLiteral("add Planner subtask"));
    if (query.numRowsAffected() != 1)
        return missing<void>(QStringLiteral("add Planner subtask"));
    auto activity = recordTaskActivity(m_database.database(), workspaceId, taskId,
        QStringLiteral("task.relationship"), QStringLiteral("Subtask added"),
        QJsonObject{{QStringLiteral("relation"), QStringLiteral("subtask")},
                    {QStringLiteral("subtaskId"), subtask.id}, {QStringLiteral("title"), subtask.title}});
    if (!activity) return Result<void>::failure(activity.error());
    return Result<void>::success();
}

Result<PlannerSubtask> SqlPlannerRepository::updateSubtask(const QString &workspaceId,
                                                           const QString &taskId,
                                                           PlannerSubtask subtask,
                                                           qint64 expectedRevision)
{
    const auto operation = QStringLiteral("update Planner subtask");
    if (!onOwnerThread()) return threadFailure<PlannerSubtask>(operation);
    if (subtask.title.trimmed().isEmpty() || subtask.position < 0)
        return missing<PlannerSubtask>(operation);
    const auto written = mutateTaskRelation(m_database.database(), m_accountId, workspaceId, taskId,
                                            expectedRevision, operation, [&] {
        return writeSubtask(workspaceId, taskId, subtask);
    });
    if (!written) return Result<PlannerSubtask>::failure(written.error());
    return Result<PlannerSubtask>::success(std::move(subtask));
}

Result<void> SqlPlannerRepository::writeSubtask(const QString& workspaceId, const QString& taskId,
                                            const PlannerSubtask& subtask)
{
    QSqlQuery previous(m_database.database());
    previous.prepare(QStringLiteral("SELECT title,is_completed FROM planner_subtasks WHERE id=? AND task_id=? AND workspace_id=?"));
    previous.addBindValue(subtask.id); previous.addBindValue(taskId); previous.addBindValue(workspaceId);
    if (!previous.exec()) return sqlFailure<void>(previous, QStringLiteral("read Planner subtask"));
    if (!previous.next()) return missing<void>(QStringLiteral("update Planner subtask"));
    const QString oldTitle = previous.value(0).toString();
    const bool oldCompleted = previous.value(1).toBool();
    previous.finish();
    QSqlQuery query(m_database.database());
    query.prepare(
        QStringLiteral("UPDATE planner_subtasks SET "
                       "title=?,is_completed=?,position=?,updated_at_utc=strftime('%Y-%m-%dT%H:%M:%"
                       "fZ','now') WHERE id=? AND task_id=? AND workspace_id=? AND workspace_id "
                       "IN(SELECT id FROM workspaces WHERE account_id=?)"));
    query.addBindValue(subtask.title);
    query.addBindValue(subtask.completed ? 1 : 0);
    query.addBindValue(subtask.position);
    query.addBindValue(subtask.id);
    query.addBindValue(taskId);
    query.addBindValue(workspaceId);
    query.addBindValue(m_accountId.toString());
    if (!query.exec())
        return sqlFailure<void>(query, QStringLiteral("update Planner subtask"));
    if (query.numRowsAffected() != 1)
        return missing<void>(QStringLiteral("update Planner subtask"));
    if (oldTitle != subtask.title) {
        auto activity = recordTaskActivity(m_database.database(), workspaceId, taskId,
            QStringLiteral("task.relationship"), QStringLiteral("Subtask changed"),
            QJsonObject{{QStringLiteral("relation"), QStringLiteral("subtask")},
                        {QStringLiteral("subtaskId"), subtask.id}, {QStringLiteral("field"), QStringLiteral("title")},
                        {QStringLiteral("from"), oldTitle}, {QStringLiteral("to"), subtask.title}});
        if (!activity) return Result<void>::failure(activity.error());
    }
    if (oldCompleted != subtask.completed) {
        auto activity = recordTaskActivity(m_database.database(), workspaceId, taskId,
            QStringLiteral("task.relationship"), subtask.completed ? QStringLiteral("Subtask completed") : QStringLiteral("Subtask reopened"),
            QJsonObject{{QStringLiteral("relation"), QStringLiteral("subtask")},
                        {QStringLiteral("subtaskId"), subtask.id}, {QStringLiteral("completed"), subtask.completed}});
        if (!activity) return Result<void>::failure(activity.error());
    }
    return Result<void>::success();
}

Result<void> SqlPlannerRepository::removeSubtask(const QString &workspaceId, const QString &taskId,
                                                 const QString &subtaskId, qint64 expectedRevision)
{
    const auto operation = QStringLiteral("delete Planner subtask");
    if (!onOwnerThread()) return threadFailure<void>(operation);
    return mutateTaskRelation(m_database.database(), m_accountId, workspaceId, taskId,
                              expectedRevision, operation, [&] { return deleteSubtask(workspaceId, taskId, subtaskId); });
}

Result<void> SqlPlannerRepository::deleteSubtask(const QString& workspaceId, const QString& taskId,
                                            const QString& subtaskId)
{
    QSqlQuery previous(m_database.database());
    previous.prepare(QStringLiteral("SELECT title FROM planner_subtasks WHERE id=? AND task_id=? AND workspace_id=?"));
    previous.addBindValue(subtaskId); previous.addBindValue(taskId); previous.addBindValue(workspaceId);
    if (!previous.exec()) return sqlFailure<void>(previous, QStringLiteral("read Planner subtask"));
    if (!previous.next()) return missing<void>(QStringLiteral("delete Planner subtask"));
    const QString title = previous.value(0).toString(); previous.finish();
    QSqlQuery query(m_database.database());
    query.prepare(
        QStringLiteral("DELETE FROM planner_subtasks WHERE id=? AND task_id=? AND workspace_id=? "
                       "AND workspace_id IN(SELECT id FROM workspaces WHERE account_id=?)"));
    query.addBindValue(subtaskId);
    query.addBindValue(taskId);
    query.addBindValue(workspaceId);
    query.addBindValue(m_accountId.toString());
    if (!query.exec())
        return sqlFailure<void>(query, QStringLiteral("delete Planner subtask"));
    if (query.numRowsAffected() != 1)
        return missing<void>(QStringLiteral("delete Planner subtask"));
    auto activity = recordTaskActivity(m_database.database(), workspaceId, taskId,
        QStringLiteral("task.relationship"), QStringLiteral("Subtask removed"),
        QJsonObject{{QStringLiteral("relation"), QStringLiteral("subtask")},
                    {QStringLiteral("subtaskId"), subtaskId}, {QStringLiteral("title"), title}});
    if (!activity) return activity;
    return Result<void>::success();
}

Result<void> SqlPlannerRepository::reorderSubtasks(const QString &workspaceId,
                                                   const QString &taskId,
                                                   const QStringList &subtaskIds,
                                                   qint64 expectedRevision)
{
    if (!onOwnerThread())
        return threadFailure<void>(QStringLiteral("reorder Planner subtasks"));
    if (!uniqueIds(subtaskIds))
        return missing<void>(QStringLiteral("reorder Planner subtasks"));
    database::SqlTransactionGuard transaction(m_database.database());
    if (!transaction.active())
        return Result<void>::failure(*transaction.error());
    QSqlQuery count(m_database.database());
    count.prepare(QStringLiteral(
        "SELECT COUNT(*) FROM planner_subtasks s JOIN workspaces w ON w.id=s.workspace_id WHERE "
        "s.workspace_id=? AND s.task_id=? AND w.account_id=?"));
    count.addBindValue(workspaceId);
    count.addBindValue(taskId);
    count.addBindValue(m_accountId.toString());
    if (!count.exec() || !count.next())
        return sqlFailure<void>(count, QStringLiteral("validate Planner subtask order"));
    if (count.value(0).toInt() != subtaskIds.size())
        return missing<void>(QStringLiteral("reorder Planner subtasks"));
    auto advanced =
        advanceTaskRevision(m_database.database(), m_accountId, workspaceId, taskId,
                            expectedRevision, QStringLiteral("reorder Planner subtasks"));
    if (!advanced)
        return advanced;
    QSqlQuery update(m_database.database());
    update.prepare(QStringLiteral(
        "UPDATE planner_subtasks SET "
        "position=?,updated_at_utc=strftime('%Y-%m-%dT%H:%M:%fZ','now') WHERE id=? AND task_id=? "
        "AND workspace_id=? AND workspace_id IN(SELECT id FROM workspaces WHERE account_id=?)"));
    for (qsizetype i = 0; i < subtaskIds.size(); ++i)
    {
        update.bindValue(0, static_cast<int>(i));
        update.bindValue(1, subtaskIds.at(i));
        update.bindValue(2, taskId);
        update.bindValue(3, workspaceId);
        update.bindValue(4, m_accountId.toString());
        if (!update.exec() || update.numRowsAffected() != 1)
            return update.lastError().isValid()
                       ? sqlFailure<void>(update, QStringLiteral("reorder Planner subtasks"))
                       : missing<void>(QStringLiteral("reorder Planner subtasks"));
        update.finish();
    }
    return transaction.commit();
}

Result<domain::planner::PlannerTimeEntry> SqlPlannerRepository::addTimeEntry(
    domain::planner::PlannerTimeEntry entry, qint64 expectedRevision)
{
    if (!onOwnerThread())
        return threadFailure<domain::planner::PlannerTimeEntry>(QStringLiteral("record Planner time"));
    if (entry.durationMinutes <= 0 || expectedRevision < 1)
        return missing<domain::planner::PlannerTimeEntry>(QStringLiteral("record Planner time"));
    database::SqlTransactionGuard transaction(m_database.database());
    if (!transaction.active())
        return Result<domain::planner::PlannerTimeEntry>::failure(*transaction.error());
    QSqlQuery update(m_database.database());
    update.prepare(QStringLiteral(
        "UPDATE planner_tasks SET actual_tracked_minutes=actual_tracked_minutes+?,revision=revision+1,"
        "updated_at_utc=? WHERE id=? AND workspace_id=? AND revision=? AND actual_tracked_minutes<=? "
        "AND workspace_id IN(SELECT id FROM workspaces WHERE account_id=? AND archived_at_utc IS NULL)"));
    update.addBindValue(entry.durationMinutes);
    update.addBindValue(timestamp(entry.recordedAtUtc));
    update.addBindValue(entry.taskId);
    update.addBindValue(entry.workspaceId);
    update.addBindValue(expectedRevision);
    update.addBindValue(std::numeric_limits<qint64>::max() - entry.durationMinutes);
    update.addBindValue(m_accountId.toString());
    if (!update.exec())
        return sqlFailure<domain::planner::PlannerTimeEntry>(update, QStringLiteral("update tracked Planner time"));
    if (update.numRowsAffected() != 1)
        return conflict<domain::planner::PlannerTimeEntry>(QStringLiteral("update tracked Planner time"));
    QSqlQuery insert(m_database.database());
    insert.prepare(QStringLiteral(
        "INSERT INTO planner_time_entries(id,workspace_id,task_id,duration_minutes,note,recorded_at_utc) "
        "VALUES(?,?,?,?,?,?)"));
    insert.addBindValue(entry.id);
    insert.addBindValue(entry.workspaceId);
    insert.addBindValue(entry.taskId);
    insert.addBindValue(entry.durationMinutes);
    insert.addBindValue(textValue(entry.note));
    insert.addBindValue(timestamp(entry.recordedAtUtc));
    if (!insert.exec())
        return sqlFailure<domain::planner::PlannerTimeEntry>(insert, QStringLiteral("save Planner time entry"));
    auto committed = transaction.commit();
    if (!committed) return Result<domain::planner::PlannerTimeEntry>::failure(committed.error());
    return Result<domain::planner::PlannerTimeEntry>::success(std::move(entry));
}

Result<QVector<domain::planner::PlannerTimeEntry>> SqlPlannerRepository::listTimeEntries(
    const QString &workspaceId, const QString &taskId)
{
    if (!onOwnerThread())
        return threadFailure<QVector<domain::planner::PlannerTimeEntry>>(QStringLiteral("list Planner time entries"));
    QSqlQuery query(m_database.database());
    query.prepare(QStringLiteral(
        "SELECT e.id,e.workspace_id,e.task_id,e.duration_minutes,e.note,e.recorded_at_utc "
        "FROM planner_time_entries e JOIN planner_tasks t ON t.workspace_id=e.workspace_id AND t.id=e.task_id "
        "JOIN workspaces w ON w.id=t.workspace_id WHERE e.workspace_id=? AND e.task_id=? AND w.account_id=? "
        "ORDER BY e.recorded_at_utc DESC,e.id DESC"));
    query.addBindValue(workspaceId);
    query.addBindValue(taskId);
    query.addBindValue(m_accountId.toString());
    if (!query.exec())
        return sqlFailure<QVector<domain::planner::PlannerTimeEntry>>(query, QStringLiteral("list Planner time entries"));
    QVector<domain::planner::PlannerTimeEntry> entries;
    while (query.next())
        entries.append({query.value(0).toString(), query.value(1).toString(), query.value(2).toString(),
                        query.value(3).toLongLong(), query.value(4).toString(), readTimestamp(query.value(5))});
    return Result<QVector<domain::planner::PlannerTimeEntry>>::success(std::move(entries));
}

Result<void> SqlPlannerRepository::removeTimeEntry(const QString &workspaceId, const QString &taskId,
                                                   const QString &entryId, qint64 expectedRevision)
{
    if (!onOwnerThread()) return threadFailure<void>(QStringLiteral("remove Planner time entry"));
    database::SqlTransactionGuard transaction(m_database.database());
    if (!transaction.active()) return Result<void>::failure(*transaction.error());
    QSqlQuery read(m_database.database());
    read.prepare(QStringLiteral(
        "SELECT duration_minutes FROM planner_time_entries WHERE workspace_id=? AND task_id=? AND id=?"));
    read.addBindValue(workspaceId);
    read.addBindValue(taskId);
    read.addBindValue(entryId);
    if (!read.exec()) return sqlFailure<void>(read, QStringLiteral("read Planner time entry"));
    if (!read.next()) return missing<void>(QStringLiteral("read Planner time entry"));
    const qint64 duration = read.value(0).toLongLong();
    read.finish();
    QSqlQuery update(m_database.database());
    update.prepare(QStringLiteral(
        "UPDATE planner_tasks SET actual_tracked_minutes=actual_tracked_minutes-?,revision=revision+1,"
        "updated_at_utc=strftime('%Y-%m-%dT%H:%M:%fZ','now') WHERE id=? AND workspace_id=? AND revision=? "
        "AND actual_tracked_minutes>=? AND workspace_id IN(SELECT id FROM workspaces WHERE account_id=? "
        "AND archived_at_utc IS NULL)"));
    update.addBindValue(duration);
    update.addBindValue(taskId);
    update.addBindValue(workspaceId);
    update.addBindValue(expectedRevision);
    update.addBindValue(duration);
    update.addBindValue(m_accountId.toString());
    if (!update.exec()) return sqlFailure<void>(update, QStringLiteral("remove Planner tracked time"));
    if (update.numRowsAffected() != 1) return conflict<void>(QStringLiteral("remove Planner tracked time"));
    QSqlQuery remove(m_database.database());
    remove.prepare(QStringLiteral("DELETE FROM planner_time_entries WHERE workspace_id=? AND task_id=? AND id=?"));
    remove.addBindValue(workspaceId);
    remove.addBindValue(taskId);
    remove.addBindValue(entryId);
    if (!remove.exec()) return sqlFailure<void>(remove, QStringLiteral("delete Planner time entry"));
    if (remove.numRowsAffected() != 1) return missing<void>(QStringLiteral("delete Planner time entry"));
    return transaction.commit();
}

Result<PlannerActionRun> SqlPlannerRepository::beginActionRun(PlannerActionRun run)
{
    if (!onOwnerThread())
        return threadFailure<PlannerActionRun>(QStringLiteral("start Planner action"));
    const QString actionPrefix = QStringLiteral("service.start:");
    const QString serviceId = run.actionId.startsWith(actionPrefix)
        ? run.actionId.mid(actionPrefix.size()) : QString{};
    if (serviceId.isEmpty() || QUuid::fromString(serviceId).isNull() || run.id.isEmpty()
        || run.workspaceId.isEmpty() || run.taskId.isEmpty() || run.logReference.size() > 160
        || (!run.logReference.isEmpty()
            && run.logReference != QStringLiteral("service:%1:stdout").arg(serviceId)))
        return missing<PlannerActionRun>(QStringLiteral("start Planner action"));
    QSqlQuery query(m_database.database());
    query.prepare(QStringLiteral(
        "INSERT INTO planner_action_runs(id,workspace_id,task_id,action_id,started_at_utc,log_reference) "
        "SELECT ?,?,?,?,?,? WHERE EXISTS(SELECT 1 FROM planner_tasks t JOIN workspaces w "
        "ON w.id=t.workspace_id WHERE t.workspace_id=? AND t.id=? AND t.linked_service_id<>'' "
        "AND t.linked_service_id=? AND w.account_id=? AND w.archived_at_utc IS NULL)"));
    query.addBindValue(run.id);
    query.addBindValue(run.workspaceId);
    query.addBindValue(run.taskId);
    query.addBindValue(run.actionId);
    query.addBindValue(timestamp(run.startedAtUtc));
    query.addBindValue(textValue(run.logReference));
    query.addBindValue(run.workspaceId);
    query.addBindValue(run.taskId);
    query.addBindValue(serviceId);
    query.addBindValue(m_accountId.toString());
    if (!query.exec())
        return sqlFailure<PlannerActionRun>(query, QStringLiteral("start Planner action"));
    if (query.numRowsAffected() != 1)
        return missing<PlannerActionRun>(QStringLiteral("start Planner action"));
    QSqlQuery prune(m_database.database());
    prune.prepare(QStringLiteral(
        "DELETE FROM planner_action_runs WHERE workspace_id=? AND task_id=? AND finished_at_utc IS NOT NULL "
        "AND id NOT IN (SELECT id FROM planner_action_runs WHERE workspace_id=? AND task_id=? "
        "AND finished_at_utc IS NOT NULL ORDER BY started_at_utc DESC,id DESC LIMIT 20)"));
    prune.addBindValue(run.workspaceId);
    prune.addBindValue(run.taskId);
    prune.addBindValue(run.workspaceId);
    prune.addBindValue(run.taskId);
    if (!prune.exec())
        return sqlFailure<PlannerActionRun>(prune, QStringLiteral("prune Planner action history"));
    return Result<PlannerActionRun>::success(std::move(run));
}

Result<void> SqlPlannerRepository::finishActionRun(const QString& workspaceId, const QString& taskId,
                                                    const QString& runId, bool succeeded,
                                                    qint64 durationMilliseconds, QString errorSummary)
{
    if (!onOwnerThread()) return threadFailure<void>(QStringLiteral("finish Planner action"));
    if (durationMilliseconds < 0) return missing<void>(QStringLiteral("finish Planner action"));
    errorSummary = errorSummary.left(512);
    QSqlQuery query(m_database.database());
    query.prepare(QStringLiteral(
        "UPDATE planner_action_runs SET finished_at_utc=strftime('%Y-%m-%dT%H:%M:%fZ','now'),"
        "succeeded=?,duration_ms=?,error_summary=? WHERE workspace_id=? AND task_id=? AND id=? "
        "AND finished_at_utc IS NULL AND workspace_id IN(SELECT id FROM workspaces WHERE account_id=? )"));
    query.addBindValue(succeeded ? 1 : 0);
    query.addBindValue(durationMilliseconds);
    query.addBindValue(textValue(errorSummary));
    query.addBindValue(workspaceId);
    query.addBindValue(taskId);
    query.addBindValue(runId);
    query.addBindValue(m_accountId.toString());
    if (!query.exec()) return sqlFailure<void>(query, QStringLiteral("finish Planner action"));
    if (query.numRowsAffected() != 1) return conflict<void>(QStringLiteral("finish Planner action"));
    QSqlQuery prune(m_database.database());
    prune.prepare(QStringLiteral(
        "DELETE FROM planner_action_runs WHERE workspace_id=? AND task_id=? AND finished_at_utc IS NOT NULL "
        "AND id NOT IN (SELECT id FROM planner_action_runs WHERE workspace_id=? AND task_id=? "
        "AND finished_at_utc IS NOT NULL ORDER BY started_at_utc DESC,id DESC LIMIT 20)"));
    prune.addBindValue(workspaceId); prune.addBindValue(taskId);
    prune.addBindValue(workspaceId); prune.addBindValue(taskId);
    if (!prune.exec()) return sqlFailure<void>(prune, QStringLiteral("prune Planner action history"));
    return Result<void>::success();
}

Result<QVector<PlannerActionRun>> SqlPlannerRepository::listActionRuns(const QString& workspaceId,
                                                                        const QString& taskId,
                                                                        int limit)
{
    if (!onOwnerThread()) return threadFailure<QVector<PlannerActionRun>>(QStringLiteral("list Planner actions"));
    QSqlQuery query(m_database.database());
    query.prepare(QStringLiteral(
        "SELECT r.id,r.workspace_id,r.task_id,r.action_id,r.started_at_utc,r.finished_at_utc,"
        "r.succeeded,r.duration_ms,r.error_summary,r.log_reference FROM planner_action_runs r "
        "JOIN planner_tasks t ON t.workspace_id=r.workspace_id AND t.id=r.task_id "
        "JOIN workspaces w ON w.id=t.workspace_id WHERE r.workspace_id=? AND r.task_id=? "
        "AND w.account_id=? ORDER BY CASE WHEN r.finished_at_utc IS NULL THEN 0 ELSE 1 END,"
        "r.started_at_utc DESC,r.id DESC LIMIT ?"));
    query.addBindValue(workspaceId);
    query.addBindValue(taskId);
    query.addBindValue(m_accountId.toString());
    query.addBindValue(qBound(1, limit, 20));
    if (!query.exec()) return sqlFailure<QVector<PlannerActionRun>>(query, QStringLiteral("list Planner actions"));
    QVector<PlannerActionRun> rows;
    while (query.next()) {
        PlannerActionRun row;
        row.id = query.value(0).toString(); row.workspaceId = query.value(1).toString();
        row.taskId = query.value(2).toString(); row.actionId = query.value(3).toString();
        row.startedAtUtc = readTimestamp(query.value(4));
        if (!query.value(5).isNull()) row.finishedAtUtc = readTimestamp(query.value(5));
        if (!query.value(6).isNull()) row.succeeded = query.value(6).toBool();
        row.durationMilliseconds = query.value(7).toLongLong();
        row.errorSummary = query.value(8).toString(); row.logReference = query.value(9).toString();
        rows.append(std::move(row));
    }
    return Result<QVector<PlannerActionRun>>::success(std::move(rows));
}

Result<PlannerMilestone> SqlPlannerRepository::createMilestone(PlannerMilestone milestone)
{
    if (!onOwnerThread())
        return threadFailure<PlannerMilestone>(QStringLiteral("create Planner milestone"));
    QSqlQuery query(m_database.database());
    query.prepare(QStringLiteral(
        "INSERT INTO "
        "planner_milestones(id,workspace_id,title,description,start_date,due_date,is_completed,"
        "revision,created_at_utc,updated_at_utc) SELECT ?,?,?,?,?,?,?,?, ?,? WHERE EXISTS(SELECT 1 "
        "FROM workspaces WHERE id=? AND account_id=?)"));
    query.addBindValue(milestone.id);
    query.addBindValue(milestone.workspaceId);
    query.addBindValue(milestone.title);
    query.addBindValue(textValue(milestone.description));
    query.addBindValue(dateValue(milestone.startDate));
    query.addBindValue(dateValue(milestone.dueDate));
    query.addBindValue(milestone.completed ? 1 : 0);
    query.addBindValue(milestone.revision);
    query.addBindValue(timestamp(milestone.createdAtUtc));
    query.addBindValue(timestamp(milestone.updatedAtUtc));
    query.addBindValue(milestone.workspaceId);
    query.addBindValue(m_accountId.toString());
    if (!query.exec())
        return sqlFailure<PlannerMilestone>(query, QStringLiteral("create Planner milestone"));
    if (query.numRowsAffected() != 1)
        return missing<PlannerMilestone>(QStringLiteral("create Planner milestone"));
    return Result<PlannerMilestone>::success(std::move(milestone));
}

Result<QVector<PlannerMilestone>> SqlPlannerRepository::listMilestones(const QString &workspaceId)
{
    if (!onOwnerThread())
        return threadFailure<QVector<PlannerMilestone>>(QStringLiteral("list Planner milestones"));
    QSqlQuery query(m_database.database());
    query.prepare(QStringLiteral(
        "SELECT "
        "m.id,m.workspace_id,m.title,m.description,m.start_date,m.due_date,m.is_completed,m."
        "revision,m.created_at_utc,m.updated_at_utc,"
        "(SELECT COUNT(*) FROM planner_tasks t WHERE t.workspace_id=m.workspace_id AND t.milestone_id=m.id),"
        "(SELECT COUNT(*) FROM planner_tasks t WHERE t.workspace_id=m.workspace_id AND t.milestone_id=m.id AND t.is_completed=1) "
        "FROM planner_milestones m JOIN workspaces w ON "
        "w.id=m.workspace_id WHERE m.workspace_id=? AND w.account_id=? ORDER BY m.due_date,m.title "
        "COLLATE NOCASE,m.id"));
    query.addBindValue(workspaceId);
    query.addBindValue(m_accountId.toString());
    if (!query.exec())
        return sqlFailure<QVector<PlannerMilestone>>(query,
                                                     QStringLiteral("list Planner milestones"));
    QVector<PlannerMilestone> milestones;
    while (query.next())
        milestones.append({query.value(0).toString(), query.value(1).toString(),
                           query.value(2).toString(), query.value(3).toString(),
                           readDate(query.value(4)), readDate(query.value(5)),
                           query.value(6).toBool(), query.value(7).toLongLong(),
                           readTimestamp(query.value(8)), readTimestamp(query.value(9)),
                           query.value(10).toInt(), query.value(11).toInt()});
    return Result<QVector<PlannerMilestone>>::success(std::move(milestones));
}

Result<PlannerMilestone> SqlPlannerRepository::updateMilestone(PlannerMilestone milestone,
                                                               qint64 expectedRevision)
{
    if (!onOwnerThread())
        return threadFailure<PlannerMilestone>(QStringLiteral("update Planner milestone"));
    QSqlQuery query(m_database.database());
    query.prepare(
        QStringLiteral("UPDATE planner_milestones SET "
                       "title=?,description=?,start_date=?,due_date=?,is_completed=?,revision="
                       "revision+1,updated_at_utc=? WHERE id=? AND workspace_id=? AND revision=? "
                       "AND workspace_id IN(SELECT id FROM workspaces WHERE account_id=?)"));
    query.addBindValue(milestone.title);
    query.addBindValue(textValue(milestone.description));
    query.addBindValue(dateValue(milestone.startDate));
    query.addBindValue(dateValue(milestone.dueDate));
    query.addBindValue(milestone.completed ? 1 : 0);
    query.addBindValue(timestamp(milestone.updatedAtUtc));
    query.addBindValue(milestone.id);
    query.addBindValue(milestone.workspaceId);
    query.addBindValue(expectedRevision);
    query.addBindValue(m_accountId.toString());
    if (!query.exec())
        return sqlFailure<PlannerMilestone>(query, QStringLiteral("update Planner milestone"));
    if (query.numRowsAffected() != 1)
        return conflict<PlannerMilestone>(QStringLiteral("update Planner milestone"));
    milestone.revision = expectedRevision + 1;
    return Result<PlannerMilestone>::success(std::move(milestone));
}

Result<void> SqlPlannerRepository::removeMilestone(const QString &workspaceId,
                                                   const QString &milestoneId,
                                                   qint64 expectedRevision)
{
    if (!onOwnerThread())
        return threadFailure<void>(QStringLiteral("delete Planner milestone"));
    database::SqlTransactionGuard transaction(m_database.database());
    if (!transaction.active())
        return Result<void>::failure(*transaction.error());
    QSqlQuery clear(m_database.database());
    clear.prepare(
        QStringLiteral("UPDATE planner_tasks SET "
                       "milestone_id=NULL,revision=revision+1,updated_at_utc=strftime('%Y-%m-%dT%H:"
                       "%M:%fZ','now') WHERE workspace_id=? AND milestone_id=? AND workspace_id "
                       "IN(SELECT id FROM workspaces WHERE account_id=?)"));
    clear.addBindValue(workspaceId);
    clear.addBindValue(milestoneId);
    clear.addBindValue(m_accountId.toString());
    if (!clear.exec())
        return sqlFailure<void>(clear, QStringLiteral("unlink Planner milestone"));
    QSqlQuery remove(m_database.database());
    remove.prepare(QStringLiteral(
        "DELETE FROM planner_milestones WHERE workspace_id=? AND id=? AND revision=? AND "
        "workspace_id IN(SELECT id FROM workspaces WHERE account_id=?)"));
    remove.addBindValue(workspaceId);
    remove.addBindValue(milestoneId);
    remove.addBindValue(expectedRevision);
    remove.addBindValue(m_accountId.toString());
    if (!remove.exec())
        return sqlFailure<void>(remove, QStringLiteral("delete Planner milestone"));
    if (remove.numRowsAffected() != 1)
        return conflict<void>(QStringLiteral("delete Planner milestone"));
    return transaction.commit();
}

Result<void> SqlPlannerRepository::addDependency(const QString& workspaceId, const QString& taskId,
                                                 const QString& dependsOnTaskId, qint64 expectedRevision)
{
    const auto operation = QStringLiteral("add Planner dependency");
    if (!onOwnerThread()) return threadFailure<void>(operation);
    if (taskId == dependsOnTaskId) return missing<void>(operation);
    return inTransaction<void>(m_database.database(), [&] {
        const auto valid = validateDependencies(workspaceId, taskId, {dependsOnTaskId});
        if (!valid) return valid;
        const auto advanced = advanceTaskRevision(m_database.database(), m_accountId, workspaceId,
                                                  taskId, expectedRevision, operation);
        if (!advanced) return advanced;
        return insertDependency(workspaceId, taskId, dependsOnTaskId);
    });
}

Result<void> SqlPlannerRepository::validateDependencies(const QString& workspaceId,
                                                        const QString& taskId,
                                                        const QStringList& dependencies)
{
    const auto operation = QStringLiteral("validate Planner dependencies");
    if (dependencies.isEmpty()) return Result<void>::success();
    if (!uniqueIds(dependencies)) return missing<void>(operation);
    QSqlQuery endpoint(m_database.database());
    endpoint.prepare(QStringLiteral(
        "SELECT 1 FROM planner_tasks t JOIN workspaces w ON w.id=t.workspace_id "
        "WHERE t.workspace_id=? AND t.id=? AND w.account_id=?"));
    for (const auto& id : dependencies) {
        endpoint.bindValue(0, workspaceId);
        endpoint.bindValue(1, id);
        endpoint.bindValue(2, m_accountId.toString());
        if (!endpoint.exec()) return sqlFailure<void>(endpoint, operation);
        if (!endpoint.next()) return missing<void>(operation);
        endpoint.finish();
    }
    QSqlQuery graph(m_database.database());
    graph.prepare(QStringLiteral(
        "SELECT task_id,depends_on_task_id FROM planner_task_dependencies "
        "WHERE workspace_id=? AND task_id<>?"));
    graph.addBindValue(workspaceId);
    graph.addBindValue(taskId);
    if (!graph.exec())
        return sqlFailure<void>(graph, QStringLiteral("read Planner dependency graph"));
    QVector<QPair<QString, QString>> edges;
    while (graph.next()) edges.append({graph.value(0).toString(), graph.value(1).toString()});
    // All proposed outgoing edges share the same source. A cycle exists if any target
    // already reaches that source without traversing the source's old outgoing edges.
    for (const auto& id : dependencies) {
        if (domain::planner::PlannerRules::wouldCreateDependencyCycle(edges, taskId, id))
            return Result<void>::failure(AppError::failure(
                ErrorCode::InvalidArgument, ErrorCategory::Workspace,
                QStringLiteral("That dependency would create a cycle."),
                QStringLiteral("Dependency graph contains a path back to the task."), operation));
    }
    return Result<void>::success();
}

Result<void> SqlPlannerRepository::insertDependency(const QString& workspaceId, const QString& taskId,
                                                    const QString& dependsOnTaskId)
{
    QSqlQuery insert(m_database.database());
    insert.prepare(
        QStringLiteral("INSERT INTO "
                       "planner_task_dependencies(workspace_id,task_id,depends_on_task_id,created_"
                       "at_utc) VALUES(?,?,?,strftime('%Y-%m-%dT%H:%M:%fZ','now'))"));
    insert.addBindValue(workspaceId);
    insert.addBindValue(taskId);
    insert.addBindValue(dependsOnTaskId);
    if (!insert.exec())
        return sqlFailure<void>(insert, QStringLiteral("add Planner dependency"));
    auto activity = recordTaskActivity(m_database.database(), workspaceId, taskId,
        QStringLiteral("task.relationship"), QStringLiteral("Dependency added"),
        QJsonObject{{QStringLiteral("relation"), QStringLiteral("dependency")},
                    {QStringLiteral("taskId"), dependsOnTaskId}});
    if (!activity) return activity;
    return Result<void>::success();
}

Result<void> SqlPlannerRepository::removeDependency(const QString &workspaceId,
                                                    const QString &taskId,
                                                    const QString &dependsOnTaskId,
                                                    qint64 expectedRevision)
{
    const auto operation = QStringLiteral("remove Planner dependency");
    if (!onOwnerThread()) return threadFailure<void>(operation);
    return mutateTaskRelation(m_database.database(), m_accountId, workspaceId, taskId,
                              expectedRevision, operation, [&] { return deleteDependency(workspaceId, taskId, dependsOnTaskId); });
}

Result<void> SqlPlannerRepository::deleteDependency(const QString& workspaceId, const QString& taskId,
                                            const QString& dependsOnTaskId)
{
    QSqlQuery query(m_database.database());
    query.prepare(QStringLiteral(
        "DELETE FROM planner_task_dependencies WHERE workspace_id=? AND task_id=? AND "
        "depends_on_task_id=? AND workspace_id IN(SELECT id FROM workspaces WHERE account_id=?)"));
    query.addBindValue(workspaceId);
    query.addBindValue(taskId);
    query.addBindValue(dependsOnTaskId);
    query.addBindValue(m_accountId.toString());
    if (!query.exec())
        return sqlFailure<void>(query, QStringLiteral("remove Planner dependency"));
    if (query.numRowsAffected() == 1) {
        auto activity = recordTaskActivity(m_database.database(), workspaceId, taskId,
            QStringLiteral("task.relationship"), QStringLiteral("Dependency removed"),
            QJsonObject{{QStringLiteral("relation"), QStringLiteral("dependency")},
                        {QStringLiteral("taskId"), dependsOnTaskId}});
        if (!activity) return activity;
    }
    return Result<void>::success();
}

} // namespace devhub::infrastructure::planner
