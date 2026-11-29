#include "../src/application/github/GitHubRepositoryResolver.h"
#include "../src/application/github/GitHubMonitorService.h"
#include "../src/application/github/GitHubService.h"
#include "../src/application/events/ApplicationEventHub.h"
#include "../src/application/notifications/NotificationService.h"
#include "../src/application/settings/SettingsService.h"
#include "../src/presentation/git/GitHubPullRequestsPanel.h"
#include "../src/shared/identifiers/IdGenerator.h"
#include "../src/shared/time/ApplicationClock.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTableWidget>
#include <QTabWidget>
#include <QTextBrowser>
#include <QTest>
#include <QTimer>
#include <QUrlQuery>

#include <algorithm>
#include <cstring>
#include <functional>
#include <memory>

using namespace devhub::application::github;

namespace {
struct RecordedRequest final
{
    QByteArray method;
    QUrl url;
    QByteArray body;
    QByteArray authorization;
    qint64 atMs = 0;
};

class FakeReply final : public QNetworkReply
{
public:
    FakeReply(QNetworkAccessManager* manager, const QNetworkRequest& request, QNetworkAccessManager::Operation operation,
              QByteArray body, int status, QByteArray link = {}, QByteArray rateRemaining = {},
              QByteArray rateReset = {}, bool deferred = false, QByteArray location = {})
        : QNetworkReply(manager), m_body(std::move(body)), m_deferred(deferred)
    {
        setRequest(request);
        setUrl(request.url());
        setOperation(operation);
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, status);
        setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        if (!link.isEmpty()) setRawHeader("Link", std::move(link));
        if (!rateRemaining.isEmpty()) setRawHeader("X-RateLimit-Remaining", std::move(rateRemaining));
        if (!rateReset.isEmpty()) setRawHeader("X-RateLimit-Reset", std::move(rateReset));
        if (!location.isEmpty()) setRawHeader("Location", std::move(location));
        open(QIODevice::ReadOnly | QIODevice::Unbuffered);
        if (!m_deferred) QTimer::singleShot(0, this, &FakeReply::finishResponse);
    }

    void finishResponse()
    {
        if (isFinished()) return;
        emit readyRead();
        if (isFinished()) return;
        setFinished(true);
        emit finished();
    }

    void abort() override
    {
        aborted = true;
        if (m_deferred) return; // Allows a cancelled request to deliver a late reply in tests.
        if (isFinished()) return;
        setError(QNetworkReply::OperationCanceledError, QStringLiteral("cancelled"));
        setFinished(true);
        emit finished();
    }

    bool aborted = false;

    qint64 bytesAvailable() const override
    {
        return m_body.size() - m_offset + QNetworkReply::bytesAvailable();
    }

protected:
    qint64 readData(char* destination, qint64 maximum) override
    {
        if (m_offset >= m_body.size()) return -1;
        const qint64 count = qMin(maximum, static_cast<qint64>(m_body.size()) - m_offset);
        std::memcpy(destination, m_body.constData() + m_offset, static_cast<size_t>(count));
        m_offset += count;
        return count;
    }

private:
    QByteArray m_body;
    qint64 m_offset = 0;
    bool m_deferred = false;
};

class FakeGitHubNetwork final : public QNetworkAccessManager
{
public:
    enum class PollMode { PendingThenSuccess, SlowDown, Denied };
    PollMode pollMode = PollMode::PendingThenSuccess;
    QVector<RecordedRequest> requests;
    QVector<qint64> pollTimes;
    std::function<void()> onPoll;
    int pollCount = 0;
    bool rejectRefresh = false;
    bool rateLimitPulls = false;
    bool monitorPrMerged = false;
    bool monitorRunInProgress = false;
    bool rejectUserToken = false;
    struct Response {
        QByteArray body;
        int status = 200;
        bool deferred = false;
        QByteArray location{};
    };
    QHash<QString, Response> responses;
    QHash<QString, QVector<QPointer<FakeReply>>> pending;

