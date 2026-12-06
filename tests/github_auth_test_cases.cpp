#include "github_test.h"

void GitHubTests::parsesSupportedRemoteForms()
{
    const auto https = GitHubRepositoryResolver::parseRemoteUrl(QStringLiteral("origin"),
        QStringLiteral("https://github.com/octocat/Hello-World.git"));
    QVERIFY(https.has_value());
    QCOMPARE(https->owner, QStringLiteral("octocat"));
    QCOMPARE(https->name, QStringLiteral("Hello-World"));
    QVERIFY(GitHubRepositoryResolver::parseRemoteUrl(QStringLiteral("upstream"),
        QStringLiteral("git@github.com:octocat/Hello-World.git")).has_value());
    QVERIFY(GitHubRepositoryResolver::parseRemoteUrl(QStringLiteral("ssh"),
        QStringLiteral("ssh://git@github.com/octocat/Hello-World.git")).has_value());

    QVector<devhub::application::git::GitRemote> remotes{
        {QStringLiteral("origin"), QStringLiteral("https://github.com/octocat/Hello-World.git"),
         QStringLiteral("git@github.com:octocat/Hello-World.git")},
        {QStringLiteral("upstream"), QStringLiteral("https://github.com/acme/project"), {}}
    };
    const auto repositories = GitHubRepositoryResolver::fromRemotes(remotes);
    QCOMPARE(repositories.size(), 2);
    QCOMPARE(repositories.at(0).remoteName, QStringLiteral("origin"));
    QCOMPARE(repositories.at(1).fullName(), QStringLiteral("acme/project"));
}

void GitHubTests::rejectsUntrustedOrAmbiguousRemoteUrls()
{
    QVERIFY(!GitHubRepositoryResolver::parseRemoteUrl(QStringLiteral("origin"),
        QStringLiteral("https://github.com.evil.test/octocat/repo")).has_value());
    QVERIFY(!GitHubRepositoryResolver::parseRemoteUrl(QStringLiteral("origin"),
        QStringLiteral("http://github.com/octocat/repo")).has_value());
    QVERIFY(!GitHubRepositoryResolver::parseRemoteUrl(QStringLiteral("origin"),
        QStringLiteral("https://github.com/octocat/repo/tree/main")).has_value());
    QVERIFY(!GitHubRepositoryResolver::parseRemoteUrl(QStringLiteral("origin"),
        QStringLiteral("ssh://git@gitlab.com/octocat/repo.git")).has_value());
    QVERIFY(!GitHubRepositoryResolver::parseRemoteUrl(QStringLiteral("origin"),
        QStringLiteral("https://token@github.com/octocat/repo.git")).has_value());
    QVERIFY(!GitHubRepositoryResolver::parseRemoteUrl(QStringLiteral("origin"),
        QStringLiteral("https://github.com:22/octocat/repo.git")).has_value());
    QVERIFY(!GitHubRepositoryResolver::parseRemoteUrl(QStringLiteral("origin"),
        QStringLiteral("ssh://alice@github.com/octocat/repo.git")).has_value());
    QVERIFY(!GitHubRepositoryResolver::parseRemoteUrl(QStringLiteral("origin"),
        QStringLiteral("git@github.com:../repo.git")).has_value());
}

void GitHubTests::mapsCheckStateAndConclusionSeparately()
{
    QCOMPARE(checkRunStatusText(QStringLiteral("queued"), {}), QStringLiteral("Queued"));
    QCOMPARE(checkRunStatusText(QStringLiteral("in_progress"), {}), QStringLiteral("In progress"));
    QCOMPARE(checkRunStatusText(QStringLiteral("completed"), QStringLiteral("success")), QStringLiteral("Success"));
    QCOMPARE(checkRunStatusText(QStringLiteral("completed"), QStringLiteral("failure")), QStringLiteral("Failure"));
    QCOMPARE(checkRunStatusText(QStringLiteral("completed"), QStringLiteral("cancelled")), QStringLiteral("Cancelled"));
    QCOMPARE(checkRunStatusText(QStringLiteral("completed"), QStringLiteral("skipped")), QStringLiteral("Skipped"));
    QCOMPARE(checkRunStatusText(QStringLiteral("completed"), QStringLiteral("neutral")), QStringLiteral("Neutral"));
    QCOMPARE(checkRunStatusText(QStringLiteral("completed"), {}), QStringLiteral("Unknown"));
}

