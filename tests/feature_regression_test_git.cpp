#include "feature_regression_test.h"

void FeatureRegressionTest::gitTypedMutationsRejectOptionInputsInDisposableRepository()
{
        QTemporaryDir root; QVERIFY(root.isValid());
        const QString git = QStandardPaths::findExecutable(QStringLiteral("git")); QVERIFY(!git.isEmpty());
        const QString repository = root.filePath(QStringLiteral("repo")); QVERIFY(QDir().mkpath(repository));
        auto run = [&](QStringList arguments) {
            QProcess process; process.setProgram(git); process.setArguments(arguments); process.setWorkingDirectory(repository);
            process.start(); if (!process.waitForStarted(3000) || !process.waitForFinished(10000)) return -1;
            return process.exitCode();
        };
        QCOMPARE(run({QStringLiteral("init")}), 0);
        QCOMPARE(run({QStringLiteral("symbolic-ref"), QStringLiteral("HEAD"), QStringLiteral("refs/heads/main")}), 0);
        QFile seed(root.filePath(QStringLiteral("repo/seed.txt")));
        QVERIFY(seed.open(QIODevice::WriteOnly)); seed.write("fixture\n"); seed.close();
        QCOMPARE(run({QStringLiteral("add"), QStringLiteral("--"), QStringLiteral("seed.txt")}), 0);
        QCOMPARE(run({QStringLiteral("-c"), QStringLiteral("user.name=Regression"), QStringLiteral("-c"),
                      QStringLiteral("user.email=regression@example.invalid"), QStringLiteral("commit"),
                      QStringLiteral("-m"), QStringLiteral("fixture")}), 0);
        QCOMPARE(run({QStringLiteral("branch"), QStringLiteral("victim")}), 0);
        application::git::GitService service{application::git::GitCommandRunner(git)};
        QVERIFY(!service.createBranch(repository, QStringLiteral("-D"), QStringLiteral("victim")));
        QVERIFY(!service.checkout(repository, QStringLiteral("-D")));
        QVERIFY(!service.renameBranch(repository, QStringLiteral("victim"), QStringLiteral("-D")));
        QVERIFY(!service.deleteBranch(repository, QStringLiteral("-D")));
        QVERIFY(!service.fetch(repository, QStringLiteral("-D")));
        QVERIFY(!service.pull(repository, QStringLiteral("-D"), QStringLiteral("victim"), QStringLiteral("merge")));
        QVERIFY(!service.preparePush(repository, QStringLiteral("-D"), QStringLiteral("victim"), false));
        QVERIFY(!service.merge(repository, QStringLiteral("-D")));
        QVERIFY(!service.stashApply(repository, QStringLiteral("-D"), false));
        QCOMPARE(run({QStringLiteral("show-ref"), QStringLiteral("--verify"), QStringLiteral("refs/heads/victim")}), 0);
        auto created = service.createBranch(repository, QStringLiteral("safe-name"), QStringLiteral("HEAD"));
        QVERIFY2(created, qPrintable(created ? QString{} : created.error().userMessage));
        QVERIFY(service.renameBranch(repository, QStringLiteral("safe-name"), QStringLiteral("renamed")));
        QVERIFY(service.checkout(repository, QStringLiteral("renamed")));
        QVERIFY(service.deleteBranch(repository, QStringLiteral("victim")));
    }

