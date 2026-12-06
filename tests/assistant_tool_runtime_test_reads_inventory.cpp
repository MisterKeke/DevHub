#include "assistant_tool_runtime_test.h"

void AssistantToolRuntimeTest::advertisedInventoryMatchesNativeAlphaEvidence()
{
        QFile file(QFINDTESTDATA("fixtures/codex/0.162.0-alpha.17.2/phase9-tool-specifications.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QJsonArray advertised = AssistantToolRuntime::experimentalToolSpecifications();
        for (qsizetype i = advertised.size() - 1; i >= 0; --i) {
            const QString name = advertised.at(i).toObject().value(QStringLiteral("name")).toString();
            if (name == QStringLiteral("devhub_something_tasks_find")
                || name == QStringLiteral("devhub_something_task_read")
                || name == QStringLiteral("devhub_git_push_preview")
                || name == QStringLiteral("devhub_git_push")) advertised.removeAt(i);
        }
        QCOMPARE(QJsonDocument::fromJson(file.readAll()).array(), advertised);
        const auto all = AssistantToolRuntime::experimentalToolSpecifications();
        QStringList taskTools;
        for (const auto& item : all) {
            const QString name = item.toObject().value(QStringLiteral("name")).toString();
            if (name.startsWith(QStringLiteral("devhub_something_task"))) taskTools.append(name);
        }
        QCOMPARE(taskTools, QStringList({QStringLiteral("devhub_something_tasks_find"), QStringLiteral("devhub_something_task_read")}));
    }

void AssistantToolRuntimeTest::allReadHandlersExecuteExistingCapabilitiesOnce_data()
{
        QTest::addColumn<QString>("tool"); QTest::addColumn<QString>("version");
        for (const auto& version : {"0.160.1", "0.162.0-alpha.17.2"})
            for (const auto& spec : AssistantToolRuntime::experimentalToolSpecifications()) {
                const QString tool = spec.toObject().value("name").toString();
                if (tool == "devhub_notes_edit" || tool == "devhub_project_open"
                    || tool == "devhub_git_push_preview" || tool == "devhub_git_push"
                    || (tool.startsWith("devhub_services_") && tool != "devhub_services_list")) continue;
                QTest::newRow(qPrintable(QString::fromLatin1(version) + '-' + tool)) << tool << QString::fromLatin1(version);
            }
    }

void AssistantToolRuntimeTest::allReadHandlersExecuteExistingCapabilitiesOnce()
{
        QFETCH(QString, tool); QFETCH(QString, version);
        devhub::tests::assistant::Harness h({}, {}, nullptr, version);
        const QString root = QFileInfo(h.scratch.path()).canonicalFilePath();
        const auto accountId = domain::account::AccountId::fromString(QStringLiteral("92f343d4-5b1e-41ac-9c83-99f6410e1b3f")).value();
        const auto workspaceId = domain::workspace::WorkspaceId::fromString(QStringLiteral("8a0d03aa-6cd0-46b6-941b-2b362053d97f")).value();
        const domain::workspace::Workspace workspace(workspaceId, accountId, QStringLiteral("Counts"),
            {root, root}, domain::workspace::WorkspaceStatus::Ready, false, 0, h.clock.utcNow());
        WorkspaceRepo workspaceRepo; workspaceRepo.rows.append(workspace); workspaces::WorkspaceValidator validator;
        workspaces::WorkspaceManager manager(workspaceRepo, validator, h.ids, h.clock, accountId);
        workspaces::WorkspaceContext workspaceContext; workspaceContext.activate(workspace);
        ServiceRepo serviceRepo; ProcessLauncher launcher; services::ServiceCoordinator coordinator(serviceRepo, launcher);
        NotesRepo noteRepo; notes::NoteNode note; note.id = QStringLiteral("note-id");
        note.kind = notes::NoteNodeKind::Note; note.workspaceId = workspaceId.toString(); noteRepo.nodes.append(note);
        noteRepo.notePath = QDir(root).filePath(QStringLiteral("note.md"));
        QFile file(noteRepo.notePath); QVERIFY(file.open(QIODevice::WriteOnly)); file.write("private note body"); file.close();
        if (tool.startsWith("devhub_git_")) {
            const QString git = QStandardPaths::findExecutable(QStringLiteral("git"));
            if (git.isEmpty()) QSKIP("Git is required for the existing GitService invocation accounting.");
            const auto run = [&](QStringList args) {
                QProcess process; process.setProgram(git); process.setArguments(args); process.setWorkingDirectory(root); process.start();
                return process.waitForStarted(3000) && process.waitForFinished(10000) && process.exitCode() == 0;
            };
            QVERIFY(run({"init", "--quiet"}));
            QVERIFY(run({"-c", "user.name=DevHub test", "-c", "user.email=test@example.invalid", "commit", "--allow-empty", "-m", "fixture", "--quiet"}));
        }
        devhub::tests::assistant::SyntheticProfile profile;
        const bool taskTool = tool.startsWith(QStringLiteral("devhub_something_task"));
        if (taskTool) {
            QVERIFY(profile.created);
            QVERIFY(profile.addTask(9007199254740993LL, QStringLiteral("Synthetic DevHub task")));
            QVERIFY(profile.addTag(9007199254740993LL, QStringLiteral("DevHub")));
        }
        tasks::TaskScheduler scheduler(h.ids);
        AssistantToolRuntime runtime(h.client, h.controller, scheduler, manager, workspaceContext, serviceRepo, coordinator, noteRepo);
        h.controller.setPersistenceContext(accountId.toString(), false);
        h.controller.setContext({workspaceId.toString(), workspace.displayName(), root});
        QVERIFY(h.readyController()); QVERIFY(h.sendAndAccept()); h.controller.setToolDisclosureGrants(true, true);
        if (taskTool) {
            runtime.setSomethingTasksProfilePath(profile.path);
            h.controller.setTaskDataDisclosureGrant(true);
        }
        QSignalSpy activity(&h.controller, &AssistantController::toolActivityChanged);
        GitInvocationObserver gitCalls;
        QJsonObject args;
        if (tool == "devhub_git_branches") args = {{"remote", false}};
        if (tool == "devhub_notes_read") args = {{"noteId", "note-id"}};
        if (tool == "devhub_notes_search") args = {{"query", "private"}};
        if (tool == "devhub_files_read") args = {{"path", "note.md"}};
        if (tool == "devhub_files_search") args = {{"query", "note"}};
        if (tool == "devhub_something_tasks_find") args = {{"tags", QJsonArray{QStringLiteral("DevHub")}}};
        if (tool == "devhub_something_task_read") args = {{"taskId", QStringLiteral("9007199254740993")}};
        const auto deliver = [&](QString id, QString callId, const QString& name, QJsonObject arguments) {
            h.transport.deliver({{"id", id}, {"method", "item/tool/call"}, {"params", QJsonObject{
                {"threadId", "thread-1"}, {"turnId", "turn-1"}, {"callId", callId}, {"tool", name}, {"arguments", arguments}}}});
        };
        const auto response = [&](const QString& id) {
            for (const auto& message : h.transport.sent)
                if (message.value("id") == QJsonValue(id) && message.contains("result")) return message.value("result").toObject();
            return QJsonObject{};
        };
        QJsonObject nativeItem{{"type", "dynamicToolCall"}, {"id", "native-tool-item"}, {"tool", tool},
            {"arguments", args}, {"status", "inProgress"}};
        h.item("item/started", nativeItem);
        QVERIFY(h.client.isInitialized());
        deliver("first", "same-call", tool, args);
        deliver("in-flight-alias", "same-call", tool, args);
        QTRY_VERIFY_WITH_TIMEOUT(!response("first").isEmpty(), 5000);
        QVERIFY(response("first").value("success").toBool());
        if (taskTool) {
            const auto wireResponse = response("first");
            const auto text = wireResponse.value(QStringLiteral("contentItems")).toArray().first().toObject()
                .value(QStringLiteral("text")).toString();
            const auto body = QJsonDocument::fromJson(text.toUtf8()).object();
            QVERIFY(body.value(QStringLiteral("success")).toBool());
            const auto data = body.value(QStringLiteral("data")).toObject();
            QCOMPARE(data.value(QStringLiteral("source")).toString(), QStringLiteral("SomethingQt"));
            const auto task = tool == QStringLiteral("devhub_something_tasks_find")
                ? data.value(QStringLiteral("tasks")).toArray().first().toObject()
                : data.value(QStringLiteral("task")).toObject();
            QCOMPARE(task.value(QStringLiteral("taskId")).toString(), QStringLiteral("9007199254740993"));
            QCOMPARE(task.value(QStringLiteral("title")).toString(), QStringLiteral("Synthetic DevHub task"));
        }
        QCOMPARE(response("in-flight-alias"), response("first"));
        deliver("completed-alias", "same-call", tool, args);
        QCOMPARE(response("completed-alias"), response("first"));
        nativeItem.insert("status", "completed"); nativeItem.insert("success", true);
        nativeItem.insert("contentItems", QJsonArray{QJsonObject{{"type", "inputText"}, {"text", "PRIVATE_TOOL_BODY"}}});
        h.item("item/completed", nativeItem);
        auto conflicting = args; conflicting.insert("unexpected", true);
        deliver("invalid", "invalid-call", tool, conflicting);
        QVERIFY(!response("invalid").value("success").toBool());
        deliver("unknown", "unknown-call", QStringLiteral("devhub_unknown"), {});
        QVERIFY(!response("unknown").value("success").toBool());
        h.delta("Done");
        h.finish("completed", QJsonArray{nativeItem, devhub::tests::codex::agent("agent-1", "Done")});
        QVERIFY(h.client.isInitialized()); QCOMPARE(h.controller.messages().size(), 2);
        for (const auto& message : h.controller.messages()) {
            QVERIFY(!message.source.contains("PRIVATE_TOOL_BODY"));
            QVERIFY(!message.source.contains("private note body"));
        }
        QTRY_COMPARE_WITH_TIMEOUT(scheduler.activeTaskCount(), 0, 3000);
        QCOMPARE(activity.size(), 2);
        QCOMPARE(activity.first().at(0).toString(), AssistantToolRuntime::internalName(tool));
        QVERIFY(activity.first().at(1).toBool()); QVERIFY(!activity.last().at(1).toBool()); QVERIFY(activity.last().at(2).toBool());
        QCOMPARE(workspaceRepo.listCalls, tool == "devhub_workspace_metadata" ? 1 : 0);
        QCOMPARE(serviceRepo.listCalls, tool == "devhub_services_list" ? 1 : 0);
        QCOMPARE(noteRepo.boundedReads, tool == "devhub_notes_read" ? 1 : 0);
        QCOMPARE(noteRepo.listCalls, tool == "devhub_notes_search" ? 1 : 0);
        QCOMPARE(gitCalls.status.load(), tool == "devhub_git_status" ? 1 : 0);
        QCOMPARE(gitCalls.branches.load(), tool == "devhub_git_branches" ? 1 : 0);
        QCOMPARE(gitCalls.history.load(), tool == "devhub_git_log" ? 1 : 0);
    }

void AssistantToolRuntimeTest::integratedReadLifecycle_data()
{
        QTest::addColumn<QString>("tool");
        QTest::addColumn<QString>("transition");
        QTest::addColumn<QString>("version");
        for (const auto& version : {"0.160.1", "0.162.0-alpha.17.2"})
        for (const auto& tool : {"devhub_files_read", "devhub_files_search", "devhub_notes_search"})
            for (const auto& transition : {"denial", "lock", "crash", "stop", "disclosure", "completed", "workspace"})
                QTest::newRow(qPrintable(QString::fromLatin1(version) + '-' + tool + '-' + transition))
                    << QString::fromLatin1(tool) << QString::fromLatin1(transition) << QString::fromLatin1(version);
    }

void AssistantToolRuntimeTest::integratedReadLifecycle()
{
        QFETCH(QString, tool); QFETCH(QString, transition);
        QFETCH(QString, version);
        devhub::tests::assistant::Harness h({}, {}, nullptr, version);
        QVERIFY(h.scratch.isValid());
        const auto accountId = domain::account::AccountId::fromString(QStringLiteral("92f343d4-5b1e-41ac-9c83-99f6410e1b3f")).value();
        const auto workspaceId = domain::workspace::WorkspaceId::fromString(QStringLiteral("8a0d03aa-6cd0-46b6-941b-2b362053d97f")).value();
        const QString root = QFileInfo(h.scratch.path()).canonicalFilePath();
        const domain::workspace::Workspace workspace(workspaceId, accountId, QStringLiteral("Lifecycle"),
            {root, root}, domain::workspace::WorkspaceStatus::Ready, false, 0, h.clock.utcNow());
        WorkspaceRepo workspaceRepo; workspaceRepo.rows.append(workspace);
        workspaces::WorkspaceValidator validator;
        workspaces::WorkspaceManager manager(workspaceRepo, validator, h.ids, h.clock, accountId);
        workspaces::WorkspaceContext workspaceContext; workspaceContext.activate(workspace);
        ServiceRepo serviceRepo; ProcessLauncher launcher; services::ServiceCoordinator coordinator(serviceRepo, launcher);
        NotesRepo noteRepo;
        notes::NoteNode node; node.id = QStringLiteral("note-id"); node.kind = notes::NoteNodeKind::Note;
        node.workspaceId = workspaceId.toString(); noteRepo.nodes.append(node);
        noteRepo.notePath = QDir(root).filePath(QStringLiteral("private.txt"));
        QFile file(noteRepo.notePath); QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("PRIVATE_LIFECYCLE_BODY"); file.close();
        tasks::TaskScheduler scheduler(h.ids, 1);
        AssistantToolRuntime runtime(h.client, h.controller, scheduler, manager, workspaceContext,
            serviceRepo, coordinator, noteRepo);
        h.controller.setPersistenceContext(accountId.toString(), false);
        h.controller.setContext({workspaceId.toString(), workspace.displayName(), root});
        QVERIFY(h.readyController()); QVERIFY(h.sendAndAccept());
        h.controller.setToolDisclosureGrants(transition != "denial", transition != "denial");
        QSignalSpy activity(&h.controller, &AssistantController::toolActivityChanged);

        // Hold the single worker before dispatch; release it after revocation to
        // exercise a real queued read and its late completion deterministically.
        auto entered = std::make_shared<QSemaphore>();
        auto release = std::make_shared<QSemaphore>();
        tasks::TaskRequest blocker; blocker.moduleKey = QStringLiteral("lifecycle-blocker");
        bool blockerFinished = false;
        const auto handle = scheduler.submit<int>(blocker, [entered, release](const tasks::TaskContext&) {
            entered->release(); release->tryAcquire(1, 5000);
            return shared::common::Result<int>::success(0);
        }, [&blockerFinished](auto) { blockerFinished = true; });
        Q_UNUSED(handle);
        QTRY_VERIFY_WITH_TIMEOUT(entered->available() > 0, 1000);
        const QJsonObject arguments = tool == "devhub_files_read"
            ? QJsonObject{{"path", "private.txt"}} : QJsonObject{{"query", "PRIVATE_LIFECYCLE_BODY"}};
        const auto deliver = [&](QString id, QString callId) {
            h.transport.deliver({{"id", id}, {"method", "item/tool/call"}, {"params", QJsonObject{
                {"threadId", "thread-1"}, {"turnId", "turn-1"}, {"callId", callId},
                {"tool", tool}, {"arguments", arguments}}}});
        };
        const auto responses = [&] {
            QList<QJsonObject> result;
            for (const auto& message : h.transport.sent)
                if (message.value("id") == QJsonValue("lifecycle-request") && message.contains("result")) result.append(message);
            return result;
        };
        deliver("lifecycle-request", "lifecycle-call");
        // File-name search does not require body disclosure.
        const bool denied = transition == "denial" && tool != "devhub_files_search";
        QCOMPARE(runtime.registry().activeCount(), denied ? 0 : 1);
        if (!denied) {
            if (transition == "lock") h.controller.setSessionAllowed(false, true);
            else if (transition == "crash") emit h.transport.stopped(1, true, h.transport.generation);
            else if (transition == "stop") h.controller.stopTurn();
            else if (transition == "disclosure") h.controller.setToolDisclosureGrants(false, false);
            else if (transition == "completed") h.finish();
            else if (transition == "workspace") workspaceContext.clear();
        }
        const bool cancelled = !denied && transition != "denial";
        if (cancelled) QCOMPARE(runtime.registry().activeCount(), 0);
        const auto responseCount = responses().size();
        release->release();
        QTRY_VERIFY_WITH_TIMEOUT(blockerFinished, 3000);
        QTRY_COMPARE_WITH_TIMEOUT(scheduler.activeTaskCount(), 0, 3000);
        QCoreApplication::processEvents();
        if (transition == "crash") QCOMPARE(responses().size(), 0);
        else {
            QCOMPARE(responses().size(), 1);
            QCOMPARE(responses().first().value("result").toObject().value("success").toBool(), !denied && !cancelled);
        }
        if (cancelled) QCOMPARE(responses().size(), responseCount);
        for (const auto& message : responses())
            QVERIFY(!QJsonDocument(message).toJson().contains("PRIVATE_LIFECYCLE_BODY"));
        for (const auto& event : activity) {
            QVERIFY(!event.at(0).toString().contains("PRIVATE_LIFECYCLE_BODY"));
            if (!event.at(1).toBool() && cancelled) QVERIFY(!event.at(2).toBool());
        }
        QCOMPARE(activity.size(), denied ? 0 : 2);
        if (transition == "lock") {
            QVERIFY(!h.controller.notesDisclosureGranted()); QVERIFY(!h.controller.filesDisclosureGranted());
        }
        if (transition == "stop") {
            // A fresh call during cancellation must also be denied.
            deliver("after-stop", "after-stop-call");
            QCOMPARE(runtime.registry().activeCount(), 0);
            QVERIFY(!h.transport.sent.back().value("result").toObject().value("success").toBool());
        }
    }

void AssistantToolRuntimeTest::ownerHandlersReuseRepositoriesAndStripSecrets()
{
        QTemporaryDir workspaceRoot; QVERIFY(workspaceRoot.isValid());
        const auto accountId = domain::account::AccountId::fromString(QStringLiteral("92f343d4-5b1e-41ac-9c83-99f6410e1b3f")).value();
        const auto workspaceId = domain::workspace::WorkspaceId::fromString(QStringLiteral("8a0d03aa-6cd0-46b6-941b-2b362053d97f")).value();
        const QString canonicalRoot = QFileInfo(workspaceRoot.path()).canonicalFilePath();
        const domain::workspace::Workspace workspace(workspaceId, accountId, QStringLiteral("Sample workspace"),
            {workspaceRoot.path(), canonicalRoot}, domain::workspace::WorkspaceStatus::Ready, true, 0, QDateTime::currentDateTimeUtc());
        WorkspaceRepo workspaceRepo; workspaceRepo.rows.append(workspace);
        workspaces::WorkspaceValidator validator;
        shared::identifiers::UuidIdGenerator ids;
        shared::time::SystemApplicationClock clock;
        workspaces::WorkspaceManager manager(workspaceRepo, validator, ids, clock, accountId);
        workspaces::WorkspaceContext workspaceContext;
        workspaceContext.activate(workspace);

        ServiceRepo serviceRepo;
        domain::services::ServiceDefinition service;
        service.id = QStringLiteral("service-id"); service.workspaceId = workspaceId.toString();
        service.name = QStringLiteral("Local API"); service.program = QStringLiteral("PLANTED_COMMAND_SECRET");
        service.environmentNames = {QStringLiteral("PLANTED_ENV_SECRET")};
        serviceRepo.rows.append(service);
        ProcessLauncher launcher;
        services::ServiceCoordinator coordinator(serviceRepo, launcher);
        NotesRepo noteRepo;
        notes::NoteNode note; note.id = QStringLiteral("note-id"); note.workspaceId = workspaceId.toString();
        note.title = QStringLiteral("Note"); note.kind = notes::NoteNodeKind::Note;
        noteRepo.nodes.append(note);
        noteRepo.notePath = QDir(canonicalRoot).filePath(QStringLiteral("note.md"));
        QFile noteFile(noteRepo.notePath); QVERIFY(noteFile.open(QIODevice::WriteOnly)); noteFile.write("private note body"); noteFile.close();

        tasks::TaskScheduler scheduler(ids);
        FakeToolClient client;
        AssistantController controller(client, clock, ids, workspaceRoot.path(), {}, QProcessEnvironment{});
        controller.applyConfiguration({QStringLiteral("codex.exe"), {}});
        QSignalSpy probe(&controller, &AssistantController::executableProbeRequested);
        controller.open(); QCOMPARE(probe.size(), 1);
        controller.setPersistenceContext(accountId.toString(), false);
        controller.setContext({workspaceId.toString(), workspace.displayName(), canonicalRoot});
        controller.executableFound({QStringLiteral("C:/fixture/codex.exe"), QStringLiteral("0.160.1")},
            probe.front().at(1).toULongLong());
        QCOMPARE(client.generation, quint64(1));

        AssistantToolRuntime runtime(client, controller, scheduler, manager, workspaceContext,
            serviceRepo, coordinator, noteRepo);
        QVERIFY(runtime.enabledForTestedWireProfile());
        QCOMPARE(client.specifications, AssistantToolRuntime::experimentalToolSpecifications());
        client.call(11, QStringLiteral("devhub_workspace_metadata"));
        QTRY_COMPARE_WITH_TIMEOUT(client.replies.size(), 1, 1000);
        QCOMPARE(workspaceRepo.listCalls, 1);
        auto body = responseBody(client.replies);
        QVERIFY(body.value(QStringLiteral("success")).toBool());
        QCOMPARE(body.value(QStringLiteral("data")).toObject().value(QStringLiteral("name")).toString(), workspace.displayName());
        QVERIFY(!body.value(QStringLiteral("data")).toObject().contains(QStringLiteral("path")));

        client.call(12, QStringLiteral("devhub_services_list"));
        QTRY_COMPARE_WITH_TIMEOUT(client.replies.size(), 2, 1000);
        QCOMPARE(serviceRepo.listCalls, 1); QCOMPARE(serviceRepo.lastWorkspace, workspaceId.toString());
        body = responseBody(client.replies);
        QVERIFY(body.value(QStringLiteral("success")).toBool());
        const auto publicService = body.value(QStringLiteral("data")).toObject().value(QStringLiteral("services")).toArray().first().toObject();
        QCOMPARE(publicService.value(QStringLiteral("name")).toString(), QStringLiteral("Local API"));
        QCOMPARE(publicService.value(QStringLiteral("state")).toString(), QStringLiteral("stopped"));
        QVERIFY(!QJsonDocument(publicService).toJson().contains("PLANTED_COMMAND_SECRET"));
        QVERIFY(!QJsonDocument(publicService).toJson().contains("PLANTED_ENV_SECRET"));

        client.call(13, QStringLiteral("devhub_notes_read"), {{QStringLiteral("noteId"), QStringLiteral("note-id")}});
        QTRY_COMPARE_WITH_TIMEOUT(client.replies.size(), 3, 1000);
        QCOMPARE(noteRepo.boundedReads, 0);
        body = responseBody(client.replies);
        QCOMPARE(body.value(QStringLiteral("data")).toObject().value(QStringLiteral("error")).toString(), QStringLiteral("scope_denied"));
        controller.setToolDisclosureGrants(true, false);
        client.call(14, QStringLiteral("devhub_notes_read"), {{QStringLiteral("noteId"), QStringLiteral("note-id")}});
        QTRY_COMPARE_WITH_TIMEOUT(client.replies.size(), 4, 1000);
        QCOMPARE(noteRepo.boundedReads, 1); QCOMPARE(noteRepo.lastCap, qint64(16 * 1024));
        QCOMPARE(noteRepo.lastWorkspace, workspaceId.toString()); QCOMPARE(noteRepo.lastId, QStringLiteral("note-id"));
        QVERIFY(responseBody(client.replies).value(QStringLiteral("success")).toBool());
        client.call(15, QStringLiteral("devhub_notes_search"), {{QStringLiteral("query"), QStringLiteral("private note")}});
        QTRY_COMPARE_WITH_TIMEOUT(client.replies.size(), 5, 3000);
        QCOMPARE(noteRepo.listCalls, 1);
        const auto noteIds = responseBody(client.replies, 4).value(QStringLiteral("data")).toObject()
            .value(QStringLiteral("noteIds")).toArray();
        QCOMPARE(noteIds, QJsonArray{QStringLiteral("note-id")});
        controller.setPersistenceContext(QStringLiteral("different-account"), true);
        client.call(16, QStringLiteral("devhub_services_list"));
        QTRY_COMPARE_WITH_TIMEOUT(client.replies.size(), 6, 1000);
        QCOMPARE(responseBody(client.replies, 5).value(QStringLiteral("data")).toObject()
            .value(QStringLiteral("error")).toString(), QStringLiteral("scope_denied"));
        QCOMPARE(serviceRepo.listCalls, 1);
    }

void AssistantToolRuntimeTest::explicitFileDisclosureUsesSharedBoundedService()
{
        QTemporaryDir workspaceRoot; QVERIFY(workspaceRoot.isValid());
        const auto accountId = domain::account::AccountId::fromString(QStringLiteral("92f343d4-5b1e-41ac-9c83-99f6410e1b3f")).value();
        const auto workspaceId = domain::workspace::WorkspaceId::fromString(QStringLiteral("8a0d03aa-6cd0-46b6-941b-2b362053d97f")).value();
        const QString root = QFileInfo(workspaceRoot.path()).canonicalFilePath();
        const auto workspace = domain::workspace::Workspace(workspaceId, accountId, QStringLiteral("Files"),
            {workspaceRoot.path(), root}, domain::workspace::WorkspaceStatus::Ready, false, 0, QDateTime::currentDateTimeUtc());
        WorkspaceRepo workspaceRepo; workspaceRepo.rows.append(workspace); workspaces::WorkspaceValidator validator;
        shared::identifiers::UuidIdGenerator ids; shared::time::SystemApplicationClock clock;
        workspaces::WorkspaceManager manager(workspaceRepo, validator, ids, clock, accountId);
        workspaces::WorkspaceContext workspaceContext; workspaceContext.activate(workspace);
        ServiceRepo servicesRepo; ProcessLauncher launcher; services::ServiceCoordinator coordinator(servicesRepo, launcher);
        NotesRepo noteRepo; tasks::TaskScheduler scheduler(ids); FakeToolClient client;
        AssistantController controller(client, clock, ids, workspaceRoot.path(), {}, QProcessEnvironment{});
        controller.applyConfiguration({QStringLiteral("codex.exe"), {}}); QSignalSpy probe(&controller, &AssistantController::executableProbeRequested);
        controller.open(); controller.setPersistenceContext(accountId.toString(), false);
        controller.setContext({workspaceId.toString(), workspace.displayName(), root});
        controller.executableFound({QStringLiteral("C:/fixture/codex.exe"), QStringLiteral("0.160.1")}, probe.front().at(1).toULongLong());
        AssistantToolRuntime runtime(client, controller, scheduler, manager, workspaceContext, servicesRepo, coordinator, noteRepo);
        const QString relative = QStringLiteral("src/readme.txt");
        QVERIFY(QDir().mkpath(QDir(root).filePath(QStringLiteral("src"))));
        QFile file(QDir(root).filePath(relative)); QVERIFY(file.open(QIODevice::WriteOnly)); file.write("safe UTF-8 text"); file.close();
        QFile largeFile(QDir(root).filePath(QStringLiteral("src/large.txt")));
        QVERIFY(largeFile.open(QIODevice::WriteOnly)); largeFile.write(QByteArray(64 * 1024, 'x')); largeFile.close();

        client.call(1, QStringLiteral("devhub_files_read"), {{QStringLiteral("path"), relative}});
        QCOMPARE(client.replies.size(), 1);
        QCOMPARE(responseBody(client.replies).value(QStringLiteral("data")).toObject().value(QStringLiteral("error")).toString(), QStringLiteral("scope_denied"));
        controller.setToolDisclosureGrants(false, true);
        client.call(2, QStringLiteral("devhub_files_read"), {{QStringLiteral("path"), relative},
            {QStringLiteral("offset"), 0}, {QStringLiteral("length"), 64}});
        QTRY_COMPARE_WITH_TIMEOUT(client.replies.size(), 2, 3000);
        auto body = responseBody(client.replies);
        QVERIFY(body.value(QStringLiteral("success")).toBool());
        QCOMPARE(body.value(QStringLiteral("data")).toObject().value(QStringLiteral("text")).toString(), QStringLiteral("safe UTF-8 text"));

        client.call(4, QStringLiteral("devhub_files_read"), {{QStringLiteral("path"), QStringLiteral("src/large.txt")},
            {QStringLiteral("offset"), 0}, {QStringLiteral("length"), 64 * 1024}});
        QTRY_COMPARE_WITH_TIMEOUT(client.replies.size(), 3, 3000);
        body = responseBody(client.replies, 2);
        QCOMPARE(body.value(QStringLiteral("data")).toObject().value(QStringLiteral("text")).toString().size(), 24 * 1024);
        QVERIFY(body.value(QStringLiteral("data")).toObject().value(QStringLiteral("truncated")).toBool());

        client.call(3, QStringLiteral("devhub_files_search"), {{QStringLiteral("query"), QStringLiteral("readme")}});
        QTRY_COMPARE_WITH_TIMEOUT(client.replies.size(), 4, 3000);
        const auto paths = responseBody(client.replies, 3).value(QStringLiteral("data")).toObject().value(QStringLiteral("paths")).toArray();
        QCOMPARE(paths.size(), 1); QCOMPARE(paths.first().toString(), relative);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(QStringLiteral("Aé🙂中Z").toUtf8()); file.close();
        client.call(5, QStringLiteral("devhub_files_read"), {{QStringLiteral("path"), relative},
            {QStringLiteral("offset"), 3}, {QStringLiteral("length"), 4}});
        QTRY_COMPARE_WITH_TIMEOUT(client.replies.size(), 5, 3000);
        body = responseBody(client.replies, 4);
        QVERIFY(body.value(QStringLiteral("success")).toBool());
        QCOMPARE(body.value(QStringLiteral("data")).toObject().value(QStringLiteral("text")).toString(), QStringLiteral("🙂"));
        client.call(6, QStringLiteral("devhub_files_read"), {{QStringLiteral("path"), relative},
            {QStringLiteral("offset"), 1e30}});
        QCOMPARE(client.replies.size(), 6);
        body = responseBody(client.replies, 5);
        QVERIFY(!body.value(QStringLiteral("success")).toBool());
        QCOMPARE(body.value(QStringLiteral("data")).toObject().value(QStringLiteral("error")).toString(), QStringLiteral("invalid_arguments"));
    }

void AssistantToolRuntimeTest::gitStatusUsesExistingServiceAndRejectsParentRepositoryExpansion()
{
        const QString git = QStandardPaths::findExecutable(QStringLiteral("git"));
        if (git.isEmpty()) QSKIP("Git is not installed; the production Git tool remains fail-closed.");
        QTemporaryDir workspaceRoot(QDir::current().filePath(QStringLiteral("phase8-git-XXXXXX")));
        QVERIFY(workspaceRoot.isValid());
        QProcess init;
        init.setProgram(git); init.setArguments({QStringLiteral("init"), QStringLiteral("--quiet")});
        init.setWorkingDirectory(workspaceRoot.path()); init.start();
        QVERIFY(init.waitForStarted(3000)); QVERIFY(init.waitForFinished(10000)); QCOMPARE(init.exitCode(), 0);
        const auto gitCommand = [&git, &workspaceRoot](QStringList arguments) {
            QProcess process; process.setProgram(git); process.setArguments(std::move(arguments));
            process.setWorkingDirectory(workspaceRoot.path()); process.start();
            return process.waitForStarted(3000) && process.waitForFinished(10000) && process.exitCode() == 0;
        };
        QVERIFY(gitCommand({QStringLiteral("-c"), QStringLiteral("user.name=DevHub test"),
            QStringLiteral("-c"), QStringLiteral("user.email=devhub-test@example.invalid"),
            QStringLiteral("commit"), QStringLiteral("--allow-empty"), QStringLiteral("-m"), QStringLiteral("first"), QStringLiteral("--quiet")}));
        QVERIFY(gitCommand({QStringLiteral("-c"), QStringLiteral("user.name=DevHub test"),
            QStringLiteral("-c"), QStringLiteral("user.email=devhub-test@example.invalid"),
            QStringLiteral("commit"), QStringLiteral("--allow-empty"), QStringLiteral("-m"), QStringLiteral("second"), QStringLiteral("--quiet")}));

        const auto accountId = domain::account::AccountId::fromString(QStringLiteral("92f343d4-5b1e-41ac-9c83-99f6410e1b3f")).value();
        const auto workspaceId = domain::workspace::WorkspaceId::fromString(QStringLiteral("8a0d03aa-6cd0-46b6-941b-2b362053d97f")).value();
        const QString root = QFileInfo(workspaceRoot.path()).canonicalFilePath();
        const auto workspace = domain::workspace::Workspace(workspaceId, accountId, QStringLiteral("Git"),
            {workspaceRoot.path(), root}, domain::workspace::WorkspaceStatus::Ready, false, 0, QDateTime::currentDateTimeUtc());
        WorkspaceRepo workspaceRepo; workspaceRepo.rows.append(workspace); workspaces::WorkspaceValidator validator;
        shared::identifiers::UuidIdGenerator ids; shared::time::SystemApplicationClock clock;
        workspaces::WorkspaceManager manager(workspaceRepo, validator, ids, clock, accountId);
        workspaces::WorkspaceContext workspaceContext; workspaceContext.activate(workspace);
        ServiceRepo serviceRepo; ProcessLauncher launcher; services::ServiceCoordinator coordinator(serviceRepo, launcher);
        NotesRepo noteRepo; tasks::TaskScheduler scheduler(ids); FakeToolClient client;
        AssistantController controller(client, clock, ids, workspaceRoot.path(), {}, QProcessEnvironment{});
        controller.applyConfiguration({QStringLiteral("codex.exe"), {}}); QSignalSpy probe(&controller, &AssistantController::executableProbeRequested);
        controller.open(); controller.setPersistenceContext(accountId.toString(), false);
        controller.setContext({workspaceId.toString(), workspace.displayName(), root});
        controller.executableFound({QStringLiteral("C:/fixture/codex.exe"), QStringLiteral("0.160.1")}, probe.front().at(1).toULongLong());
        AssistantToolRuntime runtime(client, controller, scheduler, manager, workspaceContext, serviceRepo, coordinator, noteRepo);

        application::git::GitExecutableLocator locator;
        const auto executable = locator.locate(); QVERIFY(executable);
        application::git::GitService service(application::git::GitCommandRunner(executable.value().path));
        const auto expected = service.status(root); QVERIFY(expected); QVERIFY(expected.value().isRepository);
        client.call(1, QStringLiteral("devhub_git_status"));
        QTRY_COMPARE_WITH_TIMEOUT(client.replies.size(), 1, 5000);
        auto body = responseBody(client.replies);
        QVERIFY(body.value(QStringLiteral("success")).toBool());
        QCOMPARE(body.value(QStringLiteral("data")).toObject().value(QStringLiteral("isRepository")).toBool(), expected.value().isRepository);
        QCOMPARE(body.value(QStringLiteral("data")).toObject().value(QStringLiteral("branch")).toString(), expected.value().branch);
        const auto expectedBranches = service.branches(root, false); QVERIFY(expectedBranches);
        client.call(2, QStringLiteral("devhub_git_branches"), {{QStringLiteral("remote"), false}});
        QTRY_COMPARE_WITH_TIMEOUT(client.replies.size(), 2, 5000);
        QCOMPARE(responseBody(client.replies, 1).value(QStringLiteral("data")).toObject()
            .value(QStringLiteral("branches")).toArray().size(), expectedBranches.value().size());
        const auto expectedHistory = service.history(root, 0, 50); QVERIFY(expectedHistory);
        client.call(3, QStringLiteral("devhub_git_log"));
        QTRY_COMPARE_WITH_TIMEOUT(client.replies.size(), 3, 5000);
        body = responseBody(client.replies, 2);
        QCOMPARE(body.value(QStringLiteral("data")).toObject().value(QStringLiteral("limit")).toInt(), 50);
        QCOMPARE(body.value(QStringLiteral("data")).toObject().value(QStringLiteral("commits")).toArray().size(), expectedHistory.value().size());
        client.call(4, QStringLiteral("devhub_git_log"), {{QStringLiteral("limit"), 100}});
        QTRY_COMPARE_WITH_TIMEOUT(client.replies.size(), 4, 5000);
        QCOMPARE(responseBody(client.replies, 3).value(QStringLiteral("data")).toObject().value(QStringLiteral("limit")).toInt(), 100);

        QTemporaryDir parentRepo(QDir::current().filePath(QStringLiteral("phase8-parent-git-XXXXXX")));
        QVERIFY(parentRepo.isValid());
        QProcess parentInit; parentInit.setProgram(git); parentInit.setArguments({QStringLiteral("init"), QStringLiteral("--quiet")});
        parentInit.setWorkingDirectory(parentRepo.path()); parentInit.start();
        QVERIFY(parentInit.waitForStarted(3000)); QVERIFY(parentInit.waitForFinished(10000)); QCOMPARE(parentInit.exitCode(), 0);
        const QString nested = QDir(parentRepo.path()).filePath(QStringLiteral("selected")); QVERIFY(QDir().mkpath(nested));
        const QString nestedCanonical = QFileInfo(nested).canonicalFilePath();
        const auto nestedWorkspaceId = domain::workspace::WorkspaceId::fromString(QStringLiteral("f93e9980-e56d-4e64-b855-5fe97977d0e1")).value();
        const auto nestedWorkspace = domain::workspace::Workspace(nestedWorkspaceId, accountId, QStringLiteral("Nested"),
            {nested, nestedCanonical}, domain::workspace::WorkspaceStatus::Ready, false, 0, QDateTime::currentDateTimeUtc());
        workspaceContext.activate(nestedWorkspace);
        controller.setContext({nestedWorkspaceId.toString(), nestedWorkspace.displayName(), nestedCanonical});
        client.call(5, QStringLiteral("devhub_git_status"));
        QTRY_COMPARE_WITH_TIMEOUT(client.replies.size(), 5, 5000);
        body = responseBody(client.replies, 4);
        QVERIFY(body.value(QStringLiteral("success")).toBool());
        QVERIFY(!body.value(QStringLiteral("data")).toObject().value(QStringLiteral("isRepository")).toBool());
    }

