#include "assistant_ui_test.h"

void AssistantUiTest::restoredConversationKeepsComposerVisible_data()
{
        QTest::addColumn<QString>("timing"); QTest::addColumn<int>("turnCount");
        for (const auto* timing : {"before-view", "before-show", "after-show"})
            for (const int turns : {2, 12})
                QTest::newRow(qPrintable(QString("%1-%2-turns").arg(timing).arg(turns))) << QString::fromLatin1(timing) << turns;
    }

void AssistantUiTest::restoredConversationKeepsComposerVisible()
{
        QFETCH(QString, timing); QFETCH(int, turnCount);
        MemoryConversationRepository repository;
        {
            Harness original({}, {}, &repository, "0.162.0-alpha.17.2");
            original.controller.setPersistenceContext("local-account", true); QVERIFY(original.readyController());
            QVERIFY(original.sendAndAccept("Hello")); original.finish();
        }
        Harness h({}, {}, &repository, "0.162.0-alpha.17.2");
        repository.rows.first().binding.codexHomeKey = QString::fromLatin1(
            QCryptographicHash::hash(h.scratch.path().toUtf8(), QCryptographicHash::Sha256).toHex());
        h.controller.setPersistenceContext("local-account", true); QVERIFY(h.readyController());
        QCOMPARE(h.controller.operation(), AssistantOperation::Restoring);
        QJsonArray history;
        for (int i = 0; i < turnCount; ++i) {
            const auto id = QString::number(i);
            const QJsonObject user{{"type", "userMessage"}, {"id", "user-" + id}, {"content", QJsonArray{
                QJsonObject{{"type", "text"}, {"text", i == 0 ? "Hello" : "What can you do inside DevHub?"}}}}};
            const QString answer = i == 0 ? QString("Hello! What would you like to work on?")
                : QString("Inside DevHub, I can help with the selected workspace by:\n\n"
                    "- Finding files and reading their contents\n- Checking Git status, branches, and recent history\n"
                    "- Reading and searching workspace notes\n- Checking which managed services are running\n\n"
                    "Some actions need your approval, such as editing a note, starting or stopping a service, or opening another workspace.");
            history.append(turn("turn-" + id, "completed", QJsonArray{user, agent("agent-" + id, answer)}));
        }
        const auto restore = [&] { h.reply("thread/resume", h.threadResult(h.thread("thread-1", history))); };
        QWidget legacyRoot; legacyRoot.setAttribute(Qt::WA_DontShowOnScreen);
        auto* legacyLayout = new QVBoxLayout(&legacyRoot);
        auto* stack = new devhub::presentation::widgets::CurrentPageStack(&legacyRoot); legacyLayout->addWidget(stack);
        auto* hiddenModule = new QWidget; auto* hiddenLayout = new QVBoxLayout(hiddenModule);
        auto* hiddenText = new QLabel(QString("Hidden module with wrapped content. ").repeated(500), hiddenModule);
        hiddenText->setWordWrap(true); hiddenLayout->addWidget(hiddenText); hiddenModule->setMinimumSize(1000, 1800);
        stack->addWidget(hiddenModule);
        QDialog window(&legacyRoot); window.setAttribute(Qt::WA_DontShowOnScreen);
        window.resize(1120, 760); window.setMinimumSize(720, 520);
        auto* layout = new QVBoxLayout(&window); layout->setContentsMargins(0, 0, 0, 0);
        if (timing == "before-view") restore();
        auto* page = new AssistantPage(h.controller, stack); stack->addWidget(page);
        if (timing == "before-show") restore();
        layout->addWidget(stack); stack->setCurrentWidget(page);
        window.show(); QTest::qWait(60);
        if (timing == "after-show") restore();
        QTest::qWait(100); QCOMPARE(h.controller.messages().size(), turnCount * 2);
        // Parent layouts ask the QWidgetItem, which can bypass widget virtuals
        // and query the installed stack layout directly.
        QCOMPARE(layout->itemAt(0)->heightForWidth(window.width()), page->heightForWidth(window.width()));
        QVERIFY2(page->sizeHint().height() <= 760, qPrintable(QString("Restored history requests a %1-pixel page, exceeding the default 760-pixel window")
            .arg(page->sizeHint().height())));
        auto* composer = page->findChild<QPlainTextEdit*>("assistantComposer");
        const auto checkComposer = [&] {
            const QRect bounds(composer->mapTo(&window, QPoint{}), composer->size());
            QVERIFY2(window.rect().contains(bounds), qPrintable(QString("Composer bottom %1 exceeds window height %2; page height %3, minimum %4, height-for-width %5")
                .arg(bounds.bottom()).arg(window.height()).arg(page->height()).arg(page->minimumSizeHint().height()).arg(page->heightForWidth(page->width()))));
            QCOMPARE(window.size(), QSize(1120, 760));
            auto* scroll = page->findChild<QScrollArea*>("assistantTranscript");
            QVERIFY(scroll->verticalScrollBar()->maximum() > 0);
            QCOMPARE(scroll->horizontalScrollBar()->maximum(), 0);
        };
        const auto snapshot = qEnvironmentVariable("DEVHUB_ASSISTANT_RESTORE_SNAPSHOT");
        if (!snapshot.isEmpty() && timing == "before-show") QVERIFY(window.grab().save(snapshot + QString("-%1.png").arg(turnCount)));
        checkComposer(); window.hide(); QTest::qWait(30); window.show(); QTest::qWait(60); checkComposer();
        composer->setFocus(); QTest::keyClicks(composer, "A follow-up after restarting");
        QCOMPARE(composer->toPlainText(), QString("A follow-up after restarting"));
        QVERIFY(page->findChild<QPushButton*>("assistantSend")->isEnabled());
        page->findChild<QPushButton*>("assistantSend")->click();
        h.reply("turn/start", {{"turn", turn("live-turn")}});
        h.transport.event("item/agentMessage/delta", {{"threadId", "thread-1"}, {"turnId", "live-turn"},
            {"itemId", "live-answer"}, {"delta", "A new answer following the restored conversation.\n\nMore details are available."}});
        QTest::qWait(80);
        h.transport.event("turn/completed", {{"threadId", "thread-1"}, {"turn", turn("live-turn", "completed")}});
        QTest::qWait(80); checkComposer();
    }