void FeatureRegressionTest::gitPushPreviewPinsFirstPublicationAndRejectsExpandedOrStalePlans()
{
        QTemporaryDir root; QVERIFY(root.isValid());
        const QString git = QStandardPaths::findExecutable(QStringLiteral("git")); QVERIFY(!git.isEmpty());
        const QString repository = root.filePath(QStringLiteral("repo"));
        const QString bare = root.filePath(QStringLiteral("remote.git"));
        const QString alternateBare = root.filePath(QStringLiteral("alternate.git"));
        QVERIFY(QDir().mkpath(repository));
        QVERIFY(QDir().mkpath(bare));
        QVERIFY(QDir().mkpath(alternateBare));
        const auto run = [git](const QString& directory, QStringList arguments) {
            QProcess process; process.setProgram(git); process.setArguments(std::move(arguments));
            process.setWorkingDirectory(directory); process.start();
            return process.waitForStarted(3000) && process.waitForFinished(10000) && process.exitCode() == 0;
        };
        QVERIFY(run(repository, {QStringLiteral("init"), QStringLiteral("--quiet"),
            QStringLiteral("--initial-branch=feature/local")}));
        QVERIFY(run(bare, {QStringLiteral("init"), QStringLiteral("--bare"), QStringLiteral("--quiet")}));
        QVERIFY(run(alternateBare, {QStringLiteral("init"), QStringLiteral("--bare"), QStringLiteral("--quiet")}));
        QFile seed(QDir(repository).filePath(QStringLiteral("seed.txt")));
        QVERIFY(seed.open(QIODevice::WriteOnly)); seed.write("fixture\n"); seed.close();
        QVERIFY(run(repository, {QStringLiteral("add"), QStringLiteral("--"), QStringLiteral("seed.txt")}));
        QVERIFY(run(repository, {QStringLiteral("-c"), QStringLiteral("user.name=Regression"),
            QStringLiteral("-c"), QStringLiteral("user.email=regression@example.invalid"),
            QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("first commit"), QStringLiteral("--quiet")}));
        application::git::GitService service{application::git::GitCommandRunner(git)};
        QVERIFY(!service.preparePush(repository, QStringLiteral("origin"), QStringLiteral("published/server"), true));
        QVERIFY(run(repository, {QStringLiteral("remote"), QStringLiteral("add"), QStringLiteral("origin"), bare}));

        QFile dirty(QDir(repository).filePath(QStringLiteral("seed.txt")));
        QVERIFY(dirty.open(QIODevice::Append)); dirty.write("uncommitted\n"); dirty.close();
        auto first = service.preparePush(repository, QStringLiteral("origin"), QStringLiteral("published/server"), true);
        QVERIFY2(first, qPrintable(first ? QString{} : first.error().userMessage));
        QCOMPARE(first.value().localBranch, QStringLiteral("feature/local"));
        QCOMPARE(first.value().targetBranch, QStringLiteral("published/server"));
        QVERIFY(first.value().sourceCommit.size() == 40 || first.value().sourceCommit.size() == 64);
        QVERIFY(first.value().upstreamChange);
        QCOMPARE(first.value().remoteState, QStringLiteral("notQueried"));
        QVERIFY(!first.value().outgoingCountAvailable);
        auto published = service.executePush(repository, first.value());
        QVERIFY2(published, qPrintable(published ? QString{} : published.error().userMessage));
        QVERIFY(published.value().outcome == application::git::GitPushOutcome::Published);
        QVERIFY(published.value().remotePublished);
        QVERIFY(published.value().trackingConfigured);
        QVERIFY(published.value().fetchAttempted);
        QVERIFY2(published.value().fetchSucceeded, qPrintable(published.value().fetchDiagnostic));
        QVERIFY(!published.value().fetchUrlDiffersFromPushUrl);
        QVERIFY(run(bare, {QStringLiteral("show-ref"), QStringLiteral("--verify"), QStringLiteral("--quiet"),
            QStringLiteral("refs/heads/published/server")}));
        auto status = service.status(repository);
        QVERIFY(status);
        QCOMPARE(status.value().ahead, 0);
        QVERIFY(!status.value().files.isEmpty()); // Dirty files remain outside the committed push.
        auto existingUpstream = service.preparePush(repository);
        QVERIFY(existingUpstream);
        QCOMPARE(existingUpstream.value().upstream, QStringLiteral("origin/published/server"));
        QCOMPARE(existingUpstream.value().remoteTrackingCommit, first.value().sourceCommit);

        QFile second(QDir(repository).filePath(QStringLiteral("second.txt")));
        QVERIFY(second.open(QIODevice::WriteOnly)); second.write("second\n"); second.close();
        QVERIFY(run(repository, {QStringLiteral("add"), QStringLiteral("--"), QStringLiteral("second.txt")}));
        QVERIFY(run(repository, {QStringLiteral("-c"), QStringLiteral("user.name=Regression"),
            QStringLiteral("-c"), QStringLiteral("user.email=regression@example.invalid"),
            QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("second commit"), QStringLiteral("--quiet")}));
        auto ahead = service.status(repository);
        QVERIFY(ahead);
        QCOMPARE(ahead.value().ahead, 1);
        auto nextPush = service.preparePush(repository);
        QVERIFY(nextPush);
        auto pushedAgain = service.executePush(repository, nextPush.value());
        QVERIFY(pushedAgain);
        QVERIFY(pushedAgain.value().remotePublished);
        QVERIFY2(pushedAgain.value().fetchSucceeded, qPrintable(pushedAgain.value().fetchDiagnostic));
        auto refreshed = service.status(repository);
        QVERIFY(refreshed);
        QCOMPARE(refreshed.value().ahead, 0);
        auto staleSource = service.preparePush(repository, QStringLiteral("origin"), QStringLiteral("other-name"), false);
        QVERIFY(staleSource);
        QFile third(QDir(repository).filePath(QStringLiteral("third.txt")));
        QVERIFY(third.open(QIODevice::WriteOnly)); third.write("third\n"); third.close();
        QVERIFY(run(repository, {QStringLiteral("add"), QStringLiteral("--"), QStringLiteral("third.txt")}));
        QVERIFY(run(repository, {QStringLiteral("-c"), QStringLiteral("user.name=Regression"),
            QStringLiteral("-c"), QStringLiteral("user.email=regression@example.invalid"),
            QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("third commit"), QStringLiteral("--quiet")}));
        auto rejectedStaleSource = service.executePush(repository, staleSource.value());
        QVERIFY(rejectedStaleSource);
        QVERIFY(rejectedStaleSource.value().outcome == application::git::GitPushOutcome::PreviewChanged);

        const QString hookPath = QDir(repository).filePath(QStringLiteral(".git/hooks/pre-push"));
        auto writeHook = [&hookPath](const QByteArray& contents) {
            QFile hook(hookPath);
            if (!hook.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
            hook.write(contents); hook.close();
            return hook.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        };
        QVERIFY(writeHook("#!/bin/sh\ngit config --local user.name hook-updated\nexit 0\n"));
        auto trackingPartial = service.preparePush(repository, QStringLiteral("origin"), QStringLiteral("tracking-failure"), true);
        QVERIFY(trackingPartial);
        auto partialResult = service.executePush(repository, trackingPartial.value());
        QVERIFY(partialResult);
        QVERIFY(partialResult.value().outcome == application::git::GitPushOutcome::PartialTrackingFailure);
        QVERIFY(partialResult.value().remotePublished);
        QVERIFY(!partialResult.value().fetchAttempted); // The hook changed approved configuration.
        QVERIFY(run(bare, {QStringLiteral("show-ref"), QStringLiteral("--verify"), QStringLiteral("--quiet"),
            QStringLiteral("refs/heads/tracking-failure")}));
        QVERIFY(writeHook("#!/bin/sh\nprintf 'pre-push hook rejected fixture\\n' >&2\nexit 1\n"));
        auto hookRejected = service.preparePush(repository, QStringLiteral("origin"), QStringLiteral("hook-failure"), false);
        QVERIFY(hookRejected);
        auto hookResult = service.executePush(repository, hookRejected.value());
        QVERIFY(hookResult);
        QVERIFY(hookResult.value().outcome == application::git::GitPushOutcome::HookRejected);
        QVERIFY(!hookResult.value().fetchAttempted);
        QVERIFY(QFile::remove(hookPath));

        auto changedDestination = service.preparePush(repository, QStringLiteral("origin"), QStringLiteral("other-name"), false);
        QVERIFY(changedDestination);
        QVERIFY(run(repository, {QStringLiteral("remote"), QStringLiteral("set-url"), QStringLiteral("--push"),
            QStringLiteral("origin"), alternateBare}));
        auto rejectedDestination = service.executePush(repository, changedDestination.value());
        QVERIFY(rejectedDestination);
        QVERIFY(rejectedDestination.value().outcome == application::git::GitPushOutcome::PreviewChanged);

        const QString rewriteKey = QStringLiteral("url.%1.insteadOf")
            .arg(QDir::fromNativeSeparators(alternateBare));
        QVERIFY(run(repository, {QStringLiteral("config"), QStringLiteral("--local"), QStringLiteral("--add"),
            rewriteKey, QStringLiteral("push-alias:")}));
        QVERIFY(run(repository, {QStringLiteral("remote"), QStringLiteral("set-url"), QStringLiteral("--push"),
            QStringLiteral("origin"), QStringLiteral("push-alias:")}));
        auto rewrittenDestination = service.preparePush(repository, QStringLiteral("origin"), QStringLiteral("other-name"), false);
        QVERIFY(rewrittenDestination);
        QCOMPARE(rewrittenDestination.value().pushUrlForExecution, QDir::fromNativeSeparators(alternateBare));
        QVERIFY(run(repository, {QStringLiteral("remote"), QStringLiteral("set-url"), QStringLiteral("--push"),
            QStringLiteral("origin"), bare}));
        QVERIFY(run(repository, {QStringLiteral("config"), QStringLiteral("--local"), QStringLiteral("--unset-all"),
            rewriteKey}));

        QVERIFY(run(repository, {QStringLiteral("remote"), QStringLiteral("set-url"), QStringLiteral("--push"),
            QStringLiteral("--add"), QStringLiteral("origin"), bare}));
        auto multipleDestinations = service.preparePush(repository, QStringLiteral("origin"), QStringLiteral("other-name"), false);
        QVERIFY(!multipleDestinations);
        QVERIFY(run(repository, {QStringLiteral("config"), QStringLiteral("--local"), QStringLiteral("--unset-all"),
            QStringLiteral("remote.origin.pushurl")}));
        QVERIFY(run(repository, {QStringLiteral("remote"), QStringLiteral("set-url"), QStringLiteral("--push"),
            QStringLiteral("origin"), bare}));
        QVERIFY(run(repository, {QStringLiteral("config"), QStringLiteral("--local"),
            QStringLiteral("remotes.origin"), QStringLiteral("origin another-remote")}));
        QVERIFY(!service.preparePush(repository, QStringLiteral("origin"), QStringLiteral("other-name"), false));
        QVERIFY(run(repository, {QStringLiteral("config"), QStringLiteral("--local"),
            QStringLiteral("--unset"), QStringLiteral("remotes.origin")}));
        QVERIFY(run(repository, {QStringLiteral("config"), QStringLiteral("--local"),
            QStringLiteral("remote.origin.mirror"), QStringLiteral("true")}));
        QVERIFY(!service.preparePush(repository, QStringLiteral("origin"), QStringLiteral("other-name"), false));
        QVERIFY(run(repository, {QStringLiteral("config"), QStringLiteral("--local"),
            QStringLiteral("--unset"), QStringLiteral("remote.origin.mirror")}));
        QVERIFY(run(repository, {QStringLiteral("config"), QStringLiteral("--local"),
            QStringLiteral("push.followTags"), QStringLiteral("true")}));
        QVERIFY(!service.preparePush(repository, QStringLiteral("origin"), QStringLiteral("other-name"), false));
        QVERIFY(run(repository, {QStringLiteral("config"), QStringLiteral("--local"),
            QStringLiteral("--unset"), QStringLiteral("push.followTags")}));
        QVERIFY(run(repository, {QStringLiteral("config"), QStringLiteral("--local"), QStringLiteral("--add"),
            QStringLiteral("remote.origin.push"), QStringLiteral("refs/heads/*:refs/heads/*")}));
        QVERIFY(!service.preparePush(repository, QStringLiteral("origin"), QStringLiteral("other-name"), false));
        QVERIFY(run(repository, {QStringLiteral("config"), QStringLiteral("--local"),
            QStringLiteral("--unset-all"), QStringLiteral("remote.origin.push")}));
        QVERIFY(run(repository, {QStringLiteral("config"), QStringLiteral("--local"),
            QStringLiteral("push.recurseSubmodules"), QStringLiteral("on-demand")}));
        QVERIFY(!service.preparePush(repository, QStringLiteral("origin"), QStringLiteral("other-name"), false));
        QVERIFY(run(repository, {QStringLiteral("config"), QStringLiteral("--local"),
            QStringLiteral("--unset"), QStringLiteral("push.recurseSubmodules")}));

        QVERIFY(run(repository, {QStringLiteral("checkout"), QStringLiteral("--detach"), QStringLiteral("HEAD")}));
        QVERIFY(!service.preparePush(repository, QStringLiteral("origin"), QStringLiteral("other-name"), false));
        const QString unborn = root.filePath(QStringLiteral("unborn"));
        QVERIFY(QDir().mkpath(unborn));
        QVERIFY(run(unborn, {QStringLiteral("init"), QStringLiteral("--quiet"), QStringLiteral("--initial-branch=empty" )}));
        QVERIFY(!service.preparePush(unborn, QStringLiteral("origin"), QStringLiteral("empty"), false));
    }

void FeatureRegressionTest::gitPushUsesApprovedDestinationBeforeCommitRefspec_data()
{
        QTest::addColumn<bool>("useFileUrl");
        QTest::addColumn<bool>("fetchFails");
        QTest::newRow("local path with spaces") << false << false;
        QTest::newRow("file URL with spaces") << true << false;
        QTest::newRow("unavailable fetch destination") << false << true;
    }

void FeatureRegressionTest::gitPushUsesApprovedDestinationBeforeCommitRefspec()
{
        QFETCH(bool, useFileUrl);
        QFETCH(bool, fetchFails);
        QTemporaryDir root; QVERIFY(root.isValid());
        const QString git = QStandardPaths::findExecutable(QStringLiteral("git")); QVERIFY(!git.isEmpty());
        const QString repository = root.filePath(QStringLiteral("working repository"));
        const QString fetchBare = root.filePath(QStringLiteral("fetch destination.git"));
        const QString pushBare = root.filePath(QStringLiteral("approved push destination.git"));
        QVERIFY(QDir().mkpath(repository));
        const auto run = [git](const QString& directory, QStringList arguments, QByteArray* output = nullptr) {
            QProcess process; process.setProgram(git); process.setArguments(std::move(arguments));
            process.setWorkingDirectory(directory); process.start();
            const bool success = process.waitForStarted(3000) && process.waitForFinished(10000)
                && process.exitCode() == 0;
            if (output) *output = process.readAllStandardOutput().trimmed();
            return success;
        };
        QVERIFY(run(repository, {QStringLiteral("init"), QStringLiteral("--quiet"),
            QStringLiteral("--initial-branch=feature/local")}));
        if (!fetchFails)
            QVERIFY(run(root.path(), {QStringLiteral("init"), QStringLiteral("--bare"), QStringLiteral("--quiet"), fetchBare}));
        QVERIFY(run(root.path(), {QStringLiteral("init"), QStringLiteral("--bare"), QStringLiteral("--quiet"), pushBare}));
        QVERIFY(run(repository, {QStringLiteral("-c"), QStringLiteral("user.name=Regression"),
            QStringLiteral("-c"), QStringLiteral("user.email=regression@example.invalid"),
            QStringLiteral("commit"), QStringLiteral("--allow-empty"), QStringLiteral("-m"),
            QStringLiteral("approved publication"), QStringLiteral("--quiet")}));
        // A distinct fetch URL catches fallback to the remote's fetch destination.
        QVERIFY(run(repository, {QStringLiteral("remote"), QStringLiteral("add"), QStringLiteral("reviewed"), fetchBare}));
        const QString pushUrl = useFileUrl ? QUrl::fromLocalFile(pushBare).toString(QUrl::FullyEncoded) : pushBare;
        QVERIFY(run(repository, {QStringLiteral("remote"), QStringLiteral("set-url"), QStringLiteral("--push"),
            QStringLiteral("reviewed"), pushUrl}));

        application::git::GitService service{application::git::GitCommandRunner(git)};
        auto preview = service.preparePush(repository, QStringLiteral("reviewed"), QStringLiteral("published/server"), true);
        QVERIFY2(preview, qPrintable(preview ? QString{} : preview.error().userMessage));
        QCOMPARE(preview.value().pushUrlForExecution, pushUrl);
        QCOMPARE(preview.value().effectiveFetchUrl, fetchBare);
        QVERIFY(preview.value().fetchUrlDiffersFromPushUrl);
        auto published = service.executePush(repository, preview.value());
        QVERIFY2(published, qPrintable(published ? QString{} : published.error().userMessage));
        QVERIFY2(published.value().outcome == application::git::GitPushOutcome::Published,
            qPrintable(published.value().message + QLatin1Char('\n') + published.value().diagnostic));
        QVERIFY(published.value().remotePublished);
        QVERIFY(published.value().trackingConfigured);
        QVERIFY(published.value().fetchAttempted);
        QCOMPARE(published.value().fetchSucceeded, !fetchFails);
        QVERIFY(published.value().fetchUrlDiffersFromPushUrl);
        QVERIFY(published.value().fetchMessage.contains(QStringLiteral("fetch and push URLs differ")));
        QVERIFY(!published.value().completionUncertain);
        if (fetchFails) {
            QVERIFY(published.value().fetchMessage.startsWith(QStringLiteral("Push succeeded; tracking refresh failed.")));
            QVERIFY(!published.value().fetchDiagnostic.isEmpty());
        }
        QByteArray remoteCommit;
        QVERIFY(run(pushBare, {QStringLiteral("rev-parse"), QStringLiteral("--verify"),
            QStringLiteral("refs/heads/published/server")}, &remoteCommit));
        QCOMPARE(QString::fromLatin1(remoteCommit), preview.value().sourceCommit);
        QVERIFY(!run(fetchBare, {QStringLiteral("show-ref"), QStringLiteral("--verify"), QStringLiteral("--quiet"),
            QStringLiteral("refs/heads/published/server")}));

        auto existingUpstream = service.preparePush(repository);
        QVERIFY(existingUpstream);
        QCOMPARE(existingUpstream.value().remote, QStringLiteral("reviewed"));
        QCOMPARE(existingUpstream.value().targetBranch, QStringLiteral("published/server"));
        auto repeated = service.executePush(repository, existingUpstream.value());
        QVERIFY(repeated);
        QVERIFY2(repeated.value().outcome == application::git::GitPushOutcome::AlreadyUpToDate,
            qPrintable(repeated.value().message + QLatin1Char('\n') + repeated.value().diagnostic));
        QVERIFY(repeated.value().fetchAttempted);
        QCOMPARE(repeated.value().fetchSucceeded, !fetchFails);
    }

void FeatureRegressionTest::gitPushPorcelainResultsClassifyFailuresAndRedactCredentials()
{
        application::git::GitPushPreview preview;
        preview.sourceCommit = QString(40, QLatin1Char('a'));
        preview.remote = QStringLiteral("origin");
        preview.targetBranch = QStringLiteral("release/name");
        auto classify = [&preview](QByteArray standardOutput, QByteArray standardError = {}, int exitCode = 1,
                                   bool timedOut = false, bool cancelled = false, bool processStarted = true) {
            application::git::GitCommandResult process;
            process.standardOutput = std::move(standardOutput);
            process.standardError = std::move(standardError);
            process.exitCode = exitCode;
            process.timedOut = timedOut;
            process.cancelled = cancelled;
            process.processStarted = processStarted;
            return application::git::GitService::classifyPushResult(preview, process);
        };
        QVERIFY(classify({}, "fatal: Authentication failed for 'https://user:super-secret-token@example.invalid/repo'\n")
            .outcome == application::git::GitPushOutcome::AuthenticationRequired);
        const auto authentication = classify({}, "fatal: Authentication failed for 'https://user:super-secret-token@example.invalid/repo'\n");
        QVERIFY(!authentication.diagnostic.contains(QStringLiteral("super-secret-token")));
        QVERIFY(classify("! refs/heads/topic:refs/heads/release/name [rejected] (non-fast-forward)\n")
            .outcome == application::git::GitPushOutcome::NonFastForward);
        QVERIFY(classify("! refs/heads/topic:refs/heads/release/name [remote rejected] (pre-receive hook declined)\n")
            .outcome == application::git::GitPushOutcome::HookRejected);
        QVERIFY(classify("! refs/heads/topic:refs/heads/release/name [remote rejected] (protected branch)\n")
            .outcome == application::git::GitPushOutcome::RemoteRejected);
        QVERIFY(classify("= refs/heads/topic:refs/heads/release/name [up to date]\n", {}, 0)
            .outcome == application::git::GitPushOutcome::AlreadyUpToDate);
        const auto timedOut = classify({}, {}, -1, true, false, true);
        QVERIFY(timedOut.outcome == application::git::GitPushOutcome::TimedOut);
        QVERIFY(timedOut.completionUncertain);
        const auto cancelledAfterStart = classify({}, {}, -1, false, true, true);
        QVERIFY(cancelledAfterStart.outcome == application::git::GitPushOutcome::Cancelled);
        QVERIFY(cancelledAfterStart.completionUncertain);
        const auto cancelledBeforeStart = classify({}, {}, -1, false, true, false);
        QVERIFY(cancelledBeforeStart.outcome == application::git::GitPushOutcome::Cancelled);
        QVERIFY(!cancelledBeforeStart.completionUncertain);
    }

void FeatureRegressionTest::gitPushCancellationAfterRemoteUpdateIsReconciled()
{
        QTemporaryDir root; QVERIFY(root.isValid());
        const QString git = QStandardPaths::findExecutable(QStringLiteral("git")); QVERIFY(!git.isEmpty());
        const QString repository = root.filePath(QStringLiteral("repo"));
        const QString bare = root.filePath(QStringLiteral("remote.git"));
        QVERIFY(QDir().mkpath(repository));
        QVERIFY(QDir().mkpath(bare));
        const auto run = [git](const QString& directory, QStringList arguments) {
            QProcess process; process.setProgram(git); process.setArguments(std::move(arguments));
            process.setWorkingDirectory(directory); process.start();
            return process.waitForStarted(3000) && process.waitForFinished(10000) && process.exitCode() == 0;
        };
        QVERIFY(run(repository, {QStringLiteral("init"), QStringLiteral("--quiet"),
            QStringLiteral("--initial-branch=feature/cancel-test")}));
        QVERIFY(run(bare, {QStringLiteral("init"), QStringLiteral("--bare"), QStringLiteral("--quiet")}));
        QFile seed(QDir(repository).filePath(QStringLiteral("seed.txt")));
        QVERIFY(seed.open(QIODevice::WriteOnly)); seed.write("seed\n"); seed.close();
        QVERIFY(run(repository, {QStringLiteral("add"), QStringLiteral("--"), QStringLiteral("seed.txt")}));
        QVERIFY(run(repository, {QStringLiteral("-c"), QStringLiteral("user.name=Regression"),
            QStringLiteral("-c"), QStringLiteral("user.email=regression@example.invalid"),
            QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("cancel test commit"), QStringLiteral("--quiet")}));
        QVERIFY(run(repository, {QStringLiteral("remote"), QStringLiteral("add"), QStringLiteral("origin"), bare}));

        const QString hookPath = QDir(bare).filePath(QStringLiteral("hooks/post-receive"));
        QFile hook(hookPath);
        QVERIFY(hook.open(QIODevice::WriteOnly | QIODevice::Truncate));
        hook.write("#!/bin/sh\ntouch \"$(dirname \"$0\")/received\"\nsleep 3\n");
        hook.close();
        QVERIFY(hook.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));

        application::git::GitService service{application::git::GitCommandRunner(git)};
        auto preview = service.preparePush(repository, QStringLiteral("origin"), QStringLiteral("cancelled/publication"), false);
        QVERIFY2(preview, qPrintable(preview ? QString{} : preview.error().userMessage));
        const QString received = QDir(bare).filePath(QStringLiteral("hooks/received"));
        application::tasks::CancellationSource cancellation;
        std::thread cancelAfterReceive([&] {
            QElapsedTimer timer; timer.start();
            while (!QFileInfo::exists(received) && timer.elapsed() < 10000)
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            if (QFileInfo::exists(received)) cancellation.requestCancellation();
        });
        auto result = service.executePush(repository, preview.value(), cancellation.token());
        cancelAfterReceive.join();
        QVERIFY(cancellation.isCancellationRequested());
        QVERIFY2(result, qPrintable(result ? QString{} : result.error().userMessage));
        QCOMPARE(result.value().outcome, application::git::GitPushOutcome::Published);
        QVERIFY(result.value().remotePublished);
        QVERIFY(!result.value().completionUncertain);
        QVERIFY(!result.value().fetchAttempted); // Cancellation must not start another network operation.
        QVERIFY(run(bare, {QStringLiteral("show-ref"), QStringLiteral("--verify"), QStringLiteral("--quiet"),
            QStringLiteral("refs/heads/cancelled/publication")}));
    }

