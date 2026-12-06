#include "GitService.h"
#include "GitServicePrivate.h"
#include "GitStatusParser.h"
#include "GitRepositoryLocator.h"
#include "../../shared/security/RedactionService.h"
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QMutex>
#include <QMutexLocker>
#include <memory>
#include <mutex>
#include <thread>

namespace devhub::application::git {
namespace service_detail {
std::mutex& mutationLockFor(const QString& directory) {
    static QMutex guard;
    static QHash<QString, std::shared_ptr<std::mutex>> lockByPath;
    QString canonical = QFileInfo(directory).canonicalFilePath();
    if (canonical.isEmpty()) canonical = QDir::cleanPath(QFileInfo(directory).absoluteFilePath());
    const QString key = QDir::cleanPath(canonical).toCaseFolded();
    QMutexLocker lock(&guard);
    auto& repositoryLock = lockByPath[key];
    if (!repositoryLock) repositoryLock = std::make_shared<std::mutex>();
    return *repositoryLock;
}
bool acquireMutationLock(std::unique_lock<std::mutex>& lock, const tasks::CancellationToken& cancellation) {
    while (!lock.try_lock()) {
        if (cancellation.isCancellationRequested()) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return !cancellation.isCancellationRequested();
}
domain::errors::AppError commandError(const GitCommandResult& result, const QString& operation) {
    QString technical = QString::fromUtf8(result.standardError).trimmed();
    if (result.timedOut) technical = QStringLiteral("Git command timed out.");
    if (result.outputTruncated) technical += QStringLiteral(" Output was truncated.");
    shared::security::RedactionService redactor;
    return domain::errors::AppError::failure(domain::errors::ErrorCode::InternalFailure,
        domain::errors::ErrorCategory::Git, QStringLiteral("Git could not complete %1.").arg(operation),
        redactor.redact(technical), operation);
}
domain::errors::AppError invalidGitInput(const QString& message, const QString& operation) {
    return domain::errors::AppError::failure(domain::errors::ErrorCode::InvalidArgument,
        domain::errors::ErrorCategory::Git, message, QStringLiteral("Rejected an invalid Git ref, remote, or selector."), operation);
}
static bool safeTextArgument(const QString& value) {
    if (value.isEmpty() || value != value.trimmed() || value.startsWith(QLatin1Char('-'))) return false;
    for (const QChar character : value) if (character.isNull() || character.category() == QChar::Other_Control) return false;
    return true;
}
bool validBranchName(const GitCommandRunner& runner, const QString& directory, const QString& value,
                     const tasks::CancellationToken& cancellation) {
    if (!safeTextArgument(value)) return false;
    const GitCommand check{QStringLiteral("validate-branch"),
        {QStringLiteral("check-ref-format"), QStringLiteral("refs/heads/") + value}, directory};
    return runner.run(check, cancellation).exitCode == 0;
}
static bool validRevision(const GitCommandRunner& runner, const QString& directory, const QString& value,
                   const tasks::CancellationToken& cancellation) {
    if (!safeTextArgument(value)) return false;
    const GitCommand check{QStringLiteral("validate-revision"),
        {QStringLiteral("rev-parse"), QStringLiteral("--verify"), QStringLiteral("--end-of-options"),
         value + QStringLiteral("^{commit}")}, directory};
    return runner.run(check, cancellation).exitCode == 0;
}
bool validRemote(const GitCommandRunner& runner, const QString& directory, const QString& value,
                 const tasks::CancellationToken& cancellation) {
    if (!safeTextArgument(value)) return false;
    const GitCommand list{QStringLiteral("validate-remote"), {QStringLiteral("remote")}, directory};
    const auto result = runner.run(list, cancellation);
    if (result.exitCode != 0) return false;
    for (const QByteArray& line : result.standardOutput.split('\n'))
        if (QString::fromUtf8(line).trimmed() == value) return true;
    return false;
}
static bool validStashSelector(const QString& value) {
    static const QRegularExpression selector(QStringLiteral("^stash@\\{[0-9]+\\}$|^[0-9a-fA-F]{40,64}$"));
    return safeTextArgument(value) && selector.match(value).hasMatch();
}
} // namespace service_detail

using namespace service_detail;

shared::common::Result<GitRepositoryState> GitService::status(const QString& directory,
    const tasks::CancellationToken& cancellation) const {
    GitRepositoryLocator locator(m_runner);
    auto repository = locator.locate(directory, cancellation);
    if (!repository) return repository;
    if (!repository.value().isRepository) return repository;
    GitCommand command{QStringLiteral("status"), {QStringLiteral("status"), QStringLiteral("--porcelain=v2"),
        QStringLiteral("--branch"), QStringLiteral("-z")}, repository.value().root, std::chrono::milliseconds(5000)};
    auto result = m_runner.run(command, cancellation);
    if (result.exitCode != 0 || result.timedOut || result.cancelled)
        return shared::common::Result<GitRepositoryState>::failure(commandError(result, command.operation));
    auto state = GitStatusParser::parse(result.standardOutput); state.root = repository.value().root;
    state.fetchedAt = QDateTime::currentDateTimeUtc();
    return shared::common::Result<GitRepositoryState>::success(std::move(state));
}
shared::common::Result<QVector<GitBranchState>> GitService::branches(const QString& directory, bool remote,
    const tasks::CancellationToken& cancellation) const {
    const QString format = QStringLiteral("%(refname:short)%00%(objectname)%00%(HEAD)%00%(upstream:short)%00%(upstream:track)");
    GitCommand command{QStringLiteral("branch-list"), {QStringLiteral("for-each-ref"), QStringLiteral("--format=") + format,
        remote ? QStringLiteral("refs/remotes/") : QStringLiteral("refs/heads/")}, directory};
    auto result = m_runner.run(command, cancellation);
    if (result.exitCode != 0) return shared::common::Result<QVector<GitBranchState>>::failure(commandError(result, command.operation));
    QVector<GitBranchState> branches;
    for (const QByteArray& row : result.standardOutput.split('\n')) {
        if (row.trimmed().isEmpty()) continue;
        const auto fields = row.split('\0'); if (fields.size() < 5) continue;
        GitBranchState branch; branch.name = QString::fromUtf8(fields[0]); branch.objectId = QString::fromLatin1(fields[1]);
        branch.current = fields[2] == QByteArray("*"); branch.upstream = QString::fromUtf8(fields[3]); branch.remote = remote;
        const QByteArray track = fields[4];
        QRegularExpression ahead(QStringLiteral("ahead (\\d+)")), behind(QStringLiteral("behind (\\d+)"));
        auto a = ahead.match(QString::fromUtf8(track)); auto b = behind.match(QString::fromUtf8(track));
        if (a.hasMatch()) branch.ahead = a.captured(1).toInt();
        if (b.hasMatch()) branch.behind = b.captured(1).toInt();
        branches.append(std::move(branch));
    }
    return shared::common::Result<QVector<GitBranchState>>::success(std::move(branches));
}
shared::common::Result<QVector<GitRemote>> GitService::remotes(const QString& directory,
    const tasks::CancellationToken& cancellation) const {
    GitCommand command{QStringLiteral("remote-list"), {QStringLiteral("remote")}, directory};
    auto result = m_runner.run(command, cancellation);
    if (result.exitCode != 0) return shared::common::Result<QVector<GitRemote>>::failure(commandError(result, command.operation));
    QVector<GitRemote> remotes; shared::security::RedactionService redactor;
    for (const QByteArray& row : result.standardOutput.split('\n')) {
        const QString name = QString::fromUtf8(row).trimmed(); if (name.isEmpty()) continue;
        GitRemote remote; remote.name = name;
        for (const auto& pair : {qMakePair(QStringLiteral("fetch"), &remote.fetchUrl), qMakePair(QStringLiteral("push"), &remote.pushUrl)}) {
            GitCommand urlCommand{QStringLiteral("remote-url"), {QStringLiteral("remote"), QStringLiteral("get-url"),
                pair.first == QStringLiteral("push") ? QStringLiteral("--push") : QStringLiteral("--all"), QStringLiteral("--"), name}, directory};
            auto urlResult = m_runner.run(urlCommand, cancellation);
            if (urlResult.exitCode == 0) *pair.second = redactor.redact(QString::fromUtf8(urlResult.standardOutput).trimmed());
        }
        remotes.append(std::move(remote));
    }
    return shared::common::Result<QVector<GitRemote>>::success(std::move(remotes));
}
shared::common::Result<QVector<GitCommit>> GitService::history(const QString& directory, int offset, int limit,
    const tasks::CancellationToken& cancellation) const {
    const QString format = QStringLiteral("%H%x00%h%x00%an%x00%ae%x00%aI%x00%cI%x00%B%x1e");
    GitCommand command{QStringLiteral("history"), {QStringLiteral("log"), QStringLiteral("--all"), QStringLiteral("--date=iso-strict"),
        QStringLiteral("--format=") + format, QStringLiteral("--skip=%1").arg(qMax(0, offset)),
        QStringLiteral("-n%1").arg(qBound(1, limit, 200))}, directory};
    auto result = m_runner.run(command, cancellation);
    if (result.exitCode != 0) return shared::common::Result<QVector<GitCommit>>::failure(commandError(result, command.operation));
    QVector<GitCommit> commits;
    for (QByteArray record : result.standardOutput.split(0x1e)) {
        // Git terminates each formatted log entry with a newline after our record separator.
        // Without removing it, every object ID after the first starts with '\n'.
        if (record.startsWith("\r\n")) record.remove(0, 2);
        else if (record.startsWith('\n')) record.remove(0, 1);
        if (record.trimmed().isEmpty()) continue;
        const auto fields = record.split('\0'); if (fields.size() < 7) continue;
        GitCommit commit; commit.objectId = QString::fromLatin1(fields[0]); commit.abbreviatedObjectId = QString::fromLatin1(fields[1]);
        commit.author = QString::fromUtf8(fields[2]); commit.email = QString::fromUtf8(fields[3]);
        commit.authoredAt = QDateTime::fromString(QString::fromUtf8(fields[4]), Qt::ISODateWithMs);
        if (!commit.authoredAt.isValid()) commit.authoredAt = QDateTime::fromString(QString::fromUtf8(fields[4]), Qt::ISODate);
        commit.committedAt = QDateTime::fromString(QString::fromUtf8(fields[5]), Qt::ISODateWithMs);
        if (!commit.committedAt.isValid()) commit.committedAt = QDateTime::fromString(QString::fromUtf8(fields[5]), Qt::ISODate);
        commit.message = QString::fromUtf8(fields[6]).trimmed();
        commit.subject = commit.message.section(QLatin1Char('\n'), 0, 0).trimmed();
        commits.append(std::move(commit));
    }
    return shared::common::Result<QVector<GitCommit>>::success(std::move(commits));
}
shared::common::Result<QVector<GitCommit>> GitService::branchHistory(const QString& directory,
    const QString& branch, const QString& baseRef, int limit, const tasks::CancellationToken& cancellation) const {
    if (!validBranchName(m_runner, directory, branch, cancellation))
        return shared::common::Result<QVector<GitCommit>>::failure(
            invalidGitInput(QStringLiteral("The task's linked branch is not available in this repository."),
                            QStringLiteral("read Planner branch activity")));
    if (!baseRef.isEmpty() && !validRevision(m_runner, directory, baseRef, cancellation))
        return shared::common::Result<QVector<GitCommit>>::failure(
            invalidGitInput(QStringLiteral("The linked branch comparison base is unavailable."),
                            QStringLiteral("read Planner branch activity")));
    const QString format = QStringLiteral("%H%x00%h%x00%an%x00%ae%x00%aI%x00%cI%x00%B%x1e");
    QStringList arguments{QStringLiteral("log"), QStringLiteral("--date=iso-strict"),
        QStringLiteral("--format=") + format, QStringLiteral("--max-count=%1").arg(qBound(1, limit, 200)), branch};
    if (!baseRef.isEmpty()) arguments.append(QStringLiteral("^%1").arg(baseRef));
    GitCommand command{QStringLiteral("planner-branch-history"), arguments, directory,
                       std::chrono::milliseconds(15000)};
    const auto result = m_runner.run(command, cancellation);
    if (result.exitCode != 0 || result.cancelled || result.timedOut)
        return shared::common::Result<QVector<GitCommit>>::failure(commandError(result, command.operation));
    QVector<GitCommit> commits;
    for (QByteArray record : result.standardOutput.split(0x1e)) {
        if (record.startsWith("\r\n")) record.remove(0, 2);
        else if (record.startsWith('\n')) record.remove(0, 1);
        if (record.trimmed().isEmpty()) continue;
        const auto fields = record.split('\0'); if (fields.size() < 7) continue;
        GitCommit commit; commit.objectId=QString::fromLatin1(fields[0]);
        commit.abbreviatedObjectId=QString::fromLatin1(fields[1]); commit.author=QString::fromUtf8(fields[2]);
        commit.email=QString::fromUtf8(fields[3]);
        commit.authoredAt=QDateTime::fromString(QString::fromUtf8(fields[4]), Qt::ISODateWithMs);
        if (!commit.authoredAt.isValid()) commit.authoredAt=QDateTime::fromString(QString::fromUtf8(fields[4]), Qt::ISODate);
        commit.committedAt=QDateTime::fromString(QString::fromUtf8(fields[5]), Qt::ISODateWithMs);
        if (!commit.committedAt.isValid()) commit.committedAt=QDateTime::fromString(QString::fromUtf8(fields[5]), Qt::ISODate);
        commit.message=QString::fromUtf8(fields[6]).trimmed();
        commit.subject=commit.message.section(QLatin1Char('\n'),0,0).trimmed();
        commits.append(std::move(commit));
    }
    return shared::common::Result<QVector<GitCommit>>::success(std::move(commits));
}
shared::common::Result<bool> GitService::commitReachableFromAnyRef(const QString& directory,
    const QString& commitSha, const tasks::CancellationToken& cancellation) const {
    static const QRegularExpression fullSha(QStringLiteral("^(?:[0-9a-fA-F]{40}|[0-9a-fA-F]{64})$"));
    if (!fullSha.match(commitSha).hasMatch())
        return shared::common::Result<bool>::failure(invalidGitInput(
            QStringLiteral("Choose a full Git commit ID."), QStringLiteral("check commit availability")));
    const auto object = m_runner.run({QStringLiteral("commit-availability-object"),
        {QStringLiteral("cat-file"), QStringLiteral("-e"), commitSha + QStringLiteral("^{commit}")},
        directory, std::chrono::milliseconds(5000), false, true}, cancellation);
    if (object.cancelled || object.timedOut)
        return shared::common::Result<bool>::failure(commandError(object, QStringLiteral("check commit availability")));
    if (object.exitCode != 0) return shared::common::Result<bool>::success(false);
    const auto refs = m_runner.run({QStringLiteral("commit-availability-refs"),
        {QStringLiteral("for-each-ref"), QStringLiteral("--contains=") + commitSha,
         QStringLiteral("--format=%(refname)")}, directory, std::chrono::milliseconds(5000), false, true}, cancellation);
    if (refs.cancelled || refs.timedOut || refs.exitCode != 0)
        return shared::common::Result<bool>::failure(commandError(refs, QStringLiteral("check commit availability")));
    return shared::common::Result<bool>::success(!refs.standardOutput.trimmed().isEmpty());
}
shared::common::Result<GitDiff> GitService::diff(const QString& directory, bool staged, const QString& commit,
    const tasks::CancellationToken& cancellation) const {
    QStringList args{QStringLiteral("diff"), QStringLiteral("--no-ext-diff"), QStringLiteral("--binary"), QStringLiteral("--")};
    if (!commit.isEmpty()) {
        if (!validRevision(m_runner, directory, commit, cancellation))
            return shared::common::Result<GitDiff>::failure(
                invalidGitInput(QStringLiteral("Choose a valid commit to inspect."), QStringLiteral("diff preview")));
        args = {QStringLiteral("show"), QStringLiteral("--format="), QStringLiteral("--no-ext-diff"), commit};
    }
    else if (staged) args = {QStringLiteral("diff"), QStringLiteral("--cached"), QStringLiteral("--no-ext-diff"), QStringLiteral("--binary")};
    else args = {QStringLiteral("diff"), QStringLiteral("--no-ext-diff"), QStringLiteral("--binary")};
    GitCommand command{QStringLiteral("diff-preview"), args, directory, std::chrono::milliseconds(15000), false, true};
    auto result = m_runner.run(command, cancellation);
    if (result.exitCode != 0) return shared::common::Result<GitDiff>::failure(commandError(result, command.operation));
    GitDiff diff; diff.bytes = std::move(result.standardOutput); diff.truncated = result.outputTruncated;
    diff.binary = diff.bytes.contains("GIT binary patch") || diff.bytes.contains("Binary files ");
    return shared::common::Result<GitDiff>::success(std::move(diff));
}
shared::common::Result<GitCommandResult> GitService::mutate(const QString& directory, QString operation,
    QStringList arguments, const tasks::CancellationToken& cancellation) const {
    GitRepositoryLocator locator(m_runner);
    const auto before = locator.locate(directory, cancellation);
    if (!before || !before.value().isRepository || before.value().commonDirectory.isEmpty())
        return shared::common::Result<GitCommandResult>::failure(before ? invalidGitInput(
            QStringLiteral("Open a Git repository before changing it."), operation) : before.error());
    std::unique_lock<std::mutex> repositoryLock(mutationLockFor(before.value().commonDirectory), std::defer_lock);
    if (!acquireMutationLock(repositoryLock, cancellation)) return shared::common::Result<GitCommandResult>::failure(
        domain::errors::AppError::failure(domain::errors::ErrorCode::OperationCancelled,
            domain::errors::ErrorCategory::Internal, QStringLiteral("Git mutation was cancelled while waiting for the repository."),
            {}, operation));
    const auto after = locator.locate(directory, cancellation);
    if (!after || !after.value().isRepository || after.value().commonDirectory.isEmpty()
        || QDir::cleanPath(after.value().commonDirectory).compare(
            QDir::cleanPath(before.value().commonDirectory), Qt::CaseInsensitive) != 0)
        return shared::common::Result<GitCommandResult>::failure(invalidGitInput(
            QStringLiteral("The repository changed while this Git operation was waiting. Refresh and try again."), operation));
    GitCommand command{operation, std::move(arguments), directory, std::chrono::milliseconds(120000), true};
    auto result = m_runner.run(command, cancellation);
    if (result.exitCode != 0 || result.timedOut || result.cancelled)
        return shared::common::Result<GitCommandResult>::failure(commandError(result, operation));
    qInfo().noquote() << QStringLiteral("Git mutation completed: operation=%1 durationMs=%2")
        .arg(operation).arg(result.durationMs);
    return shared::common::Result<GitCommandResult>::success(std::move(result));
}
shared::common::Result<GitCommandResult> GitService::stage(const QString& directory, const QStringList& paths,
    const tasks::CancellationToken& cancellation) const {
    if (paths.isEmpty()) return shared::common::Result<GitCommandResult>::failure(
        domain::errors::AppError::failure(domain::errors::ErrorCode::InvalidArgument,
            domain::errors::ErrorCategory::Git, QStringLiteral("Select at least one file to stage."),
            QStringLiteral("Empty path list rejected."), QStringLiteral("stage files")));
    QStringList args{QStringLiteral("add"), QStringLiteral("--")}; args.append(paths);
    return mutate(directory, QStringLiteral("stage"), std::move(args), cancellation);
}
shared::common::Result<GitCommandResult> GitService::stageAll(const QString& directory,
    const tasks::CancellationToken& cancellation) const {
    return mutate(directory, QStringLiteral("stage-all"),
        {QStringLiteral("add"), QStringLiteral("--all")}, cancellation);
}
shared::common::Result<GitCommandResult> GitService::unstage(const QString& directory, const QStringList& paths,
    const tasks::CancellationToken& cancellation) const {
    if (paths.isEmpty()) return shared::common::Result<GitCommandResult>::failure(
        domain::errors::AppError::failure(domain::errors::ErrorCode::InvalidArgument,
            domain::errors::ErrorCategory::Git, QStringLiteral("Select at least one file to unstage."),
            QStringLiteral("Empty path list rejected."), QStringLiteral("unstage files")));
    QStringList args{QStringLiteral("restore"), QStringLiteral("--staged"), QStringLiteral("--")}; args.append(paths);
    return mutate(directory, QStringLiteral("unstage"), std::move(args), cancellation);
}
shared::common::Result<GitCommandResult> GitService::commit(const QString& directory, const QString& summary,
    const tasks::CancellationToken& cancellation) const {
    const QString message = summary.trimmed();
    if (message.isEmpty() || message.size() > 200) return shared::common::Result<GitCommandResult>::failure(
        domain::errors::AppError::failure(domain::errors::ErrorCode::InvalidArgument,
            domain::errors::ErrorCategory::Git, QStringLiteral("Enter a commit summary between 1 and 200 characters."),
            QStringLiteral("Commit summary validation failed."), QStringLiteral("commit")));
    return mutate(directory, QStringLiteral("commit"), {QStringLiteral("commit"), QStringLiteral("-m"), message}, cancellation);
}
shared::common::Result<GitCommandResult> GitService::fetch(const QString& directory, const QString& remote,
    const tasks::CancellationToken& cancellation) const {
    if (!validRemote(m_runner, directory, remote, cancellation)) return shared::common::Result<GitCommandResult>::failure(
        invalidGitInput(QStringLiteral("Choose a valid configured remote to fetch."), QStringLiteral("fetch")));
    return mutate(directory, QStringLiteral("fetch"), {QStringLiteral("fetch"), QStringLiteral("--"), remote}, cancellation);
}
shared::common::Result<GitCommandResult> GitService::pull(const QString& directory, const QString& remote,
    const QString& branch, const QString& explicitStrategy, const tasks::CancellationToken& cancellation) const {
    if (!validRemote(m_runner, directory, remote, cancellation)
        || !validBranchName(m_runner, directory, branch, cancellation))
        return shared::common::Result<GitCommandResult>::failure(
            invalidGitInput(QStringLiteral("Choose a valid configured remote and branch to pull."), QStringLiteral("pull")));
    QString strategy = explicitStrategy;
    if (strategy.isEmpty()) {
        GitCommand query{QStringLiteral("pull-strategy"), {QStringLiteral("config"), QStringLiteral("--get"), QStringLiteral("pull.rebase")}, directory};
        const auto configured = m_runner.run(query, cancellation);
        if (configured.exitCode == 0) {
            const QString value = QString::fromUtf8(configured.standardOutput).trimmed();
            strategy = (value == QStringLiteral("true") || value == QStringLiteral("1") || value == QStringLiteral("merges"))
                ? QStringLiteral("rebase") : QStringLiteral("merge");
        } else {
            query.arguments = {QStringLiteral("config"), QStringLiteral("--get"), QStringLiteral("pull.ff")};
            const auto ff = m_runner.run(query, cancellation);
            if (ff.exitCode == 0 && QString::fromUtf8(ff.standardOutput).trimmed() == QStringLiteral("only"))
                strategy = QStringLiteral("ff-only");
        }
        if (strategy.isEmpty()) return shared::common::Result<GitCommandResult>::failure(
            domain::errors::AppError::failure(domain::errors::ErrorCode::InvalidArgument, domain::errors::ErrorCategory::Git,
                QStringLiteral("Choose a pull strategy: merge, rebase, or fast-forward only."),
                QStringLiteral("Repository pull strategy is unspecified."), QStringLiteral("pull")));
    }
    QStringList args{QStringLiteral("pull")};
    if (strategy == QStringLiteral("merge")) args.append(QStringLiteral("--no-rebase"));
    else if (strategy == QStringLiteral("rebase")) args.append(QStringLiteral("--rebase"));
    else if (strategy == QStringLiteral("ff-only")) args.append(QStringLiteral("--ff-only"));
    else return shared::common::Result<GitCommandResult>::failure(domain::errors::AppError::failure(
        domain::errors::ErrorCode::InvalidArgument, domain::errors::ErrorCategory::Git,
        QStringLiteral("Unsupported pull strategy."), strategy, QStringLiteral("pull")));
    args << QStringLiteral("--") << remote << (QStringLiteral("refs/heads/") + branch);
    return mutate(directory, QStringLiteral("pull"), std::move(args), cancellation);
}
shared::common::Result<QStringList> GitService::configuredRemoteNames(const QString& directory,
    const tasks::CancellationToken& cancellation) const {
    GitCommand command{QStringLiteral("remote-list"), {QStringLiteral("remote")}, directory};
    const auto result = m_runner.run(command, cancellation);
    if (result.exitCode != 0 || result.timedOut || result.cancelled)
        return shared::common::Result<QStringList>::failure(commandError(result, command.operation));
    QStringList remotes;
    for (const auto& row : result.standardOutput.split('\n')) {
        const QString name = QString::fromUtf8(row).trimmed();
        if (!name.isEmpty()) remotes.append(name);
    }
    return shared::common::Result<QStringList>::success(std::move(remotes));
}

shared::common::Result<GitCommandResult> GitService::checkout(const QString& directory, const QString& branch,
    const tasks::CancellationToken& cancellation) const {
    if (!validBranchName(m_runner, directory, branch, cancellation)) return shared::common::Result<GitCommandResult>::failure(
        invalidGitInput(QStringLiteral("Choose a valid branch to check out."), QStringLiteral("checkout")));
    return mutate(directory, QStringLiteral("checkout"), {QStringLiteral("switch"), QStringLiteral("--"), branch}, cancellation);
}
shared::common::Result<GitCommandResult> GitService::createBranch(const QString& directory, const QString& branch,
    const QString& startPoint, const tasks::CancellationToken& cancellation) const {
    if (!validBranchName(m_runner, directory, branch, cancellation)
        || !validRevision(m_runner, directory, startPoint, cancellation))
        return shared::common::Result<GitCommandResult>::failure(
            invalidGitInput(QStringLiteral("Enter a valid branch name and commit start point."), QStringLiteral("create branch")));
    return mutate(directory, QStringLiteral("create-branch"),
        {QStringLiteral("branch"), QStringLiteral("--"), branch, startPoint}, cancellation);
}
shared::common::Result<GitCommandResult> GitService::renameBranch(const QString& directory, const QString& oldName,
    const QString& newName, const tasks::CancellationToken& cancellation) const {
    if (!validBranchName(m_runner, directory, oldName, cancellation)
        || !validBranchName(m_runner, directory, newName, cancellation))
        return shared::common::Result<GitCommandResult>::failure(
            invalidGitInput(QStringLiteral("Enter valid old and new branch names."), QStringLiteral("rename branch")));
    return mutate(directory, QStringLiteral("rename-branch"),
        {QStringLiteral("branch"), QStringLiteral("-m"), QStringLiteral("--"), oldName, newName}, cancellation);
}
shared::common::Result<GitCommandResult> GitService::deleteBranch(const QString& directory, const QString& name,
    const tasks::CancellationToken& cancellation) const {
    if (!validBranchName(m_runner, directory, name, cancellation)) return shared::common::Result<GitCommandResult>::failure(
        invalidGitInput(QStringLiteral("Choose a valid branch to delete."), QStringLiteral("delete branch")));
    auto state = status(directory, cancellation);
    if (!state) return shared::common::Result<GitCommandResult>::failure(state.error());
    if (state.value().branch == name) return shared::common::Result<GitCommandResult>::failure(
        domain::errors::AppError::failure(domain::errors::ErrorCode::InvalidArgument, domain::errors::ErrorCategory::Git,
            QStringLiteral("Check out another branch before deleting this one."), QStringLiteral("Attempt to delete checked-out branch."), QStringLiteral("delete branch")));
    return mutate(directory, QStringLiteral("delete-branch"),
        {QStringLiteral("branch"), QStringLiteral("-d"), QStringLiteral("--"), name}, cancellation);
}
shared::common::Result<GitCommandResult> GitService::stashCreate(const QString& directory, const QString& message,
    const tasks::CancellationToken& cancellation) const {
    QStringList args{QStringLiteral("stash"), QStringLiteral("push")};
    if (!message.trimmed().isEmpty()) args << QStringLiteral("-m") << message.trimmed();
    return mutate(directory, QStringLiteral("stash-create"), std::move(args), cancellation);
}
shared::common::Result<QStringList> GitService::stashList(const QString& directory,
    const tasks::CancellationToken& cancellation) const {
    GitCommand command{QStringLiteral("stash-list"), {QStringLiteral("stash"), QStringLiteral("list"),
        QStringLiteral("--format=%gd%x00%gs%x00%H%x1e")}, directory};
    const auto result = m_runner.run(command, cancellation);
    if (result.exitCode != 0) return shared::common::Result<QStringList>::failure(commandError(result, command.operation));
    QStringList entries;
    for (const QByteArray& row : result.standardOutput.split(0x1e)) {
        if (row.trimmed().isEmpty()) continue;
        const auto fields = row.split('\0');
        if (fields.size() >= 3) entries.append(QStringLiteral("%1\t%2\t%3").arg(
            QString::fromUtf8(fields[0]), QString::fromUtf8(fields[1]), QString::fromLatin1(fields[2])));
    }
    return shared::common::Result<QStringList>::success(std::move(entries));
}
shared::common::Result<GitCommandResult> GitService::stashApply(const QString& directory, const QString& stash,
    bool pop, const tasks::CancellationToken& cancellation) const {
    if (!validStashSelector(stash)) return shared::common::Result<GitCommandResult>::failure(
        domain::errors::AppError::failure(domain::errors::ErrorCode::InvalidArgument, domain::errors::ErrorCategory::Git,
            QStringLiteral("Choose a valid stash entry."), QStringLiteral("Stash selector failed validation."), QStringLiteral("apply stash")));
    return mutate(directory, pop ? QStringLiteral("stash-pop") : QStringLiteral("stash-apply"),
        {QStringLiteral("stash"), pop ? QStringLiteral("pop") : QStringLiteral("apply"), QStringLiteral("--"), stash}, cancellation);
}
shared::common::Result<GitCommandResult> GitService::merge(const QString& directory, const QString& branch,
    const tasks::CancellationToken& cancellation) const {
    if (!validRevision(m_runner, directory, branch, cancellation)) return shared::common::Result<GitCommandResult>::failure(
        invalidGitInput(QStringLiteral("Choose a valid commit or branch to merge."), QStringLiteral("merge")));
    auto state = status(directory, cancellation);
    if (!state) return shared::common::Result<GitCommandResult>::failure(state.error());
    if (!state.value().files.isEmpty()) return shared::common::Result<GitCommandResult>::failure(
        domain::errors::AppError::failure(domain::errors::ErrorCode::InvalidArgument, domain::errors::ErrorCategory::Git,
            QStringLiteral("Commit, stage, or stash local changes before merging."), QStringLiteral("Merge preflight found local changes."), QStringLiteral("merge")));
    return mutate(directory, QStringLiteral("merge"),
        {QStringLiteral("merge"), QStringLiteral("--no-edit"), QStringLiteral("--"), branch}, cancellation);
}
shared::common::Result<GitCommandResult> GitService::abortMerge(const QString& directory,
    const tasks::CancellationToken& cancellation) const {
    GitCommand check{QStringLiteral("merge-state"), {QStringLiteral("rev-parse"), QStringLiteral("--verify"), QStringLiteral("-q"), QStringLiteral("MERGE_HEAD")}, directory};
    if (m_runner.run(check, cancellation).exitCode != 0) return shared::common::Result<GitCommandResult>::failure(
        domain::errors::AppError::failure(domain::errors::ErrorCode::InvalidArgument, domain::errors::ErrorCategory::Git,
            QStringLiteral("There is no merge in progress to abort."), QStringLiteral("MERGE_HEAD is absent."), QStringLiteral("abort merge")));
    return mutate(directory, QStringLiteral("merge-abort"), {QStringLiteral("merge"), QStringLiteral("--abort")}, cancellation);
}
}
