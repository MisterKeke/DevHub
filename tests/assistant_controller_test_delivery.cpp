#include "assistant_controller_test.h"

void AssistantControllerTest::accountRefreshAndNativeUnloadedTurnDoNotMakeDeliveryUncertain()
{
        Harness h({}, {}, nullptr, "0.162.0-alpha.17.2"); QVERIFY(h.readyController());
        QVERIFY(h.controller.send("fixture prompt")); h.reply("thread/start", h.threadResult());
        QCOMPARE(h.controller.operation(), AssistantOperation::Submitting);
        QVERIFY(h.client.readAccount());
        h.transport.event("account/updated", {{"authMode", "chatgpt"}, {"planType", "plus"}});
        QVERIFY(h.controller.errorText().isEmpty());
        auto live = turn(); live.insert("itemsView", "notLoaded"); h.reply("turn/start", {{"turn", live}});
        QCOMPARE(h.controller.operation(), AssistantOperation::Submitting);
        h.transport.event("turn/started", {{"threadId", "thread-1"}, {"turn", live}});
        h.delta("streamed answer");
        auto completed = turn("turn-1", "completed", QJsonArray{agent("agent-1", "streamed answer")}); completed.insert("itemsView", "summary");
        h.transport.event("turn/completed", {{"threadId", "thread-1"}, {"turn", completed}});
        QCOMPARE(h.controller.messages().size(), 1);
        h.reply("account/read", chatGptAccount());
        QCOMPARE(h.controller.operation(), AssistantOperation::Idle);
        QCOMPARE(h.controller.messages().size(), 2);
        QCOMPARE(h.controller.messages().first().delivery, AssistantDelivery::Completed);
        QCOMPARE(h.controller.messages().last().source, QStringLiteral("streamed answer"));
        QVERIFY(h.controller.errorText().isEmpty()); QVERIFY(h.controller.canSend());
        QCOMPARE(h.transport.stops, 0);
    }

void AssistantControllerTest::partiallyAcceptedSendPersistsUncertaintyWithoutReplay()
{
        MemoryConversationRepository repository; Harness h({}, {}, &repository);
        h.controller.setPersistenceContext(QStringLiteral("local-account"), true);
        QVERIFY(h.readyController()); QVERIFY(h.controller.send("may have been accepted")); h.reply("thread/start", h.threadResult());
        h.reply("turn/start", {{"turn", turn()}});
        QCOMPARE(repository.rows.size(), 1); QCOMPARE(repository.rows.front().lastTurnStatus, QStringLiteral("accepted"));
        const auto requests = h.transport.sent.size();
        emit h.transport.failed(AppError::failure(ErrorCode::CodexConnectionLost,
            ErrorCategory::Process, QStringLiteral("fixture disconnect"), {}, QStringLiteral("test")), h.transport.generation);
        QCOMPARE(h.controller.operation(), AssistantOperation::Uncertain);
        QCOMPARE(repository.rows.front().lastTurnStatus, QStringLiteral("uncertain"));
        QCOMPARE(h.transport.sent.size(), requests);
    }

void AssistantControllerTest::synchronousTransportCompletion()
{
        Harness h; QVERIFY(h.readyController()); QSignalSpy admitted(&h.controller, &AssistantController::sendAdmitted);
        h.transport.onSend = [&](const QJsonObject& request) {
            if (request.value("method") == "thread/start") h.transport.reply(request.value("id").toInteger(), h.threadResult());
            if (request.value("method") == "turn/start") h.transport.reply(request.value("id").toInteger(), {{"turn", turn("turn-1", "completed", QJsonArray{agent("agent-1", "inline answer")})}});
        };
        QVERIFY(h.controller.send("inline request")); QCOMPARE(admitted.size(), 1); QCOMPARE(h.controller.operation(), AssistantOperation::Idle);
        QCOMPARE(h.controller.messages().size(), 2); QCOMPARE(h.controller.messages().front().delivery, AssistantDelivery::Completed);
        QCOMPARE(h.controller.messages().last().source, QStringLiteral("inline answer"));
    }

void AssistantControllerTest::rejectedAdmissionAndPreacceptRetry()
{
        Harness h; QVERIFY(h.readyController()); QVERIFY(h.controller.send("keep draft"));
        h.transport.deliver({{"id", h.requestId("thread/start")}, {"error", QJsonObject{{"code", -32603}, {"message", "private error"}}}});
        QCOMPARE(h.controller.operation(), AssistantOperation::Idle); const auto id = h.controller.messages().front().id;
        QVERIFY(h.controller.canRetry(id)); QCOMPARE(h.controller.messages().front().delivery, AssistantDelivery::NotSent);
        QVERIFY(!h.controller.errorText().contains("private")); QSignalSpy admitted(&h.controller, &AssistantController::sendAdmitted);
        h.controller.retry(id); h.reply("thread/start", h.threadResult()); QCOMPARE(admitted.size(), 1);
        QCOMPARE(h.controller.messages().size(), 1); QCOMPARE(h.controller.messages().front().id, id);
    }

