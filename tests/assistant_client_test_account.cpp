#include "assistant_client_test.h"

void AssistantClientTest::loginFlows_data()
{ QTest::addColumn<bool>("device"); QTest::newRow("browser") << false; QTest::newRow("device code") << true; }

void AssistantClientTest::loginFlows()
{
        QFETCH(bool, device); Session s; QVERIFY(s.ready({{"account", QJsonValue(QJsonValue::Null)}, {"requiresOpenaiAuth", true}}));
        QSignalSpy challenges(&s.client, &CodexClient::loginChallenge), finished(&s.client, &CodexClient::loginFinished), cleared(&s.client, &CodexClient::loginCleared);
        QVERIFY(s.client.startLogin(device ? CodexLoginMode::DeviceCode : CodexLoginMode::Browser));
        const auto expected = device ? QStringLiteral("chatgptDeviceCode") : QStringLiteral("chatgpt");
        QCOMPARE(s.transport.lastRequest("account/login/start").value("params").toObject(), (QJsonObject{{"type", expected}}));
        s.reply("account/login/start", device ? QJsonObject{{"type", expected}, {"loginId", "login-1"}, {"verificationUrl", "https://auth.openai.com/codex/device"}, {"userCode", "FAKE-1234"}}
            : QJsonObject{{"type", expected}, {"loginId", "login-1"}, {"authUrl", "https://auth.openai.com/oauth/authorize?state=fixture"}});
        QCOMPARE(challenges.size(), 1); QVERIFY(!s.client.startLogin(CodexLoginMode::Browser));
        s.transport.event("account/login/completed", {{"loginId", "unrelated"}, {"success", true}}); QCOMPARE(finished.size(), 0);
        s.transport.event("account/login/completed", {{"loginId", "login-1"}, {"success", true}}); QCOMPARE(finished.size(), 1); QCOMPARE(cleared.size(), 1);
        s.reply("account/read", chatGptAccount()); QCOMPARE(s.client.account().mode, CodexAccountMode::ChatGpt);
        s.transport.event("account/login/completed", {{"loginId", "login-1"}, {"success", true}}); QCOMPARE(finished.size(), 1);
    }

void AssistantClientTest::earlyLoginCompletionAndCancellation()
{
        Session s; QVERIFY(s.ready()); QSignalSpy challenge(&s.client, &CodexClient::loginChallenge), finished(&s.client, &CodexClient::loginFinished);
        QVERIFY(s.client.startLogin(CodexLoginMode::Browser)); s.transport.event("account/login/completed", {{"loginId", "login-1"}, {"success", true}});
        s.reply("account/login/start", {{"type", "chatgpt"}, {"loginId", "login-1"}, {"authUrl", "https://auth.openai.com/oauth/authorize?state=fixture"}});
        QCOMPARE(challenge.size(), 0); QCOMPARE(finished.size(), 1); s.reply("account/read", chatGptAccount());
        QVERIFY(s.client.startLogin(CodexLoginMode::DeviceCode)); s.reply("account/login/start", {{"type", "chatgptDeviceCode"}, {"loginId", "login-2"}, {"verificationUrl", "https://auth.openai.com/codex/device"}, {"userCode", "FAKE"}});
        QVERIFY(s.client.cancelLogin()); QCOMPARE(s.transport.lastRequest("account/login/cancel").value("params").toObject(), (QJsonObject{{"loginId", "login-2"}}));
        s.transport.event("account/login/completed", {{"loginId", "login-2"}, {"success", true}}); QCOMPARE(finished.size(), 2);
        s.reply("account/login/cancel", {{"status", "canceled"}}); QVERIFY(!s.client.cancelLogin());
    }

void AssistantClientTest::loginChallengeExpiryAndHostValidation()
{
        CodexClientLimits limits; limits.loginLifetimeMilliseconds = 30; Session s(limits); QVERIFY(s.ready());
        QSignalSpy cleared(&s.client, &CodexClient::loginCleared), finished(&s.client, &CodexClient::loginFinished);
        QVERIFY(s.client.startLogin(CodexLoginMode::DeviceCode)); s.reply("account/login/start", {{"type", "chatgptDeviceCode"}, {"loginId", "expired"}, {"verificationUrl", "https://auth.openai.com/codex/device"}, {"userCode", "FAKE"}});
        QTRY_COMPARE_WITH_TIMEOUT(cleared.size(), 1, 1000); QCOMPARE(finished.size(), 1); QCOMPARE(s.transport.lastRequest("account/login/cancel").value("params").toObject().value("loginId"), QJsonValue("expired"));
        s.reply("account/login/cancel", {{"status", "notFound"}});
        for (const auto& url : {"http://auth.openai.com/oauth/authorize", "https://auth.openai.com.evil.test/oauth/authorize", "https://user:secret@auth.openai.com/oauth/authorize", "https://auth.openai.com:444/oauth/authorize", "file:///oauth/authorize", "https://chatgpt.com/unsupported"}) QVERIFY(!CodexRuntimeProfile::acceptsLoginUrl(QUrl(url), false));
        QVERIFY(s.client.startLogin(CodexLoginMode::Browser)); QSignalSpy failed(&s.client, &CodexClient::protocolFailed);
        s.reply("account/login/start", {{"type", "chatgpt"}, {"loginId", "login-bad"}, {"authUrl", "https://evil.test/oauth/authorize"}}); QCOMPARE(failed.size(), 1);
    }