    int count(const QString& path) const
    {
        return static_cast<int>(std::count_if(requests.cbegin(), requests.cend(), [&](const auto& request) {
            return request.url.path() == path || request.url.path() + QLatin1Char('?') + request.url.query() == path;
        }));
    }

protected:
    QNetworkReply* createRequest(Operation operation, const QNetworkRequest& request,
                                 QIODevice* outgoingData = nullptr) override
    {
        RecordedRequest recorded;
        recorded.method = operation == PostOperation ? QByteArrayLiteral("POST")
            : operation == GetOperation ? QByteArrayLiteral("GET") : QByteArrayLiteral("OTHER");
        recorded.url = request.url();
        recorded.body = outgoingData ? outgoingData->readAll() : QByteArray{};
        recorded.authorization = request.rawHeader("Authorization");
        recorded.atMs = QDateTime::currentMSecsSinceEpoch();
        requests.push_back(recorded);

        const QString path = request.url().path();
        QString key = path + QLatin1Char('?') + request.url().query();
        if (!responses.contains(key)) key = path;
        const auto fixture = responses.constFind(key);
        if (fixture != responses.cend()) {
            auto* reply = new FakeReply(this, request, operation, fixture->body, fixture->status,
                                        {}, {}, {}, fixture->deferred, fixture->location);
            if (fixture->deferred) pending[key].append(reply);
            return reply;
        }
        QByteArray response;
        int status = 200;
        QByteArray link;
        QByteArray rateRemaining;
        QByteArray rateReset;
        if (path == QStringLiteral("/login/device/code")) {
            response = R"({"device_code":"device-secret-fixture","user_code":"ABCD-EFGH","verification_uri":"https://github.com/login/device","expires_in":90,"interval":1})";
        } else if (path == QStringLiteral("/login/oauth/access_token")) {
            const QUrlQuery form(QString::fromUtf8(recorded.body));
            const QString grant = form.queryItemValue(QStringLiteral("grant_type"));
            if (grant == QStringLiteral("refresh_token")) {
                response = rejectRefresh
                    ? R"({"error":"bad_refresh_token"})"
                    : R"({"access_token":"replacement-access","expires_in":28800,"refresh_token":"replacement-refresh","refresh_token_expires_in":15897600,"token_type":"bearer"})";
            } else {
                ++pollCount;
                pollTimes.push_back(recorded.atMs);
                if (onPoll) onPoll();
                if (pollMode == PollMode::Denied) response = R"({"error":"access_denied"})";
                else if (pollMode == PollMode::SlowDown && pollCount == 1)
                    response = R"({"error":"slow_down","interval":6})";
                else if (pollMode == PollMode::PendingThenSuccess && pollCount == 1)
                    response = R"({"error":"authorization_pending"})";
                else response = R"({"access_token":"access-fixture","expires_in":28800,"refresh_token":"refresh-fixture","refresh_token_expires_in":15897600,"token_type":"bearer"})";
            }
        } else if (path == QStringLiteral("/user")) {
            if (request.rawHeader("Authorization").isEmpty()) status = 401;
            else if (rejectUserToken) {
                status = 401;
                response = R"({"message":"Bad credentials"})";
            }
            else response = R"({"login":"octocat","avatar_url":"https://avatars.githubusercontent.com/u/583231?v=4","html_url":"https://github.com/octocat"})";
        } else if (path == QStringLiteral("/repos/octocat/Hello-World/pulls")) {
            if (rateLimitPulls) {
                status = 403;
                response = R"({"message":"API rate limit exceeded"})";
                rateRemaining = QByteArrayLiteral("0");
                rateReset = QByteArray::number(QDateTime::currentSecsSinceEpoch() + 60);
            } else if (monitorPrMerged) {
                response = R"([{"number":42,"title":"Fixture PR","user":{"login":"octocat"},"head":{"ref":"feature","sha":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"},"base":{"ref":"main","sha":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"},"state":"closed","draft":false,"merged_at":"2026-11-03T10:00:00Z","created_at":"2026-11-01T10:00:00Z","updated_at":"2026-11-03T10:00:00Z","html_url":"https://github.com/octocat/Hello-World/pull/42"}])";
            } else {
                response = R"([{"number":42,"title":"Fixture PR","user":{"login":"octocat"},"head":{"ref":"feature","sha":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"},"base":{"ref":"main","sha":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"},"state":"open","draft":true,"merged_at":null,"created_at":"2026-11-01T10:00:00Z","updated_at":"2026-11-02T10:00:00Z","html_url":"https://github.com/octocat/Hello-World/pull/42"}])";
                link = R"(<https://api.github.com/repos/octocat/Hello-World/pulls?page=2>; rel="next")";
            }
        } else if (path == QStringLiteral("/repos/octocat/Hello-World/actions/runs")) {
            response = monitorRunInProgress
                ? R"({"total_count":1,"workflow_runs":[{"id":7,"name":"CI","status":"in_progress","conclusion":null,"head_sha":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","html_url":"https://github.com/octocat/Hello-World/actions/runs/7","run_started_at":"2026-11-02T09:00:00Z","created_at":"2026-11-02T09:00:00Z","updated_at":"2026-11-02T09:03:00Z"}]})"
                : R"({"total_count":1,"workflow_runs":[{"id":7,"name":"CI","status":"completed","conclusion":"success","head_sha":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","html_url":"https://github.com/octocat/Hello-World/actions/runs/7","run_started_at":"2026-11-02T09:00:00Z","created_at":"2026-11-02T09:00:00Z","updated_at":"2026-11-02T09:05:00Z"}]})";
        } else {
            status = 404;
            response = R"({"message":"Not Found"})";
        }
        return new FakeReply(this, request, operation, response, status, link, rateRemaining, rateReset);
    }
};

