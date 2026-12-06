#include "planner_test.h"

void PlannerTest::init()
{
        m_temporary.reset(
            new QTemporaryDir(QDir::current().filePath(QStringLiteral("planner-tests-XXXXXX"))));
        QVERIFY(m_temporary->isValid());
        m_database.reset(new infrastructure::database::InternalDatabaseManager(
            m_temporary->filePath(QStringLiteral("data/devhub.db")),
            m_temporary->filePath(QStringLiteral("backups"))));
        const auto opened = m_database->open();
        QVERIFY2(opened, opened ? "" : qPrintable(opened.error().technicalMessage));
        const auto migrated = m_database->migrate();
        QVERIFY2(migrated, migrated ? "" : qPrintable(migrated.error().technicalMessage));
        QCOMPARE(m_database->currentSchemaVersion(), 16);
        QSqlQuery query(m_database->database());
        QVERIFY(query.exec(
            QStringLiteral(
                "INSERT INTO accounts(id,username_normalized,display_username,password_hash) "
                "VALUES('%1','planner-user','Planner User','hash')")
                .arg(m_accountId)));
        QVERIFY(query.exec(
            QStringLiteral("INSERT INTO "
                           "workspaces(id,account_id,display_name,root_path,entered_path,canonical_"
                           "root_path) VALUES('%1','%2','Alpha','C:/Alpha','C:/Alpha','C:/Alpha')")
                .arg(m_workspaceA, m_accountId)));
        QVERIFY(query.exec(
            QStringLiteral("INSERT INTO "
                           "workspaces(id,account_id,display_name,root_path,entered_path,canonical_"
                           "root_path) VALUES('%1','%2','Beta','C:/Beta','C:/Beta','C:/Beta')")
                .arg(m_workspaceB, m_accountId)));
        auto account = domain::account::AccountId::fromString(m_accountId);
        QVERIFY(account);
        m_repository.reset(new infrastructure::planner::SqlPlannerRepository(
            *m_database, std::move(account).value()));
        m_service.reset(
            new application::planner::PlannerService(*m_repository, m_validation, m_ids, m_clock));
        auto activityAccount = domain::account::AccountId::fromString(m_accountId);
        QVERIFY(activityAccount);
        m_activityRepository.reset(new infrastructure::planner::SqlPlannerActivityRepository(
            *m_database, std::move(activityAccount).value()));
        m_activityService.reset(new application::planner::PlannerActivityService(*m_activityRepository, m_clock));
    }

void PlannerTest::cleanup()
{
        m_service.reset();
        m_activityService.reset();
        m_activityRepository.reset();
        m_repository.reset();
        if (m_database)
        {
            const auto closed = m_database->close();
            QVERIFY2(closed, closed ? "" : qPrintable(closed.error().technicalMessage));
        }
        m_database.reset();
        m_temporary.reset();
    }

void PlannerTest::freshMigrationCreatesPlannerTablesAndIndexes()
{
        QSqlQuery query(m_database->database());
        QVERIFY(query.exec(QStringLiteral(
            "SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name IN "
            "('planner_tasks','planner_tags','planner_task_tags','planner_subtasks','planner_"
            "milestones','planner_task_dependencies','planner_import_records','planner_time_entries')")));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toInt(), 8);
        QVERIFY(query.exec(QStringLiteral("PRAGMA foreign_key_check")));
        QVERIFY(!query.next());
        QVERIFY(query.exec(QStringLiteral("SELECT COUNT(*) FROM sqlite_master WHERE type='index' "
                                          "AND name LIKE 'idx_planner_%'")));
        QVERIFY(query.next());
        QVERIFY(query.value(0).toInt() >= 8);
    }

