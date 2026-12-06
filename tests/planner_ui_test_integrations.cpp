#include "planner_ui_test.h"

void PlannerUiTest::workspaceSwitchSettingsAndSessionBoundary()
{
        QVariantMap draft{{QStringLiteral("title"), QStringLiteral("Alpha only")}};
        QVERIFY(m_controller->saveTask(draft));
        m_controller->setView(QStringLiteral("calendar"));
        m_controller->setCollapsed(true);
        QCOMPARE(m_controller->view(), QStringLiteral("calendar"));
        QVERIFY(m_controller->collapsed());
        m_context->activate(makeWorkspace(m_workspaceB, QStringLiteral("Beta")));
        QCOMPARE(m_controller->workspaceId(), m_workspaceB);
        QCOMPARE(m_controller->workspaceName(), QStringLiteral("Beta"));
        QCOMPARE(m_controller->totalCount(), 0);
        QVERIFY(!m_controller->collapsed());
        QCOMPARE(m_controller->view(), QStringLiteral("board"));
        QVERIFY(m_controller->saveTask({{QStringLiteral("title"), QStringLiteral("Beta only")}}));
        QCOMPARE(m_controller->totalCount(), 1);
        m_context->activate(makeWorkspace(m_workspaceA, QStringLiteral("Alpha")));
        QCOMPARE(m_controller->totalCount(), 1);
        QCOMPARE(m_controller->taskDetails(m_controller->tasks()->index(0,0).data(presentation::overview::planner::PlannerTaskModel::IdRole).toString()).value(QStringLiteral("title")).toString(), QStringLiteral("Alpha only"));
        QCOMPARE(m_controller->view(), QStringLiteral("calendar"));
        QVERIFY(m_controller->collapsed());
        m_controller->setSessionAllowed(false);
        QCOMPARE(m_controller->totalCount(), 0);
        QVERIFY(!m_controller->hasWorkspace());
        m_controller->setSessionAllowed(true);
        QCOMPARE(m_controller->totalCount(), 1);
    }

void PlannerUiTest::deletedBranchAssociationIsVisibleAndSafeToRetain()
{
        domain::planner::PlannerTask draft;
        draft.title = QStringLiteral("Task on removed branch");
        draft.gitBranch = QStringLiteral("feature/deleted-branch");
        const auto created = m_service->createTask(m_workspaceA, draft);
        QVERIFY(created);
        m_controller->refresh();
        const auto detail = m_controller->taskDetails(created.value().id);
        QCOMPARE(detail.value(QStringLiteral("gitBranch")).toString(), QStringLiteral("feature/deleted-branch"));
        QVERIFY(!detail.value(QStringLiteral("gitBranchExists")).toBool());
        const auto options = m_controller->branchOptionsForTask(created.value().id);
        bool foundMissing = false;
        for (const auto& value : options) {
            const auto option = value.toMap();
            if (option.value(QStringLiteral("name")).toString() == QStringLiteral("feature/deleted-branch")) {
                foundMissing = true;
                QVERIFY(!option.value(QStringLiteral("exists")).toBool());
                QVERIFY(option.value(QStringLiteral("displayName")).toString().contains(QStringLiteral("missing")));
            }
        }
        QVERIFY(foundMissing);
        auto edited = detail;
        edited.insert(QStringLiteral("notes"), QStringLiteral("Keep metadata after branch deletion"));
        QVERIFY2(m_controller->saveTask(edited), qPrintable(m_controller->error()));
        QCOMPARE(m_controller->taskDetails(created.value().id).value(QStringLiteral("gitBranch")).toString(),
                 QStringLiteral("feature/deleted-branch"));
        QCOMPARE(m_controller->taskDetails(created.value().id).value(QStringLiteral("notes")).toString(),
                 QStringLiteral("Keep metadata after branch deletion"));
    }

