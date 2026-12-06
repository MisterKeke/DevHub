#include "GitHubService.h"

#include <QJsonObject>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QTimeZone>
#include <QUrlQuery>

#include <limits>
#include <memory>

namespace devhub::application::github {
namespace {
constexpr qsizetype OAuthResponseLimit = 64 * 1024;
constexpr int RequestTimeoutMs = 20000;
constexpr auto DeviceCodeEndpoint = "https://github.com/login/device/code";
constexpr auto TokenEndpoint = "https://github.com/login/oauth/access_token";

QString boundedText(const QJsonValue& value, qsizetype maximum)
{
    QString text = value.toString();
    if (text.size() > maximum) text.truncate(maximum);
    return text;
}
QString oauthErrorMessage(const QString& code)
{
    if (code == QStringLiteral("authorization_pending")) return QObject::tr("Waiting for authorization in your browser.");
    if (code == QStringLiteral("slow_down")) return QObject::tr("GitHub asked DevHub to slow down authorization checks.");
    if (code == QStringLiteral("expired_token") || code == QStringLiteral("token_expired"))
        return QObject::tr("The authorization code expired. Start a new GitHub connection.");
    if (code == QStringLiteral("access_denied")) return QObject::tr("GitHub authorization was denied.");
    if (code == QStringLiteral("incorrect_client_credentials"))
        return QObject::tr("The GitHub App Client ID is not valid. Check the OAuth Client ID in Settings → Integrations → GitHub.");
    if (code == QStringLiteral("device_flow_disabled"))
        return QObject::tr("Device Flow is disabled for this GitHub App. Enable it in the GitHub App settings and try again.");
    if (code == QStringLiteral("incorrect_device_code") || code == QStringLiteral("bad_verification_code"))
        return QObject::tr("GitHub rejected this authorization code. Start a new connection.");
    if (code == QStringLiteral("unsupported_grant_type"))
        return QObject::tr("GitHub did not accept the Device Flow grant. Check the GitHub App configuration and try again.");
    if (code == QStringLiteral("bad_refresh_token"))
        return QObject::tr("The saved GitHub refresh token expired or was revoked. Reconnect GitHub.");
    if (code == QStringLiteral("unverified_user_email"))
        return QObject::tr("Verify your primary email address on GitHub, then connect again.");
    return QObject::tr("GitHub could not complete authorization (%1). Check the GitHub App settings and try again.").arg(code);
}

QUrlQuery formQuery(const QList<QPair<QString, QString>>& values)
{
    QUrlQuery query;
    for (const auto& item : values) query.addQueryItem(item.first, item.second);
    return query;
}


} // namespace

struct GitHubService::TokenResponse final
{
    QString accessToken;
    QString refreshToken;
    std::optional<int> accessExpiresIn;
    std::optional<int> refreshExpiresIn;
    QString error;
};

void GitHubService::beginDeviceFlow()
{
    if (!m_sessionActive) {
        emit deviceFlowFinished(false, tr("Sign in to DevHub before connecting GitHub."));
        return;
    }
    if (!hasValidClientId()) {
        setConnection(GitHubConnection::State::NotConfigured,
            tr("Configure a valid GitHub App OAuth Client ID in Settings → Integrations → GitHub."));
        emit deviceFlowFinished(false, m_connection.message);
        return;
    }
    cancelDeviceFlow();
    const quint64 generation = ++m_flowGeneration;
    m_deviceCode.clear();
    setConnection(GitHubConnection::State::Connecting, tr("Requesting a GitHub authorization code…"));
    const auto form = formQuery({{QStringLiteral("client_id"), m_clientId},
                                 {QStringLiteral("scope"), QStringLiteral("offline_access")}})
                          .toString(QUrl::FullyEncoded).toUtf8();
    requestOAuth(form, QString::fromLatin1(DeviceCodeEndpoint), [this, generation](QJsonDocument document, QString error, int status, QByteArray) {
        if (generation != m_flowGeneration || !m_sessionActive) return;
        if (!error.isEmpty()) {
            finishDeviceFlow(generation, false, error);
            return;
        }
        if (status < 200 || status >= 300 || !document.isObject()) {
            finishDeviceFlow(generation, false, tr("GitHub returned an invalid authorization response."));
            return;
        }
        const auto object = document.object();
        const QString oauthError = object.value(QStringLiteral("error")).toString();
        if (!oauthError.isEmpty()) {
            finishDeviceFlow(generation, false, oauthErrorMessage(oauthError));
            return;
        }
        const QString deviceCode = object.value(QStringLiteral("device_code")).toString();
        const QString userCode = object.value(QStringLiteral("user_code")).toString();
        const QUrl verification(object.value(QStringLiteral("verification_uri")).toString(), QUrl::StrictMode);
        const int expiresIn = object.value(QStringLiteral("expires_in")).toInt(0);
        const int interval = object.value(QStringLiteral("interval")).toInt(5);
        if (deviceCode.isEmpty() || deviceCode.size() > 512 || userCode.isEmpty() || userCode.size() > 64
            || !trustedGitHubUrl(verification.toString()) || expiresIn < 30 || expiresIn > 3600
            || interval < 1 || interval > 60) {
            finishDeviceFlow(generation, false, tr("GitHub returned incomplete or unsafe Device Flow details."));
            return;
        }
        m_deviceCode = deviceCode;
        m_verificationUri = verification;
        m_deviceExpiresAtUtc = QDateTime::currentDateTimeUtc().addSecs(expiresIn);
        m_pollIntervalSeconds = interval;
        setConnection(GitHubConnection::State::WaitingForAuthorization,
                      tr("Waiting for authorization in your browser."));
        emit deviceCodeReady(userCode, verification, expiresIn);
        emit authorizationTimeRemaining(expiresIn);
        m_countdownTimer.start();
        m_pollTimer.start(m_pollIntervalSeconds * 1000);
    }, true, generation);
}

void GitHubService::cancelDeviceFlow()
{
    const bool wasActive = m_connection.state == GitHubConnection::State::Connecting
        || m_connection.state == GitHubConnection::State::WaitingForAuthorization;
    ++m_flowGeneration;
    m_pollTimer.stop();
    m_countdownTimer.stop();
    if (m_flowReply) m_flowReply->abort();
    if (m_flowProfileReply) m_flowProfileReply->abort();
    m_flowReply = nullptr;
    m_flowProfileReply = nullptr;
    m_deviceCode.clear();
    if (wasActive) {
        if (!m_sessionActive) setConnection(GitHubConnection::State::Locked, tr("Sign in to DevHub to use GitHub."));
        else if (m_hasCredentials) updateConnectionFromCredentials();
        else setConnection(hasValidClientId() ? GitHubConnection::State::Disconnected
                                              : GitHubConnection::State::NotConfigured);
    }
}

void GitHubService::pollDeviceCode(quint64 generation)
{
    if (generation != m_flowGeneration || !m_sessionActive || m_deviceCode.isEmpty()) return;
    if (QDateTime::currentDateTimeUtc() >= m_deviceExpiresAtUtc) {
        finishDeviceFlow(generation, false, tr("The authorization code expired. Start a new GitHub connection."));
        return;
    }
    exchangeDeviceToken(generation);
}

void GitHubService::exchangeDeviceToken(quint64 generation)
{
    const auto form = formQuery({
        {QStringLiteral("client_id"), m_clientId},
        {QStringLiteral("device_code"), m_deviceCode},
        {QStringLiteral("grant_type"), QStringLiteral("urn:ietf:params:oauth:grant-type:device_code")}})
        .toString(QUrl::FullyEncoded).toUtf8();
    requestOAuth(form, QString::fromLatin1(TokenEndpoint), [this, generation](QJsonDocument document, QString error, int status, QByteArray) {
        if (generation != m_flowGeneration || !m_sessionActive) return;
        if (!error.isEmpty()) {
            finishDeviceFlow(generation, false, error);
            return;
        }
        if (status < 200 || status >= 300 || !document.isObject()) {
            finishDeviceFlow(generation, false, tr("GitHub returned an invalid token response."));
            return;
        }
        QString errorCode;
        const auto token = parseTokenResponse(document, errorCode);
        if (!token) {
            if (errorCode == QStringLiteral("authorization_pending")) {
                setConnection(GitHubConnection::State::WaitingForAuthorization,
                              tr("Waiting for authorization in your browser."));
                m_pollTimer.start(m_pollIntervalSeconds * 1000);
                return;
            }
            if (errorCode == QStringLiteral("slow_down")) {
                m_pollIntervalSeconds = qMax(m_pollIntervalSeconds + 5,
                    document.object().value(QStringLiteral("interval")).toInt(m_pollIntervalSeconds + 5));
                m_pollIntervalSeconds = qMin(m_pollIntervalSeconds, 3600);
                setConnection(GitHubConnection::State::WaitingForAuthorization,
                              tr("GitHub requested a slower authorization check. Waiting %1 seconds.").arg(m_pollIntervalSeconds));
                m_pollTimer.start(m_pollIntervalSeconds * 1000);
                return;
            }
            finishDeviceFlow(generation, false, oauthErrorMessage(errorCode.isEmpty()
                ? QStringLiteral("malformed_response") : errorCode));
            return;
        }
        GitHubCredentials candidate;
        candidate.accessToken = token->accessToken;
        candidate.clientId = m_clientId;
        candidate.refreshToken = token->refreshToken;
        const auto now = QDateTime::currentDateTimeUtc();
        if (token->accessExpiresIn) candidate.accessTokenExpiresAtUtc = now.addSecs(*token->accessExpiresIn);
        if (token->refreshExpiresIn) candidate.refreshTokenExpiresAtUtc = now.addSecs(*token->refreshExpiresIn);
        // Copy before moving candidate into the callback; function argument evaluation order is unspecified.
        const QString accessToken = candidate.accessToken;
        verifyUser(accessToken,
            [this, generation, candidate = std::move(candidate)](bool ok, QString login, QString avatar, QString message) mutable {
                if (generation != m_flowGeneration || !m_sessionActive) return;
                if (!ok) {
                    finishDeviceFlow(generation, false, message);
                    return;
                }
                candidate.login = std::move(login);
                candidate.avatarUrl = std::move(avatar);
                candidate.lastVerifiedAtUtc = QDateTime::currentDateTimeUtc();
                QString storageError;
                if (!persistCredentials(candidate, storageError)) {
                    candidate.accessToken.clear();
                    candidate.refreshToken.clear();
                    finishDeviceFlow(generation, false, storageError);
                    return;
                }
                m_credentials = std::move(candidate);
                m_hasCredentials = true;
                setConnection(GitHubConnection::State::Connected,
                              tr("Connected to GitHub as %1.").arg(m_credentials.login));
                finishDeviceFlow(generation, true, m_connection.message);
            }, true, generation);
    }, true, generation);
}

void GitHubService::finishDeviceFlow(quint64 generation, bool succeeded, QString message)
{
    if (generation != m_flowGeneration) return;
    m_pollTimer.stop();
    m_countdownTimer.stop();
    if (m_flowReply) m_flowReply->abort();
    if (m_flowProfileReply) m_flowProfileReply->abort();
    m_flowReply = nullptr;
    m_flowProfileReply = nullptr;
    m_deviceCode.clear();
    if (!succeeded) {
        if (message.contains(tr("Client ID"), Qt::CaseInsensitive)
            && m_hasCredentials) setConnection(GitHubConnection::State::ReauthorizationRequired, message);
        else if (m_hasCredentials) updateConnectionFromCredentials();
        else setConnection(hasValidClientId() ? GitHubConnection::State::Error
                                              : GitHubConnection::State::NotConfigured, message);
    }
    emit deviceFlowFinished(succeeded, std::move(message));
}

void GitHubService::verifyUser(QString accessToken,
                               std::function<void(bool, QString, QString, QString)> completion,
                               bool deviceFlowRequest, quint64 flowGeneration)
{
    requestApiWithToken(QStringLiteral("/user"), std::move(accessToken),
        [this, completion = std::move(completion)](QJsonDocument document, QString error, int status, QByteArray) mutable {
            if (!error.isEmpty()) { completion(false, {}, {}, error); return; }
            if (status != 200 || !document.isObject()) {
                completion(false, {}, {}, status == 401
                    ? tr("GitHub rejected the access token. Reconnect GitHub and try again.")
                    : tr("DevHub could not verify the GitHub account."));
                return;
            }
            const auto object = document.object();
            const QString login = boundedText(object.value(QStringLiteral("login")), 100);
            const QString avatar = boundedText(object.value(QStringLiteral("avatar_url")), 2048);
            if (login.isEmpty() || (object.contains(QStringLiteral("avatar_url")) && !avatar.isEmpty()
                                    && !avatar.startsWith(QStringLiteral("https://avatars.githubusercontent.com/")))) {
                completion(false, {}, {}, tr("GitHub returned an invalid account profile."));
                return;
            }
            completion(true, login, avatar, {});
        }, deviceFlowRequest, flowGeneration, !deviceFlowRequest);
}

void GitHubService::restoreCredentials()
{
    if (!m_sessionActive) return;
    if (!hasValidClientId()) {
        setConnection(GitHubConnection::State::NotConfigured,
            tr("Configure the GitHub App OAuth Client ID in Settings → Integrations → GitHub."));
        return;
    }
    if (!m_credentialStore || m_localAccountId.isEmpty()) {
        setConnection(GitHubConnection::State::Error,
            tr("Secure GitHub credential storage is unavailable for this DevHub account."));
        return;
    }
    GitHubCredentials restored;
    QString error;
    if (!m_credentialStore->load(m_localAccountId, restored, error)) {
        setConnection(GitHubConnection::State::Error, error);
        return;
    }
    if (restored.accessToken.isEmpty()) {
        m_credentials = {};
        m_hasCredentials = false;
        setConnection(GitHubConnection::State::Disconnected,
                      tr("GitHub is not connected for this DevHub account."));
        return;
    }
    m_credentials = std::move(restored);
    m_hasCredentials = true;
    if (m_credentials.clientId != m_clientId) {
        setConnection(GitHubConnection::State::ReauthorizationRequired,
            tr("The configured GitHub App Client ID changed. Reconnect GitHub to authorize this app."));
        return;
    }
    recheckConnection();
}

void GitHubService::recheckConnection()
{
    if (!m_sessionActive) {
        setConnection(GitHubConnection::State::Locked, tr("Sign in to DevHub to use GitHub."));
        return;
    }
    if (!hasValidClientId()) {
        setConnection(GitHubConnection::State::NotConfigured,
            tr("Configure the GitHub App OAuth Client ID in Settings → Integrations → GitHub."));
        return;
    }
    if (!m_hasCredentials) {
        restoreCredentials();
        return;
    }
    if (m_credentials.clientId != m_clientId) {
        setConnection(GitHubConnection::State::ReauthorizationRequired,
            tr("The configured GitHub App Client ID changed. Reconnect GitHub to authorize this app."));
        return;
    }
    setConnection(GitHubConnection::State::Verifying, tr("Checking the saved GitHub connection…"));
    ensureValidToken([this](bool ok, QString error) {
        if (!m_sessionActive) return;
        if (!ok) {
            setConnection(error.contains(tr("refresh token"), Qt::CaseInsensitive)
                ? GitHubConnection::State::ReauthorizationRequired : GitHubConnection::State::Error, error);
            return;
        }
        verifyUser(m_credentials.accessToken, [this](bool valid, QString login, QString avatar, QString errorText) {
            if (!m_sessionActive) return;
            if (!valid) {
                setConnection(GitHubConnection::State::ReauthorizationRequired,
                              errorText.isEmpty() ? tr("GitHub authorization expired. Reconnect GitHub.") : errorText);
                return;
            }
            m_credentials.login = std::move(login);
            m_credentials.avatarUrl = std::move(avatar);
            m_credentials.lastVerifiedAtUtc = QDateTime::currentDateTimeUtc();
            QString saveError;
            if (!persistCredentials(m_credentials, saveError)) {
                setConnection(GitHubConnection::State::Error, saveError);
                return;
            }
            setConnection(GitHubConnection::State::Connected,
                          tr("Connected to GitHub as %1.").arg(m_credentials.login));
        });
    });
}

void GitHubService::ensureValidToken(std::function<void(bool, QString)> completion)
{
    if (!m_sessionActive || !m_hasCredentials || m_credentials.accessToken.isEmpty()) {
        completion(false, tr("Connect GitHub to use the Pull Request dashboard."));
        return;
    }
    if (m_connection.state == GitHubConnection::State::ReauthorizationRequired) {
        completion(false, m_connection.message.isEmpty()
            ? tr("Reconnect GitHub to continue.") : m_connection.message);
        return;
    }
    const auto now = QDateTime::currentDateTimeUtc();
    if (!m_credentials.accessTokenExpiresAtUtc.isValid()
        || m_credentials.accessTokenExpiresAtUtc > now.addSecs(120)) {
        completion(true, {});
        return;
    }
    if (m_credentials.refreshToken.isEmpty()
        || (m_credentials.refreshTokenExpiresAtUtc.isValid() && m_credentials.refreshTokenExpiresAtUtc <= now)) {
        const QString error = tr("The GitHub access token expired and no valid refresh token is available. Reconnect GitHub.");
        setConnection(GitHubConnection::State::ReauthorizationRequired, error);
        completion(false, error);
        return;
    }
    refreshAccessToken(std::move(completion));
}

void GitHubService::refreshAccessToken(std::function<void(bool, QString)> completion)
{
    if (m_refreshInFlight) {
        m_refreshWaiters.push_back(std::move(completion));
        return;
    }
    if (m_credentials.refreshToken.isEmpty()) {
        completion(false, tr("The saved GitHub refresh token is missing. Reconnect GitHub."));
        return;
    }
    m_refreshInFlight = true;
    m_refreshWaiters.push_back(std::move(completion));
    const auto form = formQuery({
        {QStringLiteral("client_id"), m_clientId},
        {QStringLiteral("grant_type"), QStringLiteral("refresh_token")},
        {QStringLiteral("refresh_token"), m_credentials.refreshToken}})
        .toString(QUrl::FullyEncoded).toUtf8();
    requestOAuth(form, QString::fromLatin1(TokenEndpoint), [this](QJsonDocument document, QString error, int status, QByteArray) {
        if (!m_sessionActive || !m_hasCredentials) {
            m_refreshInFlight = false;
            m_refreshWaiters.clear();
            return;
        }
        QString failure;
        bool success = false;
        if (!error.isEmpty()) failure = error;
        else if (status < 200 || status >= 300 || !document.isObject())
            failure = tr("GitHub returned an invalid refresh response.");
        else {
            QString oauthError;
            const auto token = parseTokenResponse(document, oauthError);
            if (!token) {
                failure = oauthError == QStringLiteral("bad_refresh_token")
                    ? oauthErrorMessage(oauthError) : tr("GitHub could not refresh the saved connection.");
            } else {
                GitHubCredentials replacement = m_credentials;
                replacement.accessToken = token->accessToken;
                if (!token->refreshToken.isEmpty()) replacement.refreshToken = token->refreshToken;
                const auto now = QDateTime::currentDateTimeUtc();
                replacement.accessTokenExpiresAtUtc = token->accessExpiresIn
                    ? now.addSecs(*token->accessExpiresIn) : QDateTime{};
                if (token->refreshExpiresIn) replacement.refreshTokenExpiresAtUtc = now.addSecs(*token->refreshExpiresIn);
                QString storeError;
                if (!persistCredentials(replacement, storeError)) failure = storeError;
                else {
                    m_credentials = std::move(replacement);
                    success = true;
                }
            }
        }
        m_refreshInFlight = false;
        auto waiters = std::move(m_refreshWaiters);
        m_refreshWaiters.clear();
        if (!success && failure.contains(tr("refresh token"), Qt::CaseInsensitive))
            setConnection(GitHubConnection::State::ReauthorizationRequired, failure);
        for (auto& waiter : waiters) waiter(success, failure);
    });
}

void GitHubService::requestOAuth(QByteArray form, QString endpoint, JsonCallback completion, bool deviceFlowRequest,
                                 quint64 flowGeneration)
{
    QNetworkRequest request{QUrl(std::move(endpoint))};
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/x-www-form-urlencoded"));
    request.setRawHeader("Accept", "application/json");
    request.setTransferTimeout(RequestTimeoutMs);
    auto* reply = m_network->post(request, std::move(form));
    if (deviceFlowRequest) m_flowReply = reply;
    else m_authReply = reply;
    auto body = std::make_shared<QByteArray>();
    auto tooLarge = std::make_shared<bool>(false);
    connect(reply, &QIODevice::readyRead, this, [reply, body, tooLarge] {
        if (*tooLarge) { reply->readAll(); return; }
        body->append(reply->readAll());
        if (body->size() > OAuthResponseLimit) {
            *tooLarge = true;
            body->clear();
            reply->abort();
        }
    });
    connect(reply, &QNetworkReply::finished, this,
        [this, reply, body, tooLarge, completion = std::move(completion), deviceFlowRequest,
         flowGeneration]() mutable {
            if (deviceFlowRequest && flowGeneration != m_flowGeneration) { reply->deleteLater(); return; }
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const auto errorCode = reply->error();
            QString error;
            if (*tooLarge) error = tr("GitHub returned an authorization response that was too large.");
            else if (errorCode != QNetworkReply::NoError && status == 0)
                error = tr("DevHub could not reach GitHub. Check your network connection and try again.");
            else if (body->isEmpty()) error = tr("GitHub returned an empty response.");
            QJsonParseError parseError;
            const auto document = QJsonDocument::fromJson(*body, &parseError);
            if (error.isEmpty() && (parseError.error != QJsonParseError::NoError || !document.isObject()))
                error = tr("GitHub returned a malformed authorization response.");
            const QByteArray contentType = reply->rawHeader("Content-Type");
            body->fill('\0');
            if (deviceFlowRequest) {
                if (m_flowReply == reply) m_flowReply = nullptr;
            } else if (m_authReply == reply) m_authReply = nullptr;
            reply->deleteLater();
            if (!error.isEmpty()) completion({}, error, status, contentType);
            else completion(document, {}, status, contentType);
        });
}

void GitHubService::updateConnectionFromCredentials()
{
    if (!m_sessionActive) setConnection(GitHubConnection::State::Locked, tr("Sign in to DevHub to use GitHub."));
    else if (m_hasCredentials && m_credentials.clientId != m_clientId)
        setConnection(GitHubConnection::State::ReauthorizationRequired,
                      tr("The configured GitHub App Client ID changed. Reconnect GitHub to authorize this app."));
    else if (m_hasCredentials)
        setConnection(GitHubConnection::State::Connected,
                      tr("Connected to GitHub as %1.").arg(m_credentials.login));
    else setConnection(hasValidClientId() ? GitHubConnection::State::Disconnected
                                          : GitHubConnection::State::NotConfigured);
}

bool GitHubService::persistCredentials(const GitHubCredentials& credentials, QString& error)
{
    if (!m_credentialStore || m_localAccountId.isEmpty()) {
        error = tr("Secure GitHub credential storage is unavailable for this DevHub account.");
        return false;
    }
    return m_credentialStore->save(m_localAccountId, credentials, error);
}

std::optional<GitHubService::TokenResponse> GitHubService::parseTokenResponse(const QJsonDocument& document,
                                                                               QString& errorCode)
{
    if (!document.isObject()) { errorCode = QStringLiteral("malformed_response"); return std::nullopt; }
    const auto object = document.object();
    const QString error = object.value(QStringLiteral("error")).toString();
    if (!error.isEmpty()) { errorCode = error; return std::nullopt; }
    TokenResponse response;
    response.accessToken = object.value(QStringLiteral("access_token")).toString();
    response.refreshToken = object.value(QStringLiteral("refresh_token")).toString();
    auto parseSeconds = [&object](const QString& key) -> std::optional<int> {
        const auto value = object.value(key);
        if (value.isUndefined() || value.isNull()) return std::nullopt;
        bool ok = false;
        const int seconds = value.toVariant().toInt(&ok);
        if (!ok || seconds <= 0 || seconds > 366 * 24 * 60 * 60) return std::nullopt;
        return seconds;
    };
    response.accessExpiresIn = parseSeconds(QStringLiteral("expires_in"));
    response.refreshExpiresIn = parseSeconds(QStringLiteral("refresh_token_expires_in"));
    if (response.accessToken.isEmpty() || response.accessToken.size() > 4096
        || (!response.refreshToken.isEmpty() && response.refreshToken.size() > 4096)) {
        errorCode = QStringLiteral("malformed_response");
        return std::nullopt;
    }
    if (object.contains(QStringLiteral("expires_in")) && !response.accessExpiresIn) {
        errorCode = QStringLiteral("malformed_response");
        return std::nullopt;
    }
    if (object.contains(QStringLiteral("refresh_token_expires_in")) && !response.refreshExpiresIn) {
        errorCode = QStringLiteral("malformed_response");
        return std::nullopt;
    }
    if (response.accessExpiresIn && response.refreshToken.isEmpty()) {
        errorCode = QStringLiteral("malformed_response");
        return std::nullopt;
    }
    return response;
}


} // namespace devhub::application::github
