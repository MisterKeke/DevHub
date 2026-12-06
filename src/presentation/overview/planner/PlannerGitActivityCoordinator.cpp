#include "PlannerGitActivityCoordinator.h"

#include "../../../application/planner/PlannerActivityService.h"
#include "../../../domain/planner/PlannerTypes.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QSet>
#include <QUuid>

#include <algorithm>
#include <variant>

namespace devhub::presentation::overview::planner {
namespace {
QString controllerText(const char* text)
{
    return QCoreApplication::translate(
        "devhub::presentation::overview::planner::PlannerController", text);
}

QString errorText(const auto& result)
{
    return result.error().userMessage.isEmpty()
        ? QObject::tr("The Planner change could not be saved.") : result.error().userMessage;
}
} // namespace

PlannerGitActivityCoordinator::PlannerGitActivityCoordinator(
    application::planner::PlannerService& planner,
    application::tasks::TaskScheduler* scheduler,
    application::planner::PlannerActivityService* activity,
    WorkspaceProvider currentWorkspace,
    QObject* parent)
    : QObject(parent), m_planner(planner), m_scheduler(scheduler), m_activity(activity),
      m_currentWorkspace(std::move(currentWorkspace))
{
}

void PlannerGitActivityCoordinator::clear(bool notify)
{
    m_task.cancel();
    ++m_generation;
    m_suggestions.clear();
    m_status.clear();
    m_taskId.clear();
    if (notify) emit changed();
}

void PlannerGitActivityCoordinator::setStatus(QString status)
{
    m_status = std::move(status);
    emit changed();
}

void PlannerGitActivityCoordinator::refresh(const QString& taskId, bool browseLocalCommits)
{
    const auto workspace = m_currentWorkspace ? m_currentWorkspace() : std::nullopt;
    if (!workspace || !m_scheduler || !m_activity) {
        emit failureRaised(controllerText("Git activity refresh is unavailable. Select a workspace and sign in first."));
        return;
    }
    const auto task = m_planner.getTask(workspace->id, taskId);
    if (!task || task.value().workspaceId != workspace->id) {
        emit failureRaised(task
            ? controllerText("This task is no longer available in the active workspace.")
            : errorText(task));
        return;
    }
    const auto knownLinks = m_activity->listGitCommits(workspace->id, taskId);
    if (!knownLinks) {
        emit failureRaised(errorText(knownLinks));
        return;
    }

    m_task.cancel();
    const quint64 generation = ++m_generation;
    m_taskId = taskId;
    m_suggestions.clear();
    m_status = controllerText("Scanning up to 100 commits and checking saved links…");
    emit changed();

    application::tasks::TaskRequest request;
    request.moduleKey = QStringLiteral("planner-git-activity");
    const QUuid workspaceUuid(workspace->id);
    if (!workspaceUuid.isNull()) request.workspaceId = workspaceUuid;
    request.generation = generation;
    const QString workspaceId = workspace->id;
    const QString path = workspace->path;
    const QString branch = task.value().gitBranch;
    const auto known = knownLinks.value();
    m_task = m_scheduler->submit<BranchActivityScan>(request,
        [path, branch, browseLocalCommits, known](const application::tasks::TaskContext& context) {
            return PlannerGitActivityScanner::scan(path, branch, browseLocalCommits, known,
                                                   context.cancellationToken);
        }, [this, generation, workspaceId, taskId](
                shared::common::TaskOutcome<BranchActivityScan> outcome) {
            finishScan(generation, workspaceId, taskId, std::move(outcome));
        });
}

void PlannerGitActivityCoordinator::finishScan(
    quint64 generation, const QString& workspaceId, const QString& taskId,
    shared::common::TaskOutcome<BranchActivityScan> outcome)
{
    const auto currentWorkspace = m_currentWorkspace ? m_currentWorkspace() : std::nullopt;
    if (generation != m_generation || !currentWorkspace || currentWorkspace->id != workspaceId
        || taskId != m_taskId) return;
    const auto task = m_planner.getTask(workspaceId, taskId);
    if (!task || task.value().workspaceId != workspaceId) return;

    if (std::holds_alternative<shared::common::OperationCancelled>(outcome)) {
        setStatus(controllerText("Git activity scan cancelled."));
        return;
    }
    auto result = std::get<shared::common::Result<BranchActivityScan>>(std::move(outcome));
    if (!result) {
        setStatus(errorText(result));
        return;
    }
    const BranchActivityScan scan = std::move(result).value();
    const auto known = m_activity->listGitCommits(workspaceId, taskId);
    if (!known) {
        setStatus(errorText(known));
        return;
    }

    QHash<QString, QString> previousAvailability;
    for (const auto& row : known.value()) previousAvailability.insert(row.commitSha, row.availability);
    int availabilityChanges = 0;
    for (auto it = scan.reachability.cbegin(); it != scan.reachability.cend(); ++it) {
        const QString availability = it.value() ? QStringLiteral("reachable") : QStringLiteral("unavailable");
        if (previousAvailability.value(it.key()) != availability) ++availabilityChanges;
        const auto saved = m_activity->setGitCommitAvailability(workspaceId, taskId, it.key(), availability);
        if (!saved) {
            m_status = errorText(saved);
            emit activityChanged(taskId);
            emit changed();
            return;
        }
        ++availabilityChanges;
    }
    if (scan.branchMissing) {
        m_suggestions.clear();
        m_status = controllerText(
            "The linked branch is missing. Checked availability for %1 saved commit(s); %2 state change(s) recorded.")
                .arg(scan.reachability.size()).arg(availabilityChanges);
        emit activityChanged(taskId);
        emit changed();
        return;
    }

    QSet<QString> linked;
    for (const auto& row : known.value()) linked.insert(row.commitSha);
    int referenced = 0;
    for (const auto& commit : scan.commits) {
        if (linked.contains(commit.objectId.toLower())) continue;
        if (application::planner::PlannerActivityService::messageReferencesTask(
                commit.message.isEmpty() ? commit.subject : commit.message, taskId)) {
            const auto saved = m_activity->linkGitCommit(workspaceId, taskId, commit,
                QStringLiteral("message"), scan.branch);
            if (saved) {
                linked.insert(commit.objectId.toLower());
                ++referenced;
            } else {
                m_status = errorText(saved);
            }
        }
    }
    for (const auto& commit : scan.commits) {
        if (linked.contains(commit.objectId.toLower())) continue;
        const QString source = scan.branch.isEmpty() ? QStringLiteral("manual") : QStringLiteral("branch");
        m_suggestions.append(QVariantMap{{QStringLiteral("sha"), commit.objectId},
            {QStringLiteral("shortSha"), commit.abbreviatedObjectId},
            {QStringLiteral("subject"), commit.subject}, {QStringLiteral("author"), commit.author},
            {QStringLiteral("authoredAt"), commit.authoredAt.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))},
            {QStringLiteral("committedAt"), commit.committedAt.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))},
            {QStringLiteral("branch"), scan.branch}, {QStringLiteral("source"), source}});
    }
    const QString baseText = scan.comparisonBase.isEmpty()
        ? controllerText("no comparison base; recent commits reachable from the branch")
        : controllerText("commits unique to %1 relative to %2").arg(scan.branch, scan.comparisonBase);
    const QString branchText = scan.browsingLocalHistory ? controllerText("recent local history")
        : scan.branch.isEmpty() ? controllerText("recent local history") : baseText;
    m_status = controllerText(
        "Reviewed %1 commit(s) from %2; %3 DEVHUB reference(s) linked; checked %4 saved link(s). Suggestions require review.")
            .arg(scan.commits.size()).arg(branchText).arg(referenced).arg(scan.reachability.size());
    emit activityChanged(taskId);
    emit changed();
}

