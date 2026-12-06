#include "GitService.h"
#include "GitServicePrivate.h"
#include "GitRepositoryLocator.h"
#include "../../shared/security/RedactionService.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>

namespace devhub::application::git {
using namespace service_detail;

namespace {
QString configValue(const GitCommandRunner& runner, const QString& directory, const QString& key,
                    const tasks::CancellationToken& cancellation) {
    const GitCommand query{QStringLiteral("push-config"), {QStringLiteral("config"), QStringLiteral("--get"), key}, directory};
    const auto result = runner.run(query, cancellation);
    return result.exitCode == 0 ? QString::fromUtf8(result.standardOutput).trimmed() : QString{};
}
bool gitBoolean(const QString& value) {
    const QString normalized = value.trimmed().toLower();
    return normalized == QStringLiteral("true") || normalized == QStringLiteral("yes")
        || normalized == QStringLiteral("on") || normalized == QStringLiteral("1");
}
QByteArray configurationFingerprint(const GitCommandRunner& runner, const QString& directory,
                                    const tasks::CancellationToken& cancellation) {
    const GitCommand query{QStringLiteral("push-config-fingerprint"),
        {QStringLiteral("config"), QStringLiteral("--null"), QStringLiteral("--list")}, directory};
    const auto result = runner.run(query, cancellation);
    if (result.exitCode != 0 || result.timedOut || result.cancelled || result.outputTruncated) return {};
    return QCryptographicHash::hash(result.standardOutput, QCryptographicHash::Sha256);
}
bool samePushApproval(const GitPushPreview& expected, const GitPushPreview& current) {
    return expected.repositoryRoot == current.repositoryRoot
        && expected.repositoryIdentity == current.repositoryIdentity
        && expected.localBranch == current.localBranch
        && expected.sourceCommit == current.sourceCommit
        && expected.upstream == current.upstream
        && expected.remote == current.remote
        && expected.effectivePushUrl == current.effectivePushUrl
        && expected.pushUrlForExecution == current.pushUrlForExecution
        && expected.fetchUrlForValidation == current.fetchUrlForValidation
        && expected.targetBranch == current.targetBranch
        && expected.remoteTrackingCommit == current.remoteTrackingCommit
        && expected.establishUpstream == current.establishUpstream
        && expected.upstreamChange == current.upstreamChange
        && expected.configurationFingerprint == current.configurationFingerprint;
}

QString boundedDiagnostic(const GitCommandResult& result) {
    shared::security::RedactionService redactor;
    QString detail = QString::fromUtf8(result.standardError).trimmed();
    if (detail.isEmpty()) detail = QString::fromUtf8(result.standardOutput).trimmed();
    if (detail.isEmpty()) detail = result.diagnostic.trimmed();
    if (result.outputTruncated) detail += QStringLiteral("\n[Git diagnostic output was truncated]");
    detail = redactor.redact(detail);
    if (detail.size() > 2000) detail = detail.left(2000) + QStringLiteral("…");
    return detail;
}
} // namespace

shared::common::Result<GitPushPreview> GitService::preparePush(const QString& directory,
    const QString& requestedRemote, const QString& requestedTargetBranch, bool establishUpstream,
    const tasks::CancellationToken& cancellation) const {
    GitRepositoryLocator locator(m_runner);
    const auto repository = locator.locate(directory, cancellation);
    if (!repository || !repository.value().isRepository)
        return shared::common::Result<GitPushPreview>::failure(repository ? invalidGitInput(
            QStringLiteral("Open a Git repository before pushing."), QStringLiteral("prepare push")) : repository.error());
    if (repository.value().root.isEmpty() || repository.value().commonDirectory.isEmpty())
        return shared::common::Result<GitPushPreview>::failure(invalidGitInput(
            QStringLiteral("Git could not resolve this repository's canonical identity."), QStringLiteral("prepare push")));

    const QString root = repository.value().root;
    QString selectedWorkspace = QFileInfo(directory).canonicalFilePath();
    if (selectedWorkspace.isEmpty()) selectedWorkspace = QDir::cleanPath(QFileInfo(directory).absoluteFilePath());
    if (QDir::cleanPath(selectedWorkspace).compare(QDir::cleanPath(root), Qt::CaseInsensitive) != 0)
        return shared::common::Result<GitPushPreview>::failure(invalidGitInput(
            QStringLiteral("For push safety, select the trusted workspace at the Git repository root."), QStringLiteral("prepare push")));
    auto fail = [](const QString& message) {
        return shared::common::Result<GitPushPreview>::failure(invalidGitInput(message, QStringLiteral("prepare push")));
    };
    GitCommand branchCommand{QStringLiteral("push-source-branch"),
        {QStringLiteral("symbolic-ref"), QStringLiteral("--quiet"), QStringLiteral("--short"), QStringLiteral("HEAD")}, root};
    const auto branchResult = m_runner.run(branchCommand, cancellation);
    if (branchResult.cancelled) return shared::common::Result<GitPushPreview>::failure(commandError(branchResult, branchCommand.operation));
    if (branchResult.exitCode != 0) return fail(QStringLiteral("This branch is in detached HEAD state. Check out a branch before publishing it."));
    const QString localBranch = QString::fromUtf8(branchResult.standardOutput).trimmed();
    if (!validBranchName(m_runner, root, localBranch, cancellation))
        return fail(QStringLiteral("Git could not validate the current branch. Refresh the repository and try again."));

    GitCommand commitCommand{QStringLiteral("push-source-commit"),
        {QStringLiteral("rev-parse"), QStringLiteral("--verify"), QStringLiteral("--end-of-options"),
         QStringLiteral("HEAD^{commit}")}, root};
    const auto commitResult = m_runner.run(commitCommand, cancellation);
    const QString sourceCommit = QString::fromLatin1(commitResult.standardOutput).trimmed();
    static const QRegularExpression fullObjectId(QStringLiteral("^(?:[0-9a-fA-F]{40}|[0-9a-fA-F]{64})$"));
    if (commitResult.exitCode != 0 || !fullObjectId.match(sourceCommit).hasMatch())
        return fail(QStringLiteral("This branch has no commit yet. Create a commit before publishing the branch."));

    const QString branchConfig = QStringLiteral("branch.%1.").arg(localBranch);
    const QString configuredUpstreamRemote = configValue(m_runner, root, branchConfig + QStringLiteral("remote"), cancellation);
    const QString configuredUpstreamRef = configValue(m_runner, root, branchConfig + QStringLiteral("merge"), cancellation);
    QString upstream;
    QString inferredRemote;
    QString inferredTarget;
    if (!configuredUpstreamRemote.isEmpty() && !configuredUpstreamRef.isEmpty()) {
        const QString prefix = QStringLiteral("refs/heads/");
        if (configuredUpstreamRef.startsWith(prefix)) {
            inferredRemote = configuredUpstreamRemote;
            inferredTarget = configuredUpstreamRef.mid(prefix.size());
            upstream = inferredRemote == QStringLiteral(".") ? inferredTarget
                : inferredRemote + QLatin1Char('/') + inferredTarget;
        }
    }
    const QString remote = requestedRemote.trimmed().isEmpty() ? inferredRemote : requestedRemote;
    const QString targetBranch = requestedTargetBranch.trimmed().isEmpty() ? inferredTarget : requestedTargetBranch;
    if (remote.isEmpty() || remote == QStringLiteral("."))
        return fail(QStringLiteral("Choose a configured remote for this branch. DevHub will not assume a remote."));
    if (targetBranch.isEmpty())
        return fail(QStringLiteral("Choose a target branch on the configured remote. DevHub will not assume a matching name."));
    if (!validRemote(m_runner, root, remote, cancellation)
        || !validBranchName(m_runner, root, targetBranch, cancellation))
        return fail(QStringLiteral("Choose a valid configured remote and target branch."));

    GitCommand urlsCommand{QStringLiteral("push-destination"),
        {QStringLiteral("remote"), QStringLiteral("get-url"), QStringLiteral("--push"), QStringLiteral("--all"), remote}, root};
    const auto urlsResult = m_runner.run(urlsCommand, cancellation);
    if (urlsResult.exitCode != 0 || urlsResult.timedOut || urlsResult.cancelled)
        return shared::common::Result<GitPushPreview>::failure(commandError(urlsResult, urlsCommand.operation));
    QStringList effectiveUrls;
    for (const QByteArray& line : urlsResult.standardOutput.split('\n')) {
        const QString url = QString::fromUtf8(line).trimmed();
        if (!url.isEmpty()) effectiveUrls.append(url);
    }
    if (effectiveUrls.size() != 1)
        return fail(effectiveUrls.isEmpty()
            ? QStringLiteral("This remote has no effective push URL. Configure one before publishing.")
            : QStringLiteral("This remote has multiple push destinations. DevHub supports one destination per push."));

    // Git fetch uses the first configured fetch URL. Resolve it during preview
    // so the follow-up network operation is visible and covered by approval.
    GitCommand fetchUrlCommand{QStringLiteral("post-push-fetch-destination"),
        {QStringLiteral("remote"), QStringLiteral("get-url"), QStringLiteral("--"), remote}, root};
    const auto fetchUrlResult = m_runner.run(fetchUrlCommand, cancellation);
    if (fetchUrlResult.exitCode != 0 || fetchUrlResult.timedOut || fetchUrlResult.cancelled
        || fetchUrlResult.outputTruncated)
        return shared::common::Result<GitPushPreview>::failure(commandError(fetchUrlResult, fetchUrlCommand.operation));
    const QString fetchUrl = QString::fromUtf8(fetchUrlResult.standardOutput).trimmed();
    if (fetchUrl.isEmpty()) return fail(QStringLiteral("Configure a fetch URL before using the push-and-fetch workflow."));
    // A fetch argument may also name a remote group. Do not let this approved
    // single-remote operation contact additional repositories through a group.
    GitCommand groupsCommand{QStringLiteral("post-push-fetch-groups"),
        {QStringLiteral("config"), QStringLiteral("--null"), QStringLiteral("--get-regexp"), QStringLiteral("^remotes\\.")}, root};
    const auto groups = m_runner.run(groupsCommand, cancellation);
    if (groups.timedOut || groups.cancelled || groups.outputTruncated || (groups.exitCode != 0 && groups.exitCode != 1))
        return shared::common::Result<GitPushPreview>::failure(commandError(groups, groupsCommand.operation));
    for (const QByteArray& row : groups.standardOutput.split('\0')) {
        const qsizetype separator = row.indexOf('\n');
        if (separator < 0) continue;
        if (QString::fromUtf8(row.left(separator)).compare(QStringLiteral("remotes.") + remote, Qt::CaseInsensitive) == 0
            && !row.mid(separator + 1).trimmed().isEmpty())
            return fail(QStringLiteral("The selected remote also names a remote group. Remove that group before using the single-remote push-and-fetch workflow."));
    }

    const QString remoteKey = QStringLiteral("remote.%1.").arg(remote);
    const QString mirror = configValue(m_runner, root, remoteKey + QStringLiteral("mirror"), cancellation);
    if (gitBoolean(mirror)) return fail(QStringLiteral("Mirror remotes can publish or delete multiple refs. Disable mirror mode before using DevHub push."));
    GitCommand customPushCommand{QStringLiteral("push-configured-refspec"),
        {QStringLiteral("config"), QStringLiteral("--null"), QStringLiteral("--get-all"), remoteKey + QStringLiteral("push")}, root};
    const auto customPush = m_runner.run(customPushCommand, cancellation);
    if (customPush.exitCode == 0 && !customPush.standardOutput.isEmpty())
        return fail(QStringLiteral("This remote has custom push refspecs. Remove them before using the single-branch push workflow."));
    const QString followTags = configValue(m_runner, root, QStringLiteral("push.followTags"), cancellation);
    if (gitBoolean(followTags)) return fail(QStringLiteral("Automatic tag pushing is enabled. Disable push.followTags before using the single-branch workflow."));
    const QString recurse = configValue(m_runner, root, QStringLiteral("push.recurseSubmodules"), cancellation);
    if (!recurse.isEmpty() && recurse.compare(QStringLiteral("no"), Qt::CaseInsensitive) != 0)
        return fail(QStringLiteral("Recursive submodule pushing is configured. Set push.recurseSubmodules to no before publishing one branch."));

    for (const QString& key : {QStringLiteral("push.pushOption"), remoteKey + QStringLiteral("pushOption"),
                               remoteKey + QStringLiteral("proxy"), remoteKey + QStringLiteral("receivepack")}) {
        GitCommand optionCommand{QStringLiteral("push-remote-option"),
            {QStringLiteral("config"), QStringLiteral("--null"), QStringLiteral("--get-all"), key}, root};
        const auto configured = m_runner.run(optionCommand, cancellation);
        if (configured.exitCode == 0 && !configured.standardOutput.isEmpty())
            return fail(QStringLiteral("This repository has push options or remote-specific transport settings that cannot be preserved while pinning the approved destination. Review the remote configuration first."));
    }

    // When using the resolved URL directly, reject a second rewrite that would
    // make the actual command address a different destination than the preview.
    GitCommand rewriteCommand{QStringLiteral("push-url-rewrites"),
        {QStringLiteral("config"), QStringLiteral("--null"), QStringLiteral("--get-regexp"),
         QStringLiteral("^url\\..*\\.(insteadof|pushinsteadof)$")}, root};
    const auto rewrites = m_runner.run(rewriteCommand, cancellation);
    if (rewrites.exitCode == 0) {
        for (const QByteArray& row : rewrites.standardOutput.split('\0')) {
            const qsizetype separator = row.indexOf('\n');
            if (separator < 0) continue;
            const QString prefix = QString::fromUtf8(row.mid(separator + 1));
            if (!prefix.isEmpty() && effectiveUrls.first().startsWith(prefix))
                return fail(QStringLiteral("URL rewriting would change the resolved push destination again. Simplify the URL rewrite before publishing."));
        }
    }

    GitPushPreview preview;
    preview.repositoryRoot = root;
    preview.repositoryIdentity = repository.value().commonDirectory;
    preview.localBranch = localBranch;
    preview.sourceCommit = sourceCommit;
    preview.upstream = upstream;
    preview.remote = remote;
    shared::security::RedactionService redactor;
    preview.effectivePushUrl = redactor.redact(effectiveUrls.first());
    preview.pushUrlForExecution = effectiveUrls.first();
    preview.effectiveFetchUrl = redactor.redact(fetchUrl);
    preview.fetchUrlForValidation = fetchUrl;
    preview.fetchUrlDiffersFromPushUrl = fetchUrl != effectiveUrls.first();
    preview.targetBranch = targetBranch;
    preview.establishUpstream = establishUpstream;
    preview.upstreamChange = establishUpstream
        && (configuredUpstreamRemote != remote || configuredUpstreamRef != QStringLiteral("refs/heads/") + targetBranch);
    preview.trackingDescription = establishUpstream
        ? (preview.upstreamChange ? QStringLiteral("Set %1 to track %2/%3 after publication")
            .arg(localBranch, remote, targetBranch) : QStringLiteral("Keep existing tracking for %1").arg(localBranch))
        : QStringLiteral("Do not change branch tracking");
    preview.remoteState = QStringLiteral("notQueried");
    preview.configurationFingerprint = configurationFingerprint(m_runner, root, cancellation);
    if (preview.configurationFingerprint.isEmpty())
        return fail(QStringLiteral("Git configuration could not be fingerprinted safely. Refresh and try again."));

    const QString trackingRef = QStringLiteral("refs/remotes/%1/%2").arg(remote, targetBranch);
    GitCommand trackingCommand{QStringLiteral("cached-push-destination"),
        {QStringLiteral("rev-parse"), QStringLiteral("--verify"), QStringLiteral("--quiet"),
         QStringLiteral("--end-of-options"), trackingRef + QStringLiteral("^{commit}")}, root};
    const auto trackingResult = m_runner.run(trackingCommand, cancellation);
    if (trackingResult.exitCode == 0) {
        preview.remoteTrackingCommit = QString::fromLatin1(trackingResult.standardOutput).trimmed();
        preview.hasCachedRemoteTracking = !preview.remoteTrackingCommit.isEmpty();
        preview.remoteState = QStringLiteral("cached");
    }
    if (preview.hasCachedRemoteTracking) {
        const QString format = QStringLiteral("%H%x00%h%x00%s%x00%an%x00%ae%x00%aI%x1e");
        GitCommand countCommand{QStringLiteral("outgoing-commit-count"),
            {QStringLiteral("rev-list"), QStringLiteral("--count"), sourceCommit,
             QStringLiteral("--not"), trackingRef}, root};
        const auto count = m_runner.run(countCommand, cancellation);
        bool countOk = false;
        const int outgoingCount = QString::fromLatin1(count.standardOutput).trimmed().toInt(&countOk);
        if (count.exitCode == 0 && countOk) {
            preview.outgoingCountAvailable = true;
            preview.outgoingCommitCount = outgoingCount;
        }
        GitCommand logCommand{QStringLiteral("outgoing-commits"),
            {QStringLiteral("log"), QStringLiteral("--date=iso-strict"), QStringLiteral("--format=") + format,
             QStringLiteral("-n20"), sourceCommit, QStringLiteral("--not"), trackingRef}, root};
        const auto log = m_runner.run(logCommand, cancellation);
        if (log.exitCode == 0) {
            for (QByteArray record : log.standardOutput.split(0x1e)) {
                if (record.startsWith("\r\n")) record.remove(0, 2);
                else if (record.startsWith('\n')) record.remove(0, 1);
                if (record.trimmed().isEmpty()) continue;
                const auto fields = record.split('\0'); if (fields.size() < 6) continue;
                GitCommit item;
                item.objectId = QString::fromLatin1(fields[0]);
                item.abbreviatedObjectId = QString::fromLatin1(fields[1]);
                item.subject = QString::fromUtf8(fields[2]).left(200);
                item.author = QString::fromUtf8(fields[3]).left(100);
                item.email = QString::fromUtf8(fields[4]).left(120);
                item.authoredAt = QDateTime::fromString(QString::fromUtf8(fields[5]), Qt::ISODateWithMs);
                if (!item.authoredAt.isValid()) item.authoredAt = QDateTime::fromString(QString::fromUtf8(fields[5]), Qt::ISODate);
                preview.outgoingCommits.append(std::move(item));
            }
            preview.outgoingCommitsTruncated = preview.outgoingCountAvailable
                && preview.outgoingCommitCount > preview.outgoingCommits.size();
        }
    }
    return shared::common::Result<GitPushPreview>::success(std::move(preview));
}

GitPushResult GitService::classifyPushResult(const GitPushPreview& preview,
    const GitCommandResult& processResult) {
    GitPushResult result;
    result.approvedSourceCommit = preview.sourceCommit;
    result.remote = preview.remote;
    result.targetBranch = preview.targetBranch;
    result.fetchUrlDiffersFromPushUrl = preview.fetchUrlDiffersFromPushUrl;
    result.diagnostic = boundedDiagnostic(processResult);
    const QString output = QString::fromUtf8(processResult.standardOutput + '\n' + processResult.standardError).toLower();
    QString porcelainRejection;
    bool porcelainUpToDate = false;
    for (const QByteArray& rawLine : processResult.standardOutput.split('\n')) {
        const QByteArray line = rawLine.trimmed();
        if (line.startsWith('=')) porcelainUpToDate |= line.contains("[up to date]");
        if (line.startsWith('!')) porcelainRejection = QString::fromUtf8(line).toLower();
    }
    if (processResult.exitCode == 0) {
        result.remotePublished = true;
        result.trackingConfigured = !preview.upstream.isEmpty()
            && preview.upstream == preview.remote + QLatin1Char('/') + preview.targetBranch;
        result.outcome = porcelainUpToDate || output.contains(QStringLiteral("up to date"))
            || output.contains(QStringLiteral("up-to-date"))
            ? GitPushOutcome::AlreadyUpToDate : GitPushOutcome::Published;
        result.message = result.outcome == GitPushOutcome::AlreadyUpToDate
            ? QStringLiteral("The remote branch already contains the approved commit.")
            : QStringLiteral("The approved commit was published to %1/%2.").arg(result.remote, result.targetBranch);
        return result;
    }
    if (processResult.timedOut) {
        result.outcome = GitPushOutcome::TimedOut;
        result.completionUncertain = processResult.processStarted;
        result.message = processResult.processStarted
            ? QStringLiteral("The push timed out; Git is checking the approved destination to determine whether it completed.")
            : QStringLiteral("Git timed out before contacting the remote.");
    } else if (processResult.cancelled) {
        result.outcome = GitPushOutcome::Cancelled;
        result.completionUncertain = processResult.processStarted;
        result.message = processResult.processStarted
            ? QStringLiteral("The push was interrupted; Git is checking the approved destination to determine whether it completed.")
            : QStringLiteral("Push was cancelled before Git started contacting the remote.");
    } else if (output.contains(QStringLiteral("authentication failed"))
        || output.contains(QStringLiteral("permission denied (publickey"))
        || output.contains(QStringLiteral("could not read username"))
        || output.contains(QStringLiteral("terminal prompts disabled"))
        || output.contains(QStringLiteral("authentication required"))) {
        result.outcome = GitPushOutcome::AuthenticationRequired;
        result.message = QStringLiteral("Git could not authenticate non-interactively. Configure a Git credential helper or an SSH agent, then create a fresh preview and retry.");
    } else if (porcelainRejection.contains(QStringLiteral("hook declined"))
        || output.contains(QStringLiteral("hook declined")) || output.contains(QStringLiteral("pre-push hook"))) {
        result.outcome = GitPushOutcome::HookRejected;
        result.message = QStringLiteral("The repository pre-push hook rejected the update. Review the hook output, make any required changes, and create a fresh preview.");
    } else if (porcelainRejection.contains(QStringLiteral("non-fast-forward"))
        || output.contains(QStringLiteral("non-fast-forward")) || output.contains(QStringLiteral("fetch first"))) {
        result.outcome = GitPushOutcome::NonFastForward;
        result.message = QStringLiteral("The remote branch moved ahead of this preview. Review the remote history and decide how to update your branch; DevHub will not pull or rebase automatically.");
    } else if (porcelainRejection.contains(QStringLiteral("remote rejected"))
        || output.contains(QStringLiteral("remote rejected")) || output.contains(QStringLiteral("[rejected]"))) {
        result.outcome = GitPushOutcome::RemoteRejected;
        result.message = QStringLiteral("The remote rejected this update. Review its policy and the Git diagnostic, then create a fresh preview after resolving the issue.");
    } else {
        result.outcome = GitPushOutcome::Failed;
        result.message = QStringLiteral("Git could not publish this branch. Review the redacted diagnostic and try again after resolving the cause.");
    }
    return result;
}

shared::common::Result<GitPushResult> GitService::executePush(const QString& directory,
    const GitPushPreview& approvedPreview, const tasks::CancellationToken& cancellation,
    std::function<void()> mutationStarted) const {
    std::unique_lock<std::mutex> repositoryLock(mutationLockFor(approvedPreview.repositoryIdentity), std::defer_lock);
    if (!acquireMutationLock(repositoryLock, cancellation)) {
        GitPushResult cancelled; cancelled.outcome = GitPushOutcome::Cancelled;
        cancelled.message = QStringLiteral("Push was cancelled while waiting for the repository mutation slot.");
        cancelled.approvedSourceCommit = approvedPreview.sourceCommit;
        cancelled.remote = approvedPreview.remote; cancelled.targetBranch = approvedPreview.targetBranch;
        return shared::common::Result<GitPushResult>::success(std::move(cancelled));
    }
    const auto current = preparePush(directory, approvedPreview.remote, approvedPreview.targetBranch,
        approvedPreview.establishUpstream, cancellation);
    if (!current) return shared::common::Result<GitPushResult>::failure(current.error());
    if (!samePushApproval(approvedPreview, current.value())) {
        GitPushResult changed;
        changed.outcome = GitPushOutcome::PreviewChanged;
        changed.message = QStringLiteral("The branch, destination, or Git configuration changed after preview. Prepare a fresh push preview and approve it again.");
        changed.remote = approvedPreview.remote;
        changed.targetBranch = approvedPreview.targetBranch;
        changed.approvedSourceCommit = approvedPreview.sourceCommit;
        return shared::common::Result<GitPushResult>::success(std::move(changed));
    }
    // Revalidate the common directory after waiting for the repository-wide
    // mutation slot, so path aliases and linked worktrees share coordination.
    GitRepositoryLocator locator(m_runner);
    const auto identityNow = locator.locate(directory, cancellation);
    if (!identityNow || !identityNow.value().isRepository
        || QDir::cleanPath(identityNow.value().commonDirectory).compare(
            QDir::cleanPath(approvedPreview.repositoryIdentity), Qt::CaseInsensitive) != 0) {
        GitPushResult changed;
        changed.outcome = GitPushOutcome::PreviewChanged;
        changed.message = QStringLiteral("The repository identity changed after preview. Prepare and approve a fresh push.");
        changed.remote = approvedPreview.remote; changed.targetBranch = approvedPreview.targetBranch;
        changed.approvedSourceCommit = approvedPreview.sourceCommit;
        return shared::common::Result<GitPushResult>::success(std::move(changed));
    }
    if (cancellation.isCancellationRequested()) {
        GitPushResult cancelled; cancelled.outcome = GitPushOutcome::Cancelled;
        cancelled.message = QStringLiteral("Push was cancelled before contacting the remote.");
        cancelled.approvedSourceCommit = approvedPreview.sourceCommit;
        cancelled.remote = approvedPreview.remote; cancelled.targetBranch = approvedPreview.targetBranch;
        return shared::common::Result<GitPushResult>::success(std::move(cancelled));
    }

    const QString refspec = approvedPreview.sourceCommit + QStringLiteral(":refs/heads/") + approvedPreview.targetBranch;
    // The repository must be the first positional argument: with --repo alone,
    // Git treats the refspec as a repository and its commit ID as an SSH host.
    GitCommand command{QStringLiteral("push"),
        {QStringLiteral("push"), QStringLiteral("--porcelain"), QStringLiteral("--no-follow-tags"),
         QStringLiteral("--recurse-submodules=no"), QStringLiteral("--"),
         current.value().pushUrlForExecution, refspec}, approvedPreview.repositoryRoot,
        std::chrono::milliseconds(300000), true};
    if (mutationStarted) mutationStarted();
    const auto pushed = m_runner.run(command, cancellation);
    GitPushResult result = classifyPushResult(approvedPreview, pushed);
    if ((pushed.timedOut || pushed.cancelled) && !pushed.processStarted) {
        result.outcome = pushed.timedOut ? GitPushOutcome::TimedOut : GitPushOutcome::Cancelled;
        result.message = QStringLiteral("Push was cancelled before Git started contacting the remote.");
        return shared::common::Result<GitPushResult>::success(std::move(result));
    }
    if (pushed.timedOut || pushed.cancelled || (pushed.exitCode < 0 && pushed.processStarted))
        return reconcileInterruptedPush(approvedPreview, pushed);
    if (pushed.exitCode == 0) {
        // Keep the same mutation slot. Calling fetch() here would try to acquire
        // it again. Fetch before tracking config writes so the approved config
        // fingerprint can still be checked without accepting unrelated changes.
        refreshAfterPush(approvedPreview, result, cancellation);
        if (approvedPreview.establishUpstream && approvedPreview.upstreamChange) {
            // Config writes the exact approved tracking pair after publication;
            // branch --set-upstream-to requires a local remote-tracking ref.
            GitCommand localBranchCommand{QStringLiteral("current-local-branch"),
                {QStringLiteral("symbolic-ref"), QStringLiteral("--quiet"), QStringLiteral("--short"), QStringLiteral("HEAD")},
                approvedPreview.repositoryRoot};
            const auto localBranch = m_runner.run(localBranchCommand, cancellation);
            GitCommand localCommitCommand{QStringLiteral("current-local-commit"),
                {QStringLiteral("rev-parse"), QStringLiteral("--verify"), QStringLiteral("--end-of-options"),
                 QStringLiteral("HEAD^{commit}")}, approvedPreview.repositoryRoot};
            const auto localCommit = m_runner.run(localCommitCommand, cancellation);
            const bool sameLocalBranch = localBranch.exitCode == 0
                && QString::fromUtf8(localBranch.standardOutput).trimmed() == approvedPreview.localBranch;
            const bool sameLocalCommit = localCommit.exitCode == 0
                && QString::fromLatin1(localCommit.standardOutput).trimmed() == approvedPreview.sourceCommit;
            const QByteArray currentConfiguration = configurationFingerprint(m_runner, approvedPreview.repositoryRoot, cancellation);
            if (!sameLocalBranch || !sameLocalCommit || currentConfiguration != approvedPreview.configurationFingerprint) {
                result.outcome = GitPushOutcome::PartialTrackingFailure;
                result.message = QStringLiteral("The remote branch was published, but the local branch or Git configuration changed before tracking could be configured. The remote update succeeded; review branch tracking manually.");
                return shared::common::Result<GitPushResult>::success(std::move(result));
            }
            const QString branchConfig = QStringLiteral("branch.%1.").arg(approvedPreview.localBranch);
            GitCommand remoteConfig{QStringLiteral("set-upstream-remote"),
                {QStringLiteral("config"), QStringLiteral("--local"), QStringLiteral("--replace-all"),
                 branchConfig + QStringLiteral("remote"), approvedPreview.remote}, approvedPreview.repositoryRoot,
                std::chrono::milliseconds(10000), true};
            const auto setRemote = m_runner.run(remoteConfig, cancellation);
            GitCommand mergeConfig{QStringLiteral("set-upstream-branch"),
                {QStringLiteral("config"), QStringLiteral("--local"), QStringLiteral("--replace-all"),
                 branchConfig + QStringLiteral("merge"), QStringLiteral("refs/heads/") + approvedPreview.targetBranch},
                approvedPreview.repositoryRoot, std::chrono::milliseconds(10000), true};
            const auto setMerge = setRemote.exitCode == 0 ? m_runner.run(mergeConfig, cancellation) : GitCommandResult{};
            if (setRemote.exitCode != 0 || setMerge.exitCode != 0) {
                result.outcome = GitPushOutcome::PartialTrackingFailure;
                result.message = QStringLiteral("The remote branch was published, but local upstream tracking could not be fully configured. The remote update succeeded; set branch tracking manually.");
                result.diagnostic = boundedDiagnostic(setRemote.exitCode == 0 ? setMerge : setRemote);
                return shared::common::Result<GitPushResult>::success(std::move(result));
            }
            result.trackingConfigured = true;
        }
        qInfo().noquote() << QStringLiteral("Git mutation completed: operation=push durationMs=%1 exitCode=0")
            .arg(pushed.durationMs);
        return shared::common::Result<GitPushResult>::success(std::move(result));
    }
    return shared::common::Result<GitPushResult>::success(std::move(result));
}

void GitService::refreshAfterPush(const GitPushPreview& preview, GitPushResult& result,
    const tasks::CancellationToken& cancellation) const {
    result.fetchUrlDiffersFromPushUrl = preview.fetchUrlDiffersFromPushUrl;
    const auto warn = [&result, &preview](const QString& detail) {
        result.fetchMessage = QStringLiteral("Push succeeded; tracking refresh failed. ") + detail;
        if (preview.fetchUrlDiffersFromPushUrl)
            result.fetchMessage += QStringLiteral(" The fetch and push URLs differ; fetched tracking data may not reflect the published branch.");
    };
    if (cancellation.isCancellationRequested()) {
        warn(QStringLiteral("The follow-up fetch was cancelled before it started."));
        return;
    }
    GitRepositoryLocator locator(m_runner);
    const auto repository = locator.locate(preview.repositoryRoot, cancellation);
    if (!repository || !repository.value().isRepository
        || repository.value().root != preview.repositoryRoot
        || repository.value().commonDirectory != preview.repositoryIdentity
        || configurationFingerprint(m_runner, preview.repositoryRoot, cancellation) != preview.configurationFingerprint) {
        warn(QStringLiteral("The repository or Git configuration changed after publication. Review the remote before fetching manually."));
        return;
    }
    GitCommand fetchUrlCommand{QStringLiteral("post-push-fetch-destination"),
        {QStringLiteral("remote"), QStringLiteral("get-url"), QStringLiteral("--"), preview.remote}, preview.repositoryRoot};
    const auto fetchUrl = m_runner.run(fetchUrlCommand, cancellation);
    if (fetchUrl.exitCode != 0 || fetchUrl.timedOut || fetchUrl.cancelled || fetchUrl.outputTruncated
        || QString::fromUtf8(fetchUrl.standardOutput).trimmed() != preview.fetchUrlForValidation) {
        warn(QStringLiteral("The approved fetch destination could not be revalidated. Prepare a fresh preview before contacting it."));
        result.fetchDiagnostic = boundedDiagnostic(fetchUrl);
        return;
    }
    // Fetch only the selected remote, with submodule recursion disabled. It
    // refreshes tracking refs; it does not pull, merge, or change working files.
    GitCommand command{QStringLiteral("post-push-fetch"),
        {QStringLiteral("fetch"), QStringLiteral("--no-recurse-submodules"), QStringLiteral("--"), preview.remote},
        preview.repositoryRoot, std::chrono::milliseconds(60000), true};
    const auto fetched = m_runner.run(command, cancellation);
    result.fetchAttempted = true;
    result.fetchSucceeded = fetched.exitCode == 0 && !fetched.timedOut && !fetched.cancelled && fetched.exitStatus == 0;
    if (!result.fetchSucceeded) {
        const QString detail = fetched.cancelled ? QStringLiteral("The follow-up fetch was cancelled.")
            : fetched.timedOut ? QStringLiteral("The follow-up fetch timed out.")
            : QStringLiteral("Git could not fetch the selected remote. Review the fetch diagnostic and retry fetching manually.");
        warn(detail);
        result.fetchDiagnostic = boundedDiagnostic(fetched);
        return;
    }
    result.fetchMessage = preview.fetchUrlDiffersFromPushUrl
        ? QStringLiteral("Fetched the selected remote, but its fetch and push URLs differ; refreshed tracking data may not reflect the published branch.")
        : QStringLiteral("Fetched the selected remote and refreshed remote-tracking information.");
}

shared::common::Result<GitPushResult> GitService::reconcileInterruptedPush(const GitPushPreview& preview,
    const GitCommandResult& interruptedResult) const {
    GitPushResult result;
    result.outcome = interruptedResult.timedOut ? GitPushOutcome::TimedOut : GitPushOutcome::Cancelled;
    result.completionUncertain = true;
    result.approvedSourceCommit = preview.sourceCommit;
    result.remote = preview.remote;
    result.targetBranch = preview.targetBranch;
    result.fetchUrlDiffersFromPushUrl = preview.fetchUrlDiffersFromPushUrl;
    result.diagnostic = boundedDiagnostic(interruptedResult);
    GitCommand query{QStringLiteral("reconcile-push"),
        {QStringLiteral("ls-remote"), QStringLiteral("--heads"), QStringLiteral("--"), preview.pushUrlForExecution,
         QStringLiteral("refs/heads/") + preview.targetBranch}, preview.repositoryRoot,
        std::chrono::milliseconds(30000)};
    const auto current = m_runner.run(query, {});
    if (current.exitCode == 0 && !current.timedOut && !current.cancelled) {
        const QByteArray firstLine = current.standardOutput.trimmed().split('\n').value(0).trimmed();
        const QString remoteObject = QString::fromLatin1(firstLine.left(firstLine.indexOf('\t')));
        if (remoteObject == preview.sourceCommit) {
            result.remotePublished = true;
            result.completionUncertain = false;
            result.fetchMessage = QStringLiteral("Automatic fetch was skipped because the push was interrupted. Fetch the selected remote manually to refresh tracking information.");
            if (preview.fetchUrlDiffersFromPushUrl)
                result.fetchMessage += QStringLiteral(" The fetch and push URLs differ; fetched tracking data may not reflect the published branch.");
            const bool trackingAlreadyMatches = !preview.upstream.isEmpty()
                && preview.upstream == preview.remote + QLatin1Char('/') + preview.targetBranch;
            if (preview.establishUpstream && preview.upstreamChange) {
                result.outcome = GitPushOutcome::PartialTrackingFailure;
                result.message = QStringLiteral("The push was interrupted, but Git confirmed that the approved commit reached %1/%2. Local tracking was not configured after interruption; set it manually or prepare a new operation.")
                    .arg(preview.remote, preview.targetBranch);
            } else {
                result.outcome = GitPushOutcome::Published;
                result.trackingConfigured = trackingAlreadyMatches;
                result.message = QStringLiteral("The push was interrupted, but Git confirmed that the approved commit is now at %1/%2.")
                    .arg(preview.remote, preview.targetBranch);
            }
            return shared::common::Result<GitPushResult>::success(std::move(result));
        }
    }
    // Preserve the interruption cause while reporting completionUncertain=true.
    result.completionUncertain = true;
    result.message = QStringLiteral("The push was interrupted. Git could not confirm whether the remote changed; DevHub will not retry automatically. Inspect the destination and create a fresh preview before another push.");
    return shared::common::Result<GitPushResult>::success(std::move(result));
}
} // namespace devhub::application::git
