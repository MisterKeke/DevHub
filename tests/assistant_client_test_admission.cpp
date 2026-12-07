#include "assistant_client_test.h"

void AssistantClientTest::nativeOfflineProtectedEvidenceRead()
{
        const auto metadata = qEnvironmentVariable("DEVHUB_TEST_BEHAVIOR_BINDING");
        const auto executable = qEnvironmentVariable("DEVHUB_OFFLINE_CODEX_EXE");
        if (metadata.isEmpty() || executable.isEmpty()) QSKIP("Child-process protected-cache check requires explicit offline bindings.");
        QFile file(metadata); QVERIFY(file.open(QIODevice::ReadOnly));
        const auto binding = QJsonDocument::fromJson(file.readAll()).object();
        CodexCompatibilityReport report; report.protocolCompatible = true;
        report.canonicalExecutable = binding.value("path").toString(); report.reportedVersion = binding.value("version").toString();
        report.binaryIdentity = binding.value("binary").toString(); report.adapter = binding.value("adapter").toString();
        report.schemaIdentity = binding.value("schema").toString(); report.configurationIdentity = binding.value("configuration").toString();
        report.policyIdentity = binding.value("policy").toString();
        QCOMPARE(report.canonicalExecutable, QFileInfo(executable).canonicalFilePath());
        QCOMPARE(CodexSchemaInspector::binaryIdentity(report.canonicalExecutable), report.binaryIdentity);
        QCOMPARE(CodexBehaviorVerifier::cachedEvidenceMatches(report), qEnvironmentVariable("DEVHUB_TEST_BEHAVIOR_EXPECTED") == "verified");
        // Reading a record does not mark a value report as verified. Production
        // admission still belongs to the client after all fresh runtime checks.
        QVERIFY(!CodexRuntimeProfile::productionChatEnabled(report));
    }

void AssistantClientTest::nativeOfflineEmbeddedBehaviorVerification()
{
        const auto executable = qEnvironmentVariable("DEVHUB_OFFLINE_CODEX_EXE");
        if (executable.isEmpty()) QSKIP("Explicit native executable required; disposable profile and loopback inference only.");
        QTemporaryDir home; QTemporaryDir scratch; QVERIFY(home.isValid() && scratch.isValid());
        auto environment = codexBaseEnvironment(QProcessEnvironment::systemEnvironment());
        environment.insert("CODEX_HOME", home.path());
        CodexProcess process; CodexClient client(process); CodexExecutableLocator locator;
        QVERIFY(client.configureDynamicTools(AssistantToolRuntime::experimentalToolSpecifications()));
        QSignalSpy found(&locator, &ICodexExecutableProbe::executableFound);
        locator.locate(executable, 1); QTRY_COMPARE_WITH_TIMEOUT(found.size(), 1, 60000);
        const auto inspected = qvariant_cast<CodexExecutable>(found.first().first());
        QSignalSpy checked(&client, &ICodexClient::profileChecked), stopped(&client, &ICodexClient::backendStopped);
        QVERIFY(client.launch({inspected, CodexRuntimeProfile::launchArguments().value(), scratch.path(), environment, 1}));
        QTRY_VERIFY_WITH_TIMEOUT(!checked.isEmpty(), 15000);
        QVERIFY2(client.profileVerified(), qPrintable(checked.first().at(1).toStringList().join(',')));
        QTRY_COMPARE_WITH_TIMEOUT(client.pendingRequestCount(), 0, 10000);
        QCOMPARE(client.account().mode, CodexAccountMode::SignedOut);
        QVERIFY(!client.compatibilityReport().runtimePolicyVerified);
        QVERIFY(client.verifyCompatibility());
        QTRY_VERIFY_WITH_TIMEOUT(!client.compatibilityReport().verificationInProgress, 200000);
        const auto report = client.compatibilityReport();
        QVERIFY2(report.runtimePolicyVerified, qPrintable(report.explanation));
        QVERIFY(CodexRuntimeProfile::productionChatEnabled(report));
        QVERIFY2(CodexBehaviorVerifier::cachedEvidenceMatches(report), qPrintable(report.explanation));
        const auto cleanupEvidence = qScopeGuard([&] { CodexBehaviorVerifier::forgetCachedEvidence(report); });
        QVERIFY(!client.canStartConversation()); // Verification cannot bypass authentication.
        client.stop(); QTRY_COMPARE_WITH_TIMEOUT(stopped.size(), 1, 10000);

        QFile metadata(home.filePath("behavior-binding.json")); QVERIFY(metadata.open(QIODevice::WriteOnly));
        const QJsonObject binding{{"path", report.canonicalExecutable}, {"version", report.reportedVersion},
            {"binary", report.binaryIdentity}, {"adapter", report.adapter}, {"schema", report.schemaIdentity},
            {"configuration", report.configurationIdentity}, {"policy", report.policyIdentity}};
        metadata.write(QJsonDocument(binding).toJson()); metadata.close();

        // A new client has no session evidence. It must recheck the runtime and
        // recover the protected record, without running the harness again.
        for (const bool corrupt : {false, true}) {
            if (corrupt) {
                const auto key = CodexBehaviorVerifier::evidenceIdentity(report);
                QFile cache(QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
                    .filePath("codex-compatibility/behavior-v1/" + key + ".bin"));
                QVERIFY(cache.open(QIODevice::ReadOnly)); auto bytes = cache.readAll(); cache.close();
                QVERIFY(!bytes.isEmpty()); bytes[bytes.size() / 2] = static_cast<char>(bytes.at(bytes.size() / 2) ^ 0x55);
                QVERIFY(cache.open(QIODevice::WriteOnly | QIODevice::Truncate)); QCOMPARE(cache.write(bytes), bytes.size()); cache.close();
                QVERIFY(!CodexBehaviorVerifier::cachedEvidenceMatches(report));
            }
            // Prove that another DevHub process can decrypt the record, not
            // merely another object with access to process-local state.
            QProcess reader; auto readerEnvironment = QProcessEnvironment::systemEnvironment();
            readerEnvironment.insert("DEVHUB_TEST_BEHAVIOR_BINDING", metadata.fileName());
            readerEnvironment.insert("DEVHUB_TEST_BEHAVIOR_EXPECTED", corrupt ? "unverified" : "verified");
            reader.setProcessEnvironment(readerEnvironment); reader.setProgram(QCoreApplication::applicationFilePath());
            const auto log = home.filePath(corrupt ? "corrupt-cache-read.txt" : "protected-cache-read.txt");
            reader.setArguments({"nativeOfflineProtectedEvidenceRead", "-o", log + ",txt"}); reader.start(); reader.closeWriteChannel();
            QTRY_VERIFY_WITH_TIMEOUT(reader.state() == QProcess::NotRunning, 30000);
            QFile childLog(log); QVERIFY(childLog.open(QIODevice::ReadOnly)); const auto childResult = childLog.readAll();
            QCOMPARE(reader.exitStatus(), QProcess::NormalExit);
            QVERIFY2(reader.exitCode() == 0, childResult.constData());
            CodexProcess nextProcess; CodexClient nextClient(nextProcess);
            QVERIFY(nextClient.configureDynamicTools(AssistantToolRuntime::experimentalToolSpecifications()));
            QSignalSpy nextChecked(&nextClient, &ICodexClient::profileChecked), nextStopped(&nextClient, &ICodexClient::backendStopped);
            QVERIFY(nextClient.launch({inspected, CodexRuntimeProfile::launchArguments().value(), scratch.path(), environment, 1}));
            QTRY_VERIFY_WITH_TIMEOUT(!nextChecked.isEmpty(), 15000);
            QVERIFY(nextClient.profileVerified());
            QCOMPARE(nextClient.compatibilityReport().runtimePolicyVerified, !corrupt);
            QCOMPARE(nextClient.compatibilityReport().evidence.contains("protected-behavior-cache-match-v1"), !corrupt);
            QVERIFY(!nextClient.compatibilityReport().verificationInProgress);
            nextClient.stop(); QTRY_COMPARE_WITH_TIMEOUT(nextStopped.size(), 1, 10000);
        }
    }