class MemorySettingsRepository final : public devhub::application::settings::ISettingsRepository
{
public:
    devhub::application::settings::SettingValues global;
    QHash<QString, devhub::application::settings::SettingValues> workspaces;

    devhub::shared::common::Result<devhub::application::settings::SettingValues> load(
        devhub::application::settings::SettingScope scope, const QString& workspaceId = {}) override
    {
        return devhub::shared::common::Result<devhub::application::settings::SettingValues>::success(
            scope == devhub::application::settings::SettingScope::Workspace
                ? workspaces.value(workspaceId) : global);
    }

    devhub::shared::common::Result<void> save(devhub::application::settings::SettingScope scope,
        const QString& workspaceId, const QString& id, const QVariant& value) override
    {
        if (scope == devhub::application::settings::SettingScope::Workspace)
            workspaces[workspaceId].insert(id, value);
        else global.insert(id, value);
        return devhub::shared::common::Result<void>::success();
    }

    devhub::shared::common::Result<void> saveBatch(
        const devhub::application::settings::SettingUpdates& updates) override
    {
        for (const auto& update : updates) {
            const auto result = save(update.scope, update.workspaceId, update.id, update.value);
            if (!result) return result;
        }
        return devhub::shared::common::Result<void>::success();
    }
};

class TestClock final : public devhub::shared::time::IApplicationClock
{
public:
    QDateTime utcNow() const override { return QDateTime::currentDateTimeUtc(); }
};

class MemoryCredentialStore final : public IGitHubCredentialStore
{
public:
    GitHubCredentials value;
    bool present = false;
    bool failSave = false;
    bool removed = false;

    bool load(const QString&, GitHubCredentials& credentials, QString& error) override
    {
        Q_UNUSED(error);
        if (present) credentials = value;
        return true;
    }
    bool save(const QString&, const GitHubCredentials& credentials, QString& error) override
    {
        if (failSave) {
            error = QStringLiteral("secure store fixture failure");
            return false;
        }
        value = credentials;
        present = true;
        return true;
    }
    bool remove(const QString&, QString& error) override
    {
        Q_UNUSED(error);
        present = false;
        removed = true;
        value = {};
        return true;
    }
};

std::unique_ptr<MemoryCredentialStore> makeStore(MemoryCredentialStore** storeOut)
{
    auto store = std::make_unique<MemoryCredentialStore>();
    *storeOut = store.get();
    return store;
}
}