void AssistantClientTest::staleAccountResponseCannotRestoreReadiness()
{
        Session s; QVERIFY(s.ready()); QVERIFY(s.openThread()); QVERIFY(s.client.readAccount(true)); const auto oldId = s.requestId("account/read");
        s.transport.event("account/updated", {{"authMode", QJsonValue(QJsonValue::Null)}}); const auto newId = s.requestId("account/read"); QVERIFY(newId > oldId);
        s.transport.reply(oldId, chatGptAccount()); QVERIFY(!s.client.canSend()); QCOMPARE(s.client.account().mode, CodexAccountMode::SignedOut);
        s.transport.reply(newId, {{"account", QJsonValue(QJsonValue::Null)}, {"requiresOpenaiAuth", true}}); QVERIFY(!s.client.canSend());
    }

void AssistantClientTest::rejectedAccountCheckRevokesSend()
{
        Session s; QVERIFY(s.ready()); QVERIFY(s.openThread()); const auto pending = s.client.readAccount(true); QVERIFY(pending); QVERIFY(!s.client.canSend());
        s.transport.deliver({{"id", pending.value()}, {"error", QJsonObject{{"code", -32603}, {"message", "private details"}}}});
        QVERIFY(!s.client.canSend()); QCOMPARE(s.client.account().mode, CodexAccountMode::Unknown);
    }

void AssistantClientTest::accountReadIdentityChangeInvalidatesInFlightThread()
{
        Session s; QVERIFY(s.ready()); QVERIFY(s.client.startThread("fixture-model")); QVERIFY(s.client.readAccount());
        s.reply("account/read", chatGptAccount("other-account")); QSignalSpy failed(&s.client, &CodexClient::protocolFailed);
        s.reply("thread/start", s.threadResult()); QCOMPARE(failed.size(), 1); QVERIFY(s.client.threadBinding().threadId.isEmpty());
    }

void AssistantClientTest::accountChangeDuringActiveTurn_data()
{ QTest::addColumn<bool>("notification"); QTest::newRow("account update") << true; QTest::newRow("different account read") << false; }

void AssistantClientTest::accountChangeDuringActiveTurn()
{
        QFETCH(bool, notification); Session s; QVERIFY(s.ready()); QVERIFY(s.openThread()); QVERIFY(s.beginTurn());
        QSignalSpy finished(&s.client, &CodexClient::turnFinished); QSignalSpy changed(&s.client, &CodexClient::itemChanged);
        if (notification) {
            s.transport.event("account/updated", {{"authMode", "chatgpt"}});
            QVERIFY(s.client.isInitialized());
            s.reply("account/read", chatGptAccount("other-account"));
        }
        else { QVERIFY(s.client.readAccount()); s.reply("account/read", chatGptAccount("other-account")); }
        QCOMPARE(finished.size(), 1); QCOMPARE(qvariant_cast<CodexTurn>(finished.front().at(0)).status, CodexTurnStatus::Uncertain);
        QCOMPARE(s.transport.stops, 1); QVERIFY(!s.client.isInitialized()); QVERIFY(!s.client.canSend());
        s.delta("stale account text"); QCOMPARE(changed.size(), 0); QCOMPARE(finished.size(), 1);
    }

void AssistantClientTest::accountRefreshRevocationDropsBufferedTraffic_data()
{
        QTest::addColumn<QString>("variant");
        for (const auto& value : {"different identity", "signed out", "auth disabled", "read error", "deadline", "buffer cap"})
            QTest::newRow(value) << QString::fromLatin1(value);
    }

