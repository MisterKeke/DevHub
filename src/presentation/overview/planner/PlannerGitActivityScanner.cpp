#include "PlannerGitActivityScanner.h"

#include "../../../application/git/GitCommandRunner.h"
#include "../../../application/git/GitExecutableLocator.h"
#include "../../../application/git/GitService.h"

#include <algorithm>

namespace devhub::presentation::overview::planner {

shared::common::Result<BranchActivityScan> PlannerGitActivityScanner::scan(
    const QString& workspacePath, const QString& branch, bool browseLocalCommits,
    const QVector<domain::planner::PlannerGitCommitAssociation>& knownLinks,
    const application::tasks::CancellationToken& cancellation)
{
    application::git::GitExecutableLocator locator;
    const auto executable = locator.locate();
    if (!executable) return shared::common::Result<BranchActivityScan>::failure(executable.error());
    application::git::GitService git{application::git::GitCommandRunner(executable.value().path)};
    BranchActivityScan scan;
    scan.branch = browseLocalCommits ? QString{} : branch;
    scan.browsingLocalHistory = browseLocalCommits;
    if (browseLocalCommits || branch.isEmpty()) {
        auto history = git.history(workspacePath, 0, 100, cancellation);
        if (!history) return shared::common::Result<BranchActivityScan>::failure(history.error());
        scan.commits = std::move(history).value();
    } else {
        const auto branches = git.branches(workspacePath, false, cancellation);
        if (!branches) return shared::common::Result<BranchActivityScan>::failure(branches.error());
        const auto found = std::find_if(branches.value().cbegin(), branches.value().cend(),
            [&branch](const auto& item) { return item.name == branch; });
        if (found == branches.value().cend()) {
            scan.branchMissing = true;
        } else {
            scan.comparisonBase = found->upstream;
            const auto history = git.branchHistory(workspacePath, branch, scan.comparisonBase, 100,
                                                   cancellation);
            if (!history) return shared::common::Result<BranchActivityScan>::failure(history.error());
            scan.commits = std::move(history).value();
        }
    }

    const qsizetype availabilityCheckCount = qMin<qsizetype>(knownLinks.size(), 100);
    for (qsizetype index = 0; index < availabilityCheckCount; ++index) {
        if (cancellation.isCancellationRequested())
            return shared::common::Result<BranchActivityScan>::failure(
                domain::errors::AppError::failure(domain::errors::ErrorCode::OperationCancelled,
                    domain::errors::ErrorCategory::Git,
                    QObject::tr("Git activity refresh was cancelled."), {},
                    QStringLiteral("refresh Planner Git activity")));
        const QString sha = knownLinks.at(index).commitSha;
        const auto reachable = git.commitReachableFromAnyRef(workspacePath, sha, cancellation);
        if (!reachable) return shared::common::Result<BranchActivityScan>::failure(reachable.error());
        scan.reachability.insert(sha, reachable.value());
    }
    return shared::common::Result<BranchActivityScan>::success(std::move(scan));
}

} // namespace devhub::presentation::overview::planner