void PlannerTest::plannerListScaleProfile()
{
        if (qEnvironmentVariableIntValue("DEVHUB_RUN_PLANNER_PERF") != 1)
            QSKIP("Set DEVHUB_RUN_PLANNER_PERF=1 to run the 10,000-task profile.");

        constexpr int totalTasks = 10000;
        auto database = m_database->database();
        QVERIFY(database.transaction());
        QSqlQuery insert(database);
        QVERIFY(insert.prepare(QStringLiteral(
            "INSERT INTO planner_tasks(id,workspace_id,title,created_at_utc,updated_at_utc) "
            "VALUES(?,?,?,?,?)")));
        QElapsedTimer seedTimer;
        seedTimer.start();
        for (int i = 0; i < totalTasks; ++i)
        {
            insert.bindValue(0, QUuid::createUuid().toString(QUuid::WithoutBraces));
            insert.bindValue(1, m_workspaceA);
            insert.bindValue(2, QStringLiteral("Scale task %1").arg(i));
            insert.bindValue(3, QStringLiteral("2026-10-23T08:00:00.000Z"));
            insert.bindValue(4, QStringLiteral("2026-10-23T08:00:00.000Z"));
            if (!insert.exec())
            {
                const QString error = insert.lastError().text();
                database.rollback();
                QFAIL(qPrintable(error));
            }
        }
        QVERIFY(database.commit());
        qInfo().noquote() << QStringLiteral("Planner scale seed: %1 rows in %2 ms")
                                 .arg(totalTasks).arg(seedTimer.elapsed());

        for (const int count : {100, 1000, 10000})
        {
            domain::planner::PlannerTaskFilter filter;
            QElapsedTimer loadTimer;
            loadTimer.start();
            QVector<domain::planner::PlannerTask> loadedTasks;
            loadedTasks.reserve(count);
            while (loadedTasks.size() < count)
            {
                filter.limit = std::min(200, count - static_cast<int>(loadedTasks.size()));
                filter.offset = static_cast<int>(loadedTasks.size());
                auto page = m_service->listTasks(m_workspaceA, filter);
                QVERIFY2(page, page ? "" : qPrintable(page.error().technicalMessage));
                QVERIFY(!page.value().isEmpty());
                loadedTasks += page.value();
            }
            const qint64 listMs = loadTimer.elapsed();
            QCOMPARE(loadedTasks.size(), count);

            quint64 estimatedModelPayload = static_cast<quint64>(sizeof(domain::planner::PlannerTask))
                * static_cast<quint64>(loadedTasks.size());
            for (const auto& task : loadedTasks)
                estimatedModelPayload += static_cast<quint64>(task.title.size()) * sizeof(QChar)
                    + static_cast<quint64>(task.description.size()) * sizeof(QChar);

            presentation::overview::planner::PlannerTaskModel model;
            QElapsedTimer modelTimer;
            modelTimer.start();
            model.setTasks(std::move(loadedTasks));
            const qint64 modelMs = modelTimer.elapsed();

            presentation::overview::planner::PlannerTaskFilterModel search;
            search.setSourceModel(&model);
            QElapsedTimer searchTimer;
            searchTimer.start();
            search.setSearchText(QStringLiteral("scale task 9"));
            const int searchMatches = search.rowCount();
            const qint64 searchMs = searchTimer.elapsed();
            QVERIFY(searchMatches > 0);

            presentation::overview::planner::PlannerTaskFilterModel board;
            board.setSourceModel(&model);
            QElapsedTimer boardTimer;
            boardTimer.start();
            board.setStatusFilter(QStringLiteral("todo"));
            QCOMPARE(board.rowCount(), count);
            const qint64 boardFilterMs = boardTimer.elapsed();

            const double payloadMiB = static_cast<double>(estimatedModelPayload) / (1024.0 * 1024.0);
            qInfo().noquote() << QStringLiteral(
                "Planner scale: tasks=%1 list=%2ms modelReset=%3ms searchFilter=%4ms boardFilter=%5ms "
                "estimatedModelPayload=%6MiB")
                .arg(count).arg(listMs).arg(modelMs).arg(searchMs).arg(boardFilterMs)
                .arg(payloadMiB, 0, 'f', 2);
        }
    }

