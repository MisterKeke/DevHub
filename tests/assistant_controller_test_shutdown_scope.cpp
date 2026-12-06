#include "assistant_controller_test.h"

void AssistantControllerTest::shutdownCoordinatorWaitsForParticipantAndBoundsTimeout()
{
        {
            application::events::ApplicationEventHub events;
            application::lifecycle::ApplicationLifecycle lifecycle(events);
            QVERIFY(lifecycle.transitionTo(application::lifecycle::ApplicationLifecycleState::Ready));
            SequenceIds ids; application::tasks::TaskScheduler scheduler(ids, 1);
            application::lifecycle::ShutdownCoordinator shutdown(*QCoreApplication::instance(), lifecycle,
                scheduler, events, nullptr, 100);
            QObject participant; QSignalSpy finished(&shutdown, &application::lifecycle::ShutdownCoordinator::shutdownFinished);
            shutdown.addPreQuitParticipant(&participant, [&participant](auto completion) {
                QTimer::singleShot(0, &participant, [completion = std::move(completion)] { completion(); });
            });
            shutdown.requestShutdown();
            QCOMPARE(lifecycle.state(), application::lifecycle::ApplicationLifecycleState::ShutdownRequested);
            QVERIFY(!scheduler.isAccepting());
            QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 1000);
            QCOMPARE(lifecycle.state(), application::lifecycle::ApplicationLifecycleState::Stopped);
        }
        {
            application::events::ApplicationEventHub events;
            application::lifecycle::ApplicationLifecycle lifecycle(events);
            QVERIFY(lifecycle.transitionTo(application::lifecycle::ApplicationLifecycleState::Ready));
            SequenceIds ids; application::tasks::TaskScheduler scheduler(ids, 1);
            application::lifecycle::ShutdownCoordinator shutdown(*QCoreApplication::instance(), lifecycle,
                scheduler, events, nullptr, 25);
            QObject participant; application::lifecycle::ShutdownCoordinator::Completion stale;
            shutdown.addPreQuitParticipant(&participant, [&stale](auto completion) { stale = std::move(completion); });
            QSignalSpy finished(&shutdown, &application::lifecycle::ShutdownCoordinator::shutdownFinished);
            shutdown.requestShutdown();
            QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 1000);
            QCOMPARE(lifecycle.state(), application::lifecycle::ApplicationLifecycleState::Stopped);
            stale(); QCoreApplication::processEvents();
            QCOMPARE(finished.size(), 1);
        }
    }

void AssistantControllerTest::stopFinalRaceAndNewChat()
{
        Harness h; QVERIFY(h.readyController()); QVERIFY(h.sendAndAccept()); const auto previous = h.controller.conversation().id;
        h.controller.newChat(); QCOMPARE(h.controller.conversation().id, previous); QCOMPARE(h.controller.operation(), AssistantOperation::Cancelling);
        h.finish(); QVERIFY(h.controller.conversation().id != previous); QVERIFY(h.controller.messages().isEmpty());
        QCOMPARE(h.controller.sessionConversations().size(), 1);
        QCOMPARE(h.controller.sessionConversations().front().conversation.id, previous);
        QCOMPARE(h.controller.sessionConversations().front().binding.threadId, QStringLiteral("thread-1"));
        h.reply("turn/interrupt", {}); QVERIFY(h.controller.canSend()); QVERIFY(h.controller.send("new conversation"));
        QCOMPARE(h.controller.operation(), AssistantOperation::CreatingThread);
    }

void AssistantControllerTest::crashNoAutomaticReplay()
{
        Harness h; QVERIFY(h.readyController()); QVERIFY(h.sendAndAccept()); const auto sent = h.transport.sent.size();
        emit h.transport.failed(devhub::domain::errors::AppError{}, h.transport.generation);
        QCOMPARE(h.controller.operation(), AssistantOperation::Uncertain); QCOMPARE(h.transport.sent.size(), sent);
        QCOMPARE(h.controller.messages().front().delivery, AssistantDelivery::Uncertain); QVERIFY(!h.controller.canSend());
        h.controller.retry(h.controller.messages().front().id); QCOMPARE(h.transport.sent.size(), sent);
    }