void GitHubTests::runsDeviceFlowAsynchronouslyAndStoresOnlyAfterProfileVerification()
{
    FakeGitHubNetwork network;
    MemoryCredentialStore* stored = nullptr;
    GitHubService service(QStringLiteral("Iv1.testClientId"), QStringLiteral("12345678-1234-1234-1234-123456789abc"),
        makeStore(&stored), nullptr, &network);
    QSignalSpy codeSpy(&service, &GitHubService::deviceCodeReady);
    QSignalSpy doneSpy(&service, &GitHubService::deviceFlowFinished);
    service.beginDeviceFlow();
    QTRY_COMPARE_WITH_TIMEOUT(codeSpy.count(), 1, 4000);
    QCOMPARE(codeSpy.at(0).at(0).toString(), QStringLiteral("ABCD-EFGH"));
    QCOMPARE(codeSpy.at(0).at(1).toUrl().toString(), QStringLiteral("https://github.com/login/device"));
    QVERIFY(!stored->present);
    QTRY_COMPARE_WITH_TIMEOUT(doneSpy.count(), 1, 7000);
    QVERIFY(doneSpy.at(0).at(0).toBool());
    QVERIFY(stored->present);
    QCOMPARE(stored->value.accessToken, QStringLiteral("access-fixture"));
    QCOMPARE(stored->value.refreshToken, QStringLiteral("refresh-fixture"));
    QCOMPARE(stored->value.clientId, QStringLiteral("Iv1.testClientId"));
    QCOMPARE(service.connection().login, QStringLiteral("octocat"));
    QVERIFY(service.connection().message.contains(QStringLiteral("octocat")));
    QVERIFY(!service.connection().message.contains(QStringLiteral("access-fixture")));
    const auto profileRequest = std::find_if(network.requests.cbegin(), network.requests.cend(), [](const auto& request) {
        return request.url.path() == QStringLiteral("/user");
    });
    QVERIFY(profileRequest != network.requests.cend());
    QCOMPARE(profileRequest->authorization, QByteArrayLiteral("Bearer access-fixture"));
    QCOMPARE(network.pollTimes.size(), 2);
    QVERIFY(network.pollTimes.at(1) - network.pollTimes.at(0) >= 950);

    const auto codeRequest = network.requests.first();
    QCOMPARE(codeRequest.url.path(), QStringLiteral("/login/device/code"));
    QVERIFY(codeRequest.url.query().isEmpty());
    QVERIFY(QUrlQuery(QString::fromUtf8(codeRequest.body)).hasQueryItem(QStringLiteral("client_id")));
    const auto poll = std::find_if(network.requests.cbegin(), network.requests.cend(), [](const auto& request) {
        return request.url.path() == QStringLiteral("/login/oauth/access_token");
    });
    QVERIFY(poll != network.requests.cend());
    QVERIFY(QUrlQuery(QString::fromUtf8(poll->body)).hasQueryItem(QStringLiteral("device_code")));
    QCOMPARE(poll->authorization, QByteArray{});
}

void GitHubTests::reportsDeviceApprovalFollowedByApiTokenRejection()
{
    FakeGitHubNetwork network;
    network.rejectUserToken = true;
    MemoryCredentialStore* stored = nullptr;
    GitHubService service(QStringLiteral("Iv23liExample123"), QStringLiteral("12345678-1234-1234-1234-123456789abc"),
        makeStore(&stored), nullptr, &network);
    QSignalSpy done(&service, &GitHubService::deviceFlowFinished);
    service.beginDeviceFlow();
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 7000);
    QVERIFY(!done.first().at(0).toBool());
    const QString message = done.first().at(1).toString();
    QVERIFY(message.contains(QStringLiteral("GET /user")));
    QVERIFY(message.contains(QStringLiteral("HTTP 401")));
    QVERIFY(message.contains(QStringLiteral("Bad credentials")));
    QVERIFY(!message.contains(QStringLiteral("access-fixture")));
    QVERIFY(!stored->present);
}

