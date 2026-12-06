#include "planner_ui_test.h"

void PlannerUiTest::init()
{
        m_temp.reset(new QTemporaryDir(QDir::current().filePath(QStringLiteral("planner-ui-XXXXXX"))));
        QVERIFY(m_temp->isValid());
        m_database.reset(new infrastructure::database::InternalDatabaseManager(
            m_temp->filePath(QStringLiteral("data/devhub.db")), m_temp->filePath(QStringLiteral("backups"))));
        auto opened = m_database->open(); QVERIFY2(opened, qPrintable(opened.error().technicalMessage));
        auto migrated = m_database->migrate(); QVERIFY2(migrated, qPrintable(migrated.error().technicalMessage));
        QSqlQuery query(m_database->database());
        QVERIFY(query.exec(QStringLiteral("INSERT INTO accounts(id,username_normalized,display_username,password_hash) VALUES('%1','planner-ui','Planner UI','hash')").arg(m_accountId)));
        for (const auto& entry : {qMakePair(m_workspaceA, QStringLiteral("Alpha")), qMakePair(m_workspaceB, QStringLiteral("Beta"))})
            QVERIFY(query.exec(QStringLiteral("INSERT INTO workspaces(id,account_id,display_name,root_path,entered_path,canonical_root_path) VALUES('%1','%2','%3','C:/%3','C:/%3','C:/%3')").arg(entry.first, m_accountId, entry.second)));
        auto account = domain::account::AccountId::fromString(m_accountId); QVERIFY(account);
        m_account = std::move(account).value();
        createServices();
        m_settingsRepository = std::make_unique<PlannerUiSettings>();
        m_settingsService = std::make_unique<application::settings::SettingsService>(*m_settingsRepository);
        m_context = std::make_unique<application::workspaces::WorkspaceContext>();
        m_context->activate(makeWorkspace(m_workspaceA, QStringLiteral("Alpha")));
        m_controller = std::make_unique<presentation::overview::planner::PlannerController>(
            *m_service, *m_settingsService, *m_context, nullptr, nullptr, nullptr, m_activityService.get());
    }

void PlannerUiTest::cleanup()
{
        m_controller.reset(); m_context.reset(); m_settingsService.reset(); m_settingsRepository.reset();
        m_service.reset(); m_repository.reset(); m_activityService.reset(); m_activityRepository.reset();
        if (m_database) { const auto result = m_database->close(); QVERIFY2(result, qPrintable(result.error().technicalMessage)); }
        m_database.reset(); m_temp.reset();
    }