std::optional<PlannerGitActivityWorkspace> PlannerGitActivityCoordinator::workspaceForTask(
    const QString& taskId, bool requireSuggestionSelection) const
{
    const auto workspace = m_currentWorkspace ? m_currentWorkspace() : std::nullopt;
    if (!workspace || !m_activity || (requireSuggestionSelection && taskId != m_taskId)) return std::nullopt;
    const auto task = m_planner.getTask(workspace->id, taskId);
    if (!task || task.value().workspaceId != workspace->id) return std::nullopt;
    return workspace;
}

bool PlannerGitActivityCoordinator::linkSuggestedCommit(const QString& taskId, const QString& sha)
{
    const auto workspace = workspaceForTask(taskId, true);
    if (!workspace) return false;
    const auto found = std::find_if(m_suggestions.cbegin(), m_suggestions.cend(),
        [&sha](const QVariant& row) { return row.toMap().value(QStringLiteral("sha")).toString() == sha; });
    if (found == m_suggestions.cend()) return false;
    const QVariantMap row = found->toMap();
    application::git::GitCommit commit;
    commit.objectId = sha;
    commit.abbreviatedObjectId = row.value(QStringLiteral("shortSha")).toString();
    commit.subject = row.value(QStringLiteral("subject")).toString();
    commit.author = row.value(QStringLiteral("author")).toString();
    commit.authoredAt = QDateTime::fromString(row.value(QStringLiteral("authoredAt")).toString(),
                                                QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    commit.committedAt = QDateTime::fromString(row.value(QStringLiteral("committedAt")).toString(),
                                                 QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    const auto saved = m_activity->linkGitCommit(workspace->id, taskId, commit,
        row.value(QStringLiteral("source")).toString(), row.value(QStringLiteral("branch")).toString());
    if (!saved) {
        emit failureRaised(errorText(saved));
        return false;
    }
    m_suggestions.removeAt(static_cast<qsizetype>(std::distance(m_suggestions.cbegin(), found)));
    m_status = controllerText("Commit linked to this task.");
    emit activityChanged(taskId);
    emit changed();
    return true;
}

bool PlannerGitActivityCoordinator::unlinkCommit(const QString& taskId, const QString& sha)
{
    const auto workspace = workspaceForTask(taskId, false);
    if (!workspace) return false;
    const auto removed = m_activity->unlinkGitCommit(workspace->id, taskId, sha);
    if (!removed) {
        emit failureRaised(errorText(removed));
        return false;
    }
    m_status = controllerText("Git association removed; its history entry was retained.");
    emit activityChanged(taskId);
    emit changed();
    return true;
}

} // namespace devhub::presentation::overview::planner