void GitHubTests::cancellationIgnoresTheLatePollResponse()
{
    FakeGitHubNetwork network;
    MemoryCredentialStore* stored = nullptr;
    GitHubService service(QStringLiteral("Iv1.testClientId"), QStringLiteral("12345678-1234-1234-1234-123456789abc"),
        makeStore(&stored), nullptr, &network);
    network.onPoll = [&service] { service.cancelDeviceFlow(); };
    QSignalSpy doneSpy(&service, &GitHubService::deviceFlowFinished);
    service.beginDeviceFlow();
    QTRY_VERIFY_WITH_TIMEOUT(network.pollCount >= 1, 5000);
    QTest::qWait(200);
    QCOMPARE(doneSpy.count(), 0);
    QVERIFY(!stored->present);
    QVERIFY(service.connection().state == GitHubConnection::State::Disconnected
        || service.connection().state == GitHubConnection::State::Error);
}

void GitHubTests::slowDownAddsTheDocumentedDelay()
{
    FakeGitHubNetwork network;
    network.pollMode = FakeGitHubNetwork::PollMode::SlowDown;
    MemoryCredentialStore* stored = nullptr;
    GitHubService service(QStringLiteral("Iv1.testClientId"), QStringLiteral("12345678-1234-1234-1234-123456789abc"),
        makeStore(&stored), nullptr, &network);
    service.beginDeviceFlow();
    QTRY_COMPARE_WITH_TIMEOUT(network.pollCount, 1, 5000);
    QTest::qWait(2500);
    QCOMPARE(network.pollCount, 1);
    service.cancelDeviceFlow();
    QVERIFY(!stored->present);
}

void GitHubTests::restoresAndRotatesRefreshCredentials()
{
    FakeGitHubNetwork network;
    MemoryCredentialStore* stored = nullptr;
    auto store = makeStore(&stored);
    stored->present = true;
    stored->value.clientId = QStringLiteral("Iv1.testClientId");
    stored->value.accessToken = QStringLiteral("expired-access");
    stored->value.accessTokenExpiresAtUtc = QDateTime::currentDateTimeUtc().addSecs(-5);
    stored->value.refreshToken = QStringLiteral("valid-refresh");
    stored->value.refreshTokenExpiresAtUtc = QDateTime::currentDateTimeUtc().addDays(30);
    stored->value.login = QStringLiteral("old-login");
    GitHubService service(QStringLiteral("Iv1.testClientId"), QStringLiteral("12345678-1234-1234-1234-123456789abc"),
        std::move(store), nullptr, &network);
    service.recheckConnection();
    QTRY_COMPARE_WITH_TIMEOUT(service.connection().state, GitHubConnection::State::Connected, 4000);
    QCOMPARE(stored->value.accessToken, QStringLiteral("replacement-access"));
    QCOMPARE(stored->value.refreshToken, QStringLiteral("replacement-refresh"));
    QCOMPARE(stored->value.login, QStringLiteral("octocat"));
    QVERIFY(std::any_of(network.requests.cbegin(), network.requests.cend(), [](const auto& request) {
        return request.url.path() == QStringLiteral("/login/oauth/access_token")
            && QUrlQuery(QString::fromUtf8(request.body)).queryItemValue(QStringLiteral("grant_type"))
                == QStringLiteral("refresh_token");
    }));
}

