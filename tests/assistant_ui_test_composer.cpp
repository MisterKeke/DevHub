#include "assistant_ui_test.h"

void AssistantUiTest::draftUntilTurnAdmission()
{
        Harness h; QVERIFY(h.readyController()); AssistantPage page(h.controller); page.resize(850, 650); page.show();
        auto* composer = page.findChild<QPlainTextEdit*>("assistantComposer"); composer->setPlainText("retain draft");
        QTest::keyClick(composer, Qt::Key_Return); QCOMPARE(composer->toPlainText(), QStringLiteral("retain draft"));
        h.reply("thread/start", h.threadResult()); QVERIFY(composer->toPlainText().isEmpty());
        QVERIFY(!page.findChild<QPushButton*>("assistantSend")->isEnabled());
    }

void AssistantUiTest::threadFailureKeepsDraft()
{
        Harness h; QVERIFY(h.readyController()); AssistantPage page(h.controller); auto* composer = page.findChild<QPlainTextEdit*>("assistantComposer");
        composer->setPlainText("not lost"); page.findChild<QPushButton*>("assistantSend")->click();
        h.transport.deliver({{"id", h.requestId("thread/start")}, {"error", QJsonObject{{"code", -32603}, {"message", "private"}}}});
        QCOMPARE(composer->toPlainText(), QStringLiteral("not lost")); QVERIFY(!page.findChild<QLabel*>("assistantError")->text().isEmpty());
    }

void AssistantUiTest::editingDuringAdmissionPreservesNewDraft()
{
        Harness h; QVERIFY(h.readyController()); AssistantPage page(h.controller); auto* composer = page.findChild<QPlainTextEdit*>("assistantComposer");
        composer->setPlainText("original"); page.findChild<QPushButton*>("assistantSend")->click(); composer->setPlainText("next draft");
        h.reply("thread/start", h.threadResult()); QCOMPARE(composer->toPlainText(), QStringLiteral("next draft"));
    }

void AssistantUiTest::lockedSessionDisablesActionsAndPreservesDraft()
{
        Harness h; QVERIFY(h.readyController()); AssistantPage page(h.controller); auto* composer = page.findChild<QPlainTextEdit*>("assistantComposer");
        composer->setPlainText("private draft"); h.controller.setSessionAllowed(false);
        for (const auto& name : {"assistantSend", "assistantStop", "assistantNewChat", "assistantReconnect"}) QVERIFY(!page.findChild<QPushButton*>(name)->isEnabled());
        QCOMPARE(composer->toPlainText(), QStringLiteral("private draft"));
    }

void AssistantUiTest::readDisclosureControlsAndToolActivityAreExplicit()
{
        Harness h; QVERIFY(h.readyController()); AssistantPage page(h.controller);
        auto* notes = page.findChild<QCheckBox*>(QStringLiteral("assistantAllowNoteText"));
        auto* files = page.findChild<QCheckBox*>(QStringLiteral("assistantAllowFileText"));
        auto* activity = page.findChild<QLabel*>(QStringLiteral("assistantToolActivity"));
        QVERIFY(notes && files && activity);
        QVERIFY(!notes->isChecked() && !files->isChecked());
        QVERIFY(!h.controller.notesDisclosureGranted() && !h.controller.filesDisclosureGranted());
        h.controller.setContext({QStringLiteral("workspace-id"), QStringLiteral("Workspace"), QStringLiteral("C:/Workspace")});
        QVERIFY(notes->isEnabled() && files->isEnabled());
        notes->click(); QVERIFY(h.controller.notesDisclosureGranted()); QVERIFY(!h.controller.filesDisclosureGranted());
        files->click(); QVERIFY(h.controller.notesDisclosureGranted() && h.controller.filesDisclosureGranted());
        h.controller.reportToolActivity(QStringLiteral("files.read"), true);
        QVERIFY(activity->text().contains(QStringLiteral("files.read")));
        h.controller.reportToolActivity(QStringLiteral("files.read"), false, true);
        QVERIFY(activity->text().contains(QStringLiteral("success")));
        h.controller.setSessionAllowed(false);
        QVERIFY(!notes->isChecked() && !files->isChecked());
        QVERIFY(!h.controller.notesDisclosureGranted() && !h.controller.filesDisclosureGranted());
    }

void AssistantUiTest::shiftEnterAndIme()
{
        Harness h; QVERIFY(h.readyController()); AssistantPage page(h.controller); page.show(); auto* composer = page.findChild<QPlainTextEdit*>("assistantComposer");
        composer->setPlainText("draft"); composer->moveCursor(QTextCursor::End); QTest::keyClick(composer, Qt::Key_Return, Qt::ShiftModifier);
        QCOMPARE(composer->toPlainText(), QStringLiteral("draft\n")); QVERIFY(h.controller.messages().isEmpty());
        QInputMethodEvent preedit(QStringLiteral("候"), {}); QApplication::sendEvent(composer, &preedit); QTest::keyClick(composer, Qt::Key_Return);
        QVERIFY(h.controller.messages().isEmpty()); QInputMethodEvent committed; committed.setCommitString(QStringLiteral("候")); QApplication::sendEvent(composer, &committed);
        QTest::keyClick(composer, Qt::Key_Return); QCOMPARE(h.controller.messages().size(), 1);
    }

