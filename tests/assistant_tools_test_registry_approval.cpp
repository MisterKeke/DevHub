#include "assistant_tools_test.h"

void AssistantToolsTest::approvalExpiryToleratesReentrantRevocation()
{
        AssistantApprovalCoordinator coordinator; int decisions = 0;
        ToolCall first; first.callId = "first"; first.name = "approved_edit"; first.expiresAtMonotonicMs = 100000;
        auto second = first; second.callId = "second";
        const auto a = coordinator.request(first, {}, "Workspace", "Edit", {}, [&](bool allow) {
            QVERIFY(!allow); ++decisions; coordinator.revokeAll();
        });
        const auto b = coordinator.request(second, {}, "Workspace", "Edit", {}, [&](bool allow) { QVERIFY(!allow); ++decisions; });
        coordinator.expireNow(100001); QCOMPARE(decisions, 2); QVERIFY(coordinator.pending().isEmpty());
        QVERIFY(!coordinator.decide(a, true)); QVERIFY(!coordinator.decide(b, true));
    }

void AssistantToolsTest::mutationsKeepOutcomesBeyondReadCacheAndNeverReplayCancelledWork()
{
        QHash<QString, ToolResult> results; int mutations = 0;
        AssistantToolRegistry registry([&](const QString& route, const ToolResult& result) { results.insert(route, result); });
        ToolDefinition write; write.name = "approved_edit"; write.description = "Approved edit"; write.effect = ToolEffect::ApprovedMutation;
        std::function<void(ToolResult)> pending;
        QVERIFY(registry.registerTool(write, [&](const ToolCall&, const ToolCancellation& cancellation, auto done) {
            ++mutations; cancellation.markMutationStarted(); pending = std::move(done);
        }));
        QSignalSpy uncertain(&registry, &AssistantToolRegistry::mutationUncertain);
        ToolCall call{"write-route", "write-call", "approved_edit", {}, authorizedScope(), 100000};
        QVERIFY(registry.invoke(call)); registry.cancelRoute(call.routeId); QCOMPARE(mutations, 1); QCOMPARE(uncertain.size(), 1);
        QCOMPARE(results.value("write-route").data.value("outcome").toString(), QString("uncertain"));
        ToolResult late; late.success = true; pending(late); QVERIFY(!results.value("write-route").success);
        ToolDefinition read; read.name = "read_meta"; read.description = "Read metadata";
        QVERIFY(registry.registerTool(read, [](const ToolCall&, const ToolCancellation&, auto done) { ToolResult r; r.success = true; done(r); }));
        for (int i = 0; i < 600; ++i) {
            const auto id = QString::number(i);
            QVERIFY(registry.invoke({"read-route-" + id, "read-call-" + id, "read_meta", {}, authorizedScope(), 100000}));
        }
        call.routeId = "after-cache-eviction"; QVERIFY(registry.invoke(call)); QCOMPARE(mutations, 1);
        QCOMPARE(results.value(call.routeId).data, results.value("write-route").data);
    }

void AssistantToolsTest::synchronousScopeRevocationPreventsHandlerEntry()
{
        int invoked = 0; AssistantToolRegistry registry([](const QString&, const ToolResult&) {});
        ToolDefinition def; def.name = "read_meta"; def.description = "Read metadata";
        QVERIFY(registry.registerTool(def, [&](const ToolCall&, const ToolCancellation&, auto) { ++invoked; }));
        connect(&registry, &AssistantToolRegistry::activityStarted, &registry, [&] { registry.cancelAll(); });
        QVERIFY(registry.invoke({"route", "call", def.name, {}, authorizedScope(), 100000})); QCOMPARE(invoked, 0);
    }

