#include "assistant_compatibility_test.h"

void AssistantCompatibilityTest::behaviorEvidenceBindsEveryRelevantIdentity()
{
        CodexCompatibilityReport report;
        report.protocolCompatible = true; report.canonicalExecutable = "C:/fixture/codex.exe";
        report.reportedVersion = "0.163.0-alpha.10.2"; report.binaryIdentity = "measured-binary";
        report.adapter = "paged-resume-v1"; report.schemaIdentity = "measured-schema";
        report.configurationIdentity = "effective-config-and-environment"; report.policyIdentity = "policy-and-tool-inventory";
        const auto key = CodexBehaviorVerifier::evidenceIdentity(report); QVERIFY(!key.isEmpty());
        QCOMPARE(CodexBehaviorVerifier::evidenceIdentity(report), key);
        for (QString CodexCompatibilityReport::* field : {&CodexCompatibilityReport::canonicalExecutable,
            &CodexCompatibilityReport::reportedVersion, &CodexCompatibilityReport::binaryIdentity,
            &CodexCompatibilityReport::adapter, &CodexCompatibilityReport::schemaIdentity,
            &CodexCompatibilityReport::configurationIdentity, &CodexCompatibilityReport::policyIdentity}) {
            auto changed = report; changed.*field += "-changed";
            QVERIFY(CodexBehaviorVerifier::evidenceIdentity(changed) != key);
            changed.*field = {}; QVERIFY(CodexBehaviorVerifier::evidenceIdentity(changed).isEmpty());
        }
        // A value report alone cannot create a saved success or bypass a freshly
        // measured executable, even if an editable flag claims compatibility.
        report.runtimePolicyVerified = true;
        QVERIFY(!CodexBehaviorVerifier::cachedEvidenceMatches(report));
        report.protocolCompatible = false; QVERIFY(CodexBehaviorVerifier::evidenceIdentity(report).isEmpty());
    }

void AssistantCompatibilityTest::behaviorFailuresExposeReviewedCheckLabelsOnly()
{
        const auto hook = CodexBehaviorVerifier::failedCheckDescription({{"hookCliPositiveAndNegativeControl", false}}, false);
        QVERIFY(hook.contains("Hook verification")); QVERIFY(hook.contains("Sending remains disabled"));
        const auto tools = CodexBehaviorVerifier::failedCheckDescription({{"responseConsumed", false}}, true);
        QVERIFY(tools.contains("DevHub tool response"));
        for (const bool toolInventory : {false, true}) {
            const auto unknown = CodexBehaviorVerifier::failedCheckDescription({{"PRIVATE_PATH_OR_PAYLOAD", false}}, toolInventory);
            QVERIFY(!unknown.contains("PRIVATE")); QVERIFY(unknown.contains("checks failed"));
            const auto malformed = CodexBehaviorVerifier::failedCheckDescription({{"hookCliPositiveAndNegativeControl", "PRIVATE_VALUE"}}, toolInventory);
            QVERIFY(!malformed.contains("PRIVATE")); QVERIFY(malformed.contains("Hook verification"));
        }
    }

void AssistantCompatibilityTest::newAccountModesCannotAuthorizeChat()
{
        auto files = bundle();
        changeDefinition(files, "Account", [](QJsonObject& account) {
            auto variants = account.value("oneOf").toArray();
            variants.append(QJsonObject{{"type", "object"}, {"required", QJsonArray{"type"}},
                {"properties", QJsonObject{{"type", QJsonObject{{"enum", QJsonArray{"newProvider"}}}}}}});
            account.insert("oneOf", variants);
        });
        changeDefinition(files, "PlanType", [](QJsonObject& plan) {
            auto labels = plan.value("enum").toArray(); labels.append("newPlan"); plan.insert("enum", labels);
        });
        QVERIFY(CodexSchemaSurface::inspect(files).protocolCompatible);
        auto account = chatGptAccount();
        account.insert("account", QJsonObject{{"type", "newProvider"}});
        Session s;
        QVERIFY(s.ready(account));
        QCOMPARE(s.client.account().mode, CodexAccountMode::Other);
        QVERIFY(!s.client.canStartConversation());
    }