void AssistantUiTest::messageLayoutKeepsComposerVisible_data()
{
        QTest::addColumn<QSize>("windowSize"); QTest::addColumn<bool>("longAnswer");
        for (const auto& size : {QSize(720, 520), QSize(900, 700), QSize(1484, 900)})
            for (const bool longAnswer : {false, true})
                QTest::newRow(qPrintable(QString("%1x%2-%3").arg(size.width()).arg(size.height()).arg(longAnswer ? "long" : "short")))
                    << size << longAnswer;
    }

void AssistantUiTest::messageLayoutKeepsComposerVisible()
{
        QFETCH(QSize, windowSize); QFETCH(bool, longAnswer);
        Harness h; QVERIFY(h.readyController());
        QDialog window; auto* layout = new QVBoxLayout(&window); layout->setContentsMargins(0, 0, 0, 0);
        auto* stack = new devhub::presentation::widgets::CurrentPageStack(&window); layout->addWidget(stack);
        auto* hiddenModule = new QWidget; auto* hiddenLayout = new QVBoxLayout(hiddenModule);
        auto* wrapped = new QLabel(QString("Hidden module text that must not determine the Assistant window height. ").repeated(500), hiddenModule);
        wrapped->setWordWrap(true); hiddenLayout->addWidget(wrapped); stack->addWidget(hiddenModule);
        auto* page = new AssistantPage(h.controller); stack->addWidget(page);
        stack->setCurrentWidget(page);
        QCOMPARE(stack->hasHeightForWidth(), page->hasHeightForWidth());
        QCOMPARE(stack->heightForWidth(windowSize.width()), page->heightForWidth(windowSize.width()));
        window.resize(windowSize); window.show(); QTest::qWait(40);
        QVERIFY(h.sendAndAccept("Hello"));
        QTest::qWait(40);
        const QString answer = longAnswer ? QString("A paragraph that wraps onto several lines in a narrow window.\n\n").repeated(120)
            : QString("Hello! What would you like to work on?");
        h.delta(answer); QTest::qWait(80); h.finish(); QTest::qWait(80);
        QCOMPARE(window.size(), windowSize);
        const auto snapshot = qEnvironmentVariable("DEVHUB_ASSISTANT_CHAT_SNAPSHOT");
        if (!snapshot.isEmpty() && windowSize == QSize(900, 700))
            QVERIFY(window.grab().save(snapshot + (longAnswer ? "-long.png" : "-short.png")));
        for (const auto* name : {"assistantComposer", "assistantSend"}) {
            auto* control = page->findChild<QWidget*>(name); QVERIFY(control);
            QVERIFY(window.rect().contains(QRect(control->mapTo(&window, QPoint{}), control->size())));
        }
        auto* user = page->findChild<QWidget*>("assistantMessageUser"); QVERIFY(user);
        QVERIFY2(user->height() < 150, qPrintable(QString("Short user bubble is %1 pixels tall (minimum hint %2)")
            .arg(user->height()).arg(user->minimumSizeHint().height())));
        auto* transcript = page->findChild<QScrollArea*>("assistantTranscript");
        QCOMPARE(transcript->horizontalScrollBar()->maximum(), 0);
        if (!longAnswer) {
            auto* reply = page->findChild<QWidget*>("assistantMessageAssistant"); QVERIFY(reply);
            QVERIFY2(reply->height() < 150, qPrintable(QString("Short reply bubble is %1 pixels tall").arg(reply->height())));
        } else {
            QVERIFY(transcript->verticalScrollBar()->maximum() > 0);
        }
        auto* composer = page->findChild<QPlainTextEdit*>("assistantComposer");
        composer->setFocus(); QTest::keyClicks(composer, "Follow-up message");
        QCOMPARE(composer->toPlainText(), QString("Follow-up message"));
        QVERIFY(page->findChild<QPushButton*>("assistantSend")->isEnabled());
        window.resize(720, 520); QTest::qWait(40); QCOMPARE(window.size(), QSize(720, 520));
        QVERIFY(window.rect().contains(QRect(composer->mapTo(&window, QPoint{}), composer->size())));
    }