void AssistantToolsTest::registryStrictArgumentsAndReadOnlyAdmission()
{
        QStringList resolved;
        AssistantToolRegistry registry([&](const QString& route, const ToolResult& result) {
            resolved.append(route + QLatin1Char(':') + result.errorCode);
        });
        int calls = 0;
        ToolDefinition definition;
        definition.name = QStringLiteral("files_read"); definition.description = QStringLiteral("Read a bounded file range.");
        definition.allowedArguments = {QStringLiteral("path"), QStringLiteral("offset")};
        definition.requiredArguments = {QStringLiteral("path")};
        definition.validateArguments = [](const QJsonObject& input, QJsonObject* normalized) {
            if (!input.value(QStringLiteral("path")).isString()) return false;
            if (input.contains(QStringLiteral("offset")) && (!input.value(QStringLiteral("offset")).isDouble()
                || input.value(QStringLiteral("offset")).toDouble() < 0)) return false;
            *normalized = input;
            return true;
        };
        QVERIFY(registry.registerTool(definition, [&](const ToolCall& call, const ToolCancellation&, auto done) {
            ++calls;
            QVERIFY(call.arguments.value(QStringLiteral("path")).isString());
            ToolResult result; result.success = true; result.data.insert(QStringLiteral("text"), QStringLiteral("safe")); done(result);
        }));
        QVERIFY(!registry.registerTool(definition, {}));
        ToolDefinition mutation; mutation.name = QStringLiteral("mutate"); mutation.description = QStringLiteral("Mutation");
        mutation.effect = ToolEffect::UnsupportedMutation;
        QVERIFY(!registry.registerTool(mutation, [](const ToolCall&, const ToolCancellation&, auto) {}));
        ToolDefinition tooSmall; tooSmall.name = QStringLiteral("too_small");
        tooSmall.description = QStringLiteral("Cannot fit bounded errors."); tooSmall.maximumOutputBytes = 64;
        QVERIFY(!registry.registerTool(tooSmall, [](const ToolCall&, const ToolCancellation&, auto) {}));
        ToolCall valid{QStringLiteral("route-1"), QStringLiteral("call-1"), QStringLiteral("files_read"),
            {{QStringLiteral("path"), QStringLiteral("src/main.cpp")}, {QStringLiteral("offset"), 2}}, authorizedScope(), 0};
        QVERIFY(registry.invoke(valid));
        QVERIFY2(calls == 1, qPrintable(resolved.isEmpty() ? QStringLiteral("handler was not invoked") : resolved.last()));
        QTRY_COMPARE(resolved.size(), 1);
        QVERIFY(registry.invoke(valid));
        QCOMPARE(resolved.size(), 1);
        ToolCall invalid = valid; invalid.routeId = QStringLiteral("route-2"); invalid.callId = QStringLiteral("call-2");
        invalid.arguments.insert(QStringLiteral("accountId"), QStringLiteral("forged"));
        QVERIFY(registry.invoke(invalid));
        QCOMPARE(resolved.last(), QStringLiteral("route-2:invalid_arguments"));
        invalid.routeId = QStringLiteral("route-3"); invalid.arguments = {{QStringLiteral("path"), 12}};
        QVERIFY(registry.invoke(invalid));
        QCOMPARE(resolved.last(), QStringLiteral("route-3:invalid_arguments"));
        invalid.routeId = QStringLiteral("route-4"); invalid.arguments = {{QStringLiteral("path"), QStringLiteral("x")}, {QStringLiteral("root"), QStringLiteral("C:/")}};
        QVERIFY(registry.invoke(invalid));
        QCOMPARE(resolved.last(), QStringLiteral("route-4:invalid_arguments"));
        QCOMPARE(calls, 1);
        ToolCall parallel = valid; parallel.callId = QStringLiteral("call-other");
        QCOMPARE(AssistantToolRegistry::schedulerModuleKey(valid) == AssistantToolRegistry::schedulerModuleKey(parallel), false);
    }