void AssistantClientTest::accountRefreshRevocationDropsBufferedTraffic()
{
        QFETCH(QString, variant); CodexClientLimits limits;
        if (variant == "deadline") limits.acknowledgementMilliseconds = 25;
        if (variant == "buffer cap") limits.earlyEvents = 0;
        Session s(limits); QVERIFY(s.ready(chatGptAccount(), "0.162.0-alpha.17.2")); QVERIFY(s.openThread()); QVERIFY(s.beginTurn());
        QSignalSpy items(&s.client, &CodexClient::itemChanged), finished(&s.client, &CodexClient::turnFinished);
        s.transport.event("account/updated", {{"authMode", "chatgpt"}}); s.delta("must remain undisclosed");
        if (variant == "different identity") s.reply("account/read", chatGptAccount("other-account"));
        if (variant == "signed out") s.reply("account/read", {{"account", QJsonValue(QJsonValue::Null)}, {"requiresOpenaiAuth", true}});
        if (variant == "auth disabled") { auto result = chatGptAccount(); result.insert("requiresOpenaiAuth", false); s.reply("account/read", result); }
        if (variant == "read error") s.transport.deliver({{"id", s.requestId("account/read")}, {"error", QJsonObject{{"code", -32603}, {"message", "PRIVATE_ERROR"}}}});
        if (variant == "deadline") QTRY_COMPARE_WITH_TIMEOUT(s.transport.stops, 1, 1000);
        QCOMPARE(items.size(), 0); QCOMPARE(finished.size(), 1); QCOMPARE(s.transport.stops, 1);
        QCOMPARE(qvariant_cast<CodexTurn>(finished.first().first()).status, CodexTurnStatus::Uncertain);
        QVERIFY(!s.client.canSend()); QVERIFY(!s.client.isInitialized());
    }

void AssistantClientTest::accountRefreshDefersDynamicToolInvocation()
{
        Session s; QVERIFY(s.client.configureDynamicTools(AssistantToolRuntime::experimentalToolSpecifications()));
        QVERIFY(s.ready(chatGptAccount(), "0.162.0-alpha.17.2")); QVERIFY(s.openThread()); QVERIFY(s.beginTurn());
        QSignalSpy calls(&s.client, &CodexClient::dynamicToolCallReceived);
        s.transport.event("account/updated", {{"authMode", "chatgpt"}});
        s.transport.deliver({{"id", 27}, {"method", "item/tool/call"}, {"params", QJsonObject{
            {"threadId", "thread-1"}, {"turnId", "turn-1"}, {"callId", "call-27"}, {"tool", "devhub_git_status"}, {"arguments", QJsonObject{}}}}});
        QCOMPARE(calls.size(), 0);
        s.reply("account/read", chatGptAccount()); QCOMPARE(calls.size(), 1); QCOMPARE(s.transport.stops, 0);
    }

void AssistantClientTest::accountRefreshHoldsToolResultsUntilIdentityIsVerified_data()
{ QTest::addColumn<bool>("changed"); QTest::newRow("unchanged") << false; QTest::newRow("changed") << true; }

void AssistantClientTest::accountRefreshHoldsToolResultsUntilIdentityIsVerified()
{
        QFETCH(bool, changed); Session s; QVERIFY(s.client.configureDynamicTools(AssistantToolRuntime::experimentalToolSpecifications()));
        QVERIFY(s.ready(chatGptAccount(), "0.162.0-alpha.17.2")); QVERIFY(s.openThread()); QVERIFY(s.beginTurn());
        s.transport.deliver({{"id", 27}, {"method", "item/tool/call"}, {"params", QJsonObject{
            {"threadId", "thread-1"}, {"turnId", "turn-1"}, {"callId", "call-27"}, {"tool", "devhub_git_status"}, {"arguments", QJsonObject{}}}}});
        s.transport.event("account/updated", {{"authMode", "chatgpt"}});
        const auto requests = s.transport.sent.size();
        const QJsonObject result{{"success", true}, {"contentItems", QJsonArray{QJsonObject{{"type", "inputText"}, {"text", "fixture tool output"}}}}};
        QVERIFY(s.client.resolveDynamicToolCall(QJsonValue(27), result));
        QVERIFY(!s.client.resolveDynamicToolCall(QJsonValue(27), result)); QCOMPARE(s.transport.sent.size(), requests);
        s.reply("account/read", chatGptAccount(changed ? "other-account" : "fixture-account"));
        QCOMPARE(s.transport.sent.size(), requests + (changed ? 0 : 1));
        if (!changed) QCOMPARE(s.transport.sent.last(), (QJsonObject{{"id", 27}, {"result", result}}));
        QCOMPARE(s.client.isInitialized(), !changed);
    }

