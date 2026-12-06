#include "assistant_tool_runtime_test.h"

void AssistantToolRuntimeTest::selectedMutations_data()
{
        QTest::addColumn<QString>("tool"); QTest::addColumn<QString>("version"); QTest::addColumn<QString>("scenario");
        for (const auto& version : {"0.160.1", "0.162.0-alpha.17.2"})
            for (const auto& tool : {"devhub_notes_edit", "devhub_services_start", "devhub_services_stop", "devhub_services_restart", "devhub_project_open"})
                for (const auto& scenario : {"allow", "deny", "expiry", "lock", "stop", "crash", "context"})
                    QTest::newRow(qPrintable(QString::fromLatin1(version) + '-' + tool + '-' + scenario)) << QString::fromLatin1(tool) << QString::fromLatin1(version) << QString::fromLatin1(scenario);
    }

void AssistantToolRuntimeTest::selectedMutations()
{
        QFETCH(QString, tool); QFETCH(QString, version); QFETCH(QString, scenario);
        MutationFixture f(version); QVERIFY(f.ready());
        if (tool == "devhub_services_stop" || tool == "devhub_services_restart") {
            QVERIFY(f.services.start(f.serviceRepo.rows.first(), f.h.scratch.path()));
            f.launcher.processes.last()->running();
        }
        const int initialLaunches = f.launcher.launches, initialSaves = f.serviceRepo.saves;
        const auto args = f.arguments(tool); f.call(tool, args); f.call(tool, args, "alias");
        QCOMPARE(f.runtime.approvals().pending().size(), 1); QVERIFY(f.response().isEmpty());
        QCOMPARE(f.notes.saves, 0); QCOMPARE(f.launcher.launches, initialLaunches); QCOMPARE(f.workspaceRepo.opened, 0);
        const auto id = f.runtime.approvals().pending().first().id;
        if (scenario == "expiry") f.runtime.approvals().expireNow(100000);
        else if (scenario == "lock") f.h.controller.setSessionAllowed(false);
        else if (scenario == "stop") f.h.controller.stopTurn();
        else if (scenario == "crash") emit f.h.transport.stopped(1, true, f.h.transport.generation);
        else if (scenario == "context") f.context.clear();
        else QVERIFY(f.runtime.approvals().decide(id, scenario == "allow"));
        QCOMPARE(f.runtime.approvals().pending().size(), 0);
        QVERIFY(!f.runtime.approvals().decide(id, true));
        if (scenario == "allow" && tool.startsWith("devhub_services_")) {
            QVERIFY(f.response().isEmpty()); // Admission must not look like completion.
            if (tool == "devhub_services_start") { QCOMPARE(f.launcher.launches, initialLaunches + 1); f.launcher.processes.last()->running(); }
            else if (tool == "devhub_services_stop") { QCOMPARE(f.launcher.processes.first()->stops, 1); f.launcher.processes.first()->exited(); }
            else {
                auto old = f.launcher.processes.first(); QCOMPARE(old->stops, 1); old->exited();
                QCOMPARE(f.launcher.launches, initialLaunches + 1); QVERIFY(f.response().isEmpty());
                f.launcher.processes.last()->running(456);
            }
        }
        if (scenario != "crash") {
            QTRY_VERIFY(!f.response().isEmpty()); QCOMPARE(f.response("alias"), f.response());
            QCOMPARE(f.response().value("success").toBool(), scenario == "allow");
            if ((scenario == "allow" && tool != "devhub_project_open") || scenario == "deny" || scenario == "expiry") {
                f.call(tool, args, "after"); QCOMPARE(f.response("after"), f.response());
            }
        }
        QCOMPARE(f.notes.saves, scenario == "allow" && tool == "devhub_notes_edit" ? 1 : 0);
        QCOMPARE(f.editRequests, f.notes.saves);
        QCOMPARE(f.workspaceRepo.opened, scenario == "allow" && tool == "devhub_project_open" ? 1 : 0);
        QCOMPARE(f.transitionRequests, f.workspaceRepo.opened);
        QCOMPARE(f.serviceRepo.saves - initialSaves, scenario == "allow" && (tool == "devhub_services_start" || tool == "devhub_services_restart") ? 1 : 0);
        QCOMPARE(f.launcher.launches - initialLaunches, scenario == "allow" && (tool == "devhub_services_start" || tool == "devhub_services_restart") ? 1 : 0);
        // Count required admission/revalidation reads as well as effects. Aliases
        // cause no additional reads or writes, including after completion.
        QCOMPARE(f.notes.listCalls, tool == "devhub_notes_edit" ? (scenario == "allow" ? 2 : 1) : 0);
        QCOMPARE(f.serviceRepo.listCalls, tool.startsWith("devhub_services_")
            ? (scenario == "allow" ? (tool == "devhub_services_restart" ? 3 : 2) : 1) : 0);
        QCOMPARE(f.workspaceRepo.listCalls, tool == "devhub_project_open" ? (scenario == "allow" ? 4 : 1) : 0);
        for (const auto& message : f.h.controller.messages()) QVERIFY(!message.source.contains("PROPOSED_PRIVATE_CONTENT"));
    }

