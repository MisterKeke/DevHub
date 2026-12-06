#pragma once

#include "CodexClient.h"

#include <QJsonArray>
#include <QJsonDocument>

namespace devhub::infrastructure::codex::codex_client_detail {

inline domain::errors::AppError error(domain::errors::ErrorCode code, const QString& message)
{
    return domain::errors::AppError::failure(code, domain::errors::ErrorCategory::Process,
        message, {}, QStringLiteral("codex.client"));
}

inline domain::errors::AppError denied()
{
    return error(domain::errors::ErrorCode::AssistantPermissionDenied,
        QStringLiteral("The Assistant operation is not admitted in this scope."));
}

inline domain::errors::AppError invalidResponse()
{
    return error(domain::errors::ErrorCode::CodexProtocolFailure,
        QStringLiteral("Codex returned an incompatible response."));
}

inline QJsonObject dynamicToolFailure(const QString& code)
{
    const QJsonObject body{{QStringLiteral("success"), false},
        {QStringLiteral("data"), QJsonObject{{QStringLiteral("error"), code}}}};
    return {{QStringLiteral("success"), false},
        {QStringLiteral("contentItems"), QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("inputText")},
            {QStringLiteral("text"), QString::fromUtf8(QJsonDocument(body).toJson(QJsonDocument::Compact))}}}}};
}

inline QByteArray idKey(const QJsonValue& id)
{ return QJsonDocument(QJsonArray{id}).toJson(QJsonDocument::Compact); }

inline bool stringId(const QString& id)
{ return !id.isEmpty() && id.size() <= 512; }

inline bool terminal(application::assistant::CodexTurnStatus status)
{ return status != application::assistant::CodexTurnStatus::InProgress; }

inline QString behaviorEvidenceKey(const application::assistant::CodexCompatibilityReport& report)
{ return CodexBehaviorVerifier::evidenceIdentity(report); }

} // namespace devhub::infrastructure::codex::codex_client_detail