void GitHubTests::lockUnlockAndDisconnectRespectCredentialBoundary()
{
    FakeGitHubNetwork network;
    MemoryCredentialStore* stored = nullptr;
    auto store = makeStore(&stored);
    stored->present = true;
    stored->value.clientId = QStringLiteral("Iv1.testClientId");
    stored->value.accessToken = QStringLiteral("active-access");
    stored->value.accessTokenExpiresAtUtc = QDateTime::currentDateTimeUtc().addSecs(3600);
    stored->value.login = QStringLiteral("old-login");
    GitHubService service(QStringLiteral("Iv1.testClientId"), QStringLiteral("12345678-1234-1234-1234-123456789abc"),
        std::move(store), nullptr, &network);

    service.setSessionActive(false);
    QCOMPARE(service.connection().state, GitHubConnection::State::Locked);
    const qsizetype requestCountWhileLocked = network.requests.size();
    service.loadPullRequests({QStringLiteral("origin"), QStringLiteral("octocat"), QStringLiteral("Hello-World")},
        QStringLiteral("open"), 1);
    QTest::qWait(100);
    QCOMPARE(network.requests.size(), requestCountWhileLocked);

    service.setSessionActive(true);
    QTRY_COMPARE_WITH_TIMEOUT(service.connection().state, GitHubConnection::State::Connected, 3000);
    QVERIFY(stored->present);
    service.disconnectGitHub();
    QVERIFY(stored->removed);
    QVERIFY(!stored->present);
    QCOMPARE(service.connection().state, GitHubConnection::State::Disconnected);
}

void GitHubTests::revokedRefreshTokenRequiresReauthorization()
{
    FakeGitHubNetwork network;
    network.rejectRefresh = true;
    MemoryCredentialStore* stored = nullptr;
    auto store = makeStore(&stored);
    stored->present = true;
    stored->value.clientId = QStringLiteral("Iv1.testClientId");
    stored->value.accessToken = QStringLiteral("expired-access");
    stored->value.accessTokenExpiresAtUtc = QDateTime::currentDateTimeUtc().addSecs(-5);
    stored->value.refreshToken = QStringLiteral("revoked-refresh");
    stored->value.refreshTokenExpiresAtUtc = QDateTime::currentDateTimeUtc().addDays(10);
    stored->value.login = QStringLiteral("old-login");
    GitHubService service(QStringLiteral("Iv1.testClientId"), QStringLiteral("12345678-1234-1234-1234-123456789abc"),
        std::move(store), nullptr, &network);

    service.recheckConnection();
    QTRY_COMPARE_WITH_TIMEOUT(service.connection().state, GitHubConnection::State::ReauthorizationRequired, 3000);
    QVERIFY(service.connection().message.contains(QStringLiteral("Reconnect")));
    const qsizetype requestsAfterFailure = network.requests.size();
    service.loadPullRequests({QStringLiteral("origin"), QStringLiteral("octocat"), QStringLiteral("Hello-World")},
        QStringLiteral("open"), 1);
    QTest::qWait(100);
    QCOMPARE(network.requests.size(), requestsAfterFailure);
    QCOMPARE(stored->value.refreshToken, QStringLiteral("revoked-refresh"));
}

void GitHubTests::changingClientIdRequiresReauthorization()
{
    FakeGitHubNetwork network;
    MemoryCredentialStore* stored = nullptr;
    auto store = makeStore(&stored);
    stored->present = true;
    stored->value.clientId = QStringLiteral("Iv1.testClientId");
    stored->value.accessToken = QStringLiteral("active-access");
    stored->value.accessTokenExpiresAtUtc = QDateTime::currentDateTimeUtc().addSecs(3600);
    stored->value.login = QStringLiteral("old-login");
    GitHubService service(QStringLiteral("Iv1.testClientId"), QStringLiteral("12345678-1234-1234-1234-123456789abc"),
        std::move(store), nullptr, &network);
    service.recheckConnection();
    QTRY_COMPARE_WITH_TIMEOUT(service.connection().state, GitHubConnection::State::Connected, 3000);

    const qsizetype beforeConfigurationChange = network.requests.size();
    service.setClientId(QStringLiteral("Iv1.replacementClientId"));
    QCOMPARE(service.connection().state, GitHubConnection::State::ReauthorizationRequired);
    QCOMPARE(network.requests.size(), beforeConfigurationChange);
}

void GitHubTests::secureStoreFailureDoesNotClaimConnection()
{
    FakeGitHubNetwork network;
    MemoryCredentialStore* stored = nullptr;
    auto store = makeStore(&stored);
    stored->failSave = true;
    GitHubService service(QStringLiteral("Iv1.testClientId"), QStringLiteral("12345678-1234-1234-1234-123456789abc"),
        std::move(store), nullptr, &network);
    QSignalSpy doneSpy(&service, &GitHubService::deviceFlowFinished);
    service.beginDeviceFlow();
    QTRY_COMPARE_WITH_TIMEOUT(doneSpy.count(), 1, 7000);
    QVERIFY(!doneSpy.at(0).at(0).toBool());
    QVERIFY(!stored->present);
    QVERIFY(service.connection().state != GitHubConnection::State::Connected);
    QVERIFY(!service.connection().message.contains(QStringLiteral("access-fixture")));
}