void PlannerUiTest::panelControllerCreatesEditsFiltersAndSelectsCalendarDates()
{
        using namespace presentation::overview::planner;
        QVERIFY(m_controller->hasWorkspace());
        QCOMPARE(m_controller->workspaceName(), QStringLiteral("Alpha"));
        QCOMPARE(m_controller->totalCount(), 0);
        QVariantMap draft{{QStringLiteral("title"), QStringLiteral("Ship Planner UI")},
            {QStringLiteral("description"), QStringLiteral("Embedded on Overview")},
            {QStringLiteral("priority"), QStringLiteral("high")}, {QStringLiteral("difficulty"), QStringLiteral("hard")},
            {QStringLiteral("status"), QStringLiteral("todo")}, {QStringLiteral("completed"), false},
            {QStringLiteral("dueDate"), QDate::currentDate().addDays(4).toString(Qt::ISODate)},
            {QStringLiteral("startDate"), QDate::currentDate().toString(Qt::ISODate)},
            {QStringLiteral("estimatedMinutes"), 90}, {QStringLiteral("actualTrackedMinutes"), 12},
            {QStringLiteral("tags"), QStringLiteral("ui, phase2")},
            {QStringLiteral("subtasks"), QVariantList{QVariantMap{{QStringLiteral("title"), QStringLiteral("Build the panel")}, {QStringLiteral("completed"), false}}}}};
        QVERIFY2(m_controller->saveTask(draft), qPrintable(m_controller->error()));
        QCOMPARE(m_controller->totalCount(), 1);
        QCOMPARE(m_controller->statusCount(QStringLiteral("todo")), 1);
        QCOMPARE(m_controller->listModel()->rowCount(), 1);
        const auto taskIndex = m_controller->tasks()->index(0, 0);
        const QString taskId = taskIndex.data(PlannerTaskModel::IdRole).toString();
        QVERIFY(!taskId.isEmpty());
        QCOMPARE(taskIndex.data(PlannerTaskModel::TitleRole).toString(), QStringLiteral("Ship Planner UI"));
        const auto modelSubtasks = taskIndex.data(PlannerTaskModel::SubtasksRole).toList();
        QCOMPARE(modelSubtasks.size(), 1);
        QCOMPARE(modelSubtasks.first().toMap().value(QStringLiteral("title")).toString(),
                 QStringLiteral("Build the panel"));
        const QString dueDate = QDate::currentDate().addDays(4).toString(Qt::ISODate);
        QCOMPARE(m_controller->countForDate(dueDate), 1);
        m_controller->setSelectedDate(dueDate);
        QCOMPARE(m_controller->calendarModel()->rowCount(), 1);
        m_controller->setSearchText(QStringLiteral("missing"));
        QCOMPARE(m_controller->listModel()->rowCount(), 0);
        QCOMPARE(m_controller->countForDate(dueDate), 0);
        m_controller->setSearchText(QString{});
        m_controller->setTagFilter(QStringLiteral("phase2"));
        QCOMPARE(m_controller->listModel()->rowCount(), 1);
        m_controller->setPriorityFilter(QStringLiteral("low"));
        QCOMPARE(m_controller->listModel()->rowCount(), 0);
        m_controller->setPriorityFilter(QString{});
        m_controller->setTagFilter(QString{});

        auto edited = m_controller->taskDetails(taskId);
        edited.insert(QStringLiteral("title"), QStringLiteral("Ship the completed Planner UI"));
        edited.insert(QStringLiteral("priority"), QStringLiteral("medium"));
        edited.insert(QStringLiteral("tags"), QStringLiteral("ui, shipped"));
        edited.insert(QStringLiteral("notes"), QStringLiteral("Saved through PlannerController"));
        auto subs = edited.value(QStringLiteral("subtasks")).toList();
        auto subtask = subs.first().toMap();
        subtask.insert(QStringLiteral("completed"), true); subs[0] = subtask;
        edited.insert(QStringLiteral("subtasks"), subs);
        QVERIFY2(m_controller->saveTask(edited), qPrintable(m_controller->error()));
        auto current = m_controller->taskDetails(taskId);
        QCOMPARE(current.value(QStringLiteral("title")).toString(), QStringLiteral("Ship the completed Planner UI"));
        QCOMPARE(current.value(QStringLiteral("notes")).toString(), QStringLiteral("Saved through PlannerController"));
        QCOMPARE(current.value(QStringLiteral("completedSubtaskCount")).toInt(), 1);
        QCOMPARE(current.value(QStringLiteral("tags")).toStringList(), QStringList({QStringLiteral("shipped"), QStringLiteral("ui")}));

        QVERIFY(m_controller->moveTask(taskId, QStringLiteral("in_progress")));
        QCOMPARE(m_controller->inProgressCount(), 1);
        QVERIFY(m_controller->setTaskCompleted(taskId, true));
        QCOMPARE(m_controller->completedCount(), 1);
        QCOMPARE(m_controller->progressPercent(), 100);
        current = m_controller->taskDetails(taskId);
        QCOMPARE(current.value(QStringLiteral("status")).toString(), QStringLiteral("done"));
        QVERIFY(m_controller->setTaskCompleted(taskId, false));
        QCOMPARE(m_controller->completedCount(), 0);
        QCOMPARE(m_controller->taskDetails(taskId).value(QStringLiteral("status")).toString(), QStringLiteral("todo"));
        QVERIFY(m_controller->saveTask({{QStringLiteral("title"), QStringLiteral("Second task")}}));
        QVERIFY(m_controller->saveTask({{QStringLiteral("title"), QStringLiteral("Third task")}}));
        const QString secondId = m_controller->tasks()->index(1, 0).data(PlannerTaskModel::IdRole).toString();
        QVERIFY(m_controller->shiftTaskOrder(secondId, -1));
        QCOMPARE(m_controller->tasks()->index(0, 0).data(PlannerTaskModel::IdRole).toString(), secondId);
    }

