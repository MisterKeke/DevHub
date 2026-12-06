#include "planner_test.h"

void PlannerTest::activityHistoryTracksPersistedChangesAndReviewedGitLinks()
{
        domain::planner::PlannerTask draft;
        draft.title = QStringLiteral("Authentication");
        auto task = m_service->createTask(m_workspaceA, draft);
        QVERIFY(task);
        auto activity = m_activityService->listEvents(m_workspaceA, task.value().id);
        QVERIFY(activity);
        QCOMPARE(activity.value().size(), 1);
        QCOMPARE(activity.value().first().eventType, QStringLiteral("task.created"));
        QVERIFY(QJsonDocument::fromJson(activity.value().first().metadataJson.toUtf8()).isObject());

        const QString reference = application::planner::PlannerActivityService::taskReference(task.value().id);
        QString compactId = task.value().id;
        compactId.remove(QLatin1Char('-'));
        QCOMPARE(reference, QStringLiteral("DEVHUB-%1").arg(compactId.toUpper()));
        QVERIFY(application::planner::PlannerActivityService::messageReferencesTask(
            QStringLiteral("Fix %1: add validation").arg(reference), task.value().id));
        QVERIFY(!application::planner::PlannerActivityService::messageReferencesTask(
            QStringLiteral("X%1: unrelated context").arg(reference), task.value().id));

        auto moved = m_service->moveTask(m_workspaceA, task.value().id, 1,
            domain::planner::PlannerStatus::InProgress);
        QVERIFY(moved);
        activity = m_activityService->listEvents(m_workspaceA, task.value().id);
        QVERIFY(activity);
        QCOMPARE(activity.value().size(), 2);
        const auto statusEvent = std::find_if(activity.value().cbegin(), activity.value().cend(),
            [](const auto& event) { return event.eventType == QStringLiteral("task.status"); });
        QVERIFY(statusEvent != activity.value().cend());
        QVERIFY(statusEvent->metadataJson.contains(QStringLiteral("in_progress")));

        QSqlQuery failEvent(m_database->database());
        QVERIFY(failEvent.exec(QStringLiteral(
            "CREATE TRIGGER fail_activity_event BEFORE INSERT ON planner_activity_events "
            "WHEN NEW.event_type='task.priority' BEGIN SELECT RAISE(ABORT,'activity write rejected'); END")));
        auto failedUpdate = moved.value();
        failedUpdate.priority = QStringLiteral("high");
        QVERIFY(!m_service->updateTask(failedUpdate, 2));
        auto unchanged = m_service->getTask(m_workspaceA, task.value().id);
        QVERIFY(unchanged);
        QCOMPARE(unchanged.value().priority, QStringLiteral("medium"));
        QVERIFY(failEvent.exec(QStringLiteral("DROP TRIGGER fail_activity_event")));

        auto descriptionUpdate = unchanged.value();
        descriptionUpdate.description = QStringLiteral("private task description");
        auto descriptionSaved = m_service->updateTask(descriptionUpdate, 2);
        QVERIFY(descriptionSaved);
        activity = m_activityService->listEvents(m_workspaceA, task.value().id);
        QVERIFY(std::any_of(activity.value().cbegin(), activity.value().cend(), [](const auto& row) {
            return row.eventType == QStringLiteral("task.updated")
                && row.description == QStringLiteral("Task text changed")
                && !row.metadataJson.contains(QStringLiteral("private task description"));
        }));

        application::git::GitCommit commit;
        commit.objectId = QString(40, QLatin1Char('a'));
        commit.abbreviatedObjectId = commit.objectId.left(12);
        commit.subject = QStringLiteral("Add login validation");
        commit.message = QStringLiteral("DEVHUB-0123456789ABCDEF0123456789ABCDEF Add login validation");
        commit.author = QStringLiteral("DevHub Test");
        commit.authoredAt = QDateTime::fromString(QStringLiteral("2024-01-02T03:04:05Z"), Qt::ISODate);
        commit.committedAt = QDateTime::fromString(QStringLiteral("2024-01-02T03:05:05Z"), Qt::ISODate);
        auto linkedCommit = m_activityService->linkGitCommit(m_workspaceA, task.value().id, commit, QStringLiteral("manual"));
        QVERIFY2(linkedCommit, qPrintable(linkedCommit.error().technicalMessage));
        QVERIFY(m_activityService->linkGitCommit(m_workspaceA, task.value().id, commit, QStringLiteral("manual")));
        auto links = m_activityService->listGitCommits(m_workspaceA, task.value().id);
        QVERIFY(links);
        QCOMPARE(links.value().size(), 1);
        QCOMPARE(links.value().first().availability, QStringLiteral("reachable"));
        QCOMPARE(links.value().first().committedAtUtc.toUTC(), commit.committedAt.toUTC());
        activity = m_activityService->listEvents(m_workspaceA, task.value().id);
        QVERIFY(activity);
        QCOMPARE(std::count_if(activity.value().cbegin(), activity.value().cend(), [](const auto& row) {
            return row.eventType == QStringLiteral("git.commit");
        }), 1);
        const auto gitEvent = *std::find_if(activity.value().cbegin(), activity.value().cend(), [](const auto& row) {
            return row.eventType == QStringLiteral("git.commit");
        });
        QCOMPARE(gitEvent.occurredAtUtc.toUTC(), commit.authoredAt.toUTC());
        QVERIFY(gitEvent.observedAtUtc.isValid());
        QVERIFY(gitEvent.observedAtUtc > gitEvent.occurredAtUtc);

        QVERIFY(m_activityService->setGitCommitAvailability(
            m_workspaceA, task.value().id, commit.objectId, QStringLiteral("unavailable")));
        QCOMPARE(m_activityService->listGitCommits(m_workspaceA, task.value().id).value().first().availability,
                 QStringLiteral("unavailable"));
        activity = m_activityService->listEvents(m_workspaceA, task.value().id);
        QVERIFY(std::any_of(activity.value().cbegin(), activity.value().cend(), [](const auto& row) {
            return row.eventType == QStringLiteral("git.commit.availability");
        }));
        QVERIFY(m_activityService->setGitCommitAvailability(
            m_workspaceA, task.value().id, commit.objectId, QStringLiteral("reachable")));

        QVERIFY(m_activityService->unlinkGitCommit(m_workspaceA, task.value().id, commit.objectId));
        QVERIFY(m_activityService->listGitCommits(m_workspaceA, task.value().id).value().isEmpty());
        activity = m_activityService->listEvents(m_workspaceA, task.value().id);
        QVERIFY(std::any_of(activity.value().cbegin(), activity.value().cend(), [](const auto& row) {
            return row.eventType == QStringLiteral("git.commit.unlinked");
        }));

        domain::planner::PlannerTask importedDraft;
        importedDraft.title = QStringLiteral("Independent import");
        importedDraft.sourceProfileIdentity = QStringLiteral("source-profile");
        importedDraft.sourceTaskId = QStringLiteral("42");
        auto imported = m_service->importTask(m_workspaceA, importedDraft);
        QVERIFY(imported);
        QVERIFY(m_activityService->listEvents(m_workspaceA, imported.value().id).value().isEmpty());

        domain::planner::PlannerTask otherDraft;
        otherDraft.title = QStringLiteral("Other workspace task");
        auto other = m_service->createTask(m_workspaceB, otherDraft);
        QVERIFY(other);
        QVERIFY(m_activityService->listEvents(m_workspaceA, other.value().id).value().isEmpty());
    }

