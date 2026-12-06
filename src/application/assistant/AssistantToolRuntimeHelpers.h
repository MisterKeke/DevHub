#pragma once

#include "AssistantToolRuntime.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>

#include <cmath>
#include <utility>

namespace devhub::application::assistant::runtime_detail {

using shared::common::Result;

inline QJsonObject objectSchema(QJsonObject properties = {}, QStringList required = {})
{
    QJsonArray requiredValues;
    for (const auto& key : required) requiredValues.append(key);
    return {{QStringLiteral("type"), QStringLiteral("object")},
        {QStringLiteral("properties"), std::move(properties)},
        {QStringLiteral("required"), requiredValues},
        {QStringLiteral("additionalProperties"), false}};
}

inline QJsonObject stringSchema(int maximumLength = 256)
{
    return {{QStringLiteral("type"), QStringLiteral("string")},
        {QStringLiteral("minLength"), 1}, {QStringLiteral("maxLength"), maximumLength}};
}

inline QJsonObject integerSchema(int minimum, int maximum)
{
    return {{QStringLiteral("type"), QStringLiteral("integer")},
        {QStringLiteral("minimum"), minimum}, {QStringLiteral("maximum"), maximum}};
}

inline ToolDefinition definition(QString wireName, QString description, QJsonObject properties,
    QStringList required = {}, bool workspace = true, qsizetype outputLimit = 48 * 1024)
{
    ToolDefinition result;
    result.name = wireName;
    result.description = std::move(description);
    result.allowedArguments = properties.keys();
    result.requiredArguments = std::move(required);
    result.requiresWorkspace = workspace;
    result.maximumOutputBytes = outputLimit;
    result.validateArguments = [properties = std::move(properties)](const QJsonObject& input, QJsonObject* normalized) {
        for (auto it = input.begin(); it != input.end(); ++it) {
            const auto schema = properties.value(it.key()).toObject();
            const auto type = schema.value(QStringLiteral("type")).toString();
            if ((type == QStringLiteral("string") && !it.value().isString())
                || (type == QStringLiteral("boolean") && !it.value().isBool())
                || (type == QStringLiteral("integer") && (!it.value().isDouble()
                    || std::floor(it.value().toDouble()) != it.value().toDouble()))) return false;
            if (type == QStringLiteral("array")) {
                if (!it.value().isArray()) return false;
                const QJsonArray array = it.value().toArray();
                if (array.size() < schema.value(QStringLiteral("minItems")).toInt()
                    || array.size() > schema.value(QStringLiteral("maxItems")).toInt()) return false;
                const QJsonObject itemSchema = schema.value(QStringLiteral("items")).toObject();
                if (itemSchema.value(QStringLiteral("type")).toString() == QStringLiteral("string")) {
                    for (const auto& item : array) {
                        if (!item.isString() || item.toString().size() < itemSchema.value(QStringLiteral("minLength")).toInt()
                            || item.toString().size() > itemSchema.value(QStringLiteral("maxLength")).toInt()) return false;
                    }
                }
            }
            if (type == QStringLiteral("string")) {
                const auto value = it.value().toString();
                if (value.size() < schema.value(QStringLiteral("minLength")).toInt()
                    || value.size() > schema.value(QStringLiteral("maxLength")).toInt()) return false;
                const QJsonArray allowed = schema.value(QStringLiteral("enum")).toArray();
                if (!allowed.isEmpty() && !allowed.contains(value)) return false;
            }
            if (type == QStringLiteral("integer") && (!std::isfinite(it.value().toDouble())
                || it.value().toDouble() < schema.value(QStringLiteral("minimum")).toDouble()
                || it.value().toDouble() > schema.value(QStringLiteral("maximum")).toDouble())) return false;
        }
        *normalized = input;
        return true;
    };
    return result;
}

inline ToolDefinition definitionFromSchema(QString wireName, QString description,
    const QJsonObject& schema, qsizetype outputLimit = 48 * 1024)
{
    QStringList required;
    for (const auto& key : schema.value(QStringLiteral("required")).toArray())
        required.append(key.toString());
    return definition(std::move(wireName), std::move(description),
        schema.value(QStringLiteral("properties")).toObject(), std::move(required), true, outputLimit);
}

inline ToolResult failed(QString code)
{
    ToolResult result;
    result.errorCode = std::move(code);
    result.data.insert(QStringLiteral("error"), result.errorCode);
    return result;
}

inline QString lifeName(services::ServiceLifecycleState state)
{
    switch (state) {
    case services::ServiceLifecycleState::Stopped: return QStringLiteral("stopped");
    case services::ServiceLifecycleState::Starting: return QStringLiteral("starting");
    case services::ServiceLifecycleState::Running: return QStringLiteral("running");
    case services::ServiceLifecycleState::Stopping: return QStringLiteral("stopping");
    case services::ServiceLifecycleState::Failed: return QStringLiteral("failed");
    }
    return QStringLiteral("unknown");
}

inline QString healthName(services::ServiceHealthState state)
{
    switch (state) {
    case services::ServiceHealthState::Unknown: return QStringLiteral("unknown");
    case services::ServiceHealthState::Checking: return QStringLiteral("checking");
    case services::ServiceHealthState::Healthy: return QStringLiteral("healthy");
    case services::ServiceHealthState::Unhealthy: return QStringLiteral("unhealthy");
    }
    return QStringLiteral("unknown");
}

inline QString workspaceStatusName(domain::workspace::WorkspaceStatus status)
{
    switch (status) {
    case domain::workspace::WorkspaceStatus::Ready: return QStringLiteral("ready");
    case domain::workspace::WorkspaceStatus::Missing: return QStringLiteral("missing");
    case domain::workspace::WorkspaceStatus::Inaccessible: return QStringLiteral("inaccessible");
    }
    return QStringLiteral("unknown");
}

inline bool exactRepositoryRoot(const QString& selectedRoot, const QString& repositoryRoot)
{
    const QString selected = QDir::cleanPath(QFileInfo(selectedRoot).canonicalFilePath());
    const QString actual = QDir::cleanPath(QFileInfo(repositoryRoot).canonicalFilePath());
    return !selected.isEmpty() && !actual.isEmpty()
        && QString::compare(QDir::toNativeSeparators(selected), QDir::toNativeSeparators(actual), Qt::CaseInsensitive) == 0;
}

inline QByteArray serviceIdentity(const domain::services::ServiceDefinition& definition)
{
    QJsonArray ports;
    for (auto port : definition.expectedPorts) ports.append(port);
    return QJsonDocument(QJsonArray{definition.id, definition.workspaceId, definition.name, definition.program,
        QJsonArray::fromStringList(definition.arguments), definition.workingDirectory, definition.shellMode,
        QJsonArray::fromStringList(definition.environmentNames), ports,
        static_cast<int>(definition.restartPolicy), definition.stopTimeoutMs})
        .toJson(QJsonDocument::Compact);
}

inline QString runtimeIdentity(const QVector<services::ServiceRuntimeState>& states, const QString& id)
{
    for (const auto& state : states) {
        if (state.definition.id == id)
            return QString::fromLatin1(QCryptographicHash::hash(serviceIdentity(state.definition), QCryptographicHash::Sha256).toHex())
                + QStringLiteral("|%1|%2|%3").arg(state.generation).arg(state.processId).arg(static_cast<int>(state.lifecycle));
    }
    return QStringLiteral("never-started");
}

inline QString gitPushOutcome(git::GitPushOutcome outcome)
{
    switch (outcome) {
    case git::GitPushOutcome::Published: return QStringLiteral("published");
    case git::GitPushOutcome::AlreadyUpToDate: return QStringLiteral("alreadyUpToDate");
    case git::GitPushOutcome::AuthenticationRequired: return QStringLiteral("authenticationRequired");
    case git::GitPushOutcome::NonFastForward: return QStringLiteral("nonFastForward");
    case git::GitPushOutcome::HookRejected: return QStringLiteral("hookRejected");
    case git::GitPushOutcome::RemoteRejected: return QStringLiteral("remoteRejected");
    case git::GitPushOutcome::TimedOut: return QStringLiteral("timedOut");
    case git::GitPushOutcome::Cancelled: return QStringLiteral("cancelled");
    case git::GitPushOutcome::PartialTrackingFailure: return QStringLiteral("partialTrackingFailure");
    case git::GitPushOutcome::Uncertain: return QStringLiteral("uncertain");
    case git::GitPushOutcome::Failed: return QStringLiteral("failed");
    case git::GitPushOutcome::PreviewChanged: return QStringLiteral("previewChanged");
    }
    return QStringLiteral("failed");
}

inline ToolResult gitPushToolResult(const git::GitPushResult& push)
{
    ToolResult result;
    result.success = push.outcome == git::GitPushOutcome::Published
        || push.outcome == git::GitPushOutcome::AlreadyUpToDate;
    result.errorCode = result.success ? QString{} : gitPushOutcome(push.outcome);
    result.data = {{QStringLiteral("outcome"), gitPushOutcome(push.outcome)},
        {QStringLiteral("remotePublished"), push.remotePublished},
        {QStringLiteral("trackingConfigured"), push.trackingConfigured},
        {QStringLiteral("completionUncertain"), push.completionUncertain},
        {QStringLiteral("fetchAttempted"), push.fetchAttempted},
        {QStringLiteral("fetchSucceeded"), push.fetchSucceeded},
        {QStringLiteral("fetchUrlDiffersFromPushUrl"), push.fetchUrlDiffersFromPushUrl},
        {QStringLiteral("fetchMessage"), push.fetchMessage},
        {QStringLiteral("retryAutomatically"), false},
        {QStringLiteral("sourceCommit"), push.approvedSourceCommit},
        {QStringLiteral("remote"), push.remote},
        {QStringLiteral("targetBranch"), push.targetBranch},
        {QStringLiteral("message"), push.message}};
    if (!push.diagnostic.isEmpty()) result.data.insert(QStringLiteral("diagnostic"), push.diagnostic);
    if (!push.fetchDiagnostic.isEmpty()) result.data.insert(QStringLiteral("fetchDiagnostic"), push.fetchDiagnostic);
    return result;
}

} // namespace devhub::application::assistant::runtime_detail