void AssistantClientTest::nativeAlphaOfflineInheritedProfile()
{
        const auto executable = qEnvironmentVariable("DEVHUB_OFFLINE_CODEX_EXE");
        if (executable.isEmpty()) QSKIP("Explicit native executable required; no inference or authentication.");
        QTemporaryDir home; QTemporaryDir scratch; QVERIFY(home.isValid() && scratch.isValid());
        QFile config(home.filePath("config.toml")); QVERIFY(config.open(QIODevice::WriteOnly));
        config.write("notify = [\"nonexistent-notification-command\"]\n"
            "[mcp_servers.inherited]\ncommand = \"nonexistent-mcp-command\"\nenabled = true\n"
            "[desktop]\nambient-suggestions-enabled = true\nsansFontSize = 13\ncodeFontSize = 12\nconversationDetailMode = \"normal\"\nfollowUpQueueMode = \"queue\"\n");
        config.write(QStringLiteral("[mcp_servers.\"name.with.dots\"]\ncommand=\"nonexistent-mcp-command\"\n"
            "[mcp_servers.\"quote\\\"name\"]\ncommand=\"nonexistent-mcp-command\"\n"
            "[mcp_servers.\"native İ\"]\ncommand=\"nonexistent-mcp-command\"\n").toUtf8()); config.close();
        auto environment = codexBaseEnvironment(QProcessEnvironment::systemEnvironment()); environment.insert("CODEX_HOME", home.path());
        CodexProcess process; CodexClient client(process);
        CodexExecutableLocator locator; QSignalSpy found(&locator, &ICodexExecutableProbe::executableFound);
        locator.locate(executable, 1); QTRY_COMPARE_WITH_TIMEOUT(found.size(), 1, 30000);
        const auto inspected = qvariant_cast<CodexExecutable>(found.first().first());
        QVERIFY(client.configureDynamicTools(AssistantToolRuntime::experimentalToolSpecifications()));
        QSignalSpy checked(&client, &ICodexClient::profileChecked), retry(&client, &ICodexClient::restrictedLaunchRequired), stopped(&client, &ICodexClient::backendStopped);
        QVERIFY(client.launch({inspected, CodexRuntimeProfile::launchArguments().value(), scratch.path(), environment, 1}));
        QTRY_COMPARE_WITH_TIMEOUT(retry.size(), 1, 15000); QVERIFY(!client.profileVerified());
        const auto inheritedReasons = checked.first().at(1).toStringList();
        QVERIFY(inheritedReasons.contains("inherited-mcp-enabled"));
        for (const auto& reason : inheritedReasons) QVERIFY(reason == "inherited-mcp-enabled" || reason == "inherited-mcp-active");
        const auto arguments = retry.first().first().toStringList(); QVERIFY(CodexRuntimeProfile::acceptsLaunch(arguments));
        client.stop(); QTRY_COMPARE_WITH_TIMEOUT(stopped.size(), 1, 10000); checked.clear();
        QVERIFY(client.launch({inspected, arguments, scratch.path(), environment, 2}));
        QTRY_VERIFY_WITH_TIMEOUT(!checked.isEmpty(), 15000);
        QVERIFY2(client.profileVerified(), qPrintable(checked.first().at(1).toStringList().join(',')));
        QVERIFY(!client.canStartConversation()); // Disposable profile is signed out.
        client.stop(); QTRY_COMPARE_WITH_TIMEOUT(stopped.size(), 2, 10000);
        QVERIFY(config.open(QIODevice::ReadOnly));
        const auto original = config.readAll(); QVERIFY(original.contains("ambient-suggestions-enabled = true"));
        QVERIFY(original.contains("enabled = true")); QVERIFY(original.contains("nonexistent-notification-command"));
    }