void AssistantUiTest::reconnectReplacesUncertainMessageCardsWithoutDuplicates()
{
        Harness h({}, {}, nullptr, "0.162.0-alpha.17.2"); QVERIFY(h.readyController());
        AssistantPage page(h.controller); page.resize(850, 520); page.show();
        QVERIFY(h.sendAndAccept("question")); h.delta("answer");
        auto invalid = turn("turn-1", "completed"); invalid.insert("itemsView", "unknown");
        h.transport.event("turn/completed", {{"threadId", "thread-1"}, {"turn", invalid}});
        QCOMPARE(page.findChildren<SafeMarkdownBrowser*>().size(), 2);
        page.findChild<QPushButton*>("assistantReconnect")->click(); QVERIFY(h.readyController());
        const QJsonObject user{{"type", "userMessage"}, {"id", "user-1"}, {"content", QJsonArray{QJsonObject{{"type", "text"}, {"text", "question"}}}}};
        h.reply("thread/resume", h.threadResult(h.thread("thread-1", QJsonArray{turn("turn-1", "completed", QJsonArray{user, agent("agent-1", "answer")})})));
        QCOMPARE(page.findChildren<SafeMarkdownBrowser*>().size(), 2);
        page.findChild<QPlainTextEdit*>("assistantComposer")->setPlainText("next question");
        QVERIFY(page.findChild<QPushButton*>("assistantSend")->isEnabled());
        QVERIFY(!page.findChild<QLabel*>("assistantStatus")->text().contains("uncertain"));
        for (const auto& message : h.controller.messages()) QCOMPARE(message.delivery, AssistantDelivery::Completed);
    }