void AssistantToolsTest::registryDuplicateExpiryCancellationAndStaleCompletion()
{
        QHash<QString, ToolResult> resolved;
        AssistantToolRegistry registry([&](const QString& route, const ToolResult& result) { resolved.insert(route, result); }, 2, 8);
        QSignalSpy finished(&registry, &AssistantToolRegistry::activityFinished);
        std::function<void(ToolResult)> pending;
        ToolCancellation workerCancellation;
        ToolDefinition def; def.name = QStringLiteral("notes_search"); def.description = QStringLiteral("Search authorized notes.");
        def.allowedArguments = {QStringLiteral("query")}; def.requiredArguments = {QStringLiteral("query")};
        def.validateArguments = [](const QJsonObject& input, QJsonObject* normalized) {
            if (!input.value(QStringLiteral("query")).isString() || input.value(QStringLiteral("query")).toString().isEmpty()) return false;
            *normalized = input; return true;
        };
        QVERIFY(registry.registerTool(def, [&](const ToolCall&, const ToolCancellation& cancellation, auto done) {
            workerCancellation = cancellation; pending = std::move(done);
        }));
        ToolCall call{QStringLiteral("r1"), QStringLiteral("same-call"), QStringLiteral("notes_search"),
            {{QStringLiteral("query"), QStringLiteral("needle")}}, authorizedScope(), 100000};
        QVERIFY(registry.invoke(call));
        ToolCall duplicate = call; duplicate.routeId = QStringLiteral("r2");
        QVERIFY(registry.invoke(duplicate));
        QCOMPARE(registry.activeCount(), 1);
        QCOMPARE(resolved.size(), 0);
        registry.cancelScope(QStringLiteral("scope-a"), 4);
        QCOMPARE(resolved.size(), 2);
        QVERIFY(workerCancellation.isCancellationRequested());
        QCOMPARE(finished.size(), 1);
        QVERIFY(!finished.first().at(2).toBool());
        auto cancelledAlias = call; cancelledAlias.routeId = QStringLiteral("cancelled-alias");
        QVERIFY(registry.invoke(cancelledAlias));
        QCOMPARE(resolved.value(QStringLiteral("cancelled-alias")).errorCode, QStringLiteral("scope_revoked"));
        QCOMPARE(registry.activeCount(), 0);
        resolved.remove(QStringLiteral("cancelled-alias"));

        ToolCall processCall{QStringLiteral("r-process"), QStringLiteral("process-call"), QStringLiteral("notes_search"),
            {{QStringLiteral("query"), QStringLiteral("x")}}, authorizedScope(QStringLiteral("scope-b"), 5, 9), 100000};
        QVERIFY(registry.invoke(processCall));
        registry.cancelProcess(9);
        QCOMPARE(resolved.value(QStringLiteral("r-process")).errorCode, QStringLiteral("process_lost"));
        QCOMPARE(resolved.size(), 3);
        QCOMPARE(registry.activeCount(), 0);
        ToolResult late; late.success = true; late.data.insert(QStringLiteral("body"), QStringLiteral("late")); pending(late);
        QCoreApplication::processEvents();
        QCOMPARE(resolved.size(), 3);

        ToolCall expiring{QStringLiteral("r3"), QStringLiteral("exp-call"), QStringLiteral("notes_search"),
            {{QStringLiteral("query"), QStringLiteral("x")}}, authorizedScope(), 5};
        QVERIFY(registry.invoke(expiring));
        registry.expireNow(5);
        QVERIFY(resolved.contains(QStringLiteral("r3")));
        QCOMPARE(resolved.value(QStringLiteral("r3")).errorCode, QStringLiteral("expired"));
        QVERIFY(workerCancellation.isCancellationRequested());

        QHash<QString, ToolResult> busyResults;
        AssistantToolRegistry boundedRegistry([&](const QString& route, const ToolResult& result) { busyResults.insert(route, result); }, 1, 2);
        ToolDefinition boundedDef; boundedDef.name = QStringLiteral("bounded"); boundedDef.description = QStringLiteral("Bounded concurrent read.");
        std::function<void(ToolResult)> heldCompletion;
        QVERIFY(boundedRegistry.registerTool(boundedDef, [&](const ToolCall&, const ToolCancellation&, auto complete) {
            heldCompletion = std::move(complete);
        }));
        ToolCall admitted{QStringLiteral("held"), QStringLiteral("held-call"), QStringLiteral("bounded"), {}, authorizedScope(), 0};
        QVERIFY(boundedRegistry.invoke(admitted));
        ToolCall alias = admitted; alias.routeId = QStringLiteral("held-alias");
        QVERIFY(boundedRegistry.invoke(alias));
        ToolCall aliasOverLimit = admitted; aliasOverLimit.routeId = QStringLiteral("held-alias-over-limit");
        QVERIFY(boundedRegistry.invoke(aliasOverLimit));
        QCOMPARE(busyResults.value(QStringLiteral("held-alias-over-limit")).errorCode, QStringLiteral("busy"));
        ToolCall rejected{QStringLiteral("busy"), QStringLiteral("busy-call"), QStringLiteral("bounded"), {}, authorizedScope(), 0};
        QVERIFY(boundedRegistry.invoke(rejected));
        QCOMPARE(busyResults.value(QStringLiteral("busy")).errorCode, QStringLiteral("busy"));
        ToolResult done; done.success = true; heldCompletion(done);
        QTRY_VERIFY(busyResults.contains(QStringLiteral("held")));
        QTRY_VERIFY(busyResults.contains(QStringLiteral("held-alias")));
    }