void AssistantClientTest::nativeAlphaOfflineProfile()
{
        const QString executable = qEnvironmentVariable("DEVHUB_OFFLINE_CODEX_EXE");
        if (executable.isEmpty()) QSKIP("Explicit native executable required for isolated offline profile check.");
        QTemporaryDir home; QTemporaryDir scratch;
        QVERIFY(home.isValid()); QVERIFY(scratch.isValid());
        auto environment = codexBaseEnvironment(QProcessEnvironment::systemEnvironment());
        environment.insert(QStringLiteral("CODEX_HOME"), home.path());
        QProcess versionProbe; versionProbe.setProgram(executable); versionProbe.setArguments({"--version"});
        versionProbe.setProcessEnvironment(environment); versionProbe.start();
        QVERIFY(versionProbe.waitForStarted(3000)); QVERIFY(versionProbe.waitForFinished(5000));
        QCOMPARE(versionProbe.exitCode(), 0);
        QCOMPARE(CodexVersionSupport::parseVersionResponse(QString::fromUtf8(versionProbe.readAllStandardOutput())).value_or(QString{}),
            QStringLiteral("0.162.0-alpha.17.2"));
        CodexProcess process; CodexClient client(process);
        CodexExecutableLocator locator; QSignalSpy found(&locator, &ICodexExecutableProbe::executableFound);
        locator.locate(executable, 1); QTRY_COMPARE_WITH_TIMEOUT(found.size(), 1, 30000);
        const auto inspected = qvariant_cast<CodexExecutable>(found.first().first());
        connect(&process, &ICodexTransport::objectReceived, &client, [](const QJsonObject& message, quint64) {
            const auto result = message.value("result").toObject();
            if (result.contains("config")) {
                QStringList sources;
                for (const auto& layer : result.value("layers").toArray())
                    sources.append(layer.toObject().value("name").toObject().value("type").toString());
                qInfo().noquote() << "Offline config source types:" << sources.join(',');
            }
            if (result.value("requirements").isObject()) {
                const auto requirements = result.value("requirements").toObject();
                for (auto it = requirements.begin(); it != requirements.end(); ++it)
                    if (!it.value().isNull()) qInfo().noquote() << "Offline non-null requirement:" << it.key();
            }
        });
        QVERIFY(client.configureDynamicTools(AssistantToolRuntime::experimentalToolSpecifications()));
        QSignalSpy checked(&client, &ICodexClient::profileChecked);
        QSignalSpy stopped(&client, &ICodexClient::backendStopped);
        QVERIFY(client.launch({inspected,
            CodexRuntimeProfile::launchArguments().value(), scratch.path(), environment, 1}));
        QTRY_VERIFY_WITH_TIMEOUT(!checked.isEmpty(), 15000);
        const auto reasons = checked.first().at(1).toStringList();
        QVERIFY2(client.profileVerified(), qPrintable(reasons.join(',')));
        QVERIFY(!client.canStartConversation()); // no auth or inference in this test
        QVERIFY(!client.startThread(QStringLiteral("fixture-model")));
        client.stop(); QTRY_COMPARE_WITH_TIMEOUT(stopped.size(), 1, 10000);
    }

void AssistantClientTest::handshakeAndRequiredFields()
{
        Session s; QSignalSpy initialized(&s.client, &CodexClient::initialized);
        QVERIFY(s.client.launch(s.spec()));
        const auto initialize = s.transport.lastRequest("initialize");
        QCOMPARE(initialize.value("params").toObject().value("clientInfo").toObject(),
            (QJsonObject{{"name", "devhub"}, {"title", "DevHub"}, {"version", DEVHUB_VERSION}}));
        QVERIFY(initialize.value("params").toObject().value("capabilities").toObject().value("experimentalApi").toBool());
        QCOMPARE(s.transport.sent.size(), 1); QVERIFY(!s.client.isInitialized()); QVERIFY(!s.client.startThread("fixture-model"));
        emit s.transport.started(s.transport.generation); QCOMPARE(s.transport.sent.size(), 1);
        s.reply("initialize", {{"codexHome", s.scratch.path()}, {"userAgent", "fixture"}, {"platformFamily", "windows"}, {"platformOs", "windows"}});
        QCOMPARE(initialized.size(), 1); QCOMPARE(s.transport.sent.at(1), (QJsonObject{{"method", "initialized"}}));
        QCOMPARE(s.client.pendingRequestCount(), 3); QVERIFY(!s.client.canSend());
        QCOMPARE(s.transport.lastRequest("account/read").value("params").toObject(), (QJsonObject{{"refreshToken", false}}));
        QCOMPARE(s.transport.lastRequest("config/read").value("params").toObject().value("includeLayers"), QJsonValue(true));
        QVERIFY(s.transport.lastRequest("configRequirements/read").value("params").isNull());
        s.transport.reply(initialize.value("id").toInteger(), {}); QCOMPARE(initialized.size(), 1);
    }