void PlannerTest::linkedServiceActionsKeepBoundedWorkspaceScopedHistory()
{
        domain::planner::PlannerTask draft;
        draft.title = QStringLiteral("Build the application");
        draft.linkedServiceId = QStringLiteral("11111111-1111-4111-8111-111111111111");
        auto task = m_service->createTask(m_workspaceA, draft);
        QVERIFY2(task, task ? "" : qPrintable(task.error().technicalMessage));
        QCOMPARE(task.value().linkedServiceId, draft.linkedServiceId);
        QVERIFY(!m_service->beginActionRun(m_workspaceB, task.value().id,
            QStringLiteral("service.start:%1").arg(draft.linkedServiceId)));
        QVERIFY(!m_service->beginActionRun(m_workspaceA, task.value().id, QStringLiteral("arbitrary.command")));

        auto first = m_service->beginActionRun(m_workspaceA, task.value().id,
            QStringLiteral("service.start:%1").arg(draft.linkedServiceId),
            QStringLiteral("service:%1:stdout").arg(draft.linkedServiceId));
        QVERIFY(first);
        QVERIFY(m_service->finishActionRun(m_workspaceA, task.value().id, first.value().id,
                                           false, QString(700, QLatin1Char('x'))));
        auto history = m_service->listActionRuns(m_workspaceA, task.value().id);
        QVERIFY(history);
        QCOMPARE(history.value().size(), 1);
        QCOMPARE(history.value().first().logReference, QStringLiteral("service:%1:stdout").arg(draft.linkedServiceId));
        QVERIFY(history.value().first().succeeded.has_value());
        QCOMPARE(*history.value().first().succeeded, false);
        QCOMPARE(history.value().first().errorSummary.size(), 512);
        QVERIFY(history.value().first().finishedAtUtc.isValid());

        for (int i = 0; i < 22; ++i) {
            auto run = m_service->beginActionRun(m_workspaceA, task.value().id,
                QStringLiteral("service.start:%1").arg(draft.linkedServiceId));
            QVERIFY2(run, run ? "" : qPrintable(run.error().technicalMessage));
            QVERIFY(m_service->finishActionRun(m_workspaceA, task.value().id, run.value().id,
                                               true));
        }
        history = m_service->listActionRuns(m_workspaceA, task.value().id, 1000);
        QVERIFY(history);
        QCOMPARE(history.value().size(), 20);
        QVERIFY(m_service->listActionRuns(m_workspaceB, task.value().id).value().isEmpty());
    }