void PlannerTest::taskCrudTagsSubtasksUnicodeAndPagination()
{
        domain::planner::PlannerTask draft;
        draft.title = QStringLiteral("日本語の計画 🛰️");
        draft.description = QStringLiteral("Καλημέρα — مرحبًا — ") + QString(250000, QChar(0x03BB));
        draft.priority = QStringLiteral("high");
        draft.difficulty = QStringLiteral("hard");
        draft.dueDate = QDate(2026, 12, 31);
        draft.startDate = QDate(2026, 10, 1);
        draft.estimatedMinutes = 150;
        draft.actualTrackedMinutes = 23;
        draft.gitBranch = QStringLiteral("feature/planner");
        draft.githubIssueUrl = QStringLiteral("https://github.com/MisterKeke/DevHub/issues/12");
        draft.githubPullRequestUrl = QStringLiteral("https://github.com/MisterKeke/DevHub/pull/13");
        draft.notes = QStringLiteral("Keep this note");
        draft.blockedReason = QStringLiteral("Waiting for review");
        draft.tags = {QStringLiteral("created with task")};
        draft.subtasks.append({{}, {}, QStringLiteral("Created with the task"), false, 0});
        auto created = m_service->createTask(m_workspaceA, draft);
        QVERIFY2(created, created ? "" : qPrintable(created.error().technicalMessage));
        QCOMPARE(created.value().title, draft.title);
        QCOMPARE(created.value().description, draft.description);
        QCOMPARE(created.value().dueDate, draft.dueDate);
        QCOMPARE(created.value().gitBranch, draft.gitBranch);
        QCOMPARE(created.value().githubIssueUrl, draft.githubIssueUrl);
        QCOMPARE(created.value().githubPullRequestUrl, draft.githubPullRequestUrl);
        QCOMPARE(created.value().notes, draft.notes);
        QCOMPARE(created.value().blockedReason, draft.blockedReason);
        QCOMPARE(created.value().revision, qint64(1));
        QVERIFY(m_service->setTags(
            m_workspaceA, created.value().id,
            {QStringLiteral("Urgent"), QStringLiteral("urgent"), QStringLiteral("UI")}, 1));
        QCOMPARE(
            m_service
                ->addSubtask(m_workspaceA, created.value().id, QStringLiteral("第一項目"), 1, 2)
                .value()
                .position,
            1);
        QCOMPARE(
            m_service
                ->addSubtask(m_workspaceA, created.value().id, QStringLiteral("Deuxième"), 2, 3)
                .value()
                .position,
            2);
        auto read = m_service->getTask(m_workspaceA, created.value().id);
        QVERIFY(read);
        QCOMPARE(read.value().tags.size(), 2);
        QCOMPARE(read.value().subtasks.size(), 3);
        const QString initialSubtask = read.value().subtasks.at(0).id;
        QCOMPARE(read.value().subtasks.at(1).title, QStringLiteral("第一項目"));
        const QString firstSubtask = read.value().subtasks.at(1).id;
        const QString secondSubtask = read.value().subtasks.at(2).id;
        QVERIFY(m_service->reorderSubtasks(m_workspaceA, created.value().id,
                                           {secondSubtask, firstSubtask, initialSubtask}, 4));
        read = m_service->getTask(m_workspaceA, created.value().id);
        QVERIFY(read);
        QCOMPARE(read.value().subtasks.at(0).id, secondSubtask);
        auto editedSubtask = read.value().subtasks.at(0);
        editedSubtask.title = QStringLiteral("Updated second item");
        QVERIFY(m_service->updateSubtask(m_workspaceA, created.value().id, editedSubtask, 5));
        QVERIFY(m_service->removeSubtask(m_workspaceA, created.value().id, firstSubtask, 6));
        QVERIFY(!m_service->setTags(m_workspaceA, created.value().id, {}, 1));
        read = m_service->getTask(m_workspaceA, created.value().id);
        QVERIFY(read);
        QCOMPARE(read.value().subtasks.size(), 2);
        domain::planner::PlannerTask secondDraft;
        secondDraft.title = QStringLiteral("other");
        auto dependencyTask = m_service->createTask(m_workspaceA, secondDraft);
        QVERIFY(dependencyTask);
        QVERIFY(m_service->addDependency(m_workspaceA, created.value().id, dependencyTask.value().id, 7));
        QVERIFY(m_service->removeDependency(m_workspaceA, created.value().id, dependencyTask.value().id, 8));
        const auto activity = m_activityService->listEvents(m_workspaceA, created.value().id);
        QVERIFY(activity);
        const auto relationshipCount = std::count_if(activity.value().cbegin(), activity.value().cend(), [](const auto& row) {
            return row.eventType == QStringLiteral("task.relationship");
        });
        QCOMPARE(relationshipCount, 9); // Tag, subtask, and dependency changes are captured; creation itself stays one event.
        domain::planner::PlannerTaskFilter filter;
        filter.searchText = QStringLiteral("計画");
        filter.limit = 1;
        auto page = m_service->listTasks(m_workspaceA, filter);
        QVERIFY(page);
        QCOMPARE(page.value().size(), 1);
        filter.offset = 1;
        page = m_service->listTasks(m_workspaceA, filter);
        QVERIFY(page);
        QVERIFY(page.value().isEmpty());
        filter.searchText.clear();
        filter.offset = 0;
        filter.tag = QStringLiteral("URGENT");
        page = m_service->listTasks(m_workspaceA, filter);
        QVERIFY(page);
        QCOMPARE(page.value().size(), 1);
        QCOMPARE(page.value().first().tags.size(), 2);
        QCOMPARE(page.value().first().subtasks.size(), 2);
    }