void FeatureRegressionTest::gitPushSerializesAgainstOtherRepositoryMutations()
{
        QTemporaryDir root; QVERIFY(root.isValid());
        const QString git = QStandardPaths::findExecutable(QStringLiteral("git")); QVERIFY(!git.isEmpty());
        const QString repository = root.filePath(QStringLiteral("repo"));
        const QString bare = root.filePath(QStringLiteral("remote.git"));
        QVERIFY(QDir().mkpath(repository));
        QVERIFY(QDir().mkpath(bare));
        const auto run = [git](const QString& directory, QStringList arguments) {
            QProcess process; process.setProgram(git); process.setArguments(std::move(arguments));
            process.setWorkingDirectory(directory); process.start();
            return process.waitForStarted(3000) && process.waitForFinished(10000) && process.exitCode() == 0;
        };
        QVERIFY(run(repository, {QStringLiteral("init"), QStringLiteral("--quiet"),
            QStringLiteral("--initial-branch=feature/serialized")}));
        QVERIFY(run(bare, {QStringLiteral("init"), QStringLiteral("--bare"), QStringLiteral("--quiet")}));
        QFile seed(QDir(repository).filePath(QStringLiteral("seed.txt")));
        QVERIFY(seed.open(QIODevice::WriteOnly)); seed.write("seed\n"); seed.close();
        QVERIFY(run(repository, {QStringLiteral("add"), QStringLiteral("--"), QStringLiteral("seed.txt")}));
        QVERIFY(run(repository, {QStringLiteral("-c"), QStringLiteral("user.name=Regression"),
            QStringLiteral("-c"), QStringLiteral("user.email=regression@example.invalid"),
            QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("serialized mutation commit"), QStringLiteral("--quiet")}));
        QVERIFY(run(repository, {QStringLiteral("remote"), QStringLiteral("add"), QStringLiteral("origin"), bare}));
        QFile pending(QDir(repository).filePath(QStringLiteral("pending.txt")));
        QVERIFY(pending.open(QIODevice::WriteOnly)); pending.write("pending\n"); pending.close();

        const QString hooks = QDir(repository).filePath(QStringLiteral(".git/hooks"));
        const QString hookPath = QDir(hooks).filePath(QStringLiteral("pre-push"));
        QFile hook(hookPath);
        QVERIFY(hook.open(QIODevice::WriteOnly | QIODevice::Truncate));
        hook.write("#!/bin/sh\nhook_dir=$(dirname \"$0\")\ntouch \"$hook_dir/push-started\"\ni=0\nwhile [ ! -f \"$hook_dir/release-push\" ] && [ $i -lt 300 ]; do sleep 0.02; i=$((i+1)); done\n");
        hook.close();
        QVERIFY(hook.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));

        application::git::GitService service{application::git::GitCommandRunner(git)};
        auto preview = service.preparePush(repository, QStringLiteral("origin"), QStringLiteral("serialized"), false);
        QVERIFY(preview);
        auto pushing = std::async(std::launch::async, [&] { return service.executePush(repository, preview.value()); });
        const QString started = QDir(hooks).filePath(QStringLiteral("push-started"));
        QElapsedTimer timer; timer.start();
        while (!QFileInfo::exists(started) && timer.elapsed() < 8000)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        QVERIFY(QFileInfo::exists(started));
        auto staging = std::async(std::launch::async, [&] { return service.stage(repository, {QStringLiteral("pending.txt")}); });
        QVERIFY(staging.wait_for(std::chrono::milliseconds(150)) == std::future_status::timeout);
        QFile release(QDir(hooks).filePath(QStringLiteral("release-push")));
        QVERIFY(release.open(QIODevice::WriteOnly)); release.write("go\n"); release.close();
        const auto pushed = pushing.get();
        const auto staged = staging.get();
        QVERIFY(pushed);
        QCOMPARE(pushed.value().outcome, application::git::GitPushOutcome::Published);
        QVERIFY(staged);
    }

