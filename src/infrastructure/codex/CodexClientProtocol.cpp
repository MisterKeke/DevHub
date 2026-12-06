#include "CodexClientSupport.h"
#include "CodexRuntimeProfile.h"
#include "CodexVersionSupport.h"
#include "CodexSchemaInspector.h"
#include "CodexSchemaSurface.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <algorithm>
#include <cmath>

namespace devhub::infrastructure::codex {
using namespace application::assistant;
using domain::errors::AppError;
using domain::errors::ErrorCode;
using shared::common::Result;
using namespace codex_client_detail;

void CodexClient::receive(const QJsonObject& object, quint64 generation)
{
    if (!m_active || generation != m_generation) { ++m_ignored; return; }
    if (m_accountRefreshPending && scopeMessage(object)) {
        const auto bytes = QJsonDocument(object).toJson(QJsonDocument::Compact).size();
        if (m_accountDeferred.size() >= m_limits.earlyEvents || bytes > m_limits.earlyEventBytes - m_accountDeferredBytes) {
            fatal(QStringLiteral("The account verification event limit was exceeded.")); return;
        }
        m_accountDeferred.append({false, object}); m_accountDeferredBytes += bytes; return;
    }
    if (object.contains("method")) {
        if (object.contains("id")) serverRequest(object);
        else notification(object);
    } else {
        response(object);
        if (generation == m_generation && !m_automaticVerificationAttempted
            && !m_compatibility.runtimePolicyVerified && m_account.mode == CodexAccountMode::ChatGpt
            && m_account.requiresOpenaiAuth && !m_account.identityFingerprint.isEmpty())
            verifyCompatibility();
    }
}
bool CodexClient::scopeMessage(const QJsonObject& object) const
{
    if (object.contains("method")) {
        const auto name = object.value("method").toString();
        return name.startsWith("turn/") || name.startsWith("item/") || name.startsWith("thread/");
    }
    const auto pending = m_requests.find(object.value("id").toInteger());
    return pending && (pending->operation == Operation::ThreadStart
        || pending->operation == Operation::ThreadResume || pending->operation == Operation::ThreadRead
        || pending->operation == Operation::TurnStart);
}
void CodexClient::response(const QJsonObject& object)
{
    const auto value = object.value("id");
    if (!value.isDouble() || std::floor(value.toDouble()) != value.toDouble() || value.toDouble() < 1
        || value.toDouble() > 9007199254740991.0) { ++m_ignored; return; }
    const auto id = value.toInteger();
    const auto pendingValue = m_requests.take(id);
    if (!pendingValue) { ++m_ignored; return; }
    const auto pending = *pendingValue;
    if (pending.generation != m_generation || (pending.accountEpoch != m_accountEpoch && pending.operation == Operation::Account)) { ++m_ignored; return; }
    if (pending.deadline <= m_clock.elapsed()) {
        failPending(id, pending, error(ErrorCode::CodexRequestTimeout, QStringLiteral("The Codex acknowledgement timed out.")), true);
        if (pending.operation == Operation::Initialize || pending.operation == Operation::LoginStart)
            fatal(QStringLiteral("Codex startup or login became uncertain."), pending.generation);
        return;
    }
    if (object.contains("error")) {
        const auto remoteError = object.value("error").toObject();
        if (!m_wire.accepts("Response:JSONRPCError", object)) { failPending(id, pending, invalidResponse(), true); fatal(QStringLiteral("An invalid error response was received."), pending.generation); return; }
        const auto code = remoteError.value("code").toInteger();
        auto safeError = error(ErrorCode::IoFailure, QStringLiteral("Codex rejected the operation."));
        safeError.nativeCode = code; // Never forward raw remote messages/data.
        if (code == 401) { expireAccount(); safeError.code = ErrorCode::AuthenticationFailed; }
        failPending(id, pending, safeError, false);
        if (pending.operation == Operation::Initialize)
            fatal(QStringLiteral("Codex initialization was rejected. Reconnect to try again."), pending.generation);
        return;
    }
    const auto result = object.value("result");
    if (!m_wire.accepts(responseContract(pending.operation), result) || !result.isObject()) {
        failPending(id, pending, invalidResponse(), true); fatal(QStringLiteral("A required response shape was invalid."), pending.generation); return;
    }
    if (!decodeResult(id, pending, result.toObject())) {
        failPending(id, pending, invalidResponse(), true);
        fatal(QStringLiteral("The %1 response did not match the active Codex scope.").arg(method(pending.operation)), pending.generation); return;
    }
    emit requestSucceeded(id, method(pending.operation));
}
bool CodexClient::decodeResult(qint64 id, const Pending& pending, const QJsonObject& result)
{
    switch (pending.operation) {
    case Operation::Initialize:
    case Operation::Config:
    case Operation::Requirements:
    case Operation::Features:
    case Operation::Hooks:
    case Operation::Mcp:
    case Operation::Plugins:
        return decodeInitializationResult(pending, result);
    case Operation::Account:
    case Operation::LoginStart:
    case Operation::LoginCancel:
    case Operation::Models:
        return decodeAccountResult(pending, result);
    case Operation::ThreadStart:
    case Operation::ThreadResume:
    case Operation::ThreadRead:
        return decodeThreadResult(pending, result);
    case Operation::TurnStart:
    case Operation::TurnInterrupt:
        return decodeTurnResult(pending, result);
    }
    Q_UNUSED(id);
    return false;
}

bool CodexClient::decodeInitializationResult(const Pending& pending, const QJsonObject& result)
{
    switch (pending.operation) {
    case Operation::Initialize: {
        const auto home = result.value("codexHome").toString();
        const QFileInfo homeInfo(home);
        if (!homeInfo.isAbsolute() || !homeInfo.isDir()
            || (!m_expectedHome.isEmpty() && homeInfo.canonicalFilePath() != m_expectedHome)) return false;
        m_initializeInfo = {homeInfo.canonicalFilePath(), result.value("userAgent").toString(),
            result.value("platformFamily").toString(), result.value("platformOs").toString()};
        const auto sent = m_transport->sendObject(QJsonObject{{"method", "initialized"}});
        if (!sent) return false;
        m_initialized = true;
        const auto accountRequest = readAccount();
        const auto profileRequest = verifyRuntime();
        if (!accountRequest || !profileRequest) return false;
        emit initialized(m_initializeInfo);
        return true;
    }
    case Operation::Config:
        m_config = result;
        finishProfileCheck();
        return true;
    case Operation::Requirements:
        m_requirements = result;
        finishProfileCheck();
        return true;
    case Operation::Features:
    case Operation::Hooks:
    case Operation::Mcp:
    case Operation::Plugins: {
        // MCP entries need the effective config to distinguish disabled entries
        // from active servers. Replies can arrive in either order.
        if (pending.operation == Operation::Mcp) m_mcpInventory = result;
        auto inventory = result;
        QStringList reasons;
        if (pending.operation == Operation::Features) {
            const auto page = result.value("data").toArray();
            const auto cursor = result.value("nextCursor").toString();
            constexpr int maximumContinuationPages = 3;
            if (page.size() > CodexRuntimeProfile::featurePageSize
                || page.size() + m_featureInventory.size() > CodexRuntimeProfile::featureInventoryLimit
                || (!cursor.isEmpty() && (page.isEmpty() || cursor.size() > 2048
                    || m_featureCursors.contains(cursor) || m_featureCursors.size() >= maximumContinuationPages))) {
                reasons << "feature-inventory-incomplete";
            } else {
                for (const auto& value : page) {
                    const auto feature = value.toObject();
                    m_featureInventory.append(QJsonObject{{"name", feature.value("name")},
                        {"enabled", feature.value("enabled")}, {"stage", feature.value("stage")}});
                }
                if (!cursor.isEmpty()) {
                    m_featureCursors.insert(cursor);
                    if (request(Operation::Features, QJsonObject{{"limit", CodexRuntimeProfile::featurePageSize},
                                                                 {"cursor", cursor}})) return true;
                    reasons << "feature-inventory-incomplete";
                }
            }
            m_imageToolAdvertised = std::any_of(m_featureInventory.cbegin(), m_featureInventory.cend(), [](const auto& feature) {
                return feature.toObject().value("name") == "view_image";
            });
            inventory = {{"data", std::exchange(m_featureInventory, {})}};
            m_featureCursors.clear();
        }
        if (pending.operation != Operation::Mcp && reasons.isEmpty())
            reasons = CodexRuntimeProfile::inventoryRejectionReasons(method(pending.operation), inventory);
        if (!reasons.isEmpty()) {
            auto failures = m_inventoryFailure.split(';', Qt::SkipEmptyParts);
            failures.append(reasons);
            failures.removeDuplicates();
            m_inventoryFailure = failures.join(';');
        }
        m_inventoryReplies.insert(method(pending.operation));
        m_runtimeInventoriesVerified = m_inventoryReplies.size() == 4 && m_inventoryFailure.isEmpty();
        finishProfileCheck();
        return true;
    }
    default:
        return false;
    }
}

bool CodexClient::decodeAccountResult(const Pending& pending, const QJsonObject& result)
{
    switch (pending.operation) {
    case Operation::Account: {
        CodexAccount account;
        account.requiresOpenaiAuth = result.value("requiresOpenaiAuth").toBool();
        const auto wireAccount = result.value("account");
        if (wireAccount.isUndefined() || wireAccount.isNull()) account.mode = CodexAccountMode::SignedOut;
        else {
            const auto fields = wireAccount.toObject();
            const auto type = fields.value("type").toString();
            account.mode = type == "chatgpt" ? CodexAccountMode::ChatGpt
                : type == "apiKey" ? CodexAccountMode::ApiKey : CodexAccountMode::Other;
            account.planType = fields.value("planType").toString();
            const auto routing = result.value("workspaceRouting").toObject();
            const auto origin = routing.value("backendOrigin").toString();
            const auto accountId = routing.value("chatgptAccountId").toString();
            if (account.mode == CodexAccountMode::ChatGpt && !origin.isEmpty() && !accountId.isEmpty())
                account.identityFingerprint = QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(QJsonArray{
                    "devhub-codex-account-v1", "chatgpt", origin, accountId}).toJson(QJsonDocument::Compact),
                    QCryptographicHash::Sha256).toHex());
        }
        if (m_account.mode != account.mode || m_account.identityFingerprint != account.identityFingerprint
            || m_account.requiresOpenaiAuth != account.requiresOpenaiAuth) {
            ++m_accountEpoch;
            if (!m_turnId.isEmpty() || hasPending(Operation::TurnStart)) {
                fatal(QStringLiteral("The account scope changed during an active turn."), pending.generation);
                return false;
            }
        }
        m_accountRefreshPending = false;
        const auto deferred = std::exchange(m_accountDeferred, {});
        m_accountDeferredBytes = 0;
        m_account = account;
        emit accountChanged(m_account);
        for (const auto& envelope : deferred) {
            if (!m_active || m_generation != pending.generation) break;
            if (envelope.first)
                (void)resolveDynamicToolCall(envelope.second.value("id"), envelope.second.value("result").toObject());
            else receive(envelope.second, pending.generation);
        }
        return true;
    }
    case Operation::LoginStart: {
        if (result.value("type").toString() != pending.argument
            || !stringId(result.value("loginId").toString())) return false;
        const bool device = pending.argument == "chatgptDeviceCode";
        CodexLoginChallenge challenge{device ? CodexLoginMode::DeviceCode : CodexLoginMode::Browser,
            result.value("loginId").toString(),
            QUrl(result.value(device ? "verificationUrl" : "authUrl").toString()),
            result.value("userCode").toString()};
        if (!CodexRuntimeProfile::acceptsLoginUrl(challenge.url, device)
            || (device && (challenge.userCode.isEmpty() || challenge.userCode.size() > 64))) return false;
        m_login = challenge;
        const auto early = std::exchange(m_earlyLogins, {});
        for (const auto& event : early) loginCompleted(event);
        if (m_login) {
            m_loginTimer.start(m_limits.loginLifetimeMilliseconds);
            emit loginChallenge(*m_login);
        }
        return true;
    }
    case Operation::LoginCancel:
        return true;
    case Operation::Models: {
        CodexModelPage page;
        page.nextCursor = result.value("nextCursor").toString();
        const auto data = result.value("data").toArray();
        if (data.size() > 100 || page.nextCursor.size() > 512) return false;
        for (const auto& record : data) {
            const auto model = record.toObject();
            if (!stringId(model.value("id").toString()) || !stringId(model.value("model").toString())) return false;
            CodexModel value{model.value("id").toString(), model.value("model").toString(),
                model.value("displayName").toString(), model.value("hidden").toBool(),
                model.value("isDefault").toBool(), true,
                model.value("availabilityNux").toObject().value("message").toString(), false};
            if (model.contains("inputModalities"))
                value.supportsText = model.value("inputModalities").toArray().contains("text");
            page.models.append(value);
        }
        emit modelsReceived(page);
        return true;
    }
    default:
        return false;
    }
}