void AssistantToolRuntimeTest::assistantGitPushBindsApprovalToPreparedStateAndConsumesItOnce()
{
        MutationFixture f(QStringLiteral("0.162.0-alpha.17.2"));
        const QString git = QStandardPaths::findExecutable(QStringLiteral("git")); QVERIFY(!git.isEmpty());
        QTemporaryDir remoteRoot; QVERIFY(remoteRoot.isValid());
        const QString bare = QDir(remoteRoot.path()).filePath(QStringLiteral("remote.git"));
        QVERIFY(QDir().mkpath(bare));
        const QString repository = f.h.scratch.path();
        const auto run = [git](const QString& directory, QStringList arguments) {
            QProcess process; process.setProgram(git); process.setArguments(std::move(arguments));
            process.setWorkingDirectory(directory); process.start();
            return process.waitForStarted(3000) && process.waitForFinished(10000) && process.exitCode() == 0;
        };
        QVERIFY(run(repository, {QStringLiteral("init"), QStringLiteral("--quiet")}));
        QVERIFY(run(repository, {QStringLiteral("-c"), QStringLiteral("user.name=Assistant Test"),
            QStringLiteral("-c"), QStringLiteral("user.email=assistant@example.invalid"),
            QStringLiteral("commit"), QStringLiteral("--allow-empty"), QStringLiteral("-m"),
            QStringLiteral("assistant push fixture"), QStringLiteral("--quiet")}));
        QVERIFY(run(bare, {QStringLiteral("init"), QStringLiteral("--bare"), QStringLiteral("--quiet")}));
        QVERIFY(run(repository, {QStringLiteral("remote"), QStringLiteral("add"), QStringLiteral("origin"), bare}));
        QVERIFY(f.ready());
        const QJsonObject previewArgs{{QStringLiteral("remote"), QStringLiteral("origin")},
            {QStringLiteral("targetBranch"), QStringLiteral("assistant-release")},
            {QStringLiteral("establishUpstream"), true}};
        f.call(QStringLiteral("devhub_git_push_preview"), previewArgs, QStringLiteral("preview"), QStringLiteral("preview-call"));
        QTRY_VERIFY_WITH_TIMEOUT(!f.response(QStringLiteral("preview")).isEmpty(), 10000);
        const auto preview = f.response(QStringLiteral("preview"));
        QVERIFY(preview.value(QStringLiteral("success")).toBool());
        const auto previewData = preview.value(QStringLiteral("data")).toObject();
        const QString operationId = previewData.value(QStringLiteral("preparedOperationId")).toString();
        QVERIFY(!operationId.isEmpty());
        QCOMPARE(previewData.value(QStringLiteral("remoteContacted")).toBool(), false);
        QVERIFY(!previewData.contains(QStringLiteral("pushUrlForExecution")));
        QVERIFY(!previewData.contains(QStringLiteral("fetchUrlForValidation")));
        QVERIFY(previewData.value(QStringLiteral("fetchAfterPush")).toBool());
        QCOMPARE(previewData.value(QStringLiteral("effectiveFetchUrl")).toString(), bare);
        QVERIFY(!previewData.value(QStringLiteral("fetchUrlDiffersFromPushUrl")).toBool());

        const QJsonObject pushArgs{{QStringLiteral("preparedOperationId"), operationId}};
        f.call(QStringLiteral("devhub_git_push"), pushArgs, QStringLiteral("push"), QStringLiteral("push-call"));
        f.call(QStringLiteral("devhub_git_push"), pushArgs, QStringLiteral("push-alias"), QStringLiteral("push-call"));
        QTRY_COMPARE_WITH_TIMEOUT(f.runtime.approvals().pending().size(), 1, 5000);
        const auto approval = f.runtime.approvals().pending().first();
        QVERIFY(approval.preview.contains(previewData.value(QStringLiteral("sourceCommit")).toString()));
        QVERIFY(approval.preview.contains(QStringLiteral("origin/assistant-release")));
        QVERIFY(approval.preview.contains(QStringLiteral("fetch origin")));
        QVERIFY(f.response(QStringLiteral("push")).isEmpty());
        QVERIFY(f.runtime.approvals().decide(approval.id, true));
        QTRY_VERIFY_WITH_TIMEOUT(!f.response(QStringLiteral("push")).isEmpty(), 15000);
        QVERIFY(f.response(QStringLiteral("push")).value(QStringLiteral("success")).toBool());
        const auto pushData = f.response(QStringLiteral("push")).value(QStringLiteral("data")).toObject();
        QVERIFY(pushData.value(QStringLiteral("fetchAttempted")).toBool());
        QVERIFY(pushData.value(QStringLiteral("fetchSucceeded")).toBool());
        QCOMPARE(f.response(QStringLiteral("push-alias")), f.response(QStringLiteral("push")));
        QVERIFY(run(bare, {QStringLiteral("show-ref"), QStringLiteral("--verify"), QStringLiteral("--quiet"),
            QStringLiteral("refs/heads/assistant-release")}));
        f.call(QStringLiteral("devhub_git_push"), pushArgs, QStringLiteral("replay"), QStringLiteral("new-push-call"));
        QVERIFY(!f.response(QStringLiteral("replay")).value(QStringLiteral("success")).toBool());
        QCOMPARE(f.runtime.approvals().pending().size(), 0);

        auto expiryArgs = previewArgs;
        expiryArgs.insert(QStringLiteral("targetBranch"), QStringLiteral("expired-approval"));
        f.call(QStringLiteral("devhub_git_push_preview"), expiryArgs, QStringLiteral("expiry-preview"), QStringLiteral("expiry-preview-call"));
        QTRY_VERIFY_WITH_TIMEOUT(!f.response(QStringLiteral("expiry-preview")).isEmpty(), 10000);
        const QString expiryOperationId = f.response(QStringLiteral("expiry-preview")).value(QStringLiteral("data"))
            .toObject().value(QStringLiteral("preparedOperationId")).toString();
        f.call(QStringLiteral("devhub_git_push"), {{QStringLiteral("preparedOperationId"), expiryOperationId}},
            QStringLiteral("expired-push"), QStringLiteral("expired-push-call"));
        QTRY_COMPARE_WITH_TIMEOUT(f.runtime.approvals().pending().size(), 1, 5000);
        f.runtime.approvals().expireNow(100000);
        QTRY_VERIFY_WITH_TIMEOUT(!f.response(QStringLiteral("expired-push")).isEmpty(), 5000);
        QVERIFY(!f.response(QStringLiteral("expired-push")).value(QStringLiteral("success")).toBool());
        QVERIFY(!run(bare, {QStringLiteral("show-ref"), QStringLiteral("--verify"), QStringLiteral("--quiet"),
            QStringLiteral("refs/heads/expired-approval")}));

        auto staleArgs = previewArgs;
        staleArgs.insert(QStringLiteral("targetBranch"), QStringLiteral("stale-preview"));
        f.call(QStringLiteral("devhub_git_push_preview"), staleArgs, QStringLiteral("stale-preview"), QStringLiteral("stale-preview-call"));
        QTRY_VERIFY_WITH_TIMEOUT(!f.response(QStringLiteral("stale-preview")).isEmpty(), 10000);
        const QString staleOperationId = f.response(QStringLiteral("stale-preview")).value(QStringLiteral("data"))
            .toObject().value(QStringLiteral("preparedOperationId")).toString();
        QVERIFY(run(repository, {QStringLiteral("-c"), QStringLiteral("user.name=Assistant Test"),
            QStringLiteral("-c"), QStringLiteral("user.email=assistant@example.invalid"),
            QStringLiteral("commit"), QStringLiteral("--allow-empty"), QStringLiteral("-m"),
            QStringLiteral("changed after preview"), QStringLiteral("--quiet")}));
        f.call(QStringLiteral("devhub_git_push"), {{QStringLiteral("preparedOperationId"), staleOperationId}},
            QStringLiteral("stale-push"), QStringLiteral("stale-push-call"));
        QTRY_COMPARE_WITH_TIMEOUT(f.runtime.approvals().pending().size(), 1, 5000);
        QVERIFY(f.runtime.approvals().decide(f.runtime.approvals().pending().first().id, true));
        QTRY_VERIFY_WITH_TIMEOUT(!f.response(QStringLiteral("stale-push")).isEmpty(), 15000);
        QVERIFY(!f.response(QStringLiteral("stale-push")).value(QStringLiteral("success")).toBool());
        QCOMPARE(f.response(QStringLiteral("stale-push")).value(QStringLiteral("errorCode")).toString(),
            QStringLiteral("previewChanged"));
        QVERIFY(!run(bare, {QStringLiteral("show-ref"), QStringLiteral("--verify"), QStringLiteral("--quiet"),
            QStringLiteral("refs/heads/stale-preview")}));

        auto revokedArgs = previewArgs;
        revokedArgs.insert(QStringLiteral("targetBranch"), QStringLiteral("revoked-scope"));
        f.call(QStringLiteral("devhub_git_push_preview"), revokedArgs, QStringLiteral("revoked-preview"), QStringLiteral("revoked-preview-call"));
        QTRY_VERIFY_WITH_TIMEOUT(!f.response(QStringLiteral("revoked-preview")).isEmpty(), 10000);
        const QString revokedOperationId = f.response(QStringLiteral("revoked-preview")).value(QStringLiteral("data"))
            .toObject().value(QStringLiteral("preparedOperationId")).toString();
        f.call(QStringLiteral("devhub_git_push"), {{QStringLiteral("preparedOperationId"), revokedOperationId}},
            QStringLiteral("revoked-push"), QStringLiteral("revoked-push-call"));
        QTRY_COMPARE_WITH_TIMEOUT(f.runtime.approvals().pending().size(), 1, 5000);
        f.h.controller.setSessionAllowed(false);
        QTRY_VERIFY_WITH_TIMEOUT(!f.response(QStringLiteral("revoked-push")).isEmpty(), 5000);
        QVERIFY(!f.response(QStringLiteral("revoked-push")).value(QStringLiteral("success")).toBool());
        const auto revokedResult = f.response(QStringLiteral("revoked-push")).value(QStringLiteral("data")).toObject();
        QCOMPARE(revokedResult.value(QStringLiteral("outcome")).toString(), QStringLiteral("cancelled"));
        QCOMPARE(revokedResult.value(QStringLiteral("completionUncertain")).toBool(), false);
        QCOMPARE(f.runtime.approvals().pending().size(), 0);
        QVERIFY(!run(bare, {QStringLiteral("show-ref"), QStringLiteral("--verify"), QStringLiteral("--quiet"),
            QStringLiteral("refs/heads/revoked-scope")}));
    }