void AssistantClientTest::alphaContractsAndSemanticConversationBinding()
{
        constexpr auto alpha = "0.162.0-alpha.17.2";
        Session s;
        QVERIFY(s.client.configureDynamicTools(AssistantToolRuntime::experimentalToolSpecifications()));
        QVERIFY(s.client.launch(s.spec(1, CodexRuntimeProfile::launchArguments().value(), QString::fromLatin1(alpha))));
        const auto initialize = s.transport.lastRequest("initialize");
        QVERIFY(!initialize.isEmpty());
        QVERIFY(initialize.value(QStringLiteral("params")).toObject().value(QStringLiteral("capabilities")).toObject()
            .value(QStringLiteral("experimentalApi")).toBool());
        s.reply("initialize", {{"codexHome", s.scratch.path()}, {"userAgent", "fixture"},
            {"platformFamily", "windows"}, {"platformOs", "windows"}});
        s.reply("account/read", chatGptAccount());
        s.reply("config/read", safeConfig());
        s.reply("configRequirements/read", {{"requirements", QJsonValue(QJsonValue::Null)},
            {"supportsIndependentSpeedModes", true}});
        QVERIFY(s.client.profileVerified());
        const CodexThreadBinding previousVersionBinding{"saved-thread", s.client.account().identityFingerprint,
            s.scratch.path(), {}, s.scratch.path(), CodexRuntimeProfile::fingerprint(QStringList{})};
        QVERIFY(!s.client.resumeThread(previousVersionBinding));
        QVERIFY(s.client.startThread(QStringLiteral("fixture-model")));
        const auto start = s.transport.lastRequest("thread/start");
        QVERIFY(!start.isEmpty());
        s.reply("thread/start", s.threadResult());
        QVERIFY(s.client.threadBinding().profileFingerprint.startsWith("semantic-v2:"));
        QVERIFY(s.client.threadBinding().profileFingerprint != previousVersionBinding.profileFingerprint);
        QCOMPARE(s.transport.lastRequest(QStringLiteral("thread/start")).value(QStringLiteral("params")).toObject()
            .value(QStringLiteral("dynamicTools")).toArray(), AssistantToolRuntime::experimentalToolSpecifications());
        QVERIFY(s.client.startTurn(QStringLiteral("alpha contract fixture")));
        QVERIFY(s.transport.lastRequest("turn/start").contains("params"));
    }

void AssistantClientTest::failedInitializeNeverSendsInitialized()
{
        Session s; QSignalSpy failed(&s.client, &CodexClient::requestFailed);
        QVERIFY(s.client.launch(s.spec()));
        s.transport.deliver({{"id", s.requestId("initialize")}, {"error", QJsonObject{{"code", -32600}, {"message", "secret remote details"}}}});
        QCOMPARE(failed.size(), 1); QVERIFY(!s.client.isInitialized()); QCOMPARE(s.transport.sent.size(), 1);
        QVERIFY(!qvariant_cast<devhub::domain::errors::AppError>(failed.front().at(2)).userMessage.contains("secret"));
    }

void AssistantClientTest::malformedRequiredResponse()
{
        Session s; QSignalSpy failed(&s.client, &CodexClient::protocolFailed);
        QVERIFY(s.client.launch(s.spec())); s.reply("initialize", {{"userAgent", "fixture"}});
        QCOMPARE(failed.size(), 1); QCOMPARE(s.transport.stops, 1); QVERIFY(!s.client.isInitialized());
    }

void AssistantClientTest::authModes_data()
{
        QTest::addColumn<QJsonObject>("account"); QTest::addColumn<int>("mode");
        QTest::newRow("null requires auth") << QJsonObject{{"account", QJsonValue(QJsonValue::Null)}, {"requiresOpenaiAuth", true}} << int(CodexAccountMode::SignedOut);
        QTest::newRow("null custom provider") << QJsonObject{{"account", QJsonValue(QJsonValue::Null)}, {"requiresOpenaiAuth", false}} << int(CodexAccountMode::SignedOut);
        QTest::newRow("API key") << QJsonObject{{"account", QJsonObject{{"type", "apiKey"}}}, {"requiresOpenaiAuth", true}} << int(CodexAccountMode::ApiKey);
        QTest::newRow("Bedrock") << QJsonObject{{"account", QJsonObject{{"type", "amazonBedrock"}}}, {"requiresOpenaiAuth", false}} << int(CodexAccountMode::Other);
        QTest::newRow("ChatGPT") << chatGptAccount() << int(CodexAccountMode::ChatGpt);
    }

void AssistantClientTest::authModes()
{
        QFETCH(QJsonObject, account); QFETCH(int, mode); Session s;
        QVERIFY(s.ready(account)); QCOMPARE(int(s.client.account().mode), mode);
        if (mode == int(CodexAccountMode::ChatGpt)) { QVERIFY(!s.client.account().identityFingerprint.isEmpty()); QVERIFY(s.openThread()); }
        else QVERIFY(!s.client.startThread("fixture-model"));
    }