void PlannerTest::statusRevisionMilestoneDependenciesAndWorkspaceIsolation()
{
        domain::planner::PlannerTask first;
        first.title = QStringLiteral("First");
        domain::planner::PlannerTask second;
        second.title = QStringLiteral("Second");
        domain::planner::PlannerTask other;
        other.title = QStringLiteral("Other workspace");
        auto a = m_service->createTask(m_workspaceA, first);
        auto b = m_service->createTask(m_workspaceA, second);
        auto foreign = m_service->createTask(m_workspaceB, other);
        QVERIFY(a && b && foreign);
        QVERIFY(!m_service->getTask(m_workspaceB, a.value().id));
        auto impostorAccount = domain::account::AccountId::fromString(
            QStringLiteral("c3333333-3333-4333-8333-333333333333"));
        QVERIFY(impostorAccount);
        auto impostor = std::make_unique<infrastructure::planner::SqlPlannerRepository>(
            *m_database, std::move(impostorAccount).value());
        QVERIFY(!impostor->getTask(m_workspaceA, a.value().id));
        QVERIFY(m_service->addDependency(m_workspaceA, a.value().id, b.value().id, 1));
        QVERIFY(!m_service->addDependency(m_workspaceA, b.value().id, a.value().id, 1));
        QVERIFY(!m_service->addDependency(m_workspaceA, a.value().id, a.value().id, 2));
        QVERIFY(!m_service->addDependency(m_workspaceA, a.value().id, foreign.value().id, 2));
        auto inProgress = m_service->moveTask(m_workspaceA, a.value().id, 2,
                                              domain::planner::PlannerStatus::InProgress);
        QVERIFY(inProgress);
        QCOMPARE(inProgress.value().completed, false);
        QCOMPARE(inProgress.value().revision, qint64(3));
        QVERIFY(!m_service->moveTask(m_workspaceA, a.value().id, 2,
                                     domain::planner::PlannerStatus::Done));
        auto done = m_service->setCompleted(m_workspaceA, a.value().id, 3, true);
        QVERIFY(done);
        QCOMPARE(done.value().status, domain::planner::PlannerStatus::Done);
        QCOMPARE(done.value().completed, true);
        auto reopened = m_service->setCompleted(m_workspaceA, a.value().id, 4, false);
        QVERIFY(reopened);
        QCOMPARE(reopened.value().status, domain::planner::PlannerStatus::Todo);
        const auto completionActivity = m_activityService->listEvents(m_workspaceA, a.value().id);
        QVERIFY(completionActivity);
        QCOMPARE(std::count_if(completionActivity.value().cbegin(), completionActivity.value().cend(), [](const auto& row) {
            return row.eventType == QStringLiteral("task.completion");
        }), 2);
        QCOMPARE(std::count_if(completionActivity.value().cbegin(), completionActivity.value().cend(), [](const auto& row) {
            return row.eventType == QStringLiteral("task.status");
        }), 3); // In progress, done, then reopened to To Do.

        domain::planner::PlannerMilestone milestone;
        milestone.title = QStringLiteral("Release 1");
        milestone.dueDate = QDate(2027, 1, 10);
        auto createdMilestone = m_service->createMilestone(m_workspaceA, milestone);
        QVERIFY(createdMilestone);
        auto milestoneEdit = createdMilestone.value();
        milestoneEdit.title = QStringLiteral("Release 1.1");
        auto updatedMilestone = m_service->updateMilestone(milestoneEdit, 1);
        QVERIFY(updatedMilestone);
        QCOMPARE(updatedMilestone.value().revision, qint64(2));
        QVERIFY(!m_service->updateMilestone(milestoneEdit, 1));
        auto foreignWithMilestone = m_service->getTask(m_workspaceB, foreign.value().id);
        QVERIFY(foreignWithMilestone);
        foreignWithMilestone.value().milestoneId = createdMilestone.value().id;
        QVERIFY(!m_service->updateTask(foreignWithMilestone.value(), 1));
        auto edited = m_service->getTask(m_workspaceA, a.value().id);
        QVERIFY(edited);
        edited.value().milestoneId = createdMilestone.value().id;
        auto linked = m_service->updateTask(edited.value(), 5);
        QVERIFY(linked);
        QCOMPARE(linked.value().milestoneId, createdMilestone.value().id);
        auto milestones = m_service->listMilestones(m_workspaceA);
        QVERIFY(milestones);
        QCOMPARE(milestones.value().size(), 1);
        QVERIFY(m_service->removeMilestone(m_workspaceA, createdMilestone.value().id, 2));
        auto unlinked = m_service->getTask(m_workspaceA, a.value().id);
        QVERIFY(unlinked);
        QVERIFY(unlinked.value().milestoneId.isEmpty());
        QVERIFY(!m_service->getTask(m_workspaceA, foreign.value().id));
        QVERIFY(m_service->reorderTasks(m_workspaceA, {b.value().id, a.value().id}, {1, 7},
                                        domain::planner::PlannerStatus::Todo));
        domain::planner::PlannerTaskFilter board;
        board.status = domain::planner::PlannerStatus::Todo;
        board.sort = domain::planner::PlannerSortField::BoardPosition;
        auto ordered = m_service->listTasks(m_workspaceA, board);
        QVERIFY(ordered);
        QCOMPARE(ordered.value().size(), 2);
        QCOMPARE(ordered.value().at(0).id, b.value().id);
        auto dependencies = m_service->getTask(m_workspaceA, a.value().id);
        QVERIFY(dependencies);
        QCOMPARE(dependencies.value().dependencyIds, QStringList{b.value().id});
        QVERIFY(m_service->removeDependency(m_workspaceA, a.value().id, b.value().id, 8));
        dependencies = m_service->getTask(m_workspaceA, a.value().id);
        QVERIFY(dependencies);
        QVERIFY(dependencies.value().dependencyIds.isEmpty());
    }

