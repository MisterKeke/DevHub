#include "PlannerTaskEditorPayload.h"

#include "../../../domain/planner/PlannerRules.h"

#include <QCoreApplication>

#include <algorithm>

namespace devhub::presentation::overview::planner {
namespace {
QString controllerText(const char* text)
{
    return QCoreApplication::translate(
        "devhub::presentation::overview::planner::PlannerController", text);
}

QStringList tagsFrom(const QVariant& value)
{
    QStringList tags;
    if (value.metaType().id() == QMetaType::QStringList) tags = value.toStringList();
    else if (value.metaType().id() == QMetaType::QVariantList) {
        for (const auto& item : value.toList()) tags.append(item.toString());
    } else tags = value.toString().split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (auto& tag : tags) tag = tag.trimmed();
    tags.removeAll(QString{});
    return tags;
}

QStringList stringsFrom(const QVariant& value)
{
    if (value.metaType().id() == QMetaType::QStringList) return value.toStringList();
    QStringList result;
    if (value.metaType().id() == QMetaType::QVariantList) {
        for (const auto& item : value.toList()) result.append(item.toString());
    }
    return result;
}
} // namespace

QDate PlannerTaskEditorPayload::parseDate(const QVariant& value)
{
    if (!value.isValid() || value.isNull() || value.toString().trimmed().isEmpty()) return {};
    return QDate::fromString(value.toString(), Qt::ISODate);
}

std::optional<PlannerTaskEditorPayload> PlannerTaskEditorPayload::convert(
    const QVariantMap& values,
    const domain::planner::PlannerTask* existing,
    const QVariantList& serviceOptions,
    const QVariantList& buildProfileOptions,
    const std::function<bool(const QString&)>& branchExists,
    QString& error)
{
    using domain::planner::PlannerTask;
    using domain::planner::PlannerStatus;

    PlannerTaskEditorPayload payload;
    PlannerTask& draft = payload.task;
    draft = existing ? *existing : PlannerTask{};
    draft.title = values.value(QStringLiteral("title")).toString().trimmed();
    draft.description = values.value(QStringLiteral("description")).toString();
    draft.priority = values.value(QStringLiteral("priority"), QStringLiteral("medium")).toString();
    draft.difficulty = values.value(QStringLiteral("difficulty")).toString();
    draft.dueDate = parseDate(values.value(QStringLiteral("dueDate")));
    draft.startDate = parseDate(values.value(QStringLiteral("startDate")));
    if ((!values.value(QStringLiteral("dueDate")).toString().trimmed().isEmpty() && !draft.dueDate.isValid())
        || (!values.value(QStringLiteral("startDate")).toString().trimmed().isEmpty() && !draft.startDate.isValid())) {
        error = controllerText("Enter start and due dates as valid YYYY-MM-DD calendar dates.");
        return std::nullopt;
    }

    const QVariant estimated = values.value(QStringLiteral("estimatedMinutes"));
    if (!estimated.isValid() || estimated.isNull() || estimated.toString().trimmed().isEmpty()) {
        draft.estimatedMinutes.reset();
    } else {
        bool ok = false;
        const qint64 minutes = estimated.toLongLong(&ok);
        if (!ok || minutes < 0) {
            error = controllerText("Estimated duration must be a non-negative number of minutes.");
            return std::nullopt;
        }
        draft.estimatedMinutes = minutes;
    }
    if (values.contains(QStringLiteral("actualTrackedMinutes"))) {
        bool trackedOk = false;
        const qint64 tracked = values.value(QStringLiteral("actualTrackedMinutes")).toLongLong(&trackedOk);
        if (!trackedOk || tracked < 0) {
            error = controllerText("Tracked time must be a non-negative number of minutes.");
            return std::nullopt;
        }
        draft.actualTrackedMinutes = tracked;
    }

    draft.milestoneId = values.value(QStringLiteral("milestoneId")).toString();
    const QString linkedServiceId = values.value(QStringLiteral("linkedServiceId")).toString().trimmed();
    const bool serviceConfigured = std::any_of(serviceOptions.cbegin(), serviceOptions.cend(),
        [&linkedServiceId](const QVariant& value) {
            return value.toMap().value(QStringLiteral("id")).toString() == linkedServiceId;
        });
    if (!linkedServiceId.isEmpty() && !serviceConfigured
        && (!existing || existing->linkedServiceId != linkedServiceId)) {
        error = controllerText("Choose a service configured in the active workspace.");
        return std::nullopt;
    }
    draft.linkedServiceId = linkedServiceId;

    const QString linkedBuildProfileId = values.contains(QStringLiteral("linkedBuildProfileId"))
        ? values.value(QStringLiteral("linkedBuildProfileId")).toString().trimmed()
        : existing ? existing->linkedBuildProfileId : QString{};
    const bool profileConfigured = std::any_of(buildProfileOptions.cbegin(), buildProfileOptions.cend(),
        [&linkedBuildProfileId](const QVariant& value) {
            return value.toMap().value(QStringLiteral("id")).toString() == linkedBuildProfileId;
        });
    const bool buildProfileType = std::any_of(buildProfileOptions.cbegin(), buildProfileOptions.cend(),
        [&linkedBuildProfileId](const QVariant& value) {
            const auto row = value.toMap();
            return row.value(QStringLiteral("id")).toString() == linkedBuildProfileId
                && !row.value(QStringLiteral("testAction")).toBool();
        });
    if (!linkedBuildProfileId.isEmpty() && (!profileConfigured || !buildProfileType)
        && (!existing || existing->linkedBuildProfileId != linkedBuildProfileId)) {
        error = controllerText("Choose a build profile configured in the active workspace.");
        return std::nullopt;
    }
    draft.linkedBuildProfileId = linkedBuildProfileId;

    const QString linkedTestProfileId = values.contains(QStringLiteral("linkedTestProfileId"))
        ? values.value(QStringLiteral("linkedTestProfileId")).toString().trimmed()
        : existing ? existing->linkedTestProfileId : QString{};
    const bool testProfileConfigured = std::any_of(buildProfileOptions.cbegin(), buildProfileOptions.cend(),
        [&linkedTestProfileId](const QVariant& value) {
            const auto row = value.toMap();
            return row.value(QStringLiteral("id")).toString() == linkedTestProfileId
                && row.value(QStringLiteral("testAction")).toBool();
        });
    if (!linkedTestProfileId.isEmpty() && !testProfileConfigured
        && (!existing || existing->linkedTestProfileId != linkedTestProfileId)) {
        error = controllerText("Choose a test profile configured in the active workspace.");
        return std::nullopt;
    }
    draft.linkedTestProfileId = linkedTestProfileId;

    const QString requestedBranch = values.value(QStringLiteral("gitBranch")).toString().trimmed();
    if (!requestedBranch.isEmpty() && requestedBranch != draft.gitBranch
        && (!branchExists || !branchExists(requestedBranch))) {
        error = controllerText("Choose an existing local branch in this workspace.");
        return std::nullopt;
    }
    draft.gitBranch = requestedBranch;
    draft.githubIssueUrl = values.value(QStringLiteral("githubIssueUrl")).toString().trimmed();
    draft.githubPullRequestUrl = values.value(QStringLiteral("githubPullRequestUrl")).toString().trimmed();
    draft.notes = values.value(QStringLiteral("notes")).toString();
    draft.blockedReason = values.value(QStringLiteral("blockedReason")).toString();
    const auto requestedStatus = domain::planner::plannerStatusFromName(
        values.value(QStringLiteral("status"), domain::planner::plannerStatusName(draft.status)).toString());
    if (!requestedStatus) {
        error = controllerText("Choose a valid Kanban status.");
        return std::nullopt;
    }
    draft.status = *requestedStatus;
    draft = domain::planner::PlannerRules::withCompletion(
        std::move(draft), values.value(QStringLiteral("completed")).toBool());
    if (!draft.completed && draft.status == PlannerStatus::Done)
        draft = domain::planner::PlannerRules::withCompletion(std::move(draft), false);
    draft.tags = tagsFrom(values.value(QStringLiteral("tags")));
    draft.subtasks.clear();
    for (const auto& value : values.value(QStringLiteral("subtasks")).toList()) {
        const auto row = value.toMap();
        const QString title = row.value(QStringLiteral("title")).toString().trimmed();
        if (title.isEmpty()) continue;
        domain::planner::PlannerSubtask subtask;
        subtask.id = row.value(QStringLiteral("id")).toString();
        subtask.title = title;
        subtask.completed = row.value(QStringLiteral("completed")).toBool();
        draft.subtasks.append(std::move(subtask));
    }
    draft.dependencyIds = stringsFrom(values.value(QStringLiteral("dependencyIds")));
    payload.expectedRevision = existing
        ? std::optional<qint64>{values.value(QStringLiteral("revision"), existing->revision).toLongLong()}
        : std::nullopt;
    return payload;
}

} // namespace devhub::presentation::overview::planner