void AssistantCompatibilityTest::automaticVerificationAttemptsOnceAndLeavesSendGatedWithoutEvidence()
{
        Session s;
        QVERIFY(s.ready());
        s.transport.native = true;
        QSignalSpy changed(&s.client, &CodexClient::compatibilityChanged);
        for (int i = 0; i < 2; ++i) {
            QVERIFY(s.client.listModels());
            s.reply("model/list", {{"data", QJsonArray{}}});
        }
        QCOMPARE(changed.size(), 2);
        QVERIFY(qvariant_cast<CodexCompatibilityReport>(changed.at(0).at(0)).verificationInProgress);
        QVERIFY(!s.client.compatibilityReport().verificationInProgress);
        QVERIFY(!s.client.compatibilityReport().runtimePolicyVerified);
        QVERIFY(!s.client.canStartConversation());
    }

void AssistantCompatibilityTest::missingOrChangedRequirementsFail()
{
        auto missing = bundle();
        auto snapshot = missing.value("projection.json").toObject();
        auto contracts = snapshot.value("contracts").toObject(); contracts.remove("ClientRequest:account/read");
        snapshot.insert("contracts", contracts); missing.insert("projection.json", snapshot);
        QVERIFY(!CodexSchemaSurface::inspect(missing).protocolCompatible);
        auto changed = bundle();
        changeDefinition(changed, "ThreadStartParams", [](QJsonObject& node) {
            auto required = node.value("required").toArray(); required.append("newMandatoryPolicy"); node.insert("required", required);
        });
        QVERIFY(!CodexSchemaSurface::inspect(changed).protocolCompatible);
        auto unsupported = bundle();
        changeDefinition(unsupported, "Turn", [](QJsonObject& node) { node.insert("unevaluatedProperties", false); });
        const auto report = CodexSchemaSurface::inspect(unsupported);
        QVERIFY(!report.protocolCompatible); QCOMPARE(report.reason, CodexCompatibilityReason::SchemaUnsupported);
    }

void AssistantCompatibilityTest::executableReplacementAndUntrustedAssertions()
{
        QTemporaryDir directory; const auto path = directory.filePath("candidate.exe");
        QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly)); file.write("first binary"); file.close();
        const auto first = CodexSchemaInspector::binaryIdentity(path); QVERIFY(!first.isEmpty());
#ifdef Q_OS_WIN
        QVERIFY(CodexSchemaInspector::matchesBinaryIdentity(path, first));
#endif
        CodexCompatibilityReport forged; forged.binaryIdentity = first; forged.protocolCompatible = true;
        forged.adapter = "paged-resume-v1"; forged.schemaIdentity = "editable-cache-assertion";
        QVERIFY(!CodexSchemaInspector::evidence({path, "0.163.0", forged}));
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate)); file.write("other binary"); file.close();
        QVERIFY(!CodexSchemaInspector::matchesBinaryIdentity(path, first));
        QVERIFY(CodexSchemaInspector::binaryIdentity(path) != first);
        QVERIFY(CodexSchemaInspector::binaryIdentity(directory.filePath("missing.exe")).isEmpty());
    }

void AssistantCompatibilityTest::sameSizeRewriteWithPreservedMetadataRevokesIdentity()
{
#ifdef Q_OS_WIN
        QTemporaryDir directory; QVERIFY(directory.isValid());
        const auto path = directory.filePath("candidate.exe");
        QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("first binary"), qint64(12)); file.close();
        const auto native = QDir::toNativeSeparators(path);
        const auto openMetadata = [&] {
            return CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()), FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        };
        FILE_BASIC_INFO original{};
        auto handle = openMetadata(); QVERIFY(handle != INVALID_HANDLE_VALUE);
        const bool captured = GetFileInformationByHandleEx(handle, FileBasicInfo, &original, sizeof(original));
        CloseHandle(handle); QVERIFY(captured);
        const auto first = CodexSchemaInspector::binaryIdentity(path); QVERIFY(!first.isEmpty());
        QVERIFY(CodexSchemaInspector::matchesBinaryIdentity(path, first));
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QCOMPARE(file.write("other binary"), qint64(12)); file.close();
        // Model a same-tick rewrite without sleeping or depending on the host's
        // clock resolution. File identity and every cached timestamp stay equal.
        handle = openMetadata(); QVERIFY(handle != INVALID_HANDLE_VALUE);
        const bool restored = SetFileInformationByHandle(handle, FileBasicInfo, &original, sizeof(original));
        FILE_BASIC_INFO after{};
        const bool readBack = GetFileInformationByHandleEx(handle, FileBasicInfo, &after, sizeof(after));
        CloseHandle(handle); QVERIFY(restored); QVERIFY(readBack);
        QCOMPARE(after.CreationTime.QuadPart, original.CreationTime.QuadPart);
        QCOMPARE(after.LastWriteTime.QuadPart, original.LastWriteTime.QuadPart);
        QCOMPARE(after.ChangeTime.QuadPart, original.ChangeTime.QuadPart);
        QVERIFY(!CodexSchemaInspector::matchesBinaryIdentity(path, first));
        const auto second = CodexSchemaInspector::binaryIdentity(path);
        QVERIFY(!second.isEmpty()); QVERIFY(second != first);
        QVERIFY(CodexSchemaInspector::matchesBinaryIdentity(path, second));
        QCOMPARE(CodexSchemaInspector::binaryIdentity(path), second);
