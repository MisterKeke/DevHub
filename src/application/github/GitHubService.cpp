#include "GitHubService.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSet>
#include <QThread>
#include <QTimeZone>
#include <QUrlQuery>

#include <algorithm>
#include <limits>
#include <memory>

namespace devhub::application::github {
namespace {
constexpr qsizetype ApiResponseLimit = 4 * 1024 * 1024;
constexpr int RequestTimeoutMs = 20000;
constexpr auto ApiRoot = "https://api.github.com";
constexpr auto ApiVersion = "2022-11-28";

QString timestamp(const QJsonValue& value)
{
    const QString raw = value.toString();
    auto parsed = QDateTime::fromString(raw, Qt::ISODateWithMs);
    if (!parsed.isValid()) parsed = QDateTime::fromString(raw, Qt::ISODate);
    return parsed.isValid() ? parsed.toUTC().toString(Qt::ISODateWithMs) : QString{};
}

QDateTime dateValue(const QJsonValue& value)
{
    return QDateTime::fromString(timestamp(value), Qt::ISODateWithMs).toUTC();
}

QString boundedText(const QJsonValue& value, qsizetype maximum)
{
    QString text = value.toString();
    if (text.size() > maximum) text.truncate(maximum);
    return text;
}

bool validRepoSegment(const QString& value)
{
    static const QRegularExpression expression(QStringLiteral("^[A-Za-z0-9_.-]{1,100}$"));
    return expression.match(value).hasMatch() && value != QStringLiteral(".")
        && value != QStringLiteral("..");
}

QString repoPath(const GitHubRepository& repository)
{
    if (!validRepoSegment(repository.owner) || !validRepoSegment(repository.name)) return {};
    return QStringLiteral("/repos/%1/%2").arg(repository.owner, repository.name);
}

bool validGitHubWebUrl(const QString& value)
{
    const QUrl url(value, QUrl::StrictMode);
    return url.isValid() && url.scheme() == QStringLiteral("https")
        && url.host().compare(QStringLiteral("github.com"), Qt::CaseInsensitive) == 0
        && url.userInfo().isEmpty() && (url.port(-1) == -1 || url.port() == 443);
}

QString safeApiErrorMessage(const QJsonDocument& document)
{
    if (!document.isObject()) return {};
    QString message = boundedText(document.object().value(QStringLiteral("message")), 240);
    for (auto& character : message) {
        if (character.isNull() || character.category() == QChar::Other_Control)
            character = QLatin1Char(' ');
    }
    message.replace(QLatin1Char('<'), QLatin1Char('['));
    message.replace(QLatin1Char('>'), QLatin1Char(']'));
    return message.simplified();
}

QString safeRequestId(const QByteArray& value)
{
    const QString requestId = QString::fromLatin1(value.left(64));
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z0-9-]{1,64}$"));
    return pattern.match(requestId).hasMatch() ? requestId : QString{};
}

bool trustedLogDownloadUrl(const QUrl& url)
{
    if (!url.isValid() || url.scheme() != QStringLiteral("https") || !url.userInfo().isEmpty()
        || (url.port(-1) != -1 && url.port() != 443) || !url.fragment().isEmpty()) return false;
    const QString host = url.host().toLower();
    return host.endsWith(QStringLiteral(".blob.core.windows.net"))
        || host.endsWith(QStringLiteral(".githubusercontent.com"))
        || host == QStringLiteral("githubusercontent.com");
}

GitHubWorkflowRun parseWorkflowRun(const QJsonObject& object)
{
    GitHubWorkflowRun run;
    run.id = object.value(QStringLiteral("id")).toVariant().toLongLong();
    run.name = boundedText(object.value(QStringLiteral("name")), 256);
    run.status = boundedText(object.value(QStringLiteral("status")), 64);
    run.conclusion = boundedText(object.value(QStringLiteral("conclusion")), 64);
    run.headSha = boundedText(object.value(QStringLiteral("head_sha")), 64);
    run.htmlUrl = boundedText(object.value(QStringLiteral("html_url")), 2048);
    run.startedAtUtc = dateValue(object.value(QStringLiteral("run_started_at")));
    if (!run.startedAtUtc.isValid()) run.startedAtUtc = dateValue(object.value(QStringLiteral("created_at")));
    run.completedAtUtc = dateValue(object.value(QStringLiteral("updated_at")));
    return run;
}

QVector<GitHubWorkflowJob> parseWorkflowJobs(const QJsonArray& array)
{
    QVector<GitHubWorkflowJob> jobs;
    for (const auto& value : array) {
        if (!value.isObject()) continue;
        const auto object = value.toObject();
        GitHubWorkflowJob job;
        job.id = object.value(QStringLiteral("id")).toVariant().toLongLong();
        job.name = boundedText(object.value(QStringLiteral("name")), 256);
        job.status = boundedText(object.value(QStringLiteral("status")), 64);
        job.conclusion = boundedText(object.value(QStringLiteral("conclusion")), 64);
        job.htmlUrl = boundedText(object.value(QStringLiteral("html_url")), 2048);
        job.startedAtUtc = dateValue(object.value(QStringLiteral("started_at")));
        job.completedAtUtc = dateValue(object.value(QStringLiteral("completed_at")));
        for (const auto& stepValue : object.value(QStringLiteral("steps")).toArray()) {
            const auto step = stepValue.toObject();
            if (step.value(QStringLiteral("conclusion")).toString() == QStringLiteral("failure"))
                job.failedSteps.push_back(boundedText(step.value(QStringLiteral("name")), 256));
        }
        jobs.push_back(std::move(job));
    }
    return jobs;
}


} // namespace