class GitHubTests final : public QObject
{
    Q_OBJECT
private slots:
    void parsesSupportedRemoteForms();
    void rejectsUntrustedOrAmbiguousRemoteUrls();
    void mapsCheckStateAndConclusionSeparately();
    void runsDeviceFlowAsynchronouslyAndStoresOnlyAfterProfileVerification();
    void reportsDeviceApprovalFollowedByApiTokenRejection();
    void cancellationIgnoresTheLatePollResponse();
    void slowDownAddsTheDocumentedDelay();
    void restoresAndRotatesRefreshCredentials();
    void dashboardLoadsPullRequestSectionsOnDemand();
    void lockUnlockAndDisconnectRespectCredentialBoundary();
    void revokedRefreshTokenRequiresReauthorization();
    void changingClientIdRequiresReauthorization();
    void secureStoreFailureDoesNotClaimConnection();
    void missingClientIdDoesNotStartNetworkRequests();
    void acceptsLegacyAndCurrentGitHubAppClientIdFormats();
    void loadsPullRequestsWithPaginationAndASeparateStatus();
    void monitorSnapshotUsesBoundedAuthorizedEndpoints();
    void cancellationInvalidatesMonitorResponses();
    void authorizationDenialDoesNotPersistCredentials();
    void expiredAccessWithoutRefreshRequiresAuthorization();
    void reportsGitHubRateLimitReset();
    void workspaceMonitoringNotifiesOnTransitionsAndRestoresItsBaseline();
};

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