void AssistantClientTest::noRoutingNoRestoreOrSend()
{
        Session s; auto account = chatGptAccount(); account.remove("workspaceRouting"); QVERIFY(s.ready(account));
        QCOMPARE(s.client.account().mode, CodexAccountMode::ChatGpt); QVERIFY(s.client.account().identityFingerprint.isEmpty());
        QVERIFY(!s.client.startThread("fixture-model")); QVERIFY(!s.client.canSend());
    }

void AssistantClientTest::profileCannotBeAdmittedByInitializeOrCallerFlags()
{
        Session s; QVERIFY(s.start()); s.reply("account/read", chatGptAccount());
        QVERIFY(!s.client.startThread("fixture-model")); s.reply("config/read", safeConfig()); QVERIFY(!s.client.profileVerified());
        s.reply("configRequirements/read", {{"requirements", QJsonValue(QJsonValue::Null)}}); QVERIFY(s.client.profileVerified()); QVERIFY(s.openThread());
        QVERIFY(s.client.canSend()); s.transport.native = true; QVERIFY(!s.client.canSend()); QVERIFY(!s.client.startTurn("hello"));
        QVERIFY(!CodexRuntimeProfile::productionChatEnabled(s.client.compatibilityReport()));
    }

void AssistantClientTest::productionBuildCannotEnableLiveValidationFromEnvironmentOrSettings()
{
        ScopedEnvironmentVariable inferenceOptIn("DEVHUB_RUN_LIVE_ASSISTANT_TESTS");
        ScopedEnvironmentVariable executablePath("DEVHUB_LIVE_CODEX_EXE");
        ScopedEnvironmentVariable disposableHome("DEVHUB_LIVE_CODEX_HOME");
        ScopedEnvironmentVariable disposableAck("DEVHUB_LIVE_DISPOSABLE_PROFILE_ACK");
        inferenceOptIn.set("I_ACKNOWLEDGE_REAL_CODEX_INFERENCE");
        executablePath.set("C:/fixture/codex.exe");
        disposableHome.set("C:/fixture/disposable-codex-home");
        disposableAck.set("I_CREATED_THIS_DISPOSABLE_PROFILE");

        QVERIFY(!CodexRuntimeProfile::developmentLiveValidationBuild());
        QVERIFY(!CodexRuntimeProfile::productionChatEnabled(CodexCompatibilityReport{}));
        QVERIFY(!CodexRuntimeProfile::developmentLiveInferenceAuthorized(
            QStringLiteral("C:/fixture/codex.exe"), QStringLiteral("0.160.1"), QProcessEnvironment{}));

        // App settings have no route to the compile-time policy. Even after a
        // valid account, capability profile and thread, native admission stays
        // disabled in the production library.
        Session s; QVERIFY(s.ready()); QVERIFY(s.openThread());
        s.transport.native = true;
        QVERIFY(!s.client.canStartConversation());
        QVERIFY(!s.client.canSend());
        QVERIFY(!s.client.startTurn(QStringLiteral("synthetic test prompt")));
    }

void AssistantClientTest::admissionRejectsUnsafeProfiles_data()
{
        QTest::addColumn<QString>("variant");
        for (const auto& name : {"shell", "mcp", "notify", "managed", "unknown layer", "missing layers", "attached", "provider", "missing features"}) QTest::newRow(name) << QString::fromLatin1(name);
    }

void AssistantClientTest::nativeLaunchCannotUseVersionOrForgedReportAsEvidence()
{
        for (const auto& version : {"0.160.1", "0.162.0-alpha.17.2", "0.163.0"}) {
            Session s; s.transport.native = true;
            CodexCompatibilityReport report;
            report.state = CodexCompatibilityState::Compatible; report.protocolCompatible = true;
            report.runtimePolicyVerified = true; report.adapter = "paged-resume-v1";
            QVERIFY(!s.client.launch({{"C:/fixture/codex.exe", version, report},
                CodexRuntimeProfile::launchArguments().value(), s.scratch.path(), QProcessEnvironment{}, 1}));
            QVERIFY(!s.client.canStartConversation()); QVERIFY(!s.client.canSend());
            QVERIFY(s.transport.sent.isEmpty());
        }
    }

void AssistantClientTest::desktopPreferencesDoNotAttachCapabilities_data()
{
        QTest::addColumn<QJsonObject>("desktop"); QTest::addColumn<bool>("accepted");
        QTest::newRow("known-appearance") << QJsonObject{{"ambient-suggestions-enabled", false}, {"sansFontSize", 13}, {"codeFontSize", 12}, {"conversationDetailMode", "normal"}, {"followUpQueueMode", "queue"}} << true;
        const QJsonObject chromeTheme{{"accent", "#fa9200"}, {"accentSource", "custom"}, {"contrast", 55},
            {"ink", "#eeeeee"}, {"opaqueWindows", true}, {"surface", "#222222"},
            {"fonts", QJsonObject{{"code", "Consolas"}, {"ui", QJsonValue::Null},
                {"codeFace", QJsonObject{{"family", "Consolas"}, {"fullName", "Consolas"}, {"postscriptName", "Consolas"}}}}},
            {"semanticColors", QJsonObject{{"diffAdded", "#006600"}, {"diffRemoved", "#660000"}, {"skill", "#000066"}}}};
        QTest::newRow("custom-themes") << QJsonObject{{"appearanceTheme", "dark"},
            {"appearanceLightCodeThemeId", "codex"}, {"appearanceDarkCodeThemeId", "codex"},
            {"appearanceLightChromeTheme", chromeTheme}, {"appearanceDarkChromeTheme", chromeTheme},
            {"migratedFollowUpQueueToSteer", true}} << true;
        QTest::newRow("unknown-theme-field") << QJsonObject{{"appearanceDarkChromeTheme",
            QJsonObject{{"fonts", QJsonObject{{"attached", true}}}}}} << false;
        QTest::newRow("invalid-migration-flag") << QJsonObject{{"migratedFollowUpQueueToSteer", "true"}} << false;
        QTest::newRow("ambient-enabled") << QJsonObject{{"ambient-suggestions-enabled", true}} << false;
        QTest::newRow("unknown-field") << QJsonObject{{"attached", true}} << false;
        QTest::newRow("bad-font") << QJsonObject{{"sansFontSize", "13"}} << false;
        QTest::newRow("oversized-font") << QJsonObject{{"sansFontSize", 10000}} << false;
    }