void PlannerUiTest::activityTimelineFiltersPlannerAndPullRequestEvents()
{
        QVERIFY(m_controller->saveTask({{QStringLiteral("title"), QStringLiteral("Timeline task")}}));
        const QString taskId = m_controller->tasks()->index(0, 0).data(
            presentation::overview::planner::PlannerTaskModel::IdRole).toString();
        auto detail = m_controller->taskDetails(taskId);
        detail.insert(QStringLiteral("githubPullRequestUrl"), QStringLiteral("https://github.com/example/app/pull/8"));
        QVERIFY2(m_controller->saveTask(detail), qPrintable(m_controller->error()));
        QVERIFY(m_controller->moveTask(taskId, QStringLiteral("in_progress")));

        const auto all = m_controller->activityEvents(taskId, QStringLiteral("all"));
        const auto taskEvents = m_controller->activityEvents(taskId, QStringLiteral("task"));
        const auto gitEvents = m_controller->activityEvents(taskId, QStringLiteral("git"));
        QVERIFY(std::any_of(all.cbegin(), all.cend(), [](const QVariant& event) {
            return event.toMap().value(QStringLiteral("eventType")).toString() == QStringLiteral("task.created");
        }));
        QVERIFY(std::any_of(taskEvents.cbegin(), taskEvents.cend(), [](const QVariant& event) {
            return event.toMap().value(QStringLiteral("eventType")).toString() == QStringLiteral("task.status");
        }));
        QVERIFY(std::any_of(gitEvents.cbegin(), gitEvents.cend(), [](const QVariant& event) {
            return event.toMap().value(QStringLiteral("eventType")).toString() == QStringLiteral("pr.reference");
        }));
        QVERIFY(m_controller->activityEvents(taskId, QStringLiteral("services")).isEmpty());
        QVERIFY(m_controller->activityEvents(taskId, QStringLiteral("builds")).isEmpty());
    }

