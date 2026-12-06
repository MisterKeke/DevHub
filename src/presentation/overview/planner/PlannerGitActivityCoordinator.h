#pragma once

#include "PlannerGitActivityScanner.h"

#include "../../../application/planner/PlannerActivityService.h"
#include "../../../application/planner/PlannerService.h"
#include "../../../application/tasks/TaskScheduler.h"

#include <QObject>
#include <QVariantList>

#include <functional>
#include <optional>

namespace devhub::presentation::overview::planner {

struct PlannerGitActivityWorkspace final {
    QString id;
    QString path;
};

class PlannerGitActivityCoordinator final : public QObject
{
    Q_OBJECT
public:
    using WorkspaceProvider = std::function<std::optional<PlannerGitActivityWorkspace>()>;

    PlannerGitActivityCoordinator(application::planner::PlannerService& planner,
                                  application::tasks::TaskScheduler* scheduler,
                                  application::planner::PlannerActivityService* activity,
                                  WorkspaceProvider currentWorkspace,
                                  QObject* parent = nullptr);

    [[nodiscard]] QString status() const { return m_status; }
    [[nodiscard]] QVariantList suggestions() const { return m_suggestions; }
    void clear(bool notify = true);
    void refresh(const QString& taskId, bool browseLocalCommits);
    [[nodiscard]] bool linkSuggestedCommit(const QString& taskId, const QString& sha);
    [[nodiscard]] bool unlinkCommit(const QString& taskId, const QString& sha);

signals:
    void changed();
    void failureRaised(QString message);
    void activityChanged(QString taskId);

private:
    void setStatus(QString status);
    [[nodiscard]] std::optional<PlannerGitActivityWorkspace> workspaceForTask(
        const QString& taskId, bool requireSuggestionSelection) const;
    void finishScan(quint64 generation, const QString& workspaceId, const QString& taskId,
                    shared::common::TaskOutcome<BranchActivityScan> outcome);

    application::planner::PlannerService& m_planner;
    application::tasks::TaskScheduler* m_scheduler = nullptr;
    application::planner::PlannerActivityService* m_activity = nullptr;
    WorkspaceProvider m_currentWorkspace;
    application::tasks::TaskHandle m_task;
    quint64 m_generation = 0;
    QString m_taskId;
    QString m_status;
    QVariantList m_suggestions;
};

} // namespace devhub::presentation::overview::planner
