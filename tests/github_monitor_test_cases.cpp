#include "github_test.h"

void GitHubTests::monitorSnapshotUsesBoundedAuthorizedEndpoints()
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
    QSignalSpy loaded(&service, &GitHubService::monitorSnapshotLoaded);
    service.loadMonitorSnapshot({QStringLiteral("origin"), QStringLiteral("octocat"), QStringLiteral("Hello-World")});
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 3000);
    const auto snapshot = qvariant_cast<GitHubMonitorSnapshot>(loaded.at(0).at(0));
    QCOMPARE(snapshot.pullRequests.size(), 1);
    QCOMPARE(snapshot.workflowRuns.size(), 1);
    QCOMPARE(snapshot.workflowRuns.first().conclusion, QStringLiteral("success"));
    int authorizedRequests = 0;
    for (const auto& request : network.requests) {
        if (request.url.path().startsWith(QStringLiteral("/repos/octocat/Hello-World/"))) {
            QCOMPARE(request.authorization, QByteArrayLiteral("Bearer active-access"));
            ++authorizedRequests;
        }
    }
    QCOMPARE(authorizedRequests, 2);
}

void GitHubTests::cancellationInvalidatesMonitorResponses()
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
    QSignalSpy loaded(&service, &GitHubService::monitorSnapshotLoaded);
    service.loadMonitorSnapshot({QStringLiteral("origin"), QStringLiteral("octocat"), QStringLiteral("Hello-World")});
    service.cancelMonitoringRequests();
    QTest::qWait(100);
    QCOMPARE(loaded.count(), 0);
}

void GitHubTests::reportsGitHubRateLimitReset()
{
    FakeGitHubNetwork network;
    network.rateLimitPulls = true;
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
    QSignalSpy loaded(&service, &GitHubService::pullRequestsLoaded);
    service.loadPullRequests({QStringLiteral("origin"), QStringLiteral("octocat"), QStringLiteral("Hello-World")},
        QStringLiteral("open"), 1);
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 3000);
    QVERIFY(loaded.first().at(3).toString().contains(QStringLiteral("rate limit"), Qt::CaseInsensitive));
    QVERIFY(loaded.first().at(3).toString().contains(QStringLiteral("Try again after")));
}

void GitHubTests::workspaceMonitoringNotifiesOnTransitionsAndRestoresItsBaseline()
{
    constexpr auto workspaceId = "12345678-1234-1234-1234-123456789abc";
    FakeGitHubNetwork network;
    network.monitorRunInProgress = true;
    MemoryCredentialStore* stored = nullptr;
    auto store = makeStore(&stored);
    stored->present = true;
    stored->value.clientId = QStringLiteral("Iv1.testClientId");
    stored->value.accessToken = QStringLiteral("active-access");
    stored->value.accessTokenExpiresAtUtc = QDateTime::currentDateTimeUtc().addSecs(3600);
    stored->value.login = QStringLiteral("old-login");
    GitHubService github(QStringLiteral("Iv1.testClientId"), QString::fromLatin1(workspaceId),
        std::move(store), nullptr, &network);
    github.recheckConnection();
    QTRY_COMPARE_WITH_TIMEOUT(github.connection().state, GitHubConnection::State::Connected, 3000);

    MemorySettingsRepository settingsRepository;
    devhub::application::settings::SettingsService settings(settingsRepository);
    QVERIFY(settings.setValue(QStringLiteral("github/monitoringEnabled"), true, QString::fromLatin1(workspaceId)));
    QVERIFY(settings.setValue(QStringLiteral("github/refreshIntervalSeconds"), 3600, QString::fromLatin1(workspaceId)));
    TestClock clock;
    devhub::shared::identifiers::UuidIdGenerator ids;
    devhub::application::events::ApplicationEventHub events;
    devhub::application::notifications::NotificationService notifications(clock, ids, events);
    QSignalSpy raised(&events, &devhub::application::events::ApplicationEventHub::notificationRaised);
    devhub::application::github::GitHubMonitorService monitor(github, settings, notifications);
    const devhub::application::github::GitHubRepository repository{
        QStringLiteral("origin"), QStringLiteral("octocat"), QStringLiteral("Hello-World")};
    monitor.setTarget(QString::fromLatin1(workspaceId), repository);
    QTRY_VERIFY_WITH_TIMEOUT(!settings.value(QStringLiteral("github/monitorSnapshot"), QString::fromLatin1(workspaceId))
        .toString().isEmpty(), 5000);
    QCOMPARE(raised.count(), 0); // A first poll establishes a baseline without backfilling notifications.

    network.monitorPrMerged = true;
    network.monitorRunInProgress = false;
    monitor.configurationChanged();
    QTRY_COMPARE_WITH_TIMEOUT(raised.count(), 2, 5000);
    bool sawMerge = false;
    bool sawActions = false;
    for (const auto& item : raised) {
        const auto notification = qvariant_cast<devhub::application::notifications::Notification>(item.at(0));
        QCOMPARE(notification.category, devhub::application::notifications::NotificationCategory::GitHub);
        QCOMPARE(notification.workspaceId.value().toString(QUuid::WithoutBraces), QString::fromLatin1(workspaceId));
        sawMerge = sawMerge || notification.title.contains(QStringLiteral("merged"), Qt::CaseInsensitive);
        sawActions = sawActions || notification.title.contains(QStringLiteral("Actions"));
        QVERIFY(notification.deduplicationKey.startsWith(QStringLiteral("github:")));
    }
    QVERIFY(sawMerge);
    QVERIFY(sawActions);

    const qsizetype beforeRestart = network.requests.size();
    devhub::application::github::GitHubMonitorService resumed(github, settings, notifications);
    resumed.setTarget(QString::fromLatin1(workspaceId), repository);
    QTRY_VERIFY_WITH_TIMEOUT(network.requests.size() >= beforeRestart + 2, 5000);
    QTest::qWait(150);
    QCOMPARE(raised.count(), 2); // The persisted snapshot prevents replay after a new monitor starts.
}