void AssistantUiTest::installedNativeReconnectWithVisibleChat()
{
        const auto executable = qEnvironmentVariable("DEVHUB_READONLY_CODEX_EXE");
        if (executable.isEmpty()) QSKIP("Opt-in read-only native account/profile/catalog check; no prompt or login.");
        QTemporaryDir scratch; QVERIFY(scratch.isValid());
        devhub::infrastructure::codex::CodexProcess process;
        devhub::infrastructure::codex::CodexClient client(process);
        devhub::infrastructure::codex::CodexExecutableLocator locator;
        FixedClock clock; SequenceIds ids;
        QVERIFY(client.configureDynamicTools(devhub::application::assistant::AssistantToolRuntime::experimentalToolSpecifications()));
        AssistantController controller(client, clock, ids, scratch.path(),
            devhub::infrastructure::codex::CodexRuntimeProfile::launchArguments().value(),
            codexBaseEnvironment(QProcessEnvironment::systemEnvironment()));
        controller.applyConfiguration({executable, {}});
        QObject::connect(&controller, &AssistantController::executableProbeRequested, &locator, &devhub::infrastructure::codex::CodexExecutableLocator::locate);
        QObject::connect(&controller, &AssistantController::cancelProbeRequested, &locator, &devhub::infrastructure::codex::CodexExecutableLocator::cancel);
        QObject::connect(&locator, &devhub::infrastructure::codex::CodexExecutableLocator::executableFound, &controller, &AssistantController::executableFound);
        QObject::connect(&locator, &devhub::infrastructure::codex::CodexExecutableLocator::probeFailed, &controller, &AssistantController::probeFailed);
        AssistantApprovalCoordinator approvals; controller.setApprovalCoordinator(&approvals);
        AssistantPage page(controller); page.resize(850, 520); page.show();
        auto* reconnect = page.findChild<QPushButton*>("assistantReconnect");
        int startingReconnects = 0;
        bool startingReconnectQueued = false;
        QObject::connect(&controller, &AssistantController::stateChanged, &page, [&] {
            if (controller.connection() != AssistantConnectionState::Starting || startingReconnects >= 3 || startingReconnectQueued) return;
            startingReconnectQueued = true;
            QTimer::singleShot(0, &page, [&] {
                startingReconnectQueued = false;
                if (controller.connection() != AssistantConnectionState::Starting) return;
                ++startingReconnects; reconnect->click();
            });
        });
        page.activate();
        auto* composer = page.findChild<QPlainTextEdit*>("assistantComposer"); composer->setPlainText("Unsent draft");
        for (int attempt = 0; attempt < 4; ++attempt) {
            QTRY_VERIFY_WITH_TIMEOUT(controller.canSend(), 15000);
            QCOMPARE(composer->toPlainText(), QStringLiteral("Unsent draft"));
            QVERIFY(page.findChild<QPushButton*>("assistantSend")->isEnabled());
            if (attempt != 3) reconnect->click();
        }
        QCOMPARE(startingReconnects, 3);
        bool stopped = false; controller.beginShutdown([&] { stopped = true; });
        QTRY_VERIFY_WITH_TIMEOUT(stopped, 10000);
    }

void AssistantUiTest::alphaFixtureReadyEnablesSend()
{
        // This is a UI fixture, not measured evidence for a native executable.
        Harness h({}, {}, nullptr, "0.162.0-alpha.17.2"); QVERIFY(h.readyController());
        AssistantPage page(h.controller); page.resize(850, 520); page.show();
        auto* composer = page.findChild<QPlainTextEdit*>("assistantComposer");
        auto* send = page.findChild<QPushButton*>("assistantSend"); QVERIFY(!send->isEnabled());
        composer->setPlainText("User chose to send this text"); QVERIFY(send->isEnabled());
        send->click(); QVERIFY(!h.transport.lastRequest("thread/start").isEmpty());
        h.reply("thread/start", h.threadResult()); QVERIFY(!h.transport.lastRequest("turn/start").isEmpty());
        QVERIFY(composer->toPlainText().isEmpty()); QVERIFY(!send->isEnabled());
        QVERIFY(!h.controller.notesDisclosureGranted()); QVERIFY(!h.controller.filesDisclosureGranted());
    }

void AssistantUiTest::hiddenModulesDoNotPushComposerOffscreen()
{
        Harness h; h.controller.open();
        h.reply("initialize", {{"codexHome", h.scratch.path()}, {"userAgent", "fixture"}, {"platformFamily", "windows"}, {"platformOs", "windows"}});
        h.reply("account/read", chatGptAccount());
        auto result = safeConfig(); auto config = result.value("config").toObject();
        config.insert("notify", QJsonArray{"private-command"});
        config.insert("mcp_servers", QJsonObject{{"private-server", QJsonObject{{"enabled", true}}}});
        config.insert("desktop", QJsonObject{{"private", true}}); result.insert("config", config);
        h.reply("config/read", result); h.reply("configRequirements/read", {{"requirements", QJsonValue(QJsonValue::Null)}});
        QDialog window; auto* layout = new QVBoxLayout(&window); layout->setContentsMargins(0, 0, 0, 0);
        auto* stack = new devhub::presentation::widgets::CurrentPageStack(&window); layout->addWidget(stack);
        auto* tallModule = new QWidget; tallModule->setMinimumSize(1000, 1800); stack->addWidget(tallModule);
        auto* page = new AssistantPage(h.controller); stack->addWidget(page); stack->setCurrentWidget(page);
        for (const int width : {720, 850, 1120}) {
            window.resize(width, 520); window.show(); QTest::qWait(20);
            QCOMPARE(window.height(), 520);
            for (const auto& name : {"assistantComposer", "assistantSend", "assistantStop", "assistantReconnect"}) {
                auto* control = page->findChild<QWidget*>(name); QVERIFY(control);
                QVERIFY(window.rect().contains(QRect(control->mapTo(&window, QPoint{}), control->size())));
            }
            const auto snapshot = qEnvironmentVariable("DEVHUB_ASSISTANT_LAYOUT_SNAPSHOT");
            if (width == 850 && !snapshot.isEmpty()) QVERIFY(window.grab().save(snapshot));
        }
        stack->setCurrentWidget(tallModule); QVERIFY(stack->minimumSizeHint().height() >= 1800);
        stack->setCurrentWidget(page); QVERIFY(stack->minimumSizeHint().height() < 520);
    }

