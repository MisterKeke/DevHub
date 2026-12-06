#pragma once

#include "../../../application/git/GitTypes.h"
#include "../../../application/tasks/Cancellation.h"
#include "../../../domain/planner/PlannerTypes.h"
#include "../../../shared/common/Result.h"

#include <QHash>
#include <QVector>

namespace devhub::presentation::overview::planner {

struct BranchActivityScan final {
    QVector<application::git::GitCommit> commits;
    QString comparisonBase;
    QString branch;
    QHash<QString, bool> reachability;
    bool branchMissing = false;
    bool browsingLocalHistory = false;
};

class PlannerGitActivityScanner final {
public:
    [[nodiscard]] static shared::common::Result<BranchActivityScan> scan(
        const QString& workspacePath, const QString& branch, bool browseLocalCommits,
        const QVector<domain::planner::PlannerGitCommitAssociation>& knownLinks,
        const application::tasks::CancellationToken& cancellation);
};

} // namespace devhub::presentation::overview::planner