void GitHubTests::missingClientIdDoesNotStartNetworkRequests()
{
    FakeGitHubNetwork network;
    MemoryCredentialStore* stored = nullptr;
    GitHubService service({}, QStringLiteral("12345678-1234-1234-1234-123456789abc"),
        makeStore(&stored), nullptr, &network);
    QSignalSpy doneSpy(&service, &GitHubService::deviceFlowFinished);
    service.beginDeviceFlow();
    QCOMPARE(network.requests.size(), 0);
    QCOMPARE(doneSpy.count(), 1);
    QVERIFY(!doneSpy.at(0).at(0).toBool());
    QCOMPARE(service.connection().state, GitHubConnection::State::NotConfigured);
}

void GitHubTests::acceptsLegacyAndCurrentGitHubAppClientIdFormats()
{
    FakeGitHubNetwork legacyNetwork;
    MemoryCredentialStore* legacyStore = nullptr;
    GitHubService legacy(QStringLiteral("Iv1.abc123"), QStringLiteral("12345678-1234-1234-1234-123456789abc"),
        makeStore(&legacyStore), nullptr, &legacyNetwork);
    QVERIFY(legacy.hasValidClientId());

    FakeGitHubNetwork currentNetwork;
    MemoryCredentialStore* currentStore = nullptr;
    GitHubService current(QStringLiteral("Iv23liExample123"), QStringLiteral("12345678-1234-1234-1234-123456789abc"),
        makeStore(&currentStore), nullptr, &currentNetwork);
    QVERIFY(current.hasValidClientId());
    QCOMPARE(current.connection().state, GitHubConnection::State::Disconnected);

    current.setClientId(QStringLiteral("12345678"));
    QVERIFY(!current.hasValidClientId());
    QCOMPARE(current.connection().state, GitHubConnection::State::NotConfigured);
}

void GitHubTests::authorizationDenialDoesNotPersistCredentials()
{
    FakeGitHubNetwork network;
    network.pollMode = FakeGitHubNetwork::PollMode::Denied;
    MemoryCredentialStore* stored = nullptr;
    GitHubService service(QStringLiteral("Iv1.testClientId"), QStringLiteral("12345678-1234-1234-1234-123456789abc"),
        makeStore(&stored), nullptr, &network);
    QSignalSpy done(&service, &GitHubService::deviceFlowFinished);
    service.beginDeviceFlow();
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 5000);
    QVERIFY(!done.first().at(0).toBool());
    QVERIFY(!stored->present);
    QCOMPARE(service.connection().state, GitHubConnection::State::Error);
    QVERIFY(service.connection().message.contains(QStringLiteral("denied"), Qt::CaseInsensitive));
}

void GitHubTests::expiredAccessWithoutRefreshRequiresAuthorization()
{
    FakeGitHubNetwork network;
    MemoryCredentialStore* stored = nullptr;
    auto store = makeStore(&stored);
    stored->present = true;
    stored->value.clientId = QStringLiteral("Iv1.testClientId");
    stored->value.accessToken = QStringLiteral("expired-access");
    stored->value.accessTokenExpiresAtUtc = QDateTime::currentDateTimeUtc().addSecs(-1);
    stored->value.login = QStringLiteral("old-login");
    GitHubService service(QStringLiteral("Iv1.testClientId"), QStringLiteral("12345678-1234-1234-1234-123456789abc"),
        std::move(store), nullptr, &network);
    service.recheckConnection();
    QCOMPARE(service.connection().state, GitHubConnection::State::ReauthorizationRequired);
    QVERIFY(service.connection().message.contains(QStringLiteral("Reconnect")));
    QVERIFY(std::none_of(network.requests.cbegin(), network.requests.cend(), [](const auto& request) {
        return request.url.path() == QStringLiteral("/login/oauth/access_token");
    }));
}