#else
        QSKIP("Windows executable identity cache regression.");
#endif
    }

void AssistantCompatibilityTest::legacyBindingMigratesOnlyAfterScopedResume()
{
        Session s; QVERIFY(s.ready()); QVERIFY(s.openThread());
        auto binding = s.client.threadBinding();
        QVERIFY(binding.profileFingerprint.startsWith("semantic-v2:"));
        binding.profileFingerprint = CodexRuntimeProfile::legacyFingerprint("0.160.1", CodexRuntimeProfile::launchArguments().value(), {});
        QVERIFY(s.client.resumeThread(binding));
        s.reply("thread/resume", s.threadResult());
        QVERIFY(s.client.threadBinding().profileFingerprint.startsWith("semantic-v2:"));
        binding.accountFingerprint = "different-account"; QVERIFY(!s.client.resumeThread(binding));
        binding = s.client.threadBinding(); binding.profileFingerprint = "weaker-policy"; QVERIFY(!s.client.resumeThread(binding));
        binding = s.client.threadBinding(); binding.codexHome = "different-home"; QVERIFY(!s.client.resumeThread(binding));
    }

void AssistantCompatibilityTest::semanticBindingSurvivesAnAdapterCompatibleUpgrade()
{
        Session legacy; QVERIFY(legacy.ready()); QVERIFY(legacy.openThread());
        Session paged; QVERIFY(paged.ready(chatGptAccount(), "0.162.0-alpha.17.2")); QVERIFY(paged.openThread());
        QCOMPARE(legacy.client.threadBinding().profileFingerprint, paged.client.threadBinding().profileFingerprint);
        auto foreign = legacy.client.threadBinding();
        QVERIFY(!paged.client.resumeThread(foreign)); // semantic equality cannot override home/workspace scope
    }

void AssistantCompatibilityTest::runtimeInventoriesFailClosed()
{
        QCOMPARE(CodexRuntimeProfile::inventoryRejectionReasons("mcpServerStatus/list", {{"data", QJsonArray{QJsonObject{}}}}), QStringList{"mcp-inventory-unverified"});
        QVERIFY(!CodexRuntimeProfile::inventoryRejectionReasons("experimentalFeature/list", {{"data", QJsonArray{}}, {"nextCursor", "more"}}).isEmpty());
        const QJsonObject plugin{{"enabled", true}};
        const QJsonObject marketplace{{"plugins", QJsonArray{plugin}}};
        QVERIFY(!CodexRuntimeProfile::inventoryRejectionReasons("plugin/list", {{"marketplaces", QJsonArray{marketplace}}}).isEmpty());
        QVERIFY(CodexRuntimeProfile::inventoryRejectionReasons("mcpServerStatus/list", {{"data", QJsonArray{}}}).isEmpty());
    }

void AssistantCompatibilityTest::disabledMcpInventoryRequiresCorroboration_data()
{
        QTest::addColumn<QString>("variant"); QTest::addColumn<bool>("accepted");
        for (const auto* variant : {"disabled", "null-status", "missing-status"})
            QTest::newRow(variant) << QString::fromLatin1(variant) << true;
        for (const auto* variant : {"notStarted", "starting", "connected", "authenticationRequired", "failed", "cancelled",
            "unknown-status", "tools", "resources", "templates", "error", "missing-config", "enabled-config",
            "missing-enabled", "duplicate", "missing-tools", "wrong-resources", "more", "invalid-cursor"})
            QTest::newRow(variant) << QString::fromLatin1(variant) << false;
    }

