#include "SqlPlannerRepository.h"
#include "SqlPlannerRepositoryPrivate.h"

#include <QHash>
#include <QThread>
#include <QVariant>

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
using namespace sql_planner_detail;

namespace {
inline QString taskProjection()
{
    return QStringLiteral(
        "t.id,t.workspace_id,t.title,t.description,t.is_completed,t.status,t.board_position,"
        "t.created_at_utc,t.updated_at_utc,t.due_date,t.start_date,t.priority,t.difficulty,t.revision,"
        "t.estimated_minutes,t.actual_tracked_minutes,COALESCE(t.milestone_id,''),"
        "COALESCE(t.git_branch,''),COALESCE(t.github_issue_url,''),"
        "COALESCE(t.github_pull_request_url,''),t.planner_notes,t.blocked_reason,t.source_type,"
        "COALESCE(i.source_profile_identity,''),COALESCE(i.source_task_id,''),"
        "COALESCE(i.source_revision,''),i.source_created_at,i.source_updated_at,i.imported_at_utc,"
        "COALESCE(t.linked_service_id,''),COALESCE(t.linked_build_profile_id,''),"
        "COALESCE(t.linked_test_profile_id,'')");
}

inline PlannerTask decodeTaskProjection(const QSqlQuery& row)
{
    PlannerTask task;
    task.id = row.value(0).toString();
    task.workspaceId = row.value(1).toString();
    task.title = row.value(2).toString();
    task.description = row.value(3).toString();
    task.completed = row.value(4).toBool();
    task.status = domain::planner::plannerStatusFromName(row.value(5).toString())
                      .value_or(PlannerStatus::Todo);
    task.boardPosition = row.value(6).toLongLong();
    task.createdAtUtc = readTimestamp(row.value(7));
    task.updatedAtUtc = readTimestamp(row.value(8));
    task.dueDate = readDate(row.value(9));
    task.startDate = readDate(row.value(10));
    task.priority = row.value(11).toString();
    task.difficulty = row.value(12).toString();
    task.revision = row.value(13).toLongLong();
    if (!row.value(14).isNull())
        task.estimatedMinutes = row.value(14).toLongLong();
    task.actualTrackedMinutes = row.value(15).toLongLong();
    task.milestoneId = row.value(16).toString();
    task.gitBranch = row.value(17).toString();
    task.githubIssueUrl = row.value(18).toString();
    task.githubPullRequestUrl = row.value(19).toString();
    task.notes = row.value(20).toString();
    task.blockedReason = row.value(21).toString();
    task.sourceType = row.value(22).toString();
    task.sourceProfileIdentity = row.value(23).toString();
    task.sourceTaskId = row.value(24).toString();
    task.sourceRevision = row.value(25).toString();
    task.sourceCreatedAt = row.value(26).toString();
    task.sourceUpdatedAt = row.value(27).toString();
    if (!row.value(28).isNull())
        task.importedAtUtc = readTimestamp(row.value(28));
    task.linkedServiceId = row.value(29).toString();
    task.linkedBuildProfileId = row.value(30).toString();
    task.linkedTestProfileId = row.value(31).toString();
    return task;
}

inline QVariant optionalMinutes(const std::optional<qint64> &minutes)
{
    return minutes ? QVariant(*minutes) : QVariant();
}

struct TaskIdQuery final
{
    QString sql;
    QVariantList bindings;
};

inline TaskIdQuery buildTaskIdQuery(const QString& workspaceId, const QString& accountId,
                             const PlannerTaskFilter& filter)
{
    TaskIdQuery query{
        QStringLiteral("SELECT t.id FROM planner_tasks t JOIN workspaces w ON "
                       "w.id=t.workspace_id WHERE t.workspace_id=? AND w.account_id=?"),
        {workspaceId, accountId}
    };

    if (!filter.searchText.isEmpty()) {
        query.sql += QStringLiteral(
            " AND (t.title LIKE ? ESCAPE '!' OR t.description LIKE ? ESCAPE '!' OR t.git_branch LIKE ? ESCAPE '!' "
            "OR EXISTS(SELECT 1 FROM planner_task_tags sl JOIN planner_tags sg ON sg.id=sl.tag_id "
            "WHERE sl.workspace_id=t.workspace_id AND sl.task_id=t.id AND sg.name LIKE ? ESCAPE '!'))");
        QString escaped = filter.searchText;
        escaped.replace(QLatin1Char('!'), QStringLiteral("!!"));
        escaped.replace(QLatin1Char('%'), QStringLiteral("!%"));
        escaped.replace(QLatin1Char('_'), QStringLiteral("!_"));
        const QString term = QStringLiteral("%") + escaped + QStringLiteral("%");
        query.bindings.append(term);
        query.bindings.append(term);
        query.bindings.append(term);
        query.bindings.append(term);
    }
    if (filter.status) {
        query.sql += QStringLiteral(" AND t.status=?");
        query.bindings.append(domain::planner::plannerStatusName(*filter.status));
    }
    if (filter.completed) {
        query.sql += QStringLiteral(" AND t.is_completed=?");
        query.bindings.append(*filter.completed ? 1 : 0);
    }
    if (filter.priority) {
        query.sql += QStringLiteral(" AND t.priority=?");
        query.bindings.append(*filter.priority);
    }
    if (!filter.milestoneId.isEmpty()) {
        query.sql += QStringLiteral(" AND t.milestone_id=?");
        query.bindings.append(filter.milestoneId);
    }
    if (!filter.gitBranch.isEmpty()) {
        query.sql += QStringLiteral(" AND t.git_branch=?");
        query.bindings.append(filter.gitBranch);
    }
    if (!filter.tag.isEmpty()) {
        query.sql += QStringLiteral(
            " AND EXISTS(SELECT 1 FROM planner_task_tags l JOIN planner_tags g ON g.id=l.tag_id "
            "WHERE l.workspace_id=t.workspace_id AND l.task_id=t.id AND g.name_normalized LIKE ? ESCAPE '!')");
        QString escaped = filter.tag.trimmed().toCaseFolded();
        escaped.replace(QLatin1Char('!'), QStringLiteral("!!"));
        escaped.replace(QLatin1Char('%'), QStringLiteral("!%"));
        escaped.replace(QLatin1Char('_'), QStringLiteral("!_"));
        query.bindings.append(QStringLiteral("%") + escaped + QStringLiteral("%"));
    }
    if (!filter.sourceType.isEmpty()) {
        query.sql += QStringLiteral(" AND t.source_type=?");
        query.bindings.append(filter.sourceType);
    }

    const QString blockedExpression = QStringLiteral(
        "(t.blocked_reason<>'' OR EXISTS(SELECT 1 FROM planner_task_dependencies d "
        "JOIN planner_tasks p ON p.workspace_id=d.workspace_id AND p.id=d.depends_on_task_id "
        "WHERE d.workspace_id=t.workspace_id AND d.task_id=t.id AND p.is_completed=0))");
    if (filter.blocked) {
        query.sql += *filter.blocked ? QStringLiteral(" AND %1").arg(blockedExpression)
                                     : QStringLiteral(" AND NOT %1").arg(blockedExpression);
    }
    if (filter.overdue) {
        query.sql += *filter.overdue
            ? QStringLiteral(" AND t.is_completed=0 AND t.due_date IS NOT NULL AND t.due_date<?")
            : QStringLiteral(" AND (t.is_completed=1 OR t.due_date IS NULL OR t.due_date>=?)");
        query.bindings.append(QDate::currentDate().toString(Qt::ISODate));
    }

    QString order;
    switch (filter.sort) {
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
    query.sql += QStringLiteral(" ORDER BY %1 %2 LIMIT ? OFFSET ?")
                     .arg(order, filter.descending ? QStringLiteral("DESC") : QStringLiteral("ASC"));
    query.bindings.append(filter.limit);
    query.bindings.append(filter.offset);
    return query;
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

        const auto relations = writeTaskRelations(task, previous, !expectedRevision.has_value());
        if (!relations) return Result<PlannerTask>::failure(relations.error());
        return getTask(workspaceId, taskId);
    });
}