void PlannerUiTest::linkedBranchHistoryExcludesBaseAndReadsTaskReferencesFromCommitBodies()
{
        const QString gitExecutable = QStandardPaths::findExecutable(QStringLiteral("git"));
        if (gitExecutable.isEmpty()) QSKIP("Git is required for the temporary branch history fixture.");
        QTemporaryDir repositoryDir(QDir::current().filePath(QStringLiteral("planner-git-XXXXXX")));
        QVERIFY(repositoryDir.isValid());
        auto runGit = [&repositoryDir, &gitExecutable](QStringList arguments, QByteArray* output = nullptr) {
            QProcess process;
            process.setWorkingDirectory(repositoryDir.path());
            process.start(gitExecutable, arguments);
            if (!process.waitForStarted(5000) || !process.waitForFinished(15000) || process.exitCode() != 0)
                return false;
            if (output) *output = process.readAllStandardOutput();
            return true;
        };
        QVERIFY(runGit({QStringLiteral("init"), QStringLiteral("--initial-branch=main")}));
        QVERIFY(runGit({QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Planner Test")}));
        QVERIFY(runGit({QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("planner@example.invalid")}));
        QFile baseFile(repositoryDir.filePath(QStringLiteral("base.txt")));
        QVERIFY(baseFile.open(QIODevice::WriteOnly)); baseFile.write("base\n"); baseFile.close();
        QVERIFY(runGit({QStringLiteral("add"), QStringLiteral("base.txt")}));
        QVERIFY(runGit({QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("Base commit")}));

        domain::planner::PlannerTask draft; draft.title = QStringLiteral("Task with branch commits");
        draft.gitBranch = QStringLiteral("feature/activity");
        auto task = m_service->createTask(m_workspaceA, draft); QVERIFY(task);
        const QString reference = application::planner::PlannerActivityService::taskReference(task.value().id);
        QVERIFY(runGit({QStringLiteral("switch"), QStringLiteral("-c"), QStringLiteral("feature/activity")}));
        QFile featureFile(repositoryDir.filePath(QStringLiteral("feature.txt")));
        QVERIFY(featureFile.open(QIODevice::WriteOnly)); featureFile.write("feature\n"); featureFile.close();
        QVERIFY(runGit({QStringLiteral("add"), QStringLiteral("feature.txt")}));
        QVERIFY(runGit({QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("Implement authentication"),
                        QStringLiteral("-m"), QStringLiteral("Follow-up for %1").arg(reference)}));

        application::git::GitService git{application::git::GitCommandRunner(gitExecutable)};
        const auto commits = git.branchHistory(repositoryDir.path(), QStringLiteral("feature/activity"),
                                                QStringLiteral("main"), 100);
        QVERIFY2(commits, commits ? "" : qPrintable(commits.error().technicalMessage));
        QCOMPARE(commits.value().size(), 1);
        QCOMPARE(commits.value().first().subject, QStringLiteral("Implement authentication"));
        QVERIFY(commits.value().first().authoredAt.isValid());
        QVERIFY(commits.value().first().committedAt.isValid());
        QVERIFY(application::planner::PlannerActivityService::messageReferencesTask(
            commits.value().first().message, task.value().id));
        auto reachable = git.commitReachableFromAnyRef(repositoryDir.path(), commits.value().first().objectId);
        QVERIFY2(reachable, reachable ? "" : qPrintable(reachable.error().technicalMessage));
        QVERIFY(reachable.value());

        const auto localHistory = git.history(repositoryDir.path(), 0, 100);
        QVERIFY(localHistory);
        const auto base = std::find_if(localHistory.value().cbegin(), localHistory.value().cend(), [](const auto& item) {
            return item.subject == QStringLiteral("Base commit");
        });
        QVERIFY(base != localHistory.value().cend());
        const QString baseSha = base->objectId;

        const domain::workspace::Workspace repositoryWorkspace(
            domain::workspace::WorkspaceId::fromString(m_workspaceA).value(), m_account, QStringLiteral("Alpha"),
            domain::workspace::WorkspacePath(repositoryDir.path(), repositoryDir.path()),
            domain::workspace::WorkspaceStatus::Ready, false, 0, QDateTime::currentDateTimeUtc());
        application::workspaces::WorkspaceContext repositoryContext;
        repositoryContext.activate(repositoryWorkspace);
        application::tasks::TaskScheduler scheduler(m_ids);
        presentation::overview::planner::PlannerController scanController(
            *m_service, *m_settingsService, repositoryContext, nullptr, &scheduler, nullptr, m_activityService.get());
        scanController.refreshGitActivity(task.value().id);
        QVERIFY(scanController.gitActivityStatus().contains(QStringLiteral("Scanning")));
        QTRY_VERIFY_WITH_TIMEOUT(scanController.gitActivityStatus().contains(QStringLiteral("Reviewed")), 20000);
        auto links = m_activityService->listGitCommits(m_workspaceA, task.value().id);
        QVERIFY(links); QCOMPARE(links.value().size(), 1);
        QCOMPARE(links.value().first().commitSha, commits.value().first().objectId);
        QCOMPARE(links.value().first().associationSource, QStringLiteral("message"));
        QCOMPARE(links.value().first().branchName, QStringLiteral("feature/activity"));
        scanController.refreshGitActivity(task.value().id, true);
        QVERIFY(scanController.gitActivityStatus().contains(QStringLiteral("Scanning")));
        QTRY_VERIFY_WITH_TIMEOUT(scanController.gitActivityStatus().contains(QStringLiteral("Reviewed")), 20000);
        auto suggestions = scanController.gitCommitSuggestions();
        QVERIFY(std::any_of(suggestions.cbegin(), suggestions.cend(), [&baseSha](const QVariant& row) {
            return row.toMap().value(QStringLiteral("sha")).toString() == baseSha;
        }));
        QVERIFY(scanController.linkSuggestedGitCommits(task.value().id, {baseSha}));

        QFile externalFile(repositoryDir.filePath(QStringLiteral("external.txt")));
        QVERIFY(externalFile.open(QIODevice::WriteOnly)); externalFile.write("external\n"); externalFile.close();
        QVERIFY(runGit({QStringLiteral("add"), QStringLiteral("external.txt")}));
        QVERIFY(runGit({QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("External follow-up")}));
        QFile secondExternalFile(repositoryDir.filePath(QStringLiteral("external-second.txt")));
        QVERIFY(secondExternalFile.open(QIODevice::WriteOnly)); secondExternalFile.write("external 2\n"); secondExternalFile.close();
        QVERIFY(runGit({QStringLiteral("add"), QStringLiteral("external-second.txt")}));
        QVERIFY(runGit({QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("Second external follow-up")}));
        scanController.refreshGitActivity(task.value().id);
        QVERIFY(scanController.gitActivityStatus().contains(QStringLiteral("Scanning")));
        QTRY_VERIFY_WITH_TIMEOUT(scanController.gitActivityStatus().contains(QStringLiteral("Reviewed")), 20000);
        suggestions = scanController.gitCommitSuggestions();
        QVariantList externalShas;
        for (const QVariant& row : suggestions) {
            const QString subject = row.toMap().value(QStringLiteral("subject")).toString();
            if (subject == QStringLiteral("External follow-up")
                || subject == QStringLiteral("Second external follow-up"))
                externalShas.append(row.toMap().value(QStringLiteral("sha")));
        }
        QCOMPARE(externalShas.size(), 2);
        const QString externalSha = externalShas.first().toString();
        const QString secondExternalSha = externalShas.last().toString();
        QVERIFY(scanController.linkSuggestedGitCommits(task.value().id, externalShas));

        QVERIFY(runGit({QStringLiteral("switch"), QStringLiteral("main")}));
        QVERIFY(runGit({QStringLiteral("branch"), QStringLiteral("-D"), QStringLiteral("feature/activity")}));
        reachable = git.commitReachableFromAnyRef(repositoryDir.path(), commits.value().first().objectId);
        QVERIFY2(reachable, reachable ? "" : qPrintable(reachable.error().technicalMessage));
        QVERIFY(!reachable.value());
        scanController.refreshGitActivity(task.value().id);
        QVERIFY(scanController.gitActivityStatus().contains(QStringLiteral("Scanning")));
        QTRY_VERIFY_WITH_TIMEOUT(scanController.gitActivityStatus().contains(QStringLiteral("branch is missing")), 20000);
        links = m_activityService->listGitCommits(m_workspaceA, task.value().id);
        QVERIFY(links); QCOMPARE(links.value().size(), 4);
        const auto bySha = [&links](const QString& sha) {
            const auto found = std::find_if(links.value().cbegin(), links.value().cend(), [&sha](const auto& link) {
                return link.commitSha == sha;
            });
            return found == links.value().cend() ? QString{} : found->availability;
        };
        QCOMPARE(bySha(baseSha), QStringLiteral("reachable"));
        QCOMPARE(bySha(commits.value().first().objectId), QStringLiteral("unavailable"));
        QCOMPARE(bySha(externalSha), QStringLiteral("unavailable"));
        QCOMPARE(bySha(secondExternalSha), QStringLiteral("unavailable"));
        QTRY_VERIFY_WITH_TIMEOUT(scheduler.activeTaskCount() == 0, 10000);
    }

void PlannerUiTest::linkedServiceStartRequiresConfiguredServiceAndCurrentWorkspace()
{
        const QString serviceId = QStringLiteral("11111111-1111-4111-8111-111111111111");
        m_controller->setServiceOptions({QVariantMap{{QStringLiteral("id"), serviceId},
                                                     {QStringLiteral("name"), QStringLiteral("Dev server")}}});
        QVERIFY(m_controller->saveTask({{QStringLiteral("title"), QStringLiteral("Task linked to saved service")},
                                        {QStringLiteral("linkedServiceId"), serviceId}}));
        const QString taskId = m_controller->tasks()->index(0, 0)
            .data(presentation::overview::planner::PlannerTaskModel::IdRole).toString();
        QVERIFY(!taskId.isEmpty());
        QCOMPARE(m_controller->taskDetails(taskId).value(QStringLiteral("linkedServiceId")).toString(), serviceId);
        QSignalSpy startSpy(m_controller.get(), &presentation::overview::planner::PlannerController::startLinkedServiceRequested);
        m_controller->startLinkedService(taskId);
        QCOMPARE(startSpy.size(), 1);
        QCOMPARE(startSpy.first().at(0).toString(), m_workspaceA);
        QCOMPARE(startSpy.first().at(2).toString(), serviceId);

        QSignalSpy cancelSpy(m_controller.get(), &presentation::overview::planner::PlannerController::cancelLinkedServiceStartRequested);
        m_controller->cancelLinkedServiceStart(taskId);
        QCOMPARE(cancelSpy.size(), 1);
        QCOMPARE(cancelSpy.first().at(1).toString(), taskId);
        const auto run = m_controller->beginLinkedServiceAction(taskId, serviceId,
            QStringLiteral("service:%1:stdout").arg(serviceId));
        QVERIFY(run.has_value());
        QVERIFY(m_controller->finishActionRun(*run, false, QStringLiteral("Synthetic launch failure")));
        const QVariantList history = m_controller->actionRuns(taskId);
        QCOMPARE(history.size(), 1);
        QCOMPARE(history.first().toMap().value(QStringLiteral("status")).toString(), QStringLiteral("Failed"));
        QCOMPARE(history.first().toMap().value(QStringLiteral("logReference")).toString(),
                 QStringLiteral("service:%1:stdout").arg(serviceId));

        m_controller->setSessionAllowed(false);
        m_controller->startLinkedService(taskId);
        QVERIFY(!m_controller->beginLinkedServiceAction(taskId, serviceId, {}));
        QCOMPARE(startSpy.size(), 1);
        m_controller->setSessionAllowed(true);

        m_context->activate(makeWorkspace(m_workspaceB, QStringLiteral("Beta")));
        m_controller->setServiceOptions({});
        m_controller->startLinkedService(taskId);
        QCOMPARE(startSpy.size(), 1);
    }

void PlannerUiTest::plannerTaskCanLinkAndExplicitlyRunWorkspaceBuildTestProfile()
{
        const QString buildProfileId = QStringLiteral("33333333-3333-4333-8333-333333333333");
        const QString profileId = QStringLiteral("22222222-2222-4222-8222-222222222222");
        QSqlQuery insert(m_database->database());
        insert.prepare(QStringLiteral(
            "INSERT INTO build_profiles(id,workspace_id,account_id,name,runner,trusted,settings_json,created_at_utc,updated_at_utc) "
            "VALUES(?,?,?,'Go tests',4,1,'{}','2026-01-01T00:00:00Z','2026-01-01T00:00:00Z')"));
        insert.addBindValue(profileId); insert.addBindValue(m_workspaceA); insert.addBindValue(m_accountId);
        QVERIFY(insert.exec());
        QSqlQuery insertBuild(m_database->database());
        insertBuild.prepare(QStringLiteral(
            "INSERT INTO build_profiles(id,workspace_id,account_id,name,runner,trusted,settings_json,created_at_utc,updated_at_utc) "
            "VALUES(?,?,?,'Go build',3,1,'{}','2026-01-01T00:00:00Z','2026-01-01T00:00:00Z')"));
        insertBuild.addBindValue(buildProfileId); insertBuild.addBindValue(m_workspaceA); insertBuild.addBindValue(m_accountId);
        QVERIFY(insertBuild.exec());
        m_controller->setBuildProfileOptions({QVariantMap{{QStringLiteral("id"), buildProfileId},
            {QStringLiteral("name"), QStringLiteral("Go build")}, {QStringLiteral("testAction"), false},
            {QStringLiteral("runner"), 3}}, QVariantMap{{QStringLiteral("id"), profileId},
            {QStringLiteral("name"), QStringLiteral("Go tests")}, {QStringLiteral("testAction"), true},
            {QStringLiteral("runner"), 4}}});
        QVERIFY2(m_controller->saveTask({{QStringLiteral("title"), QStringLiteral("Test task")},
            {QStringLiteral("linkedBuildProfileId"), buildProfileId},
            {QStringLiteral("linkedTestProfileId"), profileId}}), qPrintable(m_controller->error()));
        const QString taskId = m_controller->tasks()->index(0, 0)
            .data(presentation::overview::planner::PlannerTaskModel::IdRole).toString();
        const auto detail = m_controller->taskDetails(taskId);
        QCOMPARE(detail.value(QStringLiteral("linkedBuildProfileId")).toString(), buildProfileId);
        QCOMPARE(detail.value(QStringLiteral("buildProfileName")).toString(), QStringLiteral("Go build"));
        QVERIFY(detail.value(QStringLiteral("linkedBuildProfileAvailable")).toBool());
        QCOMPARE(detail.value(QStringLiteral("linkedTestProfileId")).toString(), profileId);
        QCOMPARE(detail.value(QStringLiteral("testProfileName")).toString(), QStringLiteral("Go tests"));
        QVERIFY(detail.value(QStringLiteral("linkedTestProfileAvailable")).toBool());

        QSignalSpy actionSpy(m_controller.get(),
            &presentation::overview::planner::PlannerController::runLinkedBuildProfileRequested);
        m_controller->runLinkedBuildProfile(taskId);
        QCOMPARE(actionSpy.size(), 1);
        QCOMPARE(actionSpy.first().at(2).toString(), buildProfileId);
        QVERIFY(!actionSpy.first().at(3).toBool());
        m_controller->runLinkedTestProfile(taskId);
        QCOMPARE(actionSpy.size(), 2);
        QCOMPARE(actionSpy.first().at(0).toString(), m_workspaceA);
        QCOMPARE(actionSpy.first().at(1).toString(), taskId);
        QCOMPARE(actionSpy.last().at(2).toString(), profileId);
        QVERIFY(actionSpy.last().at(3).toBool());

        m_controller->recordBuildTestActivity(m_workspaceA, taskId, QStringLiteral("run-one"),
            {{QStringLiteral("profileName"), QStringLiteral("Go tests")},
             {QStringLiteral("runner"), QStringLiteral("Go test")},
             {QStringLiteral("status"), QStringLiteral("Failed")},
             {QStringLiteral("exitCode"), 1}, {QStringLiteral("failedTests"), 1}});
        const auto buildEvents = m_controller->activityEvents(taskId, QStringLiteral("builds"));
        QVERIFY(std::any_of(buildEvents.cbegin(), buildEvents.cend(), [](const QVariant& value) {
            return value.toMap().value(QStringLiteral("eventType")).toString() == QStringLiteral("buildtest.completed")
                && value.toMap().value(QStringLiteral("externalRefId")).toString() == QStringLiteral("run-one");
        }));

        m_controller->setBuildProfileOptions({});
        QVERIFY(!m_controller->taskDetails(taskId).value(QStringLiteral("linkedBuildProfileAvailable")).toBool());
        m_controller->runLinkedTestProfile(taskId);
        QCOMPARE(actionSpy.size(), 2);
    }

void PlannerUiTest::taskAndPlannerPresentationSettingsPersistAfterReopen()
{
        QVariantMap draft{{QStringLiteral("title"), QStringLiteral("Survives restart")},
            {QStringLiteral("dueDate"), QDate(2026, 11, 2).toString(Qt::ISODate)}};
        QVERIFY(m_controller->saveTask(draft));
        const QString id = m_controller->tasks()->index(0,0).data(presentation::overview::planner::PlannerTaskModel::IdRole).toString();
        m_controller->setView(QStringLiteral("list"));
        m_controller->setCollapsed(true);
        m_controller.reset(); m_service.reset(); m_repository.reset();
        auto close = m_database->close(); QVERIFY2(close, qPrintable(close.error().technicalMessage));
        auto open = m_database->open(); QVERIFY2(open, qPrintable(open.error().technicalMessage));
        createServices();
        m_controller = std::make_unique<presentation::overview::planner::PlannerController>(
            *m_service, *m_settingsService, *m_context, nullptr, nullptr, nullptr, m_activityService.get());
        QCOMPARE(m_controller->totalCount(), 1);
        QCOMPARE(m_controller->tasks()->index(0,0).data(presentation::overview::planner::PlannerTaskModel::IdRole).toString(), id);
        QCOMPARE(m_controller->view(), QStringLiteral("list"));
        QVERIFY(m_controller->collapsed());
        QCOMPARE(m_controller->taskDetails(id).value(QStringLiteral("dueDate")).toString(), QStringLiteral("2026-11-02"));
    }