struct GitHubService::PullRequestSelection final
{
    struct RunJobs {
        QVector<GitHubWorkflowJob> jobs;
        QString error;
        bool ready = false;
    };
    GitHubRepository repository;
    int number = 0;
    std::optional<GitHubPullRequest> pullRequest;
    QSet<GitHubPullRequestSection> requestedSections;
    QSet<qint64> workflowRunIds;
    QHash<qint64, RunJobs> runJobs;
};

GitHubService::GitHubService(QString clientId, QString localAccountId, CredentialStore credentialStore,
                             QObject* parent, QNetworkAccessManager* network)
    : QObject(parent), m_clientId(std::move(clientId)), m_localAccountId(std::move(localAccountId)),
      m_credentialStore(std::move(credentialStore)), m_ownedNetwork(),
      m_network(network ? network : &m_ownedNetwork)
{
    Q_ASSERT(QThread::currentThread() == thread());
    qRegisterMetaType<GitHubConnection>();
    qRegisterMetaType<QVector<GitHubPullRequest>>();
    qRegisterMetaType<GitHubPullRequestSectionData>();
    qRegisterMetaType<GitHubMonitorSnapshot>();
    m_pollTimer.setSingleShot(true);
    m_pollTimer.setTimerType(Qt::CoarseTimer);
    m_countdownTimer.setInterval(1000);
    m_countdownTimer.setTimerType(Qt::CoarseTimer);
    connect(&m_pollTimer, &QTimer::timeout, this, [this] { pollDeviceCode(m_flowGeneration); });
    connect(&m_countdownTimer, &QTimer::timeout, this, [this] {
        const int remaining = static_cast<int>(QDateTime::currentDateTimeUtc().secsTo(m_deviceExpiresAtUtc));
        emit authorizationTimeRemaining(qMax(remaining, 0));
        if (remaining <= 0 && m_connection.state == GitHubConnection::State::WaitingForAuthorization)
            finishDeviceFlow(m_flowGeneration, false, tr("The authorization code expired. Start a new GitHub connection."));
    });
    setConnection(hasValidClientId() ? GitHubConnection::State::Disconnected
                                     : GitHubConnection::State::NotConfigured);
}

GitHubService::~GitHubService()
{
    cancelDeviceFlow();
    cancelDashboardRequests();
    cancelMonitoringRequests();
    if (m_authReply) m_authReply->abort();
    if (m_flowProfileReply) m_flowProfileReply->abort();
    if (m_authApiReply) m_authApiReply->abort();
}

bool GitHubService::hasValidClientId() const
{
    // GitHub has issued both legacy Iv1.* and newer Iv23* App Client IDs.
    static const QRegularExpression clientIdPattern(QStringLiteral("^Iv(?:1\\.|23)[A-Za-z0-9]+$"));
    return clientIdPattern.match(m_clientId.trimmed()).hasMatch() && m_clientId.size() <= 128;
}

void GitHubService::setClientId(QString clientId)
{
    const QString next = clientId.trimmed();
    if (m_clientId == next) return;
    m_clientId = next;
    if (!m_sessionActive) {
        setConnection(GitHubConnection::State::Locked, tr("Sign in to DevHub to use GitHub."));
        return;
    }
    if (!hasValidClientId()) {
        if (m_hasCredentials) setConnection(GitHubConnection::State::ReauthorizationRequired,
            tr("Configure a valid GitHub App OAuth Client ID to continue this connection."));
        else setConnection(GitHubConnection::State::NotConfigured,
            tr("Enter the OAuth Client ID from your GitHub App settings to enable Device Flow."));
        return;
    }
    restoreCredentials();
}

void GitHubService::setSessionActive(bool active)
{
    if (m_sessionActive == active) return;
    m_sessionActive = active;
    if (!active) {
        cancelDeviceFlow();
        cancelDashboardRequests();
        cancelMonitoringRequests();
        if (m_authReply) m_authReply->abort();
        if (m_authApiReply) m_authApiReply->abort();
        m_authReply = nullptr;
        m_refreshInFlight = false;
        m_refreshWaiters.clear();
        m_hasCredentials = false;
        m_credentials = {};
        setConnection(GitHubConnection::State::Locked, tr("Sign in to DevHub to use GitHub."));
        return;
    }
    restoreCredentials();
}

void GitHubService::requestApi(QString path, JsonCallback completion, bool deviceFlowRequest,
                               quint64 flowGeneration, bool monitorRequest)
{
    const auto generation = monitorRequest ? m_monitorGeneration : m_dashboardGeneration;
    ensureValidToken([this, path = std::move(path), completion = std::move(completion),
                      deviceFlowRequest, flowGeneration, monitorRequest, generation](bool ok, QString error) mutable {
        if (deviceFlowRequest && flowGeneration != m_flowGeneration) return;
        if (!deviceFlowRequest && generation != (monitorRequest ? m_monitorGeneration : m_dashboardGeneration)) return;
        if (!ok) { completion({}, error, 0, {}); return; }
        requestApiWithToken(std::move(path), m_credentials.accessToken, std::move(completion),
                            deviceFlowRequest, flowGeneration, false, monitorRequest);
    });
}

void GitHubService::requestApiWithToken(QString path, QString accessToken, JsonCallback completion,
                                       bool deviceFlowRequest, quint64 flowGeneration, bool authRequest,
                                       bool monitorRequest, bool pullRequestRequest)
{
    QUrl url(QString::fromLatin1(ApiRoot) + path);
    if (!url.isValid() || url.scheme() != QStringLiteral("https")
        || url.host() != QStringLiteral("api.github.com")) {
        completion({}, tr("DevHub rejected an unsafe GitHub API address."), 0, {});
        return;
    }
    QNetworkRequest request(url);
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setRawHeader("X-GitHub-Api-Version", ApiVersion);
    request.setRawHeader("Authorization", QByteArray("Bearer ") + accessToken.toUtf8());
    request.setTransferTimeout(RequestTimeoutMs);
    performRequest(std::move(request), "GET", {}, std::move(completion), ApiResponseLimit,
                   deviceFlowRequest, flowGeneration, authRequest, monitorRequest, pullRequestRequest);
}