void AssistantCompatibilityTest::disabledMcpInventoryRequiresCorroboration()
{
        QFETCH(QString, variant); QFETCH(bool, accepted);
        QJsonObject row{{"name", "name.with.dots"}, {"authStatus", "unsupported"}, {"runtimeStatus", "disabled"},
            {"tools", QJsonObject{}}, {"resources", QJsonArray{}}, {"resourceTemplates", QJsonArray{}}};
        auto config = safeConfig(); auto values = config.value("config").toObject();
        QJsonObject server{{"enabled", false}};
        if (variant == "null-status") row.insert("runtimeStatus", QJsonValue::Null);
        else if (variant == "missing-status") row.remove("runtimeStatus");
        else if (variant == "tools") row.insert("tools", QJsonObject{{"stale", QJsonObject{}}});
        else if (variant == "resources") row.insert("resources", QJsonArray{QJsonObject{}});
        else if (variant == "templates") row.insert("resourceTemplates", QJsonArray{QJsonObject{}});
        else if (variant == "error") row.insert("toolsError", "private-error");
        else if (variant == "missing-tools") row.remove("tools");
        else if (variant == "wrong-resources") row.insert("resources", QJsonObject{});
        else if (variant == "enabled-config") server.insert("enabled", true);
        else if (variant == "missing-enabled") server.remove("enabled");
        else if (variant != "disabled" && variant != "missing-config" && variant != "duplicate"
            && variant != "more" && variant != "invalid-cursor") row.insert("runtimeStatus", variant);
        values.insert("mcp_servers", variant == "missing-config" ? QJsonObject{}
            : QJsonObject{{"name.with.dots", server}}); config.insert("config", values);
        QJsonArray data{row}; if (variant == "duplicate") data.append(row);
        QJsonObject inventory{{"data", data}};
        if (variant == "more") inventory.insert("nextCursor", "more");
        if (variant == "invalid-cursor") inventory.insert("nextCursor", 1);
        QCOMPARE(CodexRuntimeProfile::inventoryRejectionReasons("mcpServerStatus/list", inventory, config).isEmpty(), accepted);
        QVERIFY(!CodexRuntimeProfile::inventoryRejectionReasons("mcpServerStatus/list", inventory).isEmpty());
    }

void AssistantCompatibilityTest::stableExecutionBackendDoesNotEnableShellTools()
{
        // Native 0.163.0-alpha.10.2 reports unified_exec=true/stable despite the
        // false config override. Its independent shell_tool master gate is off.
        QJsonArray data;
        const auto configured = safeConfig().value("config").toObject().value("features").toObject();
        for (auto it = configured.begin(); it != configured.end(); ++it)
            data.append(QJsonObject{{"name", it.key()}, {"enabled", it.key() == "unified_exec"}, {"stage", "stable"}});
        const auto reasons = [](const QJsonArray& values) {
            return CodexRuntimeProfile::inventoryRejectionReasons("experimentalFeature/list", {{"data", values}, {"nextCursor", QJsonValue::Null}});
        };
        QVERIFY(reasons(data).isEmpty());
        auto edit = [](QJsonArray values, const QString& name, const QString& key, const QJsonValue& value) {
            for (qsizetype i = 0; i < values.size(); ++i) if (values.at(i).toObject().value("name") == name) {
                auto row = values.at(i).toObject(); row.insert(key, value); values[i] = row;
            }
            return values;
        };
        QCOMPARE(reasons(edit(data, "shell_tool", "enabled", true)), (QStringList{"native-feature-enabled:shell_tool", "native-feature-enabled:unified_exec"}));
        QCOMPARE(reasons(edit(data, "unified_exec", "stage", "beta")), QStringList{"native-feature-enabled:unified_exec"});
        QCOMPARE(reasons(edit(data, "hooks", "enabled", true)), QStringList{"native-feature-enabled:hooks"});
        auto missing = data;
        for (qsizetype i = 0; i < missing.size(); ++i) if (missing.at(i).toObject().value("name") == "shell_tool") { missing.removeAt(i); break; }
        QCOMPARE(reasons(missing), QStringList{"feature-inventory-incomplete"});
        auto report = CodexSchemaSurface::inspect(bundle());
        QVERIFY(!CodexRuntimeProfile::productionChatEnabled(report)); // still needs behavior verification
    }