void AssistantUiTest::pendingPreviewsScrollWithoutDisplacingComposer()
{
        Harness h; AssistantApprovalCoordinator approvals; h.controller.setApprovalCoordinator(&approvals);
        AssistantPage page(h.controller); page.resize(850, 520); page.show();
        for (int i = 0; i < 2; ++i) {
            ToolCall call; call.callId = QString::number(i); call.name = "devhub_notes_edit"; call.expiresAtMonotonicMs = 100000;
            (void)approvals.request(call, {}, "Workspace", "Replace note", QString(8000, 'x'), [](bool) {});
        }
        QTest::qWait(20); QCOMPARE(page.height(), 520);
        auto* scroll = page.findChild<QScrollArea*>("assistantApprovals"); QVERIFY(scroll->isVisible());
        QVERIFY(scroll->verticalScrollBar()->maximum() > 0);
        for (const auto& name : {"assistantComposer", "assistantSend", "assistantStop"}) {
            auto* control = page.findChild<QWidget*>(name); QVERIFY(control);
            QVERIFY(page.rect().contains(QRect(control->mapTo(&page, QPoint{}), control->size())));
        }
        page.hide(); QVERIFY(approvals.pending().isEmpty()); h.controller.setApprovalCoordinator(nullptr);
    }

void AssistantUiTest::initTestCase()
{
        // The offscreen plugin has no Windows font database integration.
        // Load a system font for meaningful layout/DPI assertions and snapshots.
        const int font = QFontDatabase::addApplicationFont(QStringLiteral("C:/Windows/Fonts/segoeui.ttf"));
        QVERIFY(font >= 0); QApplication::setFont(QFont(QFontDatabase::applicationFontFamilies(font).front(), 10));
        QCoreApplication::setOrganizationName(QStringLiteral("DevHubAssistantTests"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsRoot.path());
        m_theme = std::make_unique<devhub::presentation::theme::ThemeManager>(*qApp);
    }

void AssistantUiTest::markdownResourceAndLinkPolicy()
{
        SafeMarkdownBrowser browser; browser.resize(550, 350);
        browser.setSourceText("# Heading\n\n**bold** and `code`\n\n<script>literal</script>\n\n![remote](https://example.test/image.png)\n![file](file:///private.png)\n![qrc](qrc:/branding/devhub.svg)\n\n```cpp\n<b>code stays literal</b>\n```");
        QVERIFY(!browser.openLinks()); QVERIFY(!browser.openExternalLinks()); QVERIFY(browser.toPlainText().contains("<script>literal</script>"));
        QVERIFY(browser.toPlainText().contains("<b>code stays literal</b>"));
        for (const auto& url : {"https://example.test/image.png", "file:///private.png", "qrc:/branding/devhub.svg", "data:image/png;base64,AAA"})
            QVERIFY2(browser.document()->resource(QTextDocument::ImageResource, QUrl(url)).isNull(), url);
        QVERIFY(SafeMarkdownBrowser::acceptsLink(QUrl("https://example.test/page")));
        for (const auto& url : {"javascript:alert(1)", "data:text/plain,text", "file:///private", "qrc:/branding/devhub.svg", "https://user:pass@example.test"}) QVERIFY(!SafeMarkdownBrowser::acceptsLink(QUrl(url)));
        SafeMarkdownBrowser notes(nullptr, SafeMarkdownBrowser::ResourcePolicy::NotesQrc); notes.setSourceText("[link](https://example.test)\n**Notes**");
        QVERIFY(!notes.openLinks()); QVERIFY(!notes.openExternalLinks()); QVERIFY(notes.toPlainText().contains("Notes"));
    }

void AssistantUiTest::selectionSurvivesUpdateAndPlainUserText()
{
        SafeMarkdownBrowser browser; browser.setSourceText("stable prefix"); auto cursor = browser.textCursor(); cursor.setPosition(0); cursor.setPosition(6, QTextCursor::KeepAnchor); browser.setTextCursor(cursor);
        browser.setSourceText("stable prefix with streaming text"); QCOMPARE(browser.textCursor().selectedText(), QStringLiteral("stable"));
        browser.setSourceText("<b>plain user</b>", false); QCOMPARE(browser.toPlainText(), QStringLiteral("<b>plain user</b>"));
    }

void AssistantUiTest::streamedPageCopyScrollAndSnapshot()
{
        Harness h; QVERIFY(h.readyController()); AssistantPage page(h.controller); page.resize(900, 700); page.show();
        QVERIFY(h.sendAndAccept("Explain **Markdown** <b>plain</b>"));
        QString answer = "# A streamed answer\n\n- First point\n- Second point\n\n```cpp\nQString message = \"Hello\";\n```\n\n";
        answer += QString("A longer paragraph for scroll testing.\n\n").repeated(35);
        h.item("item/completed", agent("agent-1", answer)); QTest::qWait(60);
        auto* scroll = page.findChild<QScrollArea*>("assistantTranscript"); QVERIFY(scroll->verticalScrollBar()->maximum() > 0);
        QCOMPARE(scroll->verticalScrollBar()->value(), scroll->verticalScrollBar()->maximum());
        QCOMPARE(scroll->widget()->y(), -scroll->verticalScrollBar()->value());
        scroll->verticalScrollBar()->setValue(0); auto* body = page.findChild<SafeMarkdownBrowser*>(h.controller.messages().last().id.toString(QUuid::WithoutBraces)); QVERIFY(body);
        auto cursor = body->textCursor(); cursor.setPosition(2); cursor.setPosition(10, QTextCursor::KeepAnchor); body->setTextCursor(cursor);
        h.finish(); QTest::qWait(30); QCOMPARE(scroll->verticalScrollBar()->value(), 0); QVERIFY(page.findChild<QPushButton*>("assistantLatest")->isVisible());
        QCOMPARE(body->textCursor().selectedText().size(), 8);
        QPushButton* copy = nullptr; for (auto* button : body->parentWidget()->findChildren<QPushButton*>()) if (button->text() == "Copy") copy = button;
        QVERIFY(copy); copy->click(); QCOMPARE(QApplication::clipboard()->text(), answer);
        page.findChild<QPushButton*>("assistantLatest")->click(); QCOMPARE(scroll->verticalScrollBar()->value(), scroll->verticalScrollBar()->maximum());
        QCOMPARE(scroll->widget()->y(), -scroll->verticalScrollBar()->value());
    }

void AssistantUiTest::visualSample()
{
        Harness h; h.controller.setContext({"workspace", "Example workspace", "C:/Example"}); QVERIFY(h.readyController());
        AssistantPage page(h.controller); page.resize(900, 700); page.show(); QVERIFY(h.sendAndAccept("How does streaming work in DevHub?"));
        const QString answer = "## Streaming inside DevHub\n\nMessages arrive as small text updates. The page refreshes changed cards every **50 ms**.\n\n"
            "- **Stop** interrupts the current turn.\n- **Copy** uses the original message source.\n- **New Chat** keeps earlier Codex history.\n\n"
            "```cpp\nQString message = \"Hello from DevHub\";\n```\n\nRaw tags such as <b>this</b> stay literal.";
        h.item("item/completed", agent("agent-1", answer)); h.finish(); QTest::qWait(50);
        QVERIFY(page.findChild<QPlainTextEdit*>("assistantComposer")->height() >= 85);
        QVERIFY(page.findChild<QPushButton*>("assistantNewChat")->isVisible());
        for (const auto& name : {"assistantComposer", "assistantSend", "assistantStop", "assistantNewChat", "assistantReconnect"}) {
            auto* control = page.findChild<QWidget*>(name); QVERIFY(control);
            QVERIFY(page.rect().contains(QRect(control->mapTo(&page, QPoint{}), control->size())));
            if (auto* button = qobject_cast<QPushButton*>(control)) QVERIFY(button->width() >= button->fontMetrics().horizontalAdvance(button->text()));
        }
        const auto snapshot = qEnvironmentVariable("DEVHUB_ASSISTANT_SNAPSHOT"); if (!snapshot.isEmpty()) QVERIFY(page.grab().save(snapshot));
    }