void AssistantControllerTest::contextChangeAndSessionRevocation()
{
        Harness h; h.controller.setContext({"workspace-a", "A", "C:/A"}); QVERIFY(h.readyController()); QVERIFY(h.sendAndAccept());
        h.controller.setContext({"workspace-b", "B", "C:/B"}); QCOMPARE(h.controller.conversation().context.name, QStringLiteral("A"));
        QCOMPARE(h.controller.operation(), AssistantOperation::Cancelling); h.finish("interrupted"); QVERIFY(!h.controller.canSend());
        h.controller.newChat(); QCOMPARE(h.controller.conversation().context.name, QStringLiteral("B"));
        h.controller.setSessionAllowed(false, true); QVERIFY(h.controller.messages().isEmpty()); QVERIFY(!h.controller.canSend());
        QVERIFY(h.controller.sessionConversations().isEmpty());
    }

void AssistantControllerTest::shutdownInterruptsBeforeStoppingAndRejectsLateWork()
{
        MemoryConversationRepository repository; Harness h({}, {}, &repository);
        h.controller.setPersistenceContext(QStringLiteral("local-account"), true);
        QVERIFY(h.readyController()); QVERIFY(h.sendAndAccept(QStringLiteral("shutdown marker")));
        QSignalSpy revoked(&h.controller, &AssistantController::accessRevoked);
        QSignalSpy stopped(&h.controller, &AssistantController::shutdownFinished);
        bool completed = false;
        h.controller.beginShutdown([&completed] { completed = true; });
        QCOMPARE(revoked.size(), 1); QVERIFY(!h.controller.canSend());
        QCOMPARE(h.transport.stops, 0);
        QCOMPARE(h.transport.lastRequest(QStringLiteral("turn/interrupt")).value("method"), QJsonValue("turn/interrupt"));
        h.finish(QStringLiteral("interrupted"));
        QVERIFY(completed); QCOMPARE(stopped.size(), 1); QCOMPARE(h.transport.stops, 1);
        QVERIFY(!h.controller.canSend());
        QCOMPARE(repository.rows.back().lastTurnStatus, QStringLiteral("interrupted"));
        const auto messages = h.controller.messages().size();
        h.delta(QStringLiteral("late callback")); QCOMPARE(h.controller.messages().size(), messages);
    }

void AssistantControllerTest::lockRevokesAssistantWithoutDeletingCodexAssociation()
{
        MemoryConversationRepository repository; Harness h({}, {}, &repository);
        h.controller.setPersistenceContext(QStringLiteral("local-account"), true);
        QVERIFY(h.readyController()); QVERIFY(h.sendAndAccept());
        const auto access = h.controller.accessGeneration();
        h.controller.setSessionAllowed(false, true);
        QVERIFY(h.controller.accessGeneration() > access); QVERIFY(h.controller.messages().isEmpty());
        QVERIFY(!h.controller.canSend()); QCOMPARE(repository.rows.size(), 1);
        QCOMPARE(h.transport.stops, 0);
        h.finish(QStringLiteral("interrupted"));
        QCOMPARE(h.transport.stops, 1); QCOMPARE(repository.rows.size(), 1);
        h.controller.setSessionAllowed(true); QVERIFY(h.controller.setupAllowed());
    }

void AssistantControllerTest::cancellationWatchdog()
{
        AssistantLimits limits; limits.cancellationMilliseconds = 30; Harness h(limits); QVERIFY(h.readyController()); QVERIFY(h.sendAndAccept());
        h.controller.stopTurn(); QTRY_COMPARE_WITH_TIMEOUT(h.transport.stops, 1, 1000); QCOMPARE(h.controller.operation(), AssistantOperation::Uncertain);
    }