void GitHubService::requestPullRequestApi(QString path, JsonCallback completion)
{
    const auto generation = m_pullRequestGeneration;
    ensureValidToken([this, generation, path = std::move(path), completion = std::move(completion)]
                     (bool ok, QString error) mutable {
        if (generation != m_pullRequestGeneration) return;
        if (!ok) { completion({}, std::move(error), 0, {}); return; }
        requestApiWithToken(std::move(path), m_credentials.accessToken, std::move(completion),
                            false, 0, false, false, true);
    });
}

void GitHubService::performRequest(QNetworkRequest request, QByteArray method, QByteArray payload,
                                   JsonCallback completion, qsizetype responseLimit,
                                   bool deviceFlowRequest, quint64 flowGeneration, bool authRequest,
                                   bool monitorRequest, bool pullRequestRequest)
{
    auto* reply = m_network->sendCustomRequest(request, method, std::move(payload));
    QVector<QPointer<QNetworkReply>>* trackedReplies = nullptr;
    const quint64* activeGeneration = nullptr;
    if (deviceFlowRequest) m_flowProfileReply = reply;
    else if (authRequest) m_authApiReply = reply;
    else if (monitorRequest) {
        trackedReplies = &m_monitorReplies;
        activeGeneration = &m_monitorGeneration;
    } else if (pullRequestRequest) {
        trackedReplies = &m_pullRequestReplies;
        activeGeneration = &m_pullRequestGeneration;
    } else {
        trackedReplies = &m_dashboardReplies;
        activeGeneration = &m_dashboardGeneration;
    }
    if (trackedReplies) trackedReplies->push_back(reply);
    const quint64 generation = activeGeneration ? *activeGeneration : 0;
    auto body = std::make_shared<QByteArray>();
    auto tooLarge = std::make_shared<bool>(false);
    connect(reply, &QIODevice::readyRead, this, [reply, body, tooLarge, responseLimit] {
        if (*tooLarge) { reply->readAll(); return; }
        body->append(reply->readAll());
        if (body->size() > responseLimit) {
            *tooLarge = true;
            body->clear();
            reply->abort();
        }
    });
    connect(reply, &QNetworkReply::finished, this,
        [this, reply, body, tooLarge, completion = std::move(completion), deviceFlowRequest,
         flowGeneration, authRequest, trackedReplies, activeGeneration, generation]() mutable {
            if (deviceFlowRequest && flowGeneration != m_flowGeneration) { reply->deleteLater(); return; }
            if (trackedReplies) {
                trackedReplies->removeAll(reply);
                if (generation != *activeGeneration) { reply->deleteLater(); return; }
            }
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const auto errorCode = reply->error();
            QString error;
            if (*tooLarge) error = tr("GitHub returned a response larger than DevHub's safe display limit.");
            else if (errorCode != QNetworkReply::NoError && status == 0)
                error = tr("DevHub could not reach GitHub. Check your network connection and try again.");
            QJsonParseError parseError;
            const auto document = QJsonDocument::fromJson(*body, &parseError);
            if (error.isEmpty() && status >= 200 && status < 300
                && (parseError.error != QJsonParseError::NoError || document.isNull()))
                error = tr("GitHub returned malformed JSON.");
            if (error.isEmpty() && (status == 429 || (status == 403 && reply->rawHeader("X-RateLimit-Remaining") == "0"))) {
                const QByteArray reset = reply->rawHeader("X-RateLimit-Reset");
                const QByteArray retryAfter = reply->rawHeader("Retry-After");
                if (!retryAfter.isEmpty()) {
                    bool secondsOk = false;
                    const qint64 seconds = retryAfter.toLongLong(&secondsOk);
                    error = secondsOk && seconds >= 0 && seconds <= 86400
                        ? tr("GitHub asked DevHub to wait %1 seconds before refreshing.").arg(seconds)
                        : tr("GitHub asked DevHub to wait before refreshing. Try again later.");
                } else if (!reset.isEmpty()) {
                    error = tr("GitHub's API rate limit was reached. Try again after %1.")
                        .arg(QDateTime::fromSecsSinceEpoch(reset.toLongLong(), QTimeZone::UTC).toLocalTime().toString());
                } else error = tr("GitHub's API rate limit was reached. Wait a while before refreshing.");
            } else if (error.isEmpty() && status == 401) {
                const QString stage = deviceFlowRequest
                    ? tr("GitHub approved the device, but DevHub could not verify the issued token (GET /user, HTTP 401).")
                    : tr("GitHub rejected the saved authorization (HTTP 401). Recheck or reconnect the account.");
                const QString apiMessage = safeApiErrorMessage(document);
                const QString requestId = safeRequestId(reply->rawHeader("X-GitHub-Request-Id"));
                error = stage;
                if (!apiMessage.isEmpty()) error += tr(" GitHub response: %1.").arg(apiMessage);
                if (!requestId.isEmpty()) error += tr(" Request ID: %1.").arg(requestId);
                setConnection(GitHubConnection::State::ReauthorizationRequired, error);
            } else if (error.isEmpty() && (status == 403 || status == 404)) {
                error = tr("GitHub denied access to this repository. Check the App's repository access and read permissions.");
            } else if (error.isEmpty() && errorCode != QNetworkReply::NoError && status == 0)
                error = tr("The GitHub API request failed.");
            const QByteArray link = reply->rawHeader("Link");
            if (deviceFlowRequest && m_flowProfileReply == reply) m_flowProfileReply = nullptr;
            else if (authRequest && m_authApiReply == reply) m_authApiReply = nullptr;
            reply->deleteLater();
            if (activeGeneration && generation != *activeGeneration) return;
            if (!error.isEmpty()) completion({}, error, status, link);
            else completion(document, {}, status, link);
        });
}