void AssistantControllerTest::coalescesItemsAndReconcilesFinal()
{
        Harness h; QVERIFY(h.readyController()); QVERIFY(h.sendAndAccept()); QSignalSpy changed(&h.controller, &AssistantController::messageChanged);
        h.item("item/started", agent()); for (int i = 0; i < 10; ++i) h.delta("a"); QCOMPARE(changed.size(), 0);
        QTRY_COMPARE_WITH_TIMEOUT(changed.size(), 1, 1000); QCOMPARE(h.controller.messages().last().source, QStringLiteral("aaaaaaaaaa"));
        h.item("item/completed", agent("agent-1", "canonical final")); QCOMPARE(changed.size(), 2);
        h.finish("completed", QJsonArray{agent("agent-1", "canonical final")});
        QCOMPARE(h.controller.messages().size(), 2); QCOMPARE(h.controller.messages().last().source, QStringLiteral("canonical final"));
        QVERIFY(h.controller.messages().last().final); QCOMPARE(h.controller.messages().last().delivery, AssistantDelivery::Completed); QVERIFY(h.controller.canSend());
        h.delta("late"); QCOMPARE(h.controller.messages().last().source, QStringLiteral("canonical final"));
    }

void AssistantControllerTest::completionBeforeAcknowledgement()
{
        Harness h; QVERIFY(h.readyController()); QVERIFY(h.controller.send("early")); h.reply("thread/start", h.threadResult());
        h.delta("before acknowledgement"); h.finish(); QCOMPARE(h.controller.messages().size(), 1);
        h.reply("turn/start", {{"turn", turn()}}); QCOMPARE(h.controller.messages().size(), 2);
        QCOMPARE(h.controller.messages().last().source, QStringLiteral("before acknowledgement"));
        QCOMPARE(h.controller.messages().last().delivery, AssistantDelivery::Completed); QVERIFY(h.controller.canSend());
    }

void AssistantControllerTest::separateItemsAndHiddenReasoning()
{
        Harness h; QVERIFY(h.readyController()); QVERIFY(h.sendAndAccept());
        h.delta("one", "item-one"); h.delta("two", "item-two"); h.item("item/started", {{"type", "reasoning"}, {"id", "internal"}, {"summary", QJsonArray{}}, {"content", QJsonArray{}}});
        h.finish(); QCOMPARE(h.controller.messages().size(), 3); QCOMPARE(h.controller.messages().at(1).source, QStringLiteral("one"));
        QCOMPARE(h.controller.messages().at(2).source, QStringLiteral("two")); QVERIFY(h.controller.messages().at(1).id != h.controller.messages().at(2).id);
    }

void AssistantControllerTest::caps_data()
{ QTest::addColumn<QString>("kind"); for (const auto* name : {"user", "assistant", "transcript", "cards"}) QTest::newRow(name) << QString::fromLatin1(name); }

void AssistantControllerTest::caps()
{
        QFETCH(QString, kind); AssistantLimits limits;
        if (kind == "user") limits.userBytes = 3;
        if (kind == "assistant") limits.assistantBytes = 5;
        if (kind == "transcript") limits.transcriptBytes = 6;
        if (kind == "cards") limits.messages = 2;
        Harness h(limits); QVERIFY(h.readyController());
        if (kind == "user") { QVERIFY(!h.controller.send("many bytes")); QVERIFY(h.controller.messages().isEmpty()); return; }
        QVERIFY(h.sendAndAccept("hi")); h.delta(kind == "cards" ? "one" : "large text");
        if (kind == "cards") h.delta("second", "second");
        QVERIFY(!h.controller.canSend()); QCOMPARE(h.controller.operation(), AssistantOperation::Cancelling);
        QVERIFY(!h.transport.lastRequest("turn/interrupt").isEmpty()); QVERIFY(!h.controller.errorText().isEmpty());
        if (kind != "cards") QVERIFY(h.controller.messages().last().truncated);
    }

void AssistantControllerTest::historyBeforeAcceptedRetry()
{
        Harness h; QVERIFY(h.readyController()); QVERIFY(h.sendAndAccept()); h.finish("interrupted");
        const auto id = h.controller.messages().front().id; QVERIFY(h.controller.canRetry(id)); const auto sent = h.transport.sent.size();
        h.controller.retry(id); QCOMPARE(h.controller.operation(), AssistantOperation::Reconciling);
        QCOMPARE(h.transport.sent.size(), sent + 1); QCOMPARE(h.transport.sent.last().value("method"), QJsonValue("thread/read"));
        h.reply("thread/read", {{"thread", h.thread("thread-1", QJsonArray{turn("turn-1", "interrupted")})}});
        QVERIFY(h.controller.retryIsNewTurn(id)); QCOMPARE(h.transport.sent.size(), sent + 1);
        h.controller.retry(id); QCOMPARE(h.transport.sent.last().value("method"), QJsonValue("turn/start"));
    }

