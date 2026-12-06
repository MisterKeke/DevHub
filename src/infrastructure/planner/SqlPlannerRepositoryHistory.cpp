#include "SqlPlannerRepository.h"
#include "SqlPlannerRepositoryPrivate.h"

namespace devhub::infrastructure::planner
{
using namespace sql_planner_detail;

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


} // namespace devhub::infrastructure::planner