void PlannerUiTest::editorSavesTaskAndRelationshipsAtomically()
{
        using namespace domain::planner;
        PlannerTask dependency;
        dependency.title = QStringLiteral("Original dependency");
        const auto original = m_service->createTask(m_workspaceA, dependency);
        QVERIFY(original);
        dependency.title = QStringLiteral("Replacement dependency");
        const auto replacement = m_service->createTask(m_workspaceA, dependency);
        QVERIFY(replacement);
        const auto outside = m_service->createTask(m_workspaceB, dependency);
        QVERIFY(outside);
        const auto row = [](const QString& title, bool completed = false, const QString& id = {}) {
            return QVariantMap{{QStringLiteral("id"), id}, {QStringLiteral("title"), title},
                               {QStringLiteral("completed"), completed}};
        };
        QVERIFY2(m_controller->saveTask({
            {QStringLiteral("title"), QStringLiteral("Editor task")},
            {QStringLiteral("status"), QStringLiteral("in_progress")},
            {QStringLiteral("tags"), QStringLiteral("original")},
            {QStringLiteral("subtasks"), QVariantList{row(QStringLiteral("Keep")), row(QStringLiteral("Remove"))}},
            {QStringLiteral("dependencyIds"), QStringList{original.value().id}}
        }), qPrintable(m_controller->error()));
        const auto tasks = m_service->listTasks(m_workspaceA, {});
        QVERIFY(tasks);
        const auto created = std::find_if(tasks.value().cbegin(), tasks.value().cend(), [](const auto& task) {
            return task.title == QStringLiteral("Editor task");
        });
        QVERIFY(created != tasks.value().cend());
        const auto id = created->id;
        QCOMPARE(created->status, PlannerStatus::InProgress);
        QCOMPARE(created->dependencyIds, QStringList{original.value().id});
        QCOMPARE(created->subtasks.size(), 2);
        const auto retainedId = created->subtasks.first().id;

        QSignalSpy activityChanged(m_controller.get(), &presentation::overview::planner::PlannerController::activityChanged);
        auto draft = m_controller->taskDetails(id);
        draft.insert(QStringLiteral("title"), QStringLiteral("Mixed edit"));
        draft.insert(QStringLiteral("status"), QStringLiteral("done"));
        draft.insert(QStringLiteral("completed"), true);
        draft.insert(QStringLiteral("tags"), QStringLiteral("updated, release"));
        draft.insert(QStringLiteral("subtasks"), QVariantList{
            row(QStringLiteral("New and complete"), true),
            row(QStringLiteral("Renamed"), true, retainedId)});
        draft.insert(QStringLiteral("dependencyIds"), QStringList{replacement.value().id});
        QVERIFY2(m_controller->saveTask(draft), qPrintable(m_controller->error()));
        QCOMPARE(activityChanged.size(), 1);
        QCOMPARE(activityChanged.takeFirst().at(0).toString(), id);
        const auto saved = m_service->getTask(m_workspaceA, id);
        QVERIFY(saved);
        QCOMPARE(saved.value().title, QStringLiteral("Mixed edit"));
        QCOMPARE(saved.value().status, PlannerStatus::Done);
        QVERIFY(saved.value().completed);
        QCOMPARE(saved.value().revision, created->revision + 1);
        QCOMPARE(saved.value().tags, (QStringList{QStringLiteral("release"), QStringLiteral("updated")}));
        QCOMPARE(saved.value().dependencyIds, QStringList{replacement.value().id});
        QCOMPARE(saved.value().subtasks.size(), 2);
        QCOMPARE(saved.value().subtasks[0].title, QStringLiteral("New and complete"));
        QVERIFY(saved.value().subtasks[0].completed);
        QCOMPARE(saved.value().subtasks[0].position, 0);
        QCOMPARE(saved.value().subtasks[1].id, retainedId);
        QCOMPARE(saved.value().subtasks[1].title, QStringLiteral("Renamed"));
        QVERIFY(saved.value().subtasks[1].completed);
        QCOMPARE(saved.value().subtasks[1].position, 1);

        QVERIFY(m_service->addDependency(m_workspaceA, original.value().id, id, original.value().revision));
        const auto count = [this](const QString& table) {
            QSqlQuery query(m_database->database());
            return query.exec(QStringLiteral("SELECT COUNT(*) FROM %1").arg(table)) && query.next()
                ? query.value(0).toInt() : -1;
        };
        const auto activityTable = QStringLiteral("planner_activity_events");
        const int activityCount = count(activityTable);
        QVERIFY(activityCount > 0);
        auto rejected = m_controller->taskDetails(id);
        rejected.insert(QStringLiteral("title"), QStringLiteral("Should roll back"));
        rejected.insert(QStringLiteral("tags"), QStringLiteral("rollback"));
        rejected.insert(QStringLiteral("subtasks"), QVariantList{row(QStringLiteral("Rollback subtask"))});
        rejected.insert(QStringLiteral("dependencyIds"), QStringList{original.value().id});
        QVERIFY(!m_controller->saveTask(rejected));
        QVERIFY(m_controller->error().contains(QStringLiteral("cycle")));
        const auto comparePersisted = [this, &id](const PlannerTask& expected) {
            const auto actual = m_service->getTask(m_workspaceA, id);
            QVERIFY(actual);
            QCOMPARE(actual.value().title, expected.title);
            QCOMPARE(actual.value().description, expected.description);
            QCOMPARE(actual.value().status, expected.status);
            QCOMPARE(actual.value().tags, expected.tags);
            QCOMPARE(actual.value().dependencyIds, expected.dependencyIds);
            QCOMPARE(actual.value().revision, expected.revision);
            QCOMPARE(actual.value().updatedAtUtc, expected.updatedAtUtc);
            QCOMPARE(actual.value().subtasks.size(), expected.subtasks.size());
            for (qsizetype i = 0; i < expected.subtasks.size(); ++i) {
                const auto& current = actual.value().subtasks[i];
                const auto& before = expected.subtasks[i];
                QCOMPARE(current.id, before.id);
                QCOMPARE(current.position, before.position);
                QCOMPARE(current.title, before.title);
                QCOMPARE(current.completed, before.completed);
            }
        };
        comparePersisted(saved.value());
        QCOMPARE(count(activityTable), activityCount);

        auto concurrent = saved.value();
        concurrent.description = QStringLiteral("Changed after the editor opened");
        const auto advanced = m_service->updateTask(concurrent, concurrent.revision);
        QVERIFY(advanced);
        m_controller->refresh();
        const int activityAfterConcurrentEdit = count(activityTable);
        QVERIFY(!m_controller->saveTask(rejected));
        QVERIFY(m_controller->error().contains(QStringLiteral("changed since it was opened")));
        comparePersisted(advanced.value());
        QCOMPARE(count(activityTable), activityAfterConcurrentEdit);

        const auto taskTable = QStringLiteral("planner_tasks");
        const auto tagTable = QStringLiteral("planner_tags");
        const auto subtaskTable = QStringLiteral("planner_subtasks");
        const auto dependencyTable = QStringLiteral("planner_task_dependencies");
        const int taskCount = count(taskTable);
        const int tagCount = count(tagTable);
        const int subtaskCount = count(subtaskTable);
        const int dependencyCount = count(dependencyTable);
        QVERIFY(!m_controller->saveTask({
            {QStringLiteral("title"), QStringLiteral("Invalid new task")},
            {QStringLiteral("tags"), QStringLiteral("uncommitted")},
            {QStringLiteral("subtasks"), QVariantList{row(QStringLiteral("Uncommitted"))}},
            {QStringLiteral("dependencyIds"), QStringList{replacement.value().id, outside.value().id}}
        }));
        QCOMPARE(count(taskTable), taskCount);
        QCOMPARE(count(tagTable), tagCount);
        QCOMPARE(count(subtaskTable), subtaskCount);
        QCOMPARE(count(dependencyTable), dependencyCount);
        QCOMPARE(count(activityTable), activityAfterConcurrentEdit);
        QCOMPARE(activityChanged.size(), 0);
    }

