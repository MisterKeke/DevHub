#include "SqlPlannerRepository.h"
#include "SqlPlannerRepositoryPrivate.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QUuid>

namespace devhub::infrastructure::planner
{
using namespace sql_planner_detail;

namespace {
inline Result<void> recordTaskActivity(QSqlDatabase database, const QString &workspaceId, const QString &taskId,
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