Result<void> SqlPlannerRepository::writeTaskRelations(
    const PlannerTask& task, const PlannerTask& previous, bool associatedRowsAlreadyInserted)
{
    const QString& workspaceId = task.workspaceId;
    const QString& taskId = task.id;
    if (!associatedRowsAlreadyInserted) {
        if (previous.tags != task.tags) {
            const auto tags = writeTags(workspaceId, taskId, task.tags);
            if (!tags) return tags;
        }

        QHash<QString, PlannerSubtask> oldSubtasks;
        for (const auto& subtask : previous.subtasks) oldSubtasks.insert(subtask.id, subtask);
        for (const auto& subtask : task.subtasks) {
            const auto old = oldSubtasks.take(subtask.id);
            if (old.id.isEmpty()) {
                const auto added = insertSubtask(workspaceId, taskId, subtask);
                if (!added) return added;
            } else if (old.title != subtask.title || old.completed != subtask.completed
                       || old.position != subtask.position) {
                const auto updated = writeSubtask(workspaceId, taskId, subtask);
                if (!updated) return updated;
            }
        }
        for (const auto& subtask : previous.subtasks) {
            if (!oldSubtasks.contains(subtask.id)) continue;
            const auto removed = deleteSubtask(workspaceId, taskId, subtask.id);
            if (!removed) return removed;
        }
    }

    const auto valid = validateDependencies(workspaceId, taskId, task.dependencyIds);
    if (!valid) return valid;
    for (const auto& id : previous.dependencyIds) {
        if (task.dependencyIds.contains(id)) continue;
        const auto removed = deleteDependency(workspaceId, taskId, id);
        if (!removed) return removed;
    }
    for (const auto& id : task.dependencyIds) {
        if (previous.dependencyIds.contains(id)) continue;
        const auto added = insertDependency(workspaceId, taskId, id);
        if (!added) return added;
    }
    return Result<void>::success();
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
        "SELECT %1 "
        "FROM planner_tasks t JOIN workspaces w ON w.id=t.workspace_id LEFT JOIN "
        "planner_import_records i ON i.task_id=t.id "
        "WHERE t.workspace_id=? AND t.id=? AND w.account_id=?").arg(taskProjection()));
    query.addBindValue(workspaceId);
    query.addBindValue(taskId);
    query.addBindValue(m_accountId.toString());
    if (!query.exec())
        return sqlFailure<PlannerTask>(query, QStringLiteral("read Planner task"));
    if (!query.next())
        return missing<PlannerTask>(QStringLiteral("read Planner task"));
    PlannerTask task = decodeTaskProjection(query);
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

    const TaskIdQuery idQuery = buildTaskIdQuery(workspaceId, m_accountId.toString(), filter);
    QSqlQuery query(m_database.database());
    query.prepare(idQuery.sql);
    for (const QVariant& binding : idQuery.bindings)
        query.addBindValue(binding);
    if (!query.exec())
        return sqlFailure<QVector<PlannerTask>>(query, QStringLiteral("list Planner tasks"));

    QStringList ids;
    while (query.next()) ids.append(query.value(0).toString());
    query.finish();
    return loadTasksByIds(workspaceId, ids);
}