bool CodexClient::decodeThreadResult(const Pending& pending, const QJsonObject& result)
{
    if (pending.operation != Operation::ThreadStart && pending.operation != Operation::ThreadResume
        && pending.operation != Operation::ThreadRead) return false;
    if (pending.accountEpoch != m_accountEpoch) return false;
    CodexThread thread;
    auto threadValue = result.value("thread").toObject();
    const bool paginatedResume = pending.operation == Operation::ThreadResume
        && m_wire.profile().initialTurnsPage
        && (threadValue.value("historyMode") == "paginated" || result.value("initialTurnsPage").isObject());
    if (paginatedResume) {
        if (threadValue.value("historyMode") != "legacy" && threadValue.value("historyMode") != "paginated") return false;
        const auto page = result.value("initialTurnsPage");
        if (!page.isObject() || !page.toObject().value("nextCursor").toString().isEmpty()
            || QJsonDocument(result).toJson(QJsonDocument::Compact).size() > m_limits.historyBytes) return false;
        // Only the explicitly requested complete page supplies transcript
        // history. Backwards cursors mark boundaries, not missing pages.
        threadValue.insert("turns", page.toObject().value("data"));
        threadValue.insert("historyMode", "legacy");
    }
    if (!decodeThread(threadValue, thread, pending.operation != Operation::ThreadStart,
            paginatedResume && m_wire.profile().scratchEnvironmentOnResume)) return false;
    if (!pending.expectedThread.isEmpty() && thread.binding.threadId != pending.expectedThread) return false;
    if (pending.operation != Operation::ThreadRead) {
        if (!matchesScratchDirectory(result.value("cwd").toString()) || result.value("modelProvider") != "openai"
            || result.value("approvalPolicy") != "on-request" || result.value("sandbox").toObject().value("type") != "readOnly"
            || result.value("sandbox").toObject().value("networkAccess").toBool()
            || !result.value("runtimeWorkspaceRoots").toArray().isEmpty()) return false;
        if (!paginatedResume) {
            if (pending.operation == Operation::ThreadResume
                && (!result.value("initialTurnsPage").isNull() && !result.value("initialTurnsPage").isUndefined())) return false;
            if (!result.value("turnsBackwardsCursor").toString().isEmpty()
                || !result.value("itemsBackwardsCursor").toString().isEmpty()) return false;
        }
        m_thread = thread.binding;
        m_lastTurnId.clear();
    }
    emit threadReceived(thread);
    return true;
}

bool CodexClient::decodeTurnResult(const Pending& pending, const QJsonObject& result)
{
    if (pending.operation == Operation::TurnInterrupt) {
        if (!m_turnId.isEmpty() && pending.argument == m_turnId) m_interruptAccepted = true;
        return true;
    }
    if (pending.operation != Operation::TurnStart) return false;
    if (pending.accountEpoch != m_accountEpoch || pending.expectedThread != m_thread.threadId) return false;
    CodexTurn turn;
    if (!decodeTurn(result.value("turn").toObject(), pending.expectedThread, turn, true)
        || turn.id == m_lastTurnId) return false;
    m_turnId = turn.id;
    emit turnAccepted(turn.threadId, turn.id);
    const auto early = std::exchange(m_earlyTurns, {});
    m_earlyBytes = 0;
    for (const auto& event : early) {
        turnEvent(event);
        if (!m_active || m_generation != pending.generation) return false;
    }
    if (m_turnId == turn.id) {
        for (const auto& item : turn.items)
            if (!mergeItem(item)) return false;
        if (terminal(turn.status)) finishTurn(turn);
    }
    return true;
}

} // namespace devhub::infrastructure::codex