void GitHubService::disconnectGitHub()
{
    cancelDeviceFlow();
    cancelDashboardRequests();
    if (m_authReply) m_authReply->abort();
    m_authReply = nullptr;
    QString error;
    if (m_credentialStore && !m_credentialStore->remove(m_localAccountId, error)) {
        setConnection(GitHubConnection::State::Error, error);
        return;
    }
    m_credentials = {};
    m_hasCredentials = false;
    setConnection(hasValidClientId() ? GitHubConnection::State::Disconnected
                                    : GitHubConnection::State::NotConfigured,
                  tr("GitHub was disconnected from this DevHub account. The GitHub authorization itself remains active until revoked on GitHub."));
}

void GitHubService::cancelDashboardRequests()
{
    ++m_dashboardGeneration;
    clearPullRequestDetails();
    QVector<QPointer<QNetworkReply>> replies;
    replies.swap(m_dashboardReplies);
    for (const auto& reply : replies) if (reply) reply->abort();
}

void GitHubService::clearPullRequestDetails()
{
    ++m_pullRequestGeneration;
    m_pullRequestSelection.reset();
    QVector<QPointer<QNetworkReply>> replies;
    replies.swap(m_pullRequestReplies);
    for (const auto& reply : replies) if (reply) reply->abort();
}

void GitHubService::cancelMonitoringRequests()
{
    ++m_monitorGeneration;
    QVector<QPointer<QNetworkReply>> replies;
    replies.swap(m_monitorReplies);
    for (const auto& reply : replies) if (reply) reply->abort();
}