void AssistantToolRuntimeTest::revalidateMutations_data()
{
        QTest::addColumn<QString>("scenario");
        for (const auto& s : {"dirty", "note-hash", "external-note", "service-definition", "service-pid", "transition-denied", "workspace-path", "delayed-start-failure", "restart-crash", "restart-definition", "restart-other-action", "start-stop", "cancel-auto-restart", "unknown-effect", "invalid-content"}) QTest::newRow(s) << QString::fromLatin1(s);
    }

void AssistantToolRuntimeTest::revalidateMutations()
{
        QFETCH(QString, scenario); MutationFixture f("0.162.0-alpha.17.2"); QVERIFY(f.ready());
        QString tool = "devhub_notes_edit";
        if (scenario.startsWith("service-") || scenario == "delayed-start-failure" || scenario == "start-stop" || scenario == "cancel-auto-restart") tool = "devhub_services_start";
        if (scenario == "service-pid" || scenario.startsWith("restart-")) {
            tool = "devhub_services_restart"; QVERIFY(f.services.start(f.serviceRepo.rows.first(), f.h.scratch.path())); f.launcher.processes.last()->running();
        }
        if (scenario.startsWith("workspace-") || scenario == "transition-denied") tool = "devhub_project_open";
        if (scenario == "unknown-effect") tool = "devhub_files_delete";
        if (scenario == "cancel-auto-restart") f.serviceRepo.rows.first().restartPolicy = domain::services::RestartPolicy::Always;
        auto args = f.arguments(tool); if (scenario == "invalid-content") args.insert("command", "FORBIDDEN");
        const int initialLaunches = f.launcher.launches;
        f.call(tool, args);
        if (scenario == "unknown-effect" || scenario == "invalid-content") { QCOMPARE(f.runtime.approvals().pending().size(), 0); QVERIFY(!f.response().value("success").toBool()); return; }
        QCOMPARE(f.runtime.approvals().pending().size(), 1);
        const auto id = f.runtime.approvals().pending().first().id;
        if (scenario == "dirty") f.dirty = true;
        if (scenario == "note-hash") f.notes.nodes.first().contentHash = QString(64, 'b');
        if (scenario == "external-note") f.notes.content = "Changed externally";
        if (scenario == "service-definition") f.serviceRepo.rows.first().arguments.append("changed");
        if (scenario == "service-pid") { auto p = f.launcher.processes.last(); p->exited(); QVERIFY(f.services.start(f.serviceRepo.rows.first(), f.h.scratch.path())); f.launcher.processes.last()->running(999); }
        if (scenario == "transition-denied") f.transitionAllowed = false;
        if (scenario == "workspace-path") f.workspaceRepo.rows.removeLast();
        QVERIFY(f.runtime.approvals().decide(id, true));
        if (scenario == "delayed-start-failure") { QVERIFY(f.response().isEmpty()); f.launcher.processes.last()->failed(); }
        if (scenario == "restart-crash") {
            QVERIFY(f.response().isEmpty()); emit f.h.transport.stopped(1, true, f.h.transport.generation); auto old = f.launcher.processes.first(); old->exited();
            QCOMPARE(f.launcher.launches, initialLaunches); QVERIFY(f.response().isEmpty()); return;
        }
        if (scenario == "start-stop") { QVERIFY(f.response().isEmpty()); f.h.controller.stopTurn(); f.launcher.processes.last()->running(); }
        if (scenario == "restart-definition") {
            QVERIFY(f.response().isEmpty()); f.serviceRepo.rows.first().arguments.append("changed-after-stop");
            f.launcher.processes.first()->exited(); QCOMPARE(f.launcher.launches, initialLaunches);
            QCOMPARE(f.response().value("data").toObject().value("outcome").toString(), QString("stopped_without_restart"));
        }
        if (scenario == "restart-other-action") {
            // An external state observer starts a different action after the old
            // process stops. It must not complete this Assistant's restart ticket.
            const auto connection = connect(&f.services, &services::ServiceCoordinator::stateChanged, &f.services,
                [&](const QString&, const services::ServiceRuntimeState& state) {
                    if (state.lifecycle == services::ServiceLifecycleState::Stopped) {
                        const auto started = f.services.start(f.serviceRepo.rows.first(), f.h.scratch.path()); QVERIFY(started);
                        f.launcher.processes.last()->running(999);
                    }
                });
            f.launcher.processes.first()->exited(); disconnect(connection);
        }
        if (scenario == "cancel-auto-restart") {
            QVERIFY(f.response().isEmpty()); f.h.controller.stopTurn(); f.launcher.processes.last()->failed();
            bool restartWindowElapsed = false; QTimer::singleShot(1200, &f.h.controller, [&] { restartWindowElapsed = true; });
            QTRY_VERIFY_WITH_TIMEOUT(restartWindowElapsed, 2000); QCOMPARE(f.launcher.launches, 1);
        }
        QTRY_VERIFY(!f.response().isEmpty()); QVERIFY(!f.response().value("success").toBool());
        if (scenario == "start-stop") QCOMPARE(f.response().value("data").toObject().value("outcome").toString(), QString("uncertain"));
        if (scenario == "external-note") QCOMPARE(f.notes.content, QString("Changed externally"));
        else QCOMPARE(f.notes.saves, 0);
        QCOMPARE(f.workspaceRepo.opened, 0);
    }