void AssistantToolsTest::identicalCallIdsInDifferentScopesKeepIndependentResults()
{
        QHash<QString, ToolResult> resolved;
        AssistantToolRegistry registry([&](const QString& route, const ToolResult& result) { resolved.insert(route, result); });
        QList<std::function<void(ToolResult)>> callbacks;
        ToolDefinition definition; definition.name = QStringLiteral("scoped_read"); definition.description = QStringLiteral("Scoped read.");
        QVERIFY(registry.registerTool(definition, [&](const ToolCall&, const ToolCancellation&, auto done) { callbacks.append(std::move(done)); }));
        ToolCall first{QStringLiteral("scope-a-route"), QStringLiteral("same-id"), definition.name, {}, authorizedScope(QStringLiteral("scope-a")), 0};
        ToolCall second = first; second.routeId = QStringLiteral("scope-b-route"); second.scope = authorizedScope(QStringLiteral("scope-b"));
        QVERIFY(registry.invoke(first)); QVERIFY(registry.invoke(second)); QCOMPARE(callbacks.size(), 2);
        ToolResult firstResult; firstResult.success = true; firstResult.data.insert(QStringLiteral("body"), QStringLiteral("scope-a-only"));
        callbacks.first()(firstResult); QTRY_COMPARE(resolved.size(), 1);
        QVERIFY(!resolved.contains(second.routeId)); QCOMPARE(registry.activeCount(), 1);
        ToolResult secondResult; secondResult.success = true; secondResult.data.insert(QStringLiteral("body"), QStringLiteral("scope-b-only"));
        callbacks.last()(secondResult); QTRY_COMPARE(resolved.size(), 2);
        QCOMPARE(resolved.value(first.routeId).data, firstResult.data);
        QCOMPARE(resolved.value(second.routeId).data, secondResult.data);
    }

void AssistantToolsTest::registryDeduplicatesCompletedCallAndCapsOutput()
{
        QHash<QString, ToolResult> resolved;
        AssistantToolRegistry registry([&](const QString& route, const ToolResult& result) { resolved.insert(route, result); });
        int calls = 0;
        ToolDefinition def; def.name = QStringLiteral("bounded"); def.description = QStringLiteral("Bounded read.");
        def.maximumOutputBytes = 128;
        def.allowedArguments = {QStringLiteral("tag")};
        def.validateArguments = [](const QJsonObject& input, QJsonObject* normalized) {
            if (input.contains(QStringLiteral("tag")) && !input.value(QStringLiteral("tag")).isString()) return false;
            *normalized = input; return true;
        };
        QVERIFY(registry.registerTool(def, [&](const ToolCall&, const ToolCancellation&, auto done) {
            ++calls; ToolResult result; result.success = true; result.data.insert(QStringLiteral("text"), QString(1000, QLatin1Char('x'))); done(result);
        }));
        ToolCall first{QStringLiteral("r1"), QStringLiteral("dedup"), QStringLiteral("bounded"), {}, authorizedScope(), 0};
        QVERIFY(registry.invoke(first)); QTRY_VERIFY(resolved.contains(QStringLiteral("r1")));
        QVERIFY(resolved.value(QStringLiteral("r1")).truncated);
        QVERIFY(resolved.value(QStringLiteral("r1")).compactJson().size() <= 128);
        ToolCall second = first; second.routeId = QStringLiteral("r2");
        QVERIFY(registry.invoke(second));
        QCOMPARE(calls, 1);
        QVERIFY(resolved.contains(QStringLiteral("r2")));
        ToolCall conflicting = first; conflicting.routeId = QStringLiteral("r3");
        conflicting.arguments.insert(QStringLiteral("tag"), QStringLiteral("different request"));
        QVERIFY(registry.invoke(conflicting));
        QCOMPARE(calls, 1);
        QCOMPARE(resolved.value(QStringLiteral("r3")).errorCode, QStringLiteral("duplicate_conflict"));
    }

void AssistantToolsTest::destroyedRegistryDropsLateWorkerCallback()
{
        std::function<void(ToolResult)> pending;
        auto registry = std::make_unique<AssistantToolRegistry>([](const QString&, const ToolResult&) {});
        ToolDefinition definition; definition.name = QStringLiteral("slow"); definition.description = QStringLiteral("Slow fake operation.");
        QVERIFY(registry->registerTool(definition, [&](const ToolCall&, const ToolCancellation&, auto done) { pending = std::move(done); }));
        ToolCall call{QStringLiteral("slow-route"), QStringLiteral("slow-call"), QStringLiteral("slow"), {}, authorizedScope(), 0};
        QVERIFY(registry->invoke(call));
        registry.reset();
        ToolResult late; late.success = true;
        pending(late);
        QCoreApplication::processEvents();
    }