void GitHubService::loadPullRequests(const GitHubRepository& repository, QString state, int page)
{
    const QString pathRoot = repoPath(repository);
    if (pathRoot.isEmpty() || !QStringList{QStringLiteral("open"), QStringLiteral("closed"), QStringLiteral("all")}.contains(state)) {
        emit pullRequestsLoaded({}, false, page, tr("The selected GitHub repository or filter is invalid."));
        return;
    }
    const quint64 generation = m_dashboardGeneration;
    QUrl url(QString::fromLatin1(ApiRoot) + pathRoot + QStringLiteral("/pulls"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("state"), state);
    query.addQueryItem(QStringLiteral("per_page"), QStringLiteral("50"));
    query.addQueryItem(QStringLiteral("page"), QString::number(qBound(1, page, 1000)));
    query.addQueryItem(QStringLiteral("sort"), QStringLiteral("updated"));
    query.addQueryItem(QStringLiteral("direction"), QStringLiteral("desc"));
    url.setQuery(query);
    requestApi(url.toString(QUrl::FullyEncoded).mid(QString::fromLatin1(ApiRoot).size()),
        [this, generation, page](QJsonDocument document, QString error, int status, QByteArray link) {
            if (generation != m_dashboardGeneration) return;
            if (!error.isEmpty() || status != 200 || !document.isArray()) {
                emit pullRequestsLoaded({}, false, page, error.isEmpty()
                    ? tr("GitHub returned an invalid Pull Request list.") : error);
                return;
            }
            QVector<GitHubPullRequest> pullRequests;
            const QJsonArray array = document.array();
            pullRequests.reserve(qMin(array.size(), 50));
            for (const auto& value : array) {
                if (!value.isObject()) continue;
                const auto object = value.toObject();
                const auto head = object.value(QStringLiteral("head")).toObject();
                const auto base = object.value(QStringLiteral("base")).toObject();
                const auto user = object.value(QStringLiteral("user")).toObject();
                GitHubPullRequest item;
                item.number = object.value(QStringLiteral("number")).toInt();
                item.title = boundedText(object.value(QStringLiteral("title")), 4096);
                item.author = boundedText(user.value(QStringLiteral("login")), 100);
                item.headBranch = boundedText(head.value(QStringLiteral("ref")), 256);
                item.baseBranch = boundedText(base.value(QStringLiteral("ref")), 256);
                item.state = boundedText(object.value(QStringLiteral("state")), 32);
                item.draft = object.value(QStringLiteral("draft")).toBool();
                item.merged = object.value(QStringLiteral("merged_at")).isString();
                item.createdAtUtc = dateValue(object.value(QStringLiteral("created_at")));
                item.updatedAtUtc = dateValue(object.value(QStringLiteral("updated_at")));
                item.htmlUrl = boundedText(object.value(QStringLiteral("html_url")), 2048);
                item.headSha = boundedText(head.value(QStringLiteral("sha")), 64);
                item.baseSha = boundedText(base.value(QStringLiteral("sha")), 64);
                if (item.number > 0 && !item.title.isEmpty() && validGitHubWebUrl(item.htmlUrl))
                    pullRequests.push_back(std::move(item));
            }
            const bool hasMore = link.contains("rel=\"next\"");
            emit pullRequestsLoaded(std::move(pullRequests), hasMore, page, {});
        });
}

void GitHubService::loadPullRequestDetails(const GitHubRepository& repository, int number)
{
    if (m_pullRequestSelection && m_pullRequestSelection->repository == repository
        && m_pullRequestSelection->number == number) return;
    clearPullRequestDetails();
    const QString root = repoPath(repository);
    if (root.isEmpty() || number < 1) {
        emit pullRequestDetailsLoaded({}, tr("The selected Pull Request is invalid."));
        return;
    }
    m_pullRequestSelection = std::make_unique<PullRequestSelection>();
    m_pullRequestSelection->repository = repository;
    m_pullRequestSelection->number = number;
    requestPullRequestApi(root + QStringLiteral("/pulls/%1").arg(number),
        [this, number](QJsonDocument document, QString error, int status, QByteArray) {
            if (!error.isEmpty() || status != 200 || !document.isObject()) {
                emit pullRequestDetailsLoaded({}, error.isEmpty()
                    ? tr("GitHub returned invalid Pull Request details.") : error);
                return;
            }
            const auto object = document.object();
            const auto head = object.value(QStringLiteral("head")).toObject();
            const auto base = object.value(QStringLiteral("base")).toObject();
            const auto user = object.value(QStringLiteral("user")).toObject();
            GitHubPullRequest pr;
            pr.number = object.value(QStringLiteral("number")).toInt();
            pr.title = boundedText(object.value(QStringLiteral("title")), 4096);
            pr.author = boundedText(user.value(QStringLiteral("login")), 100);
            pr.headBranch = boundedText(head.value(QStringLiteral("ref")), 256);
            pr.baseBranch = boundedText(base.value(QStringLiteral("ref")), 256);
            pr.state = boundedText(object.value(QStringLiteral("state")), 32);
            pr.draft = object.value(QStringLiteral("draft")).toBool();
            pr.merged = object.value(QStringLiteral("merged_at")).isString();
            pr.createdAtUtc = dateValue(object.value(QStringLiteral("created_at")));
            pr.updatedAtUtc = dateValue(object.value(QStringLiteral("updated_at")));
            pr.htmlUrl = boundedText(object.value(QStringLiteral("html_url")), 2048);
            pr.body = boundedText(object.value(QStringLiteral("body")), 256 * 1024);
            pr.headSha = boundedText(head.value(QStringLiteral("sha")), 64);
            pr.baseSha = boundedText(base.value(QStringLiteral("sha")), 64);
            pr.mergeableState = boundedText(object.value(QStringLiteral("mergeable_state")), 64);
            pr.additions = object.value(QStringLiteral("additions")).toInt();
            pr.deletions = object.value(QStringLiteral("deletions")).toInt();
            pr.changedFiles = object.value(QStringLiteral("changed_files")).toInt();
            if (!validGitHubWebUrl(pr.htmlUrl) || pr.number != number) {
                emit pullRequestDetailsLoaded({}, tr("GitHub returned invalid Pull Request data."));
                return;
            }
            m_pullRequestSelection->pullRequest = pr;
            emit pullRequestDetailsLoaded(std::move(pr), {});
        });
}

void GitHubService::loadPullRequestSection(GitHubPullRequestSection section)
{
    if (!m_pullRequestSelection || !m_pullRequestSelection->pullRequest
        || m_pullRequestSelection->requestedSections.contains(section)) return;
    auto& selection = *m_pullRequestSelection;
    selection.requestedSections.insert(section);
    const QString root = repoPath(selection.repository);
    const int number = selection.number;
    const QString sha = selection.pullRequest->headSha;
    const auto generation = m_pullRequestGeneration;
    using Section = GitHubPullRequestSection;
    auto result = std::make_shared<GitHubPullRequestSectionData>();
    auto remaining = std::make_shared<int>(section == Section::Files ? 1 : 2);
    const auto finish = [this, generation, number, section, result, remaining](QString error) {
        if (generation != m_pullRequestGeneration) return;
        if (!error.isEmpty()) result->partialErrors.append(std::move(error));
        if (--*remaining == 0) emit pullRequestSectionLoaded(number, section, std::move(*result));
    };
    // Each endpoint contributes its own result and error to the active tab.
    const auto load = [this, generation, result, finish](QString path, QString fallback, bool array, auto parse) {
        if (generation != m_pullRequestGeneration) return;
        requestPullRequestApi(std::move(path), [result, finish, fallback = std::move(fallback), array, parse]
            (QJsonDocument document, QString error, int status, QByteArray) {
                if (error.isEmpty() && status == 200 && (array ? document.isArray() : document.isObject())) {
                    if (!parse(document, *result)) error = fallback;
                } else if (error.isEmpty()) {
                    error = fallback;
                }
                finish(std::move(error));
            });
    };

    switch (section) {
    case Section::Files:
        load(root + QStringLiteral("/pulls/%1/files?per_page=100&page=1").arg(number),
             tr("Changed files were not available."), true,
             [](const QJsonDocument& document, GitHubPullRequestSectionData& data) {
                 for (const auto& value : document.array()) {
                     if (!value.isObject()) continue;
                     const auto object = value.toObject();
                     GitHubPullRequestFile file;
                     file.path = boundedText(object.value(QStringLiteral("filename")), 2048);
                     file.status = boundedText(object.value(QStringLiteral("status")), 64);
                     file.additions = object.value(QStringLiteral("additions")).toInt();
                     file.deletions = object.value(QStringLiteral("deletions")).toInt();
                     file.patch = boundedText(object.value(QStringLiteral("patch")), 128 * 1024);
                     file.patchUnavailable = !object.value(QStringLiteral("patch")).isString();
                     if (!file.path.isEmpty()) data.files.push_back(std::move(file));
                 }
                 return true;
             });
        break;
    case Section::Reviews:
        load(root + QStringLiteral("/pulls/%1/reviews?per_page=100&page=1").arg(number),
             tr("Review information was not available."), true,
             [](const QJsonDocument& document, GitHubPullRequestSectionData& data) {
                 data.reviewsAvailable = true;
                 for (const auto& value : document.array()) {
                     if (!value.isObject()) continue;
                     const auto object = value.toObject();
                     GitHubReview review;
                     review.reviewer = boundedText(object.value(QStringLiteral("user")).toObject().value(QStringLiteral("login")), 100);
                     review.state = boundedText(object.value(QStringLiteral("state")), 64);
                     review.body = boundedText(object.value(QStringLiteral("body")), 64 * 1024);
                     review.submittedAtUtc = dateValue(object.value(QStringLiteral("submitted_at")));
                     data.reviews.push_back(std::move(review));
                 }
                 return true;
             });
        load(root + QStringLiteral("/issues/%1/comments?per_page=100&page=1").arg(number),
             tr("Discussion comments were not available."), true,
             [](const QJsonDocument& document, GitHubPullRequestSectionData& data) {
                 for (const auto& value : document.array()) {
                     if (!value.isObject()) continue;
                     const auto object = value.toObject();
                     GitHubDiscussionComment comment;
                     comment.author = boundedText(object.value(QStringLiteral("user")).toObject().value(QStringLiteral("login")), 100);
                     comment.body = boundedText(object.value(QStringLiteral("body")), 64 * 1024);
                     comment.createdAtUtc = dateValue(object.value(QStringLiteral("created_at")));
                     data.comments.push_back(std::move(comment));
                 }
                 return true;
             });
        break;
    case Section::Checks: {
        static const QRegularExpression shaPattern(QStringLiteral("^[A-Fa-f0-9]{40,64}$"));
        if (!shaPattern.match(sha).hasMatch()) {
            result->partialErrors.append(tr("The Pull Request head commit could not be verified."));
            emit pullRequestSectionLoaded(number, section, std::move(*result));
            return;
        }
        load(root + QStringLiteral("/commits/%1/check-runs?per_page=100").arg(sha),
             tr("Check runs were not available."), false,
             [](const QJsonDocument& document, GitHubPullRequestSectionData& data) {
                 const auto runs = document.object().value(QStringLiteral("check_runs"));
                 if (!runs.isArray()) return false;
                 for (const auto& value : runs.toArray()) {
                     if (!value.isObject()) continue;
                     const auto object = value.toObject();
                     GitHubCheckRun check;
                     check.name = boundedText(object.value(QStringLiteral("name")), 256);
                     check.status = boundedText(object.value(QStringLiteral("status")), 64);
                     check.conclusion = boundedText(object.value(QStringLiteral("conclusion")), 64);
                     check.headSha = boundedText(object.value(QStringLiteral("head_sha")), 64);
                     check.htmlUrl = boundedText(object.value(QStringLiteral("html_url")), 2048);
                     check.startedAtUtc = dateValue(object.value(QStringLiteral("started_at")));
                     check.completedAtUtc = dateValue(object.value(QStringLiteral("completed_at")));
                     data.checks.push_back(std::move(check));
                 }
                 return true;
             });
        load(root + QStringLiteral("/actions/runs?head_sha=%1&per_page=100").arg(sha),
             tr("GitHub Actions runs were not available."), false,
             [this, sha](const QJsonDocument& document, GitHubPullRequestSectionData& data) {
                 const auto runs = document.object().value(QStringLiteral("workflow_runs"));
                 if (!runs.isArray()) return false;
                 for (const auto& value : runs.toArray()) {
                     if (!value.isObject()) continue;
                     auto run = parseWorkflowRun(value.toObject());
                     if (run.id <= 0 || run.headSha.compare(sha, Qt::CaseInsensitive) != 0) continue;
                     m_pullRequestSelection->workflowRunIds.insert(run.id);
                     data.workflowRuns.push_back(std::move(run));
                 }
                 return true;
             });
        break;
    }
    }
}

void GitHubService::loadPullRequestRunJobs(qint64 runId)
{
    if (!m_pullRequestSelection || !m_pullRequestSelection->workflowRunIds.contains(runId)) return;
    auto& selection = *m_pullRequestSelection;
    const auto known = selection.runJobs.constFind(runId);
    if (known != selection.runJobs.cend()) {
        if (known->ready) emit pullRequestRunJobsLoaded(runId, known->jobs, known->error);
        return;
    }
    selection.runJobs.insert(runId, {});
    requestPullRequestApi(repoPath(selection.repository) + QStringLiteral("/actions/runs/%1/jobs?per_page=100").arg(runId),
        [this, runId](QJsonDocument document, QString error, int status, QByteArray) {
            PullRequestSelection::RunJobs result;
            const auto jobs = document.object().value(QStringLiteral("jobs"));
            if (error.isEmpty() && status == 200 && jobs.isArray()) {
                result.jobs = parseWorkflowJobs(jobs.toArray());
                result.jobs.removeIf([](const auto& job) { return job.conclusion != QStringLiteral("failure"); });
            } else {
                result.error = error.isEmpty() ? tr("Failed job information was not available.") : std::move(error);
            }
            result.ready = true;
            m_pullRequestSelection->runJobs[runId] = result;
            emit pullRequestRunJobsLoaded(runId, std::move(result.jobs), std::move(result.error));
        });
}

void GitHubService::loadWorkflowRunJobs(const GitHubRepository& repository, qint64 runId)
{
    const QString root = repoPath(repository);
    if (root.isEmpty() || runId <= 0) {
        emit workflowRunJobsLoaded(runId, {}, tr("The selected workflow run is invalid."));
        return;
    }
    const quint64 generation = m_dashboardGeneration;
    requestApi(root + QStringLiteral("/actions/runs/%1/jobs?per_page=100").arg(runId),
        [this, generation, runId](QJsonDocument document, QString error, int status, QByteArray) {
            if (generation != m_dashboardGeneration) return;
            QVector<GitHubWorkflowJob> jobs;
            if (error.isEmpty() && status == 200 && document.isObject())
                jobs = parseWorkflowJobs(document.object().value(QStringLiteral("jobs")).toArray());
            else if (error.isEmpty()) error = tr("GitHub returned an invalid workflow jobs response.");
            emit workflowRunJobsLoaded(runId, std::move(jobs), std::move(error));
        });
}

void GitHubService::loadWorkflowHistory(const GitHubRepository& repository, int page)
{
    const QString root = repoPath(repository);
    if (root.isEmpty()) {
        emit workflowHistoryLoaded({}, false, page, tr("The selected GitHub repository is invalid."));
        return;
    }
    const quint64 generation = m_dashboardGeneration;
    const QString path = root + QStringLiteral("/actions/runs?per_page=50&page=%1")
        .arg(qBound(1, page, 1000));
    requestApi(path, [this, generation, page](QJsonDocument document, QString error, int status, QByteArray link) {
        if (generation != m_dashboardGeneration) return;
        if (!error.isEmpty() || status != 200 || !document.isObject()) {
            emit workflowHistoryLoaded({}, false, page, error.isEmpty()
                ? tr("GitHub returned an invalid workflow history response.") : error);
            return;
        }
        QVector<GitHubWorkflowRun> runs;
        for (const auto& value : document.object().value(QStringLiteral("workflow_runs")).toArray()) {
            if (!value.isObject()) continue;
            auto run = parseWorkflowRun(value.toObject());
            if (run.id > 0 && validGitHubWebUrl(run.htmlUrl)) runs.push_back(std::move(run));
        }
        emit workflowHistoryLoaded(std::move(runs), link.contains("rel=\"next\""), page, {});
    });
}

void GitHubService::loadWorkflowJobLogs(const GitHubRepository& repository, qint64 jobId)
{
    loadJobLogs(repository, jobId, false);
}

void GitHubService::loadPullRequestJobLogs(qint64 jobId)
{
    if (m_pullRequestSelection)
        loadJobLogs(m_pullRequestSelection->repository, jobId, true);
}

void GitHubService::loadJobLogs(const GitHubRepository& repository, qint64 jobId, bool pullRequestRequest)
{
    const auto complete = [this, jobId, pullRequestRequest](QString text, bool truncated, QString error) {
        if (pullRequestRequest) emit pullRequestJobLogsLoaded(jobId, std::move(text), truncated, std::move(error));
        else emit workflowJobLogsLoaded(jobId, std::move(text), truncated, std::move(error));
    };
    const QString root = repoPath(repository);
    if (root.isEmpty() || jobId <= 0) {
        complete({}, false, tr("The selected workflow job is invalid."));
        return;
    }
    const quint64 generation = pullRequestRequest ? m_pullRequestGeneration : m_dashboardGeneration;
    const auto current = [this, generation, pullRequestRequest] {
        return generation == (pullRequestRequest ? m_pullRequestGeneration : m_dashboardGeneration);
    };
    auto* replies = pullRequestRequest ? &m_pullRequestReplies : &m_dashboardReplies;
    ensureValidToken([this, root, jobId, replies, current, complete](bool ok, QString error) {
        if (!current()) return;
        if (!ok) { complete({}, false, std::move(error)); return; }
        QNetworkRequest request(QUrl(QString::fromLatin1(ApiRoot)
            + root + QStringLiteral("/actions/jobs/%1/logs").arg(jobId)));
        request.setRawHeader("Accept", "application/vnd.github+json");
        request.setRawHeader("X-GitHub-Api-Version", ApiVersion);
        request.setRawHeader("Authorization", QByteArray("Bearer ") + m_credentials.accessToken.toUtf8());
        request.setTransferTimeout(RequestTimeoutMs);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        auto* reply = m_network->get(request);
        replies->push_back(reply);
        auto body = std::make_shared<QByteArray>();
        auto oversized = std::make_shared<bool>(false);
        connect(reply, &QIODevice::readyRead, this, [reply, body, oversized] {
            body->append(reply->readAll());
            if (body->size() > 64 * 1024) {
                *oversized = true;
                body->clear();
                reply->abort();
            }
        });
        connect(reply, &QNetworkReply::finished, this,
            [this, reply, body, oversized, replies, current, complete] {
                const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                QUrl location = reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
                if (location.isEmpty()) location = QUrl::fromEncoded(reply->rawHeader("Location"), QUrl::StrictMode);
                if (!location.isEmpty()) location = reply->url().resolved(location);
                replies->removeAll(reply);
                const bool transportError = reply->error() != QNetworkReply::NoError;
                reply->deleteLater();
                if (!current()) return;
                if (*oversized || (transportError && status == 0)) {
                    complete({}, false, tr("DevHub could not safely retrieve the job log."));
                    return;
                }
                if (status != 302 || !trustedLogDownloadUrl(location)) {
                    complete({}, false,
                        status == 403 || status == 404
                            ? tr("GitHub denied access to this job log. Check the App's Actions read permission.")
                            : tr("GitHub did not return a trusted job log download."));
                    return;
                }
                QNetworkRequest downloadRequest(location);
                downloadRequest.setRawHeader("Accept", "text/plain");
                downloadRequest.setTransferTimeout(RequestTimeoutMs);
                downloadRequest.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
                auto* download = m_network->get(downloadRequest);
                replies->push_back(download);
                auto log = std::make_shared<QByteArray>();
                auto truncated = std::make_shared<bool>(false);
                connect(download, &QIODevice::readyRead, this, [download, log, truncated] {
                    log->append(download->readAll());
                    constexpr qsizetype limit = 2 * 1024 * 1024;
                    if (log->size() > limit) {
                        log->truncate(limit);
                        *truncated = true;
                        download->abort();
                    }
                });
                connect(download, &QNetworkReply::finished, this,
                    [download, log, truncated, replies, current, complete] {
                        const int downloadStatus = download->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                        const bool failed = download->error() != QNetworkReply::NoError && !*truncated;
                        replies->removeAll(download);
                        download->deleteLater();
                        if (!current()) return;
                        if ((failed || (downloadStatus != 200 && !*truncated)) || log->isEmpty()) {
                            complete({}, false, tr("The job log could not be downloaded."));
                            return;
                        }
                        QString text = QString::fromUtf8(*log);
                        constexpr qsizetype displayLimit = 128 * 1024;
                        if (text.size() > displayLimit) {
                            text.truncate(displayLimit);
                            *truncated = true;
                        }
                        complete(std::move(text), *truncated, {});
                    });
            });
    });
}

void GitHubService::loadMonitorSnapshot(const GitHubRepository& repository)
{
    const QString root = repoPath(repository);
    if (root.isEmpty()) {
        emit monitorSnapshotLoaded({}, tr("The selected GitHub repository is invalid."));
        return;
    }
    const quint64 generation = m_monitorGeneration;
    auto snapshot = std::make_shared<GitHubMonitorSnapshot>();
    auto remaining = std::make_shared<int>(2);
    auto failure = std::make_shared<QString>();
    const auto finishOne = [this, snapshot, remaining, failure, generation](QString error) {
        if (!error.isEmpty() && failure->isEmpty()) *failure = std::move(error);
        --*remaining;
        if (*remaining == 0 && generation == m_monitorGeneration)
            emit monitorSnapshotLoaded(std::move(*snapshot), *failure);
    };
    requestApi(root + QStringLiteral("/pulls?state=all&sort=updated&direction=desc&per_page=50&page=1"),
        [snapshot, finishOne](QJsonDocument document, QString error, int status, QByteArray) mutable {
            if (error.isEmpty() && status == 200 && document.isArray()) {
                for (const auto& value : document.array()) {
                    if (!value.isObject()) continue;
                    const auto object = value.toObject();
                    const auto head = object.value(QStringLiteral("head")).toObject();
                    const auto base = object.value(QStringLiteral("base")).toObject();
                    const auto user = object.value(QStringLiteral("user")).toObject();
                    GitHubPullRequest item;
                    item.number = object.value(QStringLiteral("number")).toInt();
                    item.title = boundedText(object.value(QStringLiteral("title")), 4096);
                    item.author = boundedText(user.value(QStringLiteral("login")), 100);
                    item.headBranch = boundedText(head.value(QStringLiteral("ref")), 256);
                    item.baseBranch = boundedText(base.value(QStringLiteral("ref")), 256);
                    item.state = boundedText(object.value(QStringLiteral("state")), 32);
                    item.draft = object.value(QStringLiteral("draft")).toBool();
                    item.merged = object.value(QStringLiteral("merged_at")).isString();
                    item.updatedAtUtc = dateValue(object.value(QStringLiteral("updated_at")));
                    item.htmlUrl = boundedText(object.value(QStringLiteral("html_url")), 2048);
                    if (item.number > 0 && !item.title.isEmpty() && validGitHubWebUrl(item.htmlUrl))
                        snapshot->pullRequests.push_back(std::move(item));
                }
            } else if (error.isEmpty()) error = QObject::tr("GitHub returned an invalid Pull Request monitoring response.");
            finishOne(std::move(error));
        }, false, 0, true);
    requestApi(root + QStringLiteral("/actions/runs?per_page=50&page=1"),
        [snapshot, finishOne](QJsonDocument document, QString error, int status, QByteArray) mutable {
            if (error.isEmpty() && status == 200 && document.isObject()) {
                for (const auto& value : document.object().value(QStringLiteral("workflow_runs")).toArray()) {
                    if (!value.isObject()) continue;
                    auto run = parseWorkflowRun(value.toObject());
                    if (run.id > 0 && validGitHubWebUrl(run.htmlUrl)) snapshot->workflowRuns.push_back(std::move(run));
                }
            } else if (error.isEmpty()) error = QObject::tr("GitHub returned an invalid Actions monitoring response.");
            finishOne(std::move(error));
        }, false, 0, true);
}

void GitHubService::setConnection(GitHubConnection::State state, QString message)
{
    m_connection.state = state;
    m_connection.message = std::move(message);
    m_connection.login = state == GitHubConnection::State::Connected ? m_credentials.login : QString{};
    m_connection.avatarUrl = state == GitHubConnection::State::Connected ? m_credentials.avatarUrl : QString{};
    m_connection.lastVerifiedAtUtc = state == GitHubConnection::State::Connected
        ? m_credentials.lastVerifiedAtUtc : QDateTime{};
    emit connectionChanged(m_connection);
}

bool GitHubService::trustedGitHubUrl(const QString& url)
{
    const QUrl parsed(url, QUrl::StrictMode);
    return parsed.isValid() && parsed.scheme() == QStringLiteral("https")
        && parsed.host().compare(QStringLiteral("github.com"), Qt::CaseInsensitive) == 0
        && parsed.userInfo().isEmpty() && parsed.port(-1) == -1
        && parsed.path() == QStringLiteral("/login/device")
        && parsed.query().isEmpty() && parsed.fragment().isEmpty();
}

} // namespace devhub::application::github