void PlannerTest::timeEntriesMilestoneProgressAndDevelopmentFiltersSurviveRestart()
{
        domain::planner::PlannerMilestone milestoneDraft;
        milestoneDraft.title = QStringLiteral("Phase 4 delivery");
        milestoneDraft.description = QStringLiteral("Developer planning metadata");
        milestoneDraft.dueDate = QDate::currentDate().addDays(14);
        const auto milestone = m_service->createMilestone(m_workspaceA, milestoneDraft);
        QVERIFY(milestone);

        domain::planner::PlannerTask prerequisiteDraft;
        prerequisiteDraft.title = QStringLiteral("Branch work");
        prerequisiteDraft.dueDate = QDate::currentDate().addDays(-1);
        prerequisiteDraft.gitBranch = QStringLiteral("feature/phase-four");
        prerequisiteDraft.milestoneId = milestone.value().id;
        prerequisiteDraft.notes = QStringLiteral("Planner-only notes");
        const auto prerequisite = m_service->createTask(m_workspaceA, prerequisiteDraft);
        QVERIFY(prerequisite);

        domain::planner::PlannerTask dependentDraft;
        dependentDraft.title = QStringLiteral("Imported dependent");
        dependentDraft.priority = QStringLiteral("high");
        dependentDraft.sourceType = QStringLiteral("somethingqt");
        dependentDraft.sourceProfileIdentity = QStringLiteral("source-profile");
        dependentDraft.sourceTaskId = QStringLiteral("9007199254740995");
        dependentDraft.milestoneId = milestone.value().id;
        const auto dependent = m_service->createTask(m_workspaceA, dependentDraft);
        QVERIFY(dependent);
        QVERIFY(m_service->addDependency(m_workspaceA, dependent.value().id,
                                         prerequisite.value().id, dependent.value().revision));

        auto blocked = m_service->getTask(m_workspaceA, dependent.value().id);
        QVERIFY(blocked);
        QVERIFY(blocked.value().blockedByDependency);
        QCOMPARE(blocked.value().incompletePrerequisiteTitles, QStringList{QStringLiteral("Branch work")});
        QCOMPARE(blocked.value().prerequisiteTitles, QStringList{QStringLiteral("Branch work")});
        QCOMPARE(m_service->getTask(m_workspaceA, prerequisite.value().id).value().dependentTaskTitles,
                 QStringList{QStringLiteral("Imported dependent")});

        auto addFirst = m_service->addTimeEntry(m_workspaceA, prerequisite.value().id, 35,
                                                QStringLiteral("Investigated branch"), 1);
        QVERIFY(addFirst);
        QVERIFY(m_service->addTimeEntry(m_workspaceA, prerequisite.value().id, 10,
                                        QStringLiteral("Fixed tests"), 2));
        auto timed = m_service->getTask(m_workspaceA, prerequisite.value().id);
        QVERIFY(timed);
        QCOMPARE(timed.value().actualTrackedMinutes, qint64(45));
        auto entries = m_service->listTimeEntries(m_workspaceA, prerequisite.value().id);
        QVERIFY(entries);
        QCOMPARE(entries.value().size(), 2);
        QString entry35Id;
        bool foundTen = false;
        for (const auto& entry : entries.value()) {
            if (entry.durationMinutes == 35) entry35Id = entry.id;
            if (entry.durationMinutes == 10) foundTen = true;
        }
        QVERIFY(!entry35Id.isEmpty());
        QVERIFY(foundTen);

        domain::planner::PlannerTaskFilter filter;
        filter.blocked = true;
        auto filtered = m_service->listTasks(m_workspaceA, filter);
        QVERIFY(filtered);
        QCOMPARE(filtered.value().size(), 1);
        QCOMPARE(filtered.value().first().id, dependent.value().id);
        QVERIFY(filtered.value().first().blockedByDependency);
        QCOMPARE(filtered.value().first().incompletePrerequisiteTitles,
                 QStringList{QStringLiteral("Branch work")});
        filter.blocked = false;
        filtered = m_service->listTasks(m_workspaceA, filter);
        QVERIFY(filtered);
        QCOMPARE(filtered.value().size(), 1);
        QCOMPARE(filtered.value().first().id, prerequisite.value().id);
        QCOMPARE(filtered.value().first().dependentTaskIds, QStringList{dependent.value().id});
        QCOMPARE(filtered.value().first().dependentTaskTitles,
                 QStringList{QStringLiteral("Imported dependent")});
        filter.blocked.reset();
        filter.gitBranch = QStringLiteral("feature/phase-four");
        filtered = m_service->listTasks(m_workspaceA, filter);
        QVERIFY(filtered);
        QCOMPARE(filtered.value().size(), 1);
        filter.gitBranch.clear();
        filter.milestoneId = milestone.value().id;
        filtered = m_service->listTasks(m_workspaceA, filter);
        QVERIFY(filtered);
        QCOMPARE(filtered.value().size(), 2);
        filter.milestoneId.clear();
        filter.overdue = true;
        filtered = m_service->listTasks(m_workspaceA, filter);
        QVERIFY(filtered);
        QCOMPARE(filtered.value().size(), 1);
        QCOMPARE(filtered.value().first().id, prerequisite.value().id);
        filter.overdue.reset();
        filter.sourceType = QStringLiteral("somethingqt");
        filtered = m_service->listTasks(m_workspaceA, filter);
        QVERIFY(filtered);
        QCOMPARE(filtered.value().size(), 1);
        QCOMPARE(filtered.value().first().id, dependent.value().id);
        filter.sourceType.clear();
        filter.priority = QStringLiteral("high");
        filtered = m_service->listTasks(m_workspaceA, filter);
        QVERIFY(filtered);
        QCOMPARE(filtered.value().size(), 1);
        QCOMPARE(filtered.value().first().id, dependent.value().id);

        auto milestoneRows = m_service->listMilestones(m_workspaceA);
        QVERIFY(milestoneRows);
        QCOMPARE(milestoneRows.value().first().taskCount, 2);
        QCOMPARE(milestoneRows.value().first().completedTaskCount, 0);

        const QString databasePath = m_database->databaseFilePath();
        m_service.reset();
        m_repository.reset();
        QVERIFY(m_database->close());
        m_database.reset(new infrastructure::database::InternalDatabaseManager(
            databasePath, m_temporary->filePath(QStringLiteral("backups"))));
        QVERIFY(m_database->open());
        QVERIFY(m_database->migrate());
        auto account = domain::account::AccountId::fromString(m_accountId);
        QVERIFY(account);
        m_repository = std::make_unique<infrastructure::planner::SqlPlannerRepository>(
            *m_database, std::move(account).value());
        m_service = std::make_unique<application::planner::PlannerService>(
            *m_repository, m_validation, m_ids, m_clock);
        timed = m_service->getTask(m_workspaceA, prerequisite.value().id);
        QVERIFY(timed);
        QCOMPARE(timed.value().actualTrackedMinutes, qint64(45));
        QCOMPARE(m_service->listTimeEntries(m_workspaceA, prerequisite.value().id).value().size(), 2);

        auto done = m_service->setCompleted(m_workspaceA, prerequisite.value().id,
                                            timed.value().revision, true);
        QVERIFY(done);
        milestoneRows = m_service->listMilestones(m_workspaceA);
        QVERIFY(milestoneRows);
        QCOMPARE(milestoneRows.value().first().completedTaskCount, 1);
        blocked = m_service->getTask(m_workspaceA, dependent.value().id);
        QVERIFY(blocked);
        QVERIFY(!blocked.value().blockedByDependency);
        QVERIFY(m_service->removeTimeEntry(m_workspaceA, prerequisite.value().id,
                                           entry35Id, done.value().revision));
        timed = m_service->getTask(m_workspaceA, prerequisite.value().id);
        QVERIFY(timed);
        QCOMPARE(timed.value().actualTrackedMinutes, qint64(10));

        QVERIFY(m_validation.validateGitHubIssueUrl(QStringLiteral("https://github.com/org/repo/issues/42")));
        QVERIFY(!m_validation.validateGitHubIssueUrl(QStringLiteral("https://github.com/org/repo/pull/42")));
        QVERIFY(m_validation.validateGitHubPullRequestUrl(QStringLiteral("https://github.com/org/repo/pull/42")));
        QVERIFY(!m_validation.validateGitHubUrl(QStringLiteral("http://github.com/org/repo/issues/42")));
    }

