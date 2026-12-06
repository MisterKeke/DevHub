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

QVariantList PlannerController::gitCommitAssociations(const QString& taskId) const
{
    if (!hasWorkspace() || !m_activityService || !taskById(taskId) || taskById(taskId)->workspaceId != m_workspaceId)
        return {};
    const auto links = m_activityService->listGitCommits(m_workspaceId, taskId);
    if (!links) return {};
    QVariantList rows;
    for (const auto& link : links.value())
        rows.append(QVariantMap{{QStringLiteral("sha"),link.commitSha},
            {QStringLiteral("shortSha"),link.commitSha.left(12)}, {QStringLiteral("subject"),link.subject},
            {QStringLiteral("source"),link.associationSource}, {QStringLiteral("branch"),link.branchName},
            {QStringLiteral("authoredAt"),link.authoredAtUtc.isValid() ? link.authoredAtUtc.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")) : QString{}},
            {QStringLiteral("committedAt"),link.committedAtUtc.isValid() ? link.committedAtUtc.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")) : QString{}},
            {QStringLiteral("observedAt"),link.observedAtUtc.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))},
            {QStringLiteral("availability"),link.availability}});
    return rows;
}

void PlannerController::refreshGitActivity(const QString& taskId, bool browseLocalCommits)
{
    if (m_gitActivityCoordinator) m_gitActivityCoordinator->refresh(taskId, browseLocalCommits);
}

bool PlannerController::linkSuggestedGitCommit(const QString& taskId, const QString& sha)
{
    return m_gitActivityCoordinator
        && m_gitActivityCoordinator->linkSuggestedCommit(taskId, sha);
}

bool PlannerController::linkSuggestedGitCommits(const QString& taskId, const QVariantList& shas)
{
    if (shas.isEmpty()) return false;
    for (const QVariant& value : shas) {
        if (!linkSuggestedGitCommit(taskId, value.toString())) return false;
    }
    return true;
}

bool PlannerController::unlinkGitCommit(const QString& taskId, const QString& sha)
{
    return m_gitActivityCoordinator && m_gitActivityCoordinator->unlinkCommit(taskId, sha);
}

void PlannerController::openGitCommit(const QString& taskId, const QString& sha)
{
    if (!hasWorkspace() || sha.isEmpty() || !taskById(taskId) || taskById(taskId)->workspaceId != m_workspaceId) return;
    const auto links = m_activityService ? m_activityService->listGitCommits(m_workspaceId, taskId)
        : shared::common::Result<QVector<domain::planner::PlannerGitCommitAssociation>>::failure(
            domain::errors::AppError::failure(domain::errors::ErrorCode::InvalidArgument,
                domain::errors::ErrorCategory::Workspace, tr("Git commit history is unavailable."), {},
                QStringLiteral("open Planner Git commit")));
    if (!links || std::none_of(links.value().cbegin(), links.value().cend(),
        [&sha](const auto& row) { return row.commitSha == sha; })) return;
    emit openGitCommitRequested(sha);
}


} // namespace devhub::presentation::overview::planner