void AssistantClientTest::desktopPreferencesDoNotAttachCapabilities()
{
        QFETCH(QJsonObject, desktop); QFETCH(bool, accepted);
        auto result = safeConfig(); auto config = result.value("config").toObject(); config.insert("desktop", desktop); result.insert("config", config);
        QCOMPARE(CodexRuntimeProfile::rejectionReasons(result, {}).isEmpty(), accepted);
        config.insert("computer_use", QJsonObject{{"attached", true}}); result.insert("config", config);
        QVERIFY(!CodexRuntimeProfile::rejectionReasons(result, {}).isEmpty());
    }

void AssistantClientTest::inheritedMcpRequestsRestrictedRelaunch_data()
{
        QTest::addColumn<QString>("variant"); QTest::addColumn<bool>("retry");
        QTest::newRow("valid") << QString("valid") << true;
        QTest::newRow("unsafe-policy") << QString("unsafe") << false;
        QTest::newRow("invalid-name") << QString("invalid") << false;
        QTest::newRow("too-many") << QString("too-many") << false;
    }

void AssistantClientTest::inheritedMcpRequestsRestrictedRelaunch()
{
        QFETCH(QString, variant); QFETCH(bool, retry); Session s; QVERIFY(s.start());
        QSignalSpy adjustment(&s.client, &ICodexClient::restrictedLaunchRequired);
        auto result = safeConfig(); auto config = result.value("config").toObject();
        QJsonObject servers{{"name.with.dots", QJsonObject{{"enabled", true}}}};
        if (variant == "unsafe") config.insert("notify", QJsonArray{"private-command"});
        if (variant == "invalid") servers.insert("bad\nname", QJsonObject{{"enabled", true}});
        if (variant == "too-many") for (int i = 0; i < 65; ++i) servers.insert(QString::number(i), QJsonObject{});
        config.insert("mcp_servers", servers); result.insert("config", config);
        s.reply("config/read", result); s.reply("configRequirements/read", {{"requirements", QJsonValue(QJsonValue::Null)}});
        QVERIFY(!s.client.profileVerified()); QVERIFY(!s.client.canStartConversation());
        QCOMPARE(adjustment.size(), retry ? 1 : 0);
        if (retry) {
            const auto arguments = adjustment.first().first().toStringList();
            QVERIFY(CodexRuntimeProfile::acceptsLaunch(arguments));
            QVERIFY(arguments.contains("mcp_servers={\"name.with.dots\"={enabled=false}}"));
            QCOMPARE(adjustment.first().at(1).toULongLong(), quint64(1));
        }
    }

void AssistantClientTest::mcpInventoryAndConfigReplyOrder_data()
{
        QTest::addColumn<bool>("inventoryFirst"); QTest::addColumn<QString>("variant");
        for (const bool first : {false, true}) for (const auto* variant : {
            "disabled-null", "disabled-explicit", "enabled", "image-and-mcp", "repeated-cursor",
            "connected", "unknown", "unrelated-failure"})
            QTest::newRow(qPrintable(QString("%1-%2").arg(first ? "inventory-first" : "config-first", variant)))
                << first << QString::fromLatin1(variant);
    }

