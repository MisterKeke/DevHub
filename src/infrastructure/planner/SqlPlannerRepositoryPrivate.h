#pragma once

#include "SqlPlannerRepository.h"
#include "../../domain/planner/PlannerRules.h"
#include "../database/SqlErrorMapper.h"
#include "../database/SqlTransactionGuard.h"

#include <QDate>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QSqlQuery>
#include <QThread>
#include <QUuid>
#include <QVariant>
#include <limits>

namespace devhub::infrastructure::planner::sql_planner_detail {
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

inline Result<void> advanceTaskRevision(QSqlDatabase database, const domain::account::AccountId &accountId,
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

inline QVariant dateValue(const QDate &date)
{
    return date.isValid() ? QVariant(date.toString(Qt::ISODate)) : QVariant();
}

inline QDate readDate(const QVariant &value)
{
    return value.isNull() ? QDate() : QDate::fromString(value.toString(), Qt::ISODate);
}

inline QString timestamp(const QDateTime &value)
{
    return value.toUTC().toString(Qt::ISODateWithMs);
}

inline QString textValue(const QString &value)
{
    return value.isNull() ? QStringLiteral("") : value;
}

inline QDateTime readTimestamp(const QVariant &value)
{
    QDateTime parsed = QDateTime::fromString(value.toString(), Qt::ISODateWithMs);
    if (!parsed.isValid())
        parsed = QDateTime::fromString(value.toString(), Qt::ISODate);
    return parsed.toUTC();
}

inline bool uniqueIds(const QStringList &ids)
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

} // namespace devhub::infrastructure::planner::sql_planner_detail
