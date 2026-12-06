#include "AssistantController.h"

#include <QDateTime>
#include <QDir>

namespace devhub::application::assistant {
using domain::errors::ErrorCode;
namespace {
bool sameContextBinding(const AssistantContext& left, const AssistantContext& right)
{
    return left.workspaceId == right.workspaceId
        && QString::compare(QDir::cleanPath(left.canonicalRoot), QDir::cleanPath(right.canonicalRoot), Qt::CaseInsensitive) == 0;
}
} // namespace

shared::common::Result<QList<AssistantConversationMetadata>> AssistantController::savedConversations(const QString& accountId) const
{
    if (m_repository) return m_repository->list(accountId, 100);
    return shared::common::Result<QList<AssistantConversationMetadata>>::failure(domain::errors::AppError::failure(
        ErrorCode::AssistantHistoryUnavailable, domain::errors::ErrorCategory::Persistence,
        tr("Saved Assistant conversations are not available in this session-only version."), {}, QStringLiteral("assistant.history")));
}

void AssistantController::persistCurrent(const QString& turnStatus)
{
    if (!m_restoreEnabled || !m_repository || m_accountId.isEmpty() || !m_threadOwned || m_binding.threadId.isEmpty()) return;
    AssistantConversationMetadata metadata;
    metadata.conversation = m_conversation; metadata.devhubAccountId = m_accountId; metadata.binding = m_binding;
    if (!m_conversationCreatedAtUtc.isValid()) m_conversationCreatedAtUtc = m_clock.utcNow();
    metadata.createdAtUtc = m_conversationCreatedAtUtc;
    metadata.updatedAtUtc = m_clock.utcNow(); metadata.lastOpenedAtUtc = metadata.updatedAtUtc;
    metadata.lastTurnId = m_messages.isEmpty() ? QString{} : m_messages.last().turnId;
    metadata.lastTurnStatus = turnStatus;
    const auto result = m_repository->save(metadata);
    if (!result) setError(result.error().code, tr("The live conversation is continuing, but its local resume information could not be saved."));
}

void AssistantController::maybeRestoreConversation()
{
    if (m_restoreAttempted || !m_allowed
        || !m_client.isInitialized() || !m_client.profileVerified() || m_client.account().mode != CodexAccountMode::ChatGpt
        || !m_client.account().requiresOpenaiAuth || m_client.account().identityFingerprint.isEmpty()
        || (!m_client.canStartConversation() && !m_client.canSend())
        || m_model.isEmpty() || busy()) return;
    const bool current = !m_binding.threadId.isEmpty() && m_client.threadBinding().threadId.isEmpty();
    const auto compatibility = m_client.compatibilityReport();
    if (compatibility.protocolCompatible && !compatibility.resume) {
        m_restoreAttempted = true;
        if (current) {
            m_restoreUnavailable = true;
            setError(ErrorCode::AssistantHistoryUnavailable,
                     tr("This Codex runtime cannot resume the current conversation. Start a new chat."));
        }
        return;
    }
    if (!current && (m_autoRestoreSuppressed || !m_restoreEnabled || !m_repository || m_accountId.isEmpty()
        || !m_messages.isEmpty() || m_operation != AssistantOperation::Idle)) return;
    m_restoreAttempted = true;
    AssistantConversationMetadata metadata;
    if (current) {
        metadata.conversation = m_conversation; metadata.devhubAccountId = m_accountId; metadata.binding = m_binding;
        metadata.createdAtUtc = m_conversationCreatedAtUtc;
        metadata.lastTurnId = m_messages.isEmpty() ? QString{} : m_messages.last().turnId;
        if (m_operation == AssistantOperation::Uncertain) metadata.lastTurnStatus = QStringLiteral("uncertain");
    } else {
        const auto saved = m_repository->list(m_accountId, 100);
        if (!saved) { setError(saved.error().code, tr("The live chat is available, but saved conversation metadata could not be read.")); return; }
        if (saved.value().isEmpty()) return;
        metadata = saved.value().first();
    }
    if (!sameContextBinding(metadata.conversation.context, m_selectedContext)) {
        m_restoreUnavailable = true;
        setError(ErrorCode::AssistantHistoryUnavailable, tr("The saved conversation belongs to a different workspace. Start a new chat.")); return;
    }
    if (metadata.devhubAccountId != m_accountId || metadata.binding.accountFingerprint != m_client.account().identityFingerprint
        || metadata.binding.threadId.isEmpty()) {
        m_restoreUnavailable = true;
        setError(ErrorCode::AssistantHistoryUnavailable, tr("The saved conversation belongs to a different Codex account. Start a new chat.")); return;
    }
    m_restoreMetadata = metadata;
    m_conversation = metadata.conversation; m_conversationCreatedAtUtc = metadata.createdAtUtc;
    m_binding = metadata.binding; m_binding.scratchDirectory = m_scratch;
    if (!current) m_binding.codexHome.clear();
    m_threadOwned = true; m_operation = AssistantOperation::Restoring;
    const auto result = m_client.resumeThread(m_binding);
    if (!result) {
        m_restoreMetadata.reset(); m_threadOwned = false; m_operation = AssistantOperation::Idle;
        m_restoreUnavailable = true;
        setError(ErrorCode::AssistantHistoryUnavailable, tr("The saved conversation is incompatible or no longer available. Start a new chat."));
    }
    emit stateChanged();
}

void AssistantController::hydrateConversation(const AssistantConversationMetadata& metadata, const CodexThread& thread)
{
    m_renderTimer.stop(); m_changed.clear(); m_reconciled.clear(); m_pendingUser = QUuid{}; m_retryMessage = QUuid{};
    m_messages.clear(); m_itemMessages.clear(); m_binding = thread.binding; m_threadOwned = true;
    m_error = {}; m_limitReached = false;
    m_conversation = metadata.conversation; m_conversationCreatedAtUtc = metadata.createdAtUtc;
    emit transcriptReset();
    QList<AssistantMessage> hydrated;
    for (const auto& turn : thread.turns) for (const auto& item : turn.items) {
        if (item.type != QStringLiteral("userMessage") && item.type != QStringLiteral("agentMessage")) continue;
        if (item.text.isEmpty()) continue;
        AssistantMessage message; message.id = m_ids.create();
        message.role = item.type == QStringLiteral("userMessage") ? AssistantRole::User : AssistantRole::Assistant;
        message.source = item.text; message.threadId = item.threadId; message.turnId = item.turnId; message.itemId = item.id;
        message.createdAtUtc = m_clock.utcNow(); message.final = true;
        message.delivery = turn.status == CodexTurnStatus::Completed ? AssistantDelivery::Completed
            : turn.status == CodexTurnStatus::Interrupted ? AssistantDelivery::Interrupted : AssistantDelivery::Failed;
        if (metadata.lastTurnStatus == QStringLiteral("uncertain") && turn.id == metadata.lastTurnId
            && message.role == AssistantRole::User && turn.status != CodexTurnStatus::Completed)
            m_reconciled.insert(message.id);
        hydrated.append(std::move(message));
    }
    while (hydrated.size() > m_limits.messages) hydrated.removeFirst();
    qsizetype bytes = 0;
    for (const auto& message : hydrated) bytes += message.source.toUtf8().size();
    while (!hydrated.isEmpty() && bytes > m_limits.transcriptBytes) {
        bytes -= hydrated.first().source.toUtf8().size(); hydrated.removeFirst();
    }
    for (auto& message : hydrated) {
        if (message.role == AssistantRole::Assistant && message.source.toUtf8().size() > m_limits.assistantBytes) {
            QByteArray bounded = message.source.toUtf8().left(m_limits.assistantBytes);
            while (!bounded.isEmpty() && QString::fromUtf8(bounded).toUtf8() != bounded) bounded.chop(1);
            message.source = QString::fromUtf8(bounded); message.truncated = true;
        }
        m_messages.append(message); emit messageAdded(message.id);
    }
    m_operation = AssistantOperation::Idle;
    m_restoreUnavailable = false;
    m_contextBlocked = !sameContextBinding(m_selectedContext, m_conversation.context);
    if (!m_contextBlocked) m_conversation.context.name = m_selectedContext.name;
    const auto lastStatus = thread.turns.isEmpty() ? QString{} : thread.turns.last().status == CodexTurnStatus::Completed
        ? QStringLiteral("completed") : thread.turns.last().status == CodexTurnStatus::Interrupted
        ? QStringLiteral("interrupted") : QStringLiteral("failed");
    persistCurrent(lastStatus); emit stateChanged();
}
} // namespace devhub::application::assistant