void AssistantClientTest::mcpInventoryAndConfigReplyOrder()
{
        QFETCH(bool, inventoryFirst); QFETCH(QString, variant);
        Session s; QVERIFY(s.start("0.162.0-alpha.17.2"));
        // Queue native inventory RPCs using the memory transport, then restore
        // its fixture identity. No native executable/evidence is impersonated.
        s.reply("config/read", safeConfig()); s.reply("configRequirements/read", {{"requirements", QJsonValue::Null}});
        s.transport.native = true; const auto refresh = s.client.verifyRuntime(); s.transport.native = false;
        QVERIFY(refresh); QVERIFY(!s.client.profileVerified());
        QSignalSpy checked(&s.client, &ICodexClient::profileChecked), retry(&s.client, &ICodexClient::restrictedLaunchRequired);
        auto config = safeConfig(); auto values = config.value("config").toObject();
        const bool imageTool = variant == "image-and-mcp";
        const bool repeated = variant == "repeated-cursor";
        const bool enabled = variant == "enabled" || variant == "unrelated-failure" || imageTool;
        values.insert("mcp_servers", QJsonObject{{"name.with.dots", QJsonObject{{"enabled", enabled}}}});
        if (imageTool) {
            auto flags = values.value("features").toObject();
            flags.insert("view_image", true);
            values.insert("features", flags);
            values.insert("desktop", QJsonObject{{"appearanceTheme", "dark"},
                {"appearanceDarkCodeThemeId", "codex"}, {"migratedFollowUpQueueToSteer", true},
                {"appearanceDarkChromeTheme", QJsonObject{{"fonts", QJsonObject{{"code", "Consolas"}}}}}});
        }
        if (variant == "unrelated-failure") values.insert("notify", QJsonArray{"private-command"});
        config.insert("config", values);
        const auto replyConfig = [&] {
            s.reply("config/read", config); s.reply("configRequirements/read", {{"requirements", QJsonValue::Null}});
        };
        const auto replyInventories = [&] {
            QJsonArray features;
            QJsonObject imageFeature;
            const auto flags = values.value("features").toObject();
            for (auto it = flags.begin(); it != flags.end(); ++it) {
                const QJsonObject feature{{"name", it.key()}, {"enabled", it.value()},
                    {"defaultEnabled", false}, {"stage", "stable"}};
                if (it.key() == "view_image") imageFeature = feature;
                else features.append(feature);
            }
            if (imageTool || repeated) {
                const auto firstId = s.requestId("experimentalFeature/list");
                s.reply("experimentalFeature/list", {{"data", features}, {"nextCursor", "page-2"}});
                QVERIFY(s.requestId("experimentalFeature/list") != firstId);
                QCOMPARE(s.transport.lastRequest("experimentalFeature/list").value("params").toObject().value("cursor"),
                         QJsonValue("page-2"));
                const auto secondId = s.requestId("experimentalFeature/list");
                s.reply("experimentalFeature/list", {{"data", QJsonArray{imageTool ? imageFeature : features.first().toObject()}},
                        {"nextCursor", repeated ? QJsonValue("page-2") : QJsonValue(QJsonValue::Null)}});
                QCOMPARE(s.requestId("experimentalFeature/list"), secondId);
            } else {
                s.reply("experimentalFeature/list", {{"data", features}, {"nextCursor", QJsonValue::Null}});
            }
            s.reply("hooks/list", {{"data", QJsonArray{}}});
            QJsonObject row{{"name", variant == "unknown" ? "unconfigured" : "name.with.dots"}, {"authStatus", "unsupported"},
                {"runtimeStatus", QJsonValue::Null}, {"tools", QJsonObject{}}, {"resources", QJsonArray{}}, {"resourceTemplates", QJsonArray{}}};
            if (variant == "disabled-explicit") row.insert("runtimeStatus", "disabled");
            if (variant == "connected") row.insert("runtimeStatus", "connected");
            s.reply("mcpServerStatus/list", {{"data", QJsonArray{row}}, {"nextCursor", QJsonValue::Null}});
            QVERIFY(!s.client.profileVerified()); // all four inventories are required
            s.reply("plugin/list", {{"marketplaces", QJsonArray{}}});
        };
        if (inventoryFirst) { replyInventories(); QVERIFY(checked.isEmpty()); replyConfig(); }
        else { replyConfig(); replyInventories(); }
        QCOMPARE(checked.size(), 1);
        const bool accepted = variant.startsWith("disabled-");
        QCOMPARE(s.client.profileVerified(), accepted);
        QCOMPARE(retry.size(), variant == "enabled" || imageTool ? 1 : 0);
        if (variant == "enabled" || imageTool) {
            const auto arguments = retry.first().first().toStringList();
            QVERIFY(CodexRuntimeProfile::acceptsLaunch(arguments));
            QCOMPARE(arguments.contains("features.view_image=false"), imageTool);
            QVERIFY(arguments.contains("mcp_servers={\"name.with.dots\"={enabled=false}}"));
            QVERIFY(!s.client.canStartConversation());
        }
        if (variant == "unknown") QVERIFY(checked.first().at(1).toStringList().contains("mcp-inventory-unverified"));
        if (variant == "connected") QVERIFY(checked.first().at(1).toStringList().contains("inherited-mcp-active"));
        if (repeated) QVERIFY(checked.first().at(1).toStringList().contains("feature-inventory-incomplete"));
    }

void AssistantClientTest::localSystemLayerAndLoginConstraints_data()
{
        QTest::addColumn<QJsonValue>("methods"); QTest::addColumn<bool>("accepted");
        QTest::newRow("chatgpt-only") << QJsonValue(QJsonArray{"chatgpt"}) << true;
        QTest::newRow("chatgpt-and-api") << QJsonValue(QJsonArray{"chatgpt", "api"}) << true;
        QTest::newRow("api-only") << QJsonValue(QJsonArray{"api"}) << false;
        QTest::newRow("empty") << QJsonValue(QJsonArray{}) << false;
        QTest::newRow("unknown") << QJsonValue(QJsonArray{"chatgpt", "unknown"}) << false;
        QTest::newRow("wrong-type") << QJsonValue("chatgpt") << false;
    }

void AssistantClientTest::localSystemLayerAndLoginConstraints()
{
        QFETCH(QJsonValue, methods); QFETCH(bool, accepted);
        auto config = safeConfig();
        config.insert("layers", QJsonArray{QJsonObject{{"name", QJsonObject{{"type", "system"}, {"file", "C:/fixture/config.toml"}}},
            {"config", QJsonObject{}}, {"version", "fixture"}}});
        const QJsonObject requirements{{"allowedLoginMethods", methods}};
        QCOMPARE(CodexRuntimeProfile::rejectionReasons(config, {{"requirements", requirements}}).isEmpty(), accepted);
        auto extraRequirement = requirements; extraRequirement.insert("hooks", QJsonObject{});
        QVERIFY(!CodexRuntimeProfile::rejectionReasons(config, {{"requirements", extraRequirement}}).isEmpty());
        auto unsafe = config.value("config").toObject(); auto features = unsafe.value("features").toObject();
        features.insert("shell_tool", true); unsafe.insert("features", features); config.insert("config", unsafe);
        QVERIFY(!CodexRuntimeProfile::rejectionReasons(config, {{"requirements", requirements}}).isEmpty());
    }