Result<QVector<PlannerTask>> SqlPlannerRepository::loadTasksByIds(
    const QString& workspaceId, const QStringList& ids)
{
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
    for (qsizetype start = 0; start < ids.size(); start += BatchSize) {
        const QStringList batchIds = ids.mid(start, BatchSize);
        const QString inClause = placeholdersFor(batchIds.size());

        QSqlQuery rows(m_database.database());
        rows.prepare(QStringLiteral(
            "SELECT %1 FROM planner_tasks t JOIN workspaces w ON w.id=t.workspace_id "
            "LEFT JOIN planner_import_records i ON i.task_id=t.id "
            "WHERE t.workspace_id=? AND t.id IN (%2) AND w.account_id=?")
                    .arg(taskProjection(), inClause));
        rows.addBindValue(workspaceId);
        for (const auto& taskId : batchIds) rows.addBindValue(taskId);
        rows.addBindValue(m_accountId.toString());
        if (!rows.exec())
            return sqlFailure<QVector<PlannerTask>>(rows, QStringLiteral("list Planner tasks"));
        while (rows.next()) {
            PlannerTask task = decodeTaskProjection(rows);
            tasksById.insert(task.id, std::move(task));
        }
        rows.finish();

        QSqlQuery tags(m_database.database());
        prepareBatch(tags, QStringLiteral(
            "SELECT l.task_id,t.name FROM planner_task_tags l JOIN planner_tags t ON t.id=l.tag_id "
            "WHERE l.workspace_id=? AND l.task_id IN (%1) ORDER BY l.task_id,t.name COLLATE NOCASE"), batchIds);
        if (!tags.exec())
            return sqlFailure<QVector<PlannerTask>>(tags, QStringLiteral("list Planner task tags"));
        while (tags.next()) tasksById[tags.value(0).toString()].tags.append(tags.value(1).toString());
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
        while (prerequisites.next()) {
            auto& task = tasksById[prerequisites.value(0).toString()];
            const auto title = prerequisites.value(1).toString();
            task.prerequisiteTitles.append(title);
            if (!prerequisites.value(2).toBool()) {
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
        while (dependents.next()) {
            auto& task = tasksById[dependents.value(0).toString()];
            task.dependentTaskIds.append(dependents.value(1).toString());
            task.dependentTaskTitles.append(dependents.value(2).toString());
        }
        dependents.finish();
    }

    if (tasksById.size() != ids.size())
        return missing<QVector<PlannerTask>>(QStringLiteral("list Planner tasks"));
    QVector<PlannerTask> tasks;
    tasks.reserve(ids.size());
    for (const auto& id : ids) tasks.append(tasksById.take(id));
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


} // namespace devhub::infrastructure::planner