void PlannerUiTest::milestoneTimeAndMetadataFiltersUseControllerCommands()
{
        using namespace presentation::overview::planner;
        QVERIFY(m_controller->saveMilestone({{QStringLiteral("title"), QStringLiteral("Controller milestone")},
            {QStringLiteral("description"), QStringLiteral("Workspace scoped")},
            {QStringLiteral("dueDate"), QDate::currentDate().addDays(10).toString(Qt::ISODate)}}));
        QCOMPARE(m_controller->milestones().size(), 1);
        const QString milestoneId = m_controller->milestones().first().toMap().value(QStringLiteral("id")).toString();
        QVERIFY(m_controller->saveTask({{QStringLiteral("title"), QStringLiteral("Controller task")},
            {QStringLiteral("priority"), QStringLiteral("high")},
            {QStringLiteral("dueDate"), QDate::currentDate().addDays(-1).toString(Qt::ISODate)},
            {QStringLiteral("milestoneId"), milestoneId}, {QStringLiteral("gitBranch"), QString{}}}));
        const QString taskId = m_controller->tasks()->index(0, 0).data(PlannerTaskModel::IdRole).toString();
        QVERIFY(m_controller->addTimeEntry(taskId, QStringLiteral("25"), QStringLiteral("Implementation")));
        auto detail = m_controller->taskDetails(taskId);
        QCOMPARE(detail.value(QStringLiteral("actualTrackedMinutes")).toLongLong(), qint64(25));
        const auto entries = m_controller->timeEntries(taskId);
        QCOMPARE(entries.size(), 1);
        QVERIFY(m_controller->removeTimeEntry(taskId, entries.first().toMap().value(QStringLiteral("id")).toString()));
        QCOMPARE(m_controller->taskDetails(taskId).value(QStringLiteral("actualTrackedMinutes")).toLongLong(), qint64(0));

        m_controller->setMilestoneFilter(milestoneId);
        QTRY_COMPARE(m_controller->totalCount(), 1);
        m_controller->setMilestoneFilter(QString{});
        m_controller->setGitBranchFilter(QStringLiteral("feature/no-match"));
        QTRY_COMPARE(m_controller->totalCount(), 0);
        m_controller->setGitBranchFilter(QString{});
        m_controller->setBlockedFilter(1);
        QTRY_COMPARE(m_controller->totalCount(), 0);
        QVERIFY(m_controller->taskDetails(taskId).contains(QStringLiteral("title")));
        QVERIFY(m_controller->setTaskCompleted(taskId, true));
        QVERIFY(m_controller->setTaskCompleted(taskId, false));
        m_controller->setBlockedFilter(-1);
        m_controller->setOverdueFilter(1);
        QTRY_COMPARE(m_controller->totalCount(), 1);
        m_controller->setOverdueFilter(-1);
        m_controller->setOriginFilter(QStringLiteral("local"));
        QTRY_COMPARE(m_controller->totalCount(), 1);
        m_controller->setPriorityFilter(QStringLiteral("low"));
        QTRY_COMPARE(m_controller->totalCount(), 0);
        m_controller->setPriorityFilter(QString{});
        QTRY_COMPARE(m_controller->totalCount(), 1);

        QVERIFY(m_controller->setTaskCompleted(taskId, true));
        QCOMPARE(m_controller->milestones().first().toMap().value(QStringLiteral("completedTaskCount")).toInt(), 1);
        QVERIFY(m_controller->saveMilestone({{QStringLiteral("id"), milestoneId},
            {QStringLiteral("title"), QStringLiteral("Edited milestone")},
            {QStringLiteral("description"), QStringLiteral("Edited details")},
            {QStringLiteral("completed"), true}}));
        QCOMPARE(m_controller->milestones().first().toMap().value(QStringLiteral("title")).toString(),
                 QStringLiteral("Edited milestone"));
        QVERIFY(m_controller->removeMilestone(milestoneId));
        QVERIFY(m_controller->taskDetails(taskId).value(QStringLiteral("milestoneId")).toString().isEmpty());
    }