void AssistantClientTest::admissionRejectsUnsafeProfiles()
{
        QFETCH(QString, variant); Session s; QVERIFY(s.start()); s.reply("account/read", chatGptAccount());
        auto configResult = safeConfig(); auto config = configResult.value("config").toObject(); QJsonObject requirements;
        if (variant == "shell") { auto features = config.value("features").toObject(); features.insert("shell_tool", true); config.insert("features", features); }
        if (variant == "mcp") config.insert("mcp_servers", QJsonObject{{"inherited", QJsonObject{}}});
        if (variant == "notify") config.insert("notify", QJsonArray{"unreviewed.exe"});
        if (variant == "managed") requirements.insert("hooks", QJsonObject{{"SessionStart", QJsonArray{QJsonObject{}}}});
        if (variant == "attached") config.insert("desktop", QJsonObject{{"attached", true}});
        if (variant == "provider") config.insert("model_provider", "custom");
        if (variant == "missing features") config.remove("features");
        if (variant == "unknown layer") configResult.insert("layers", QJsonArray{QJsonObject{{"name", QJsonObject{{"type", "enterpriseManaged"}, {"id", "fixture"}, {"name", "fixture"}}}, {"config", QJsonObject{}}, {"version", "1"}}});
        if (variant == "missing layers") configResult.remove("layers");
        configResult.insert("config", config); s.reply("config/read", configResult); s.reply("configRequirements/read", {{"requirements", requirements}});
        QVERIFY(!s.client.profileVerified()); QVERIFY(!s.client.startThread("fixture-model")); QVERIFY(!s.client.startTurn("hello"));
    }

void AssistantClientTest::launchOverrideValidationAndMcpQuoting()
{
        Session s; auto args = CodexRuntimeProfile::launchArguments({"name.with.dots", "quote\"name", "native İ"}); QVERIFY(args);
        QVERIFY(CodexRuntimeProfile::acceptsLaunch(args.value())); QVERIFY(args.value().last().contains("\"name.with.dots\"={enabled=false}"));
        for (const auto& bad : {"mcp_servers={\"name\"={enabled=true}}", "mcp_servers={\"name\"={enabled=false},}", "mcp_servers={\"name\"={enabled=false,command=\"unsafe\"}}", "mcp_servers={\"name\"={enabled=false}},features.shell_tool=true"}) {
            auto malformed = CodexRuntimeProfile::launchArguments().value(); malformed << "-c" << bad;
            QVERIFY(!CodexRuntimeProfile::acceptsLaunch(malformed));
        }
        QVERIFY(!CodexRuntimeProfile::launchArguments({"bad\nname"}));
        auto unsafe = args.value(); unsafe << "-c" << "features.shell_tool=true"; QVERIFY(!s.client.launch(s.spec(1, unsafe)));
        QCOMPARE(s.transport.sent.size(), 0); QVERIFY(s.client.launch(s.spec(1, args.value())));
    }

void AssistantClientTest::modelsAreAvailabilityNotEntitlement()
{
        Session s; QVERIFY(s.ready()); QSignalSpy received(&s.client, &CodexClient::modelsReceived); QVERIFY(s.client.listModels());
        const QJsonObject model{{"id", "fixture"}, {"model", "fixture-model"}, {"displayName", "Fixture"}, {"description", "Synthetic model"},
            {"defaultReasoningEffort", "medium"}, {"supportedReasoningEfforts", QJsonArray{}}, {"hidden", false}, {"isDefault", true},
            {"inputModalities", QJsonArray{"text"}}, {"availabilityNux", QJsonObject{{"message", "Not available to this account"}}}};
        s.reply("model/list", {{"data", QJsonArray{model}}, {"nextCursor", "page-2"}}); QCOMPARE(received.size(), 1);
        const auto page = qvariant_cast<CodexModelPage>(received.front().at(0)); QCOMPARE(page.nextCursor, QStringLiteral("page-2")); QCOMPARE(page.models.size(), 1);
        QVERIFY(!page.models.front().entitlementVerified); QVERIFY(page.models.front().supportsText); QVERIFY(!page.models.front().availabilityMessage.isEmpty());
        QVERIFY(s.client.listModels(page.nextCursor)); QCOMPARE(s.transport.lastRequest("model/list").value("params").toObject().value("cursor"), QJsonValue("page-2"));
        s.reply("model/list", {{"data", QJsonArray{}}}); QCOMPARE(received.size(), 2);
    }

void AssistantClientTest::environmentAllowlistAndProfileIdentity()
{
        QProcessEnvironment environment; environment.insert("OPENAI_API_KEY", "synthetic-secret"); QVERIFY(!CodexRuntimeProfile::acceptsEnvironment(environment));
        environment.clear(); environment.insert("CODEX_HOME", "relative"); QVERIFY(!CodexRuntimeProfile::acceptsEnvironment(environment));
        Session s; environment.insert("CODEX_HOME", s.scratch.path()); QVERIFY(CodexRuntimeProfile::acceptsEnvironment(environment));
        const auto other = CodexRuntimeProfile::launchArguments({"disabled-server"}); QVERIFY(other);
        QVERIFY(CodexRuntimeProfile::fingerprint() != CodexRuntimeProfile::fingerprint(other.value()));
    }

