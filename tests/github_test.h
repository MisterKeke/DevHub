#pragma once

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

inline std::unique_ptr<MemoryCredentialStore> makeStore(MemoryCredentialStore** storeOut)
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