void PlannerTest::deletingTaskCascadesRelationsAndUsesOptimisticRevision()
{
        domain::planner::PlannerTask draft;
        draft.title = QStringLiteral("Delete with children");
        auto task = m_service->createTask(m_workspaceA, draft);
        domain::planner::PlannerTask dependencyDraft;
        dependencyDraft.title = QStringLiteral("Dependency");
        auto dependency = m_service->createTask(m_workspaceA, dependencyDraft);
        QVERIFY(task && dependency);
        QVERIFY(m_service->setTags(m_workspaceA, task.value().id, {QStringLiteral("cascade")}, 1));
        QVERIFY(
            m_service->addSubtask(m_workspaceA, task.value().id, QStringLiteral("Child"), 0, 2));
        QVERIFY(m_service->addDependency(m_workspaceA, task.value().id, dependency.value().id, 3));
        QVERIFY(!m_service->removeTask(m_workspaceA, task.value().id, 3));
        QVERIFY(m_service->removeTask(m_workspaceA, task.value().id, 4));
        QVERIFY(!m_service->getTask(m_workspaceA, task.value().id));
        QSqlQuery query(m_database->database());
        for (const QString &table :
             {QStringLiteral("planner_task_tags"), QStringLiteral("planner_subtasks"),
              QStringLiteral("planner_task_dependencies"), QStringLiteral("planner_activity_events"),
              QStringLiteral("planner_task_git_commits")})
        {
            query.prepare(
                QStringLiteral("SELECT COUNT(*) FROM %1 WHERE workspace_id=? AND task_id=?")
                    .arg(table));
            query.addBindValue(m_workspaceA);
            query.addBindValue(task.value().id);
            QVERIFY(query.exec());
            QVERIFY(query.next());
            QCOMPARE(query.value(0).toInt(), 0);
            query.finish();
        }
    }