void AssistantUiTest::keyboardFocusAndActions()
{
        Harness h; QVERIFY(h.readyController()); AssistantPage page(h.controller); page.resize(900, 700); page.show(); page.activateWindow();
        auto* composer = page.findChild<QPlainTextEdit*>("assistantComposer");
        auto* send = page.findChild<QPushButton*>("assistantSend");
        auto* stop = page.findChild<QPushButton*>("assistantStop");
        auto* newChat = page.findChild<QPushButton*>("assistantNewChat");
        auto* reconnect = page.findChild<QPushButton*>("assistantReconnect");
        composer->setPlainText("Keyboard message"); composer->setFocus(); QTRY_COMPARE(QApplication::focusWidget(), composer);
        QTest::keyClick(composer, Qt::Key_Tab); QCOMPARE(QApplication::focusWidget(), send);
        QTest::keyClick(send, Qt::Key_Tab); QCOMPARE(QApplication::focusWidget(), newChat);
        QTest::keyClick(newChat, Qt::Key_Tab); QCOMPARE(QApplication::focusWidget(), reconnect);
        QTest::keyClick(reconnect, Qt::Key_Tab, Qt::ShiftModifier); QCOMPARE(QApplication::focusWidget(), newChat);
        composer->setFocus();
        QKeyEvent repeated(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, QString{}, true);
        QApplication::sendEvent(composer, &repeated); QVERIFY(h.controller.messages().isEmpty());
        QTest::keyClick(composer, Qt::Key_Return); QCOMPARE(h.controller.messages().size(), 1);
        h.reply("thread/start", h.threadResult()); h.reply("turn/start", {{"turn", turn()}});
        QVERIFY(stop->isEnabled()); QVERIFY(!send->isEnabled()); stop->setFocus();
        QTest::keyClick(stop, Qt::Key_Space); QCOMPARE(h.controller.operation(), AssistantOperation::Cancelling);
        QVERIFY(h.requestId("turn/interrupt") > 0); h.finish("interrupted");
        newChat->setFocus(); QTest::keyClick(newChat, Qt::Key_Space); QVERIFY(h.controller.messages().isEmpty());
        for (auto* button : {send, stop, newChat, reconnect}) QVERIFY(!button->accessibleName().isEmpty());
        QVERIFY(!composer->accessibleName().isEmpty());
    }

void AssistantUiTest::inputCapAndDisconnectedState()
{
        Harness h; AssistantPage page(h.controller); auto* composer = page.findChild<QPlainTextEdit*>("assistantComposer"); composer->setPlainText("draft");
        QVERIFY(!page.findChild<QPushButton*>("assistantSend")->isEnabled()); QVERIFY(h.readyController());
        composer->setPlainText(QString(65537, QChar('a'))); QVERIFY(!page.findChild<QPushButton*>("assistantSend")->isEnabled());
        QVERIFY(page.findChild<QLabel*>("assistantError")->text().contains("64 KiB"));
    }

void AssistantUiTest::navigationAndSessionOnlyRecents()
{
        devhub::application::commands::CommandRegistry registry; int selected = -1;
        devhub::presentation::assistant::AssistantNavigation::registerCommand(registry, [&](int index) { selected = index; });
        QVERIFY(registry.contains("nav.assistant")); QVERIFY(!registry.contains("nav.quickAsk"));
        QVERIFY(registry.descriptor("nav.assistant").availability.available); QVERIFY(registry.execute("nav.assistant")); QCOMPARE(selected, 9);
        QCOMPARE(registry.recentCommandIds(), QStringList{"nav.assistant"});
        selected = -1; QVERIFY(registry.execute("nav.assistant")); QCOMPARE(selected, 9);
        devhub::application::commands::CommandRegistry nextSession; QVERIFY(nextSession.recentCommandIds().isEmpty());
    }

void AssistantUiTest::plannerPaletteSearchHonorsWorkspaceAvailabilityAndPayload()
{
        devhub::application::commands::CommandRegistry registry;
        QString openedTask;
        const auto available = [](const devhub::application::commands::CommandContext& context) {
            return devhub::application::commands::CommandAvailability{context.hasWorkspace,
                context.hasWorkspace ? QString{} : QStringLiteral("Select a workspace first.")};
        };
        registry.addPayloadCommand(QStringLiteral("planner.open-task"), QStringLiteral("Planner: Open task"),
            devhub::application::commands::CommandCategory::Workspace,
            [&openedTask](const QVariant& payload) { openedTask = payload.toString(); }, available);
        devhub::application::commands::CachedSearchProvider provider(QStringLiteral("Planner tasks"));
        provider.setEntries({{QStringLiteral("Fix service startup"), QStringLiteral("Open task details · todo"),
            QStringLiteral("planner.open-task"), QStringLiteral("Planner tasks"), QStringLiteral("task-123")}});
        auto matches = provider.search(QStringLiteral("service"), registry.context());
        QCOMPARE(matches.size(), 1);
        QVERIFY(!registry.execute(matches.first().commandId, matches.first().payload));
        QVERIFY(openedTask.isEmpty());

        devhub::application::commands::CommandContext context;
        context.hasWorkspace = true;
        context.workspaceId = QStringLiteral("workspace-one");
        registry.setContext(context);
        matches = provider.search(QStringLiteral("startup"), registry.context());
        QCOMPARE(matches.size(), 1);
        QVERIFY(registry.execute(matches.first().commandId, matches.first().payload));
        QCOMPARE(openedTask, QStringLiteral("task-123"));

        context.hasWorkspace = false;
        registry.setContext(context);
        QVERIFY(!registry.execute(QStringLiteral("planner.open-task"), QStringLiteral("task-123")));
    }

