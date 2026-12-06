#include "CodexClient.h"

#include <QDir>
#include <QFileInfo>
#include <QSet>

namespace devhub::infrastructure::codex {
using namespace application::assistant;
using domain::errors::AppError;
using domain::errors::ErrorCode;
namespace {
AppError error(ErrorCode code, const QString& message)
{
    return AppError::failure(code, domain::errors::ErrorCategory::Process, message, {}, QStringLiteral("codex.client"));
}
bool stringId(const QString& id) { return !id.isEmpty() && id.size() <= 512; }
bool terminal(CodexTurnStatus status) { return status != CodexTurnStatus::InProgress; }
} // namespace

bool CodexClient::decodeItem(const QJsonObject& value, const QString& threadId, const QString& turnId, CodexItem& item) const
{
    item = {threadId, turnId, value.value("id").toString(), value.value("type").toString(), {}, true, false};
    if (!stringId(item.id)) return false;
    if (item.type == "dynamicToolCall") {
        // Retain identity only; arguments and contentItems never enter text state.
        if (!m_dynamicToolsEnabled || !value.value("namespace").toString().isEmpty()) return false;
        const QString name = value.value("tool").toString();
        for (const auto& specification : m_dynamicToolSpecifications)
            if (specification.toObject().value("name").toString() == name) return true;
        return false;
    }
    if (!CodexWireContract::textThreadItemTypes().contains(item.type)) return false;
    if (item.type == "agentMessage" || item.type == "plan") item.text = value.value("text").toString();
    if (item.type == "userMessage") {
        for (const auto& input : value.value("content").toArray()) {
            const auto object = input.toObject();
            if (object.value("type") != "text") return false;
            item.text += object.value("text").toString();
        }
    }
    return item.text.toUtf8().size() <= m_limits.itemTextBytes;
}
bool CodexClient::decodeTurn(const QJsonObject& value, const QString& threadId, CodexTurn& turn, bool live) const
{
    turn.threadId = threadId; turn.id = value.value("id").toString();
    const auto view = value.value("itemsView").toString("full");
    // Alpha starts omit items; successful completion includes only the final
    // agent message. Merge that summary into the retained item stream. Stored
    // history still requires full items.
    const bool unloadedLive = live && m_wire.profile().summarizedLiveItems
        && view == "notLoaded" && value.value("items").isArray() && value.value("items").toArray().isEmpty();
    const auto items = value.value("items").toArray();
    const bool summaryLive = live && m_wire.profile().summarizedLiveItems
        && view == "summary" && value.value("status") == "completed"
        && items.size() == 1 && items.first().toObject().value("type") == "agentMessage";
    if (!stringId(turn.id) || (view != "full" && !unloadedLive && !summaryLive)) return false;
    const auto status = value.value("status").toString();
    if (status == "completed") turn.status = CodexTurnStatus::Completed;
    else if (status == "failed") turn.status = CodexTurnStatus::Failed;
    else if (status == "interrupted") turn.status = CodexTurnStatus::Interrupted;
    else if (status == "inProgress") turn.status = CodexTurnStatus::InProgress;
    else return false;
    const auto failure = value.value("error");
    if (failure.isObject()) {
        turn.hasError = true;
        const auto info = failure.toObject().value("codexErrorInfo");
        turn.error = error(info == "unauthorized" ? ErrorCode::AuthenticationFailed : ErrorCode::IoFailure,
            info == "unauthorized" ? QStringLiteral("Codex authentication needs to be refreshed.") : QStringLiteral("The Codex turn failed."));
    }
    if (turn.status == CodexTurnStatus::Completed && turn.hasError) return false;
    if (items.size() > m_limits.itemsPerTurn) return false;
    QSet<QString> ids;
    for (const auto& record : items) {
        CodexItem item;
        if (!decodeItem(record.toObject(), threadId, turn.id, item) || ids.contains(item.id)) return false;
        ids.insert(item.id); item.completed = terminal(turn.status); turn.items.append(item);
    }
    return true;
}
bool CodexClient::matchesScratchDirectory(const QString& path) const
{
    const QFileInfo directory(path);
    if (!directory.isAbsolute() || !directory.isDir()) return false;
    const auto canonical = directory.canonicalFilePath();
    if (canonical.isEmpty()) return false;
#ifdef Q_OS_WIN
    return canonical.compare(m_scratch, Qt::CaseInsensitive) == 0;
#else
    return canonical == m_scratch;
#endif
}
bool CodexClient::decodeThread(const QJsonObject& value, CodexThread& thread, bool allowUnassignedEnvironments,
    bool allowScratchEnvironment) const
{
    const auto id = value.value("id").toString();
    const auto environments = value.value("environments");
    // Persisted legacy history omits environment assignments or returns null.
    // New threads must acknowledge our explicit [] and every turn sends [] again.
    const bool unassigned = allowUnassignedEnvironments && (environments.isNull() || environments.isUndefined());
    // Alpha resume reconstructs one local environment even when start requested
    // []. It grants no additional root: verify its cwd and require empty roots.
    const auto assignments = environments.toArray();
    const auto local = assignments.size() == 1 ? assignments.first().toObject() : QJsonObject{};
    const bool scratchOnly = allowScratchEnvironment && assignments.size() == 1
        && stringId(local.value("environmentId").toString()) && matchesScratchDirectory(local.value("cwd").toString())
        && local.value("runtimeWorkspaceRoots").isArray() && local.value("runtimeWorkspaceRoots").toArray().isEmpty();
    if (!stringId(id) || !matchesScratchDirectory(value.value("cwd").toString())
        || value.value("modelProvider") != "openai" || value.value("historyMode").toString("legacy") != "legacy"
        || (!unassigned && !scratchOnly && (!environments.isArray() || !assignments.isEmpty()))
        || QJsonDocument(value).toJson(QJsonDocument::Compact).size() > m_limits.historyBytes) return false;
    const auto turns = value.value("turns").toArray();
    if (turns.size() > m_limits.historyTurns) return false;
    thread.binding = {id, m_account.identityFingerprint, m_initializeInfo.codexHome, {}, m_scratch, m_profileFingerprint};
    QSet<QString> ids;
    for (const auto& record : turns) {
        CodexTurn turn;
        if (!decodeTurn(record.toObject(), id, turn) || !terminal(turn.status) || ids.contains(turn.id)) return false;
        ids.insert(turn.id); thread.turns.append(turn);
    }
    return true;
}

} // namespace devhub::infrastructure::codex