void GitHubTests::dashboardLoadsPullRequestSectionsOnDemand()
{
    using devhub::presentation::git::GitHubPullRequestsPanel;
    FakeGitHubNetwork network;
    MemoryCredentialStore* stored = nullptr;
    auto store = makeStore(&stored);
    stored->present = true;
    const QString clientId = QStringLiteral("Iv1.testClientId");
    stored->value.clientId = clientId;
    stored->value.accessToken = QStringLiteral("valid-access");
    stored->value.accessTokenExpiresAtUtc = QDateTime::currentDateTimeUtc().addSecs(3600);
    const QString workspaceId = QStringLiteral("12345678-1234-1234-1234-123456789abc");
    GitHubService service(clientId, workspaceId, std::move(store), nullptr, &network);
    service.recheckConnection();
    QTRY_COMPARE(service.connection().state, GitHubConnection::State::Connected);

    const QString root = QStringLiteral("/repos/octocat/Hello-World");
    const QString pulls = root + QStringLiteral("/pulls");
    const QString pr42 = pulls + QStringLiteral("/42");
    const QString pr43 = pulls + QStringLiteral("/43");
    const QString files42 = pr42 + QStringLiteral("/files");
    const QString files43 = pr43 + QStringLiteral("/files");
    const QString reviews = pr42 + QStringLiteral("/reviews");
    const QString comments = root + QStringLiteral("/issues/42/comments");
    const QString sha(40, QLatin1Char('a'));
    const QString checks = root + QStringLiteral("/commits/%1/check-runs").arg(sha);
    const QString runs = root + QStringLiteral("/actions/runs?head_sha=%1&per_page=100").arg(sha);
    const QString history = root + QStringLiteral("/actions/runs?per_page=50&page=1");
    const QString jobs7 = root + QStringLiteral("/actions/runs/7/jobs");
    const QString jobs8 = root + QStringLiteral("/actions/runs/8/jobs");
    const QString logs = root + QStringLiteral("/actions/jobs/70/logs");
    const auto prJson = [&sha](int number) {
        const QJsonObject pr{
            {QStringLiteral("number"), number}, {QStringLiteral("title"), QStringLiteral("Fixture %1").arg(number)},
            {QStringLiteral("html_url"), QStringLiteral("https://github.com/octocat/Hello-World/pull/%1").arg(number)},
            {QStringLiteral("body"), QStringLiteral("Overview body")},
            {QStringLiteral("head"), QJsonObject{{QStringLiteral("sha"), sha}}}
        };
        return QJsonDocument(pr).toJson(QJsonDocument::Compact);
    };
    network.responses.insert(pulls, {QByteArray("[") + prJson(42) + "," + prJson(43) + "]"});
    network.responses.insert(pr42, {prJson(42), 200, true});
    network.responses.insert(pr43, {prJson(43), 200, true});
    network.responses.insert(files42, {R"([{"filename":"first.cpp","patch":"+first"}])", 200, true});
    network.responses.insert(files43, {R"([{"filename":"old.cpp"}])", 200, true});
    network.responses.insert(reviews, {R"([{"state":"APPROVED","user":{"login":"reviewer"},"body":"Looks good"}])",
                                       200, true});
    network.responses.insert(comments, {"{}", 500, true});
    network.responses.insert(checks, {"{}", 500, true});
    network.responses.insert(runs, {R"({"workflow_runs":[
        {"id":7,"name":"First run","head_sha":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","status":"completed","conclusion":"failure"},
        {"id":8,"name":"Second run","head_sha":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","status":"completed","conclusion":"failure"},
        {"id":9,"name":"Unrelated","head_sha":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","status":"completed","conclusion":"failure"}
    ]})", 200, true});
    network.responses.insert(jobs7, {R"({"jobs":[
        {"id":70,"name":"Build","conclusion":"failure","steps":[{"name":"Compile","conclusion":"failure"}]},
        {"id":71,"name":"Setup","conclusion":"success"}
    ]})", 200, true});
    network.responses.insert(jobs8, {R"({"jobs":[]})", 200, true});
    network.responses.insert(logs, {"", 302, false, "https://fixture.blob.core.windows.net/job.log"});
    network.responses.insert(QStringLiteral("/job.log"), {"fixture log"});

    GitHubPullRequestsPanel panel(service, nullptr, nullptr);
    panel.setWorkspace(QUuid(workspaceId));
    panel.setRepositories({{QStringLiteral("origin"), QStringLiteral("octocat"), QStringLiteral("Hello-World")}});
    auto* table = panel.findChild<QTableWidget*>(QStringLiteral("githubPullRequestTable"));
    auto* tabs = panel.findChild<QTabWidget*>(QStringLiteral("githubPullRequestDetailTabs"));
    auto* heading = panel.findChild<QLabel*>(QStringLiteral("githubDetailHeading"));
    auto* files = panel.findChild<QListWidget*>(QStringLiteral("githubPullRequestFiles"));
    auto* reviewItems = panel.findChild<QListWidget*>(QStringLiteral("githubPullRequestReviews"));
    auto* checkItems = panel.findChild<QListWidget*>(QStringLiteral("githubPullRequestChecks"));
    auto* jobItems = panel.findChild<QListWidget*>(QStringLiteral("githubPullRequestRunJobs"));
    auto* jobDetails = panel.findChild<QPlainTextEdit*>(QStringLiteral("githubPullRequestCheckDetails"));
    auto* loadLog = panel.findChild<QPushButton*>(QStringLiteral("githubPullRequestLoadJobLog"));
    QVERIFY(table && tabs && heading && files && reviewItems && checkItems && jobItems && jobDetails && loadLog);
    auto* overview = tabs->widget(0)->findChild<QTextBrowser*>();
    QVERIFY(overview);
    const auto rowFor = [table](int number) {
        for (int row = 0; row < table->rowCount(); ++row)
            if (table->item(row, 0)->data(Qt::UserRole).toInt() == number) return row;
        return -1;
    };
    const auto reply = [&network](const QString& endpoint, qsizetype index = 0) {
        return network.pending.value(endpoint).value(index);
    };
    QTRY_COMPARE(table->rowCount(), 2);
    table->setCurrentCell(rowFor(42), 0);
    QCOMPARE(network.count(pr42), 1);
    QCOMPARE(table->item(rowFor(42), 5)->text(), QStringLiteral("Unknown"));
    QCOMPARE(table->item(rowFor(42), 6)->text(), QStringLiteral("Unknown"));
    QVERIFY(reply(pr42));
    reply(pr42)->finishResponse();
    QVERIFY(heading->text().contains(QStringLiteral("Fixture 42")));
    QVERIFY(overview->toPlainText().contains(QStringLiteral("Overview body")));
    for (const auto& path : {files42, reviews, comments, checks, runs, jobs7, history})
        QCOMPARE(network.count(path), 0);

    tabs->setCurrentIndex(1);
    QVERIFY(tabs->widget(1)->findChild<QLabel*>()->text().contains(QStringLiteral("Loading")));
    QCOMPARE(network.count(files42), 1);
    tabs->setCurrentIndex(2);
    QCOMPARE(network.count(reviews), 1);
    QCOMPARE(network.count(comments), 1);
    tabs->setCurrentIndex(1);
    QCOMPARE(network.count(files42), 1);
    QVERIFY(reply(comments) && reply(reviews) && reply(files42));
    reply(comments)->finishResponse();
    reply(files42)->finishResponse();
    reply(reviews)->finishResponse();
    QCOMPARE(files->count(), 1);
    QCOMPARE(reviewItems->count(), 1);
    QCOMPARE(table->item(rowFor(42), 5)->text(), QStringLiteral("Approved"));
    QVERIFY(tabs->widget(2)->findChild<QLabel*>()->text().contains(QStringLiteral("comments were not available")));
    tabs->setCurrentIndex(2);
    QCOMPARE(network.count(reviews), 1);

    tabs->setCurrentIndex(3);
    QCOMPARE(network.count(checks), 1);
    QCOMPARE(network.count(runs), 1);
    QVERIFY(reply(checks) && reply(runs));
    reply(runs)->finishResponse();
    reply(checks)->finishResponse();
    QCOMPARE(checkItems->count(), 2);
    QVERIFY(overview->toPlainText().contains(QStringLiteral("Overview body")));
    QCOMPARE(files->count(), 1);
    QCOMPARE(reviewItems->count(), 1);
    QCOMPARE(network.count(jobs7), 0);
    QCOMPARE(network.count(jobs8), 0);
    QCOMPARE(table->item(rowFor(42), 6)->text(), QStringLiteral("Failure"));
    checkItems->setCurrentRow(0);
    checkItems->setCurrentRow(1);
    QCOMPARE(network.count(jobs7), 1);
    QCOMPARE(network.count(jobs8), 1);
    QVERIFY(reply(jobs7) && reply(jobs8));
    reply(jobs8)->finishResponse();
    reply(jobs7)->finishResponse();
    QCOMPARE(jobItems->count(), 0);
    checkItems->setCurrentRow(0);
    QCOMPARE(network.count(jobs7), 1);
    QCOMPARE(jobItems->count(), 1);
    jobItems->setCurrentRow(0);
    QVERIFY(jobDetails->toPlainText().contains(QStringLiteral("Failed step: Compile")));
    loadLog->click();
    QTRY_COMPARE(jobDetails->toPlainText(), QStringLiteral("fixture log"));
    QCOMPARE(network.count(logs), 1);
    QVERIFY(network.requests.last().authorization.isEmpty());

    tabs->setCurrentIndex(4);
    auto* historyTable = panel.findChild<QTableWidget*>(QStringLiteral("githubWorkflowHistoryTable"));
    QVERIFY(historyTable);
    QTRY_COMPARE(historyTable->rowCount(), 1);
    QCOMPARE(network.count(history), 1);
    historyTable->setCurrentCell(0, 0);
    QCOMPARE(network.count(jobs7), 2);
    QVERIFY(reply(jobs7, 1));
    reply(jobs7, 1)->finishResponse();
    QCOMPARE(panel.findChild<QListWidget*>(QStringLiteral("githubWorkflowJobs"))->count(), 2);
    tabs->setCurrentIndex(1);
    QCOMPARE(network.count(files42), 1);
    table->setCurrentCell(rowFor(43), 0);
    QCOMPARE(network.count(pr43), 1);
    QCOMPARE(network.count(files43), 0);
    QVERIFY(reply(pr43));
    reply(pr43)->finishResponse();
    QCOMPARE(network.count(files43), 1);
    QCOMPARE(historyTable->rowCount(), 1);

    network.responses[files43].body = R"([{"filename":"refreshed.cpp"}])";
    panel.refresh();
    QCOMPARE(network.count(pr43), 2);
    QVERIFY(reply(files43) && reply(files43)->aborted);
    QVERIFY(reply(pr43, 1));
    reply(pr43, 1)->finishResponse();
    QCOMPARE(network.count(files43), 2);
    QVERIFY(reply(files43, 1));
    reply(files43, 1)->finishResponse();
    reply(files43)->finishResponse();
    QTRY_COMPARE(table->rowCount(), 2);
    QCOMPARE(table->currentRow(), rowFor(43));
    QCOMPARE(files->count(), 1);
    QVERIFY(files->item(0)->text().contains(QStringLiteral("refreshed.cpp")));

    table->setCurrentCell(rowFor(42), 0);
    table->setCurrentCell(rowFor(43), 0);
    QVERIFY(reply(pr42, 1) && reply(pr43, 2));
    QVERIFY(reply(pr42, 1)->aborted);
    reply(pr43, 2)->finishResponse();
    reply(pr42, 1)->finishResponse();
    QVERIFY(heading->text().contains(QStringLiteral("Fixture 43")));
    QCOMPARE(network.count(files42), 1);
    QCOMPARE(network.count(files43), 3);
    QVERIFY(reply(files43, 2));

    panel.setWorkspace(QUuid::createUuid());
    QVERIFY(reply(files43, 2)->aborted);
    QCOMPARE(table->rowCount(), 0);
    panel.setRepositories({{QStringLiteral("origin"), QStringLiteral("octocat"), QStringLiteral("Hello-World")}});
    QTRY_COMPARE(table->rowCount(), 2);
    table->setCurrentCell(rowFor(43), 0);
    QVERIFY(reply(pr43, 3));
    network.responses[files43].body = "[]";
    reply(pr43, 3)->finishResponse();
    QCOMPARE(network.count(files43), 4);
    reply(files43, 2)->finishResponse();
    QCOMPARE(files->count(), 0);
    QVERIFY(reply(files43, 3));
    reply(files43, 3)->finishResponse();
    QVERIFY(tabs->widget(1)->findChild<QLabel*>()->text().contains(QStringLiteral("No changed-file details")));

    table->setCurrentCell(rowFor(42), 0);
    QVERIFY(reply(pr42, 2));
    service.setSessionActive(false);
    QVERIFY(reply(pr42, 2)->aborted);
    reply(pr42, 2)->finishResponse();
    QCOMPARE(files->count(), 0);
    QCOMPARE(table->rowCount(), 0);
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

void GitHubTests::loadsPullRequestsWithPaginationAndASeparateStatus()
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
    QSignalSpy loaded(&service, &GitHubService::pullRequestsLoaded);
    service.loadPullRequests({QStringLiteral("origin"), QStringLiteral("octocat"), QStringLiteral("Hello-World")},
        QStringLiteral("open"), 1);
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 3000);
    const auto requests = loaded.takeFirst();
    const auto pullRequests = qvariant_cast<QVector<GitHubPullRequest>>(requests.at(0));
    QCOMPARE(pullRequests.size(), 1);
    QCOMPARE(pullRequests.first().number, 42);
    QVERIFY(pullRequests.first().draft);
    QVERIFY(!pullRequests.first().merged);
    QVERIFY(requests.at(1).toBool());
    QCOMPARE(requests.at(2).toInt(), 1);
    QVERIFY(std::any_of(network.requests.cbegin(), network.requests.cend(), [](const auto& request) {
        return request.url.path() == QStringLiteral("/repos/octocat/Hello-World/pulls")
            && request.authorization == QByteArrayLiteral("Bearer active-access");
    }));
}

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

QTEST_MAIN(GitHubTests)
#include "github_test.moc"
