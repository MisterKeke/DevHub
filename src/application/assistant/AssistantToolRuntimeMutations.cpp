#include "AssistantToolRuntime.h"

#include "AssistantController.h"
#include "ICodexClient.h"
#include "SomethingTasksResponse.h"
#include "../git/GitCommandRunner.h"
#include "../git/GitExecutableLocator.h"
#include "../git/GitRepositoryLocator.h"
#include "../files/WorkspaceFilePolicy.h"
#include "../notes/NoteSearchService.h"
#include "../../shared/security/RedactionService.h"
#include "../../infrastructure/assistant/SomethingTasksReader.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QPointer>
#include <QRegularExpression>
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <atomic>
#include <mutex>
#include <utility>

#include "AssistantToolRuntimeHelpers.h"

namespace devhub::application::assistant {
using namespace runtime_detail;

void AssistantToolRuntime::registerMutationHandlers() {
    for (const auto& value : experimentalToolSpecifications()) {
        const auto spec = value.toObject(); const auto name = spec.value("name").toString();
        if (name != "devhub_notes_edit" && name != "devhub_project_open"
            && name != "devhub_git_push" && !name.startsWith("devhub_services_")) continue;
        if (name == "devhub_services_list") continue;
        auto def = definitionFromSchema(name, spec.value("description").toString(),
                                        spec.value("inputSchema").toObject());
        def.effect = ToolEffect::ApprovedMutation; def.affinity = ToolAffinity::OwnerThread;
        const bool registered = m_registry.registerTool(std::move(def), [this, name](const ToolCall& call, const ToolCancellation& cancellation, auto done) {
            if (!scopeStillCurrent(call)) { done(failed("scope_denied")); return; }
            const QString workspaceName = m_controller.conversation().context.name;
            if (name == "devhub_git_push") {
                expirePreparedGitPushes();
                const QString operationId = call.arguments.value(QStringLiteral("preparedOperationId")).toString();
                const auto prepared = m_preparedGitPushes.constFind(operationId);
                if (prepared == m_preparedGitPushes.cend()) { done(failed(QStringLiteral("prepared_operation_expired_or_consumed"))); return; }
                const PreparedGitPush operation = prepared.value();
                const bool sameScope = operation.accountId == call.scope.accountId()
                    && operation.scopeId == call.scope.scopeId()
                    && operation.workspaceId == call.scope.workspaceId()
                    && operation.workspaceRoot == call.scope.workspaceRoot()
                    && operation.accessGeneration == call.scope.accessGeneration()
                    && operation.processGeneration == call.scope.processGeneration();
                if (!sameScope || operation.expiresAtMonotonicMs <= m_registry.monotonicMilliseconds()
                    || !workspaceStillRegistered(operation.workspaceId, operation.workspaceRoot)) {
                    m_preparedGitPushes.remove(operationId);
                    done(failed(QStringLiteral("prepared_operation_scope_changed"))); return;
                }
                // Consume before prompting. A denied, expired, or uncertain approval
                // always requires a new preview and cannot accidentally retry.
                m_preparedGitPushes.remove(operationId);
                const auto& preview = operation.preview;
                QStringList approvalLines{
                    tr("Repository: %1").arg(preview.repositoryRoot),
                    tr("Local branch: %1").arg(preview.localBranch),
                    tr("Approved commit: %1").arg(preview.sourceCommit),
                    tr("Destination: %1 (%2)").arg(preview.remote, preview.effectivePushUrl),
                    tr("Target branch: %1").arg(preview.targetBranch),
                    tr("Tracking: %1").arg(preview.trackingDescription),
                    tr("After a successful push, fetch %1 (%2) to refresh remote-tracking information.")
                        .arg(preview.remote, preview.effectiveFetchUrl),
                    preview.hasCachedRemoteTracking
                        ? tr("Remote state is cached remote-tracking data; it was not refreshed.")
                        : tr("Remote state was not queried; outgoing count is unavailable."),
                    tr("Uncommitted files are not included.")};
                if (preview.fetchUrlDiffersFromPushUrl)
                    approvalLines.append(tr("The fetch and push URLs differ; fetched tracking data may not reflect the published branch."));
                if (preview.outgoingCountAvailable)
                    approvalLines.append(tr("Outgoing commits: %1").arg(preview.outgoingCommitCount));
                for (const auto& commit : preview.outgoingCommits)
                    approvalLines.append(QStringLiteral("%1  %2").arg(commit.abbreviatedObjectId, commit.subject));
                const QString approvalText = approvalLines.join(QLatin1Char('\n'));
                m_approvals.request(call, cancellation, workspaceName,
                    tr("Publish exactly the approved commit to the displayed remote branch. This will not stage, commit, pull, merge, or rebase."),
                    approvalText,
                    [this, call, cancellation, operation, done](bool allow) {
                        if (!allow) { done(failed(QStringLiteral("approval_denied"))); return; }
                        if (cancellation.isCancellationRequested() || !scopeStillCurrent(call)
                            || operation.expiresAtMonotonicMs <= m_registry.monotonicMilliseconds()
                            || !workspaceStillRegistered(operation.workspaceId, operation.workspaceRoot)) {
                            done(failed(QStringLiteral("push_scope_or_preview_expired"))); return;
                        }
                        git::GitExecutableLocator executableLocator;
                        const auto executable = executableLocator.locate();
                        if (!executable) {
                            auto result = failed(QStringLiteral("git_unavailable"));
                            result.data.insert(QStringLiteral("detail"), executable.error().userMessage);
                            done(std::move(result)); return;
                        }
                        tasks::TaskRequest request;
                        request.moduleKey = AssistantToolRegistry::schedulerModuleKey(call);
                        const QUuid workspaceId = QUuid::fromString(call.scope.workspaceId());
                        if (!workspaceId.isNull()) request.workspaceId = workspaceId;
                        request.generation = 1;
                        auto* poll = new QTimer(this); poll->setInterval(20);
                        auto taskHandle = std::make_shared<std::optional<tasks::TaskHandle>>();
                        auto completedPush = std::make_shared<std::optional<git::GitPushResult>>();
                        auto completedPushMutex = std::make_shared<std::mutex>();
                        connect(poll, &QTimer::timeout, this, [cancellation, taskHandle] {
                            if (cancellation.isCancellationRequested() && *taskHandle) (*taskHandle)->cancel();
                        });
                        QPointer<QTimer> pollGuard(poll);
                        QPointer<AssistantToolRuntime> self(this);
                        const QString gitPath = executable.value().path;
                        *taskHandle = m_scheduler.submit<git::GitPushResult>(request,
                            [gitPath, operation, cancellation, completedPush, completedPushMutex](const tasks::TaskContext& context) {
                                if (cancellation.isCancellationRequested()) return Result<git::GitPushResult>::failure(
                                    domain::errors::AppError::failure(domain::errors::ErrorCode::OperationCancelled,
                                        domain::errors::ErrorCategory::Internal, QStringLiteral("Push was cancelled before execution."),
                                        {}, QStringLiteral("assistant Git push")));
                                git::GitService service{git::GitCommandRunner(gitPath)};
                                auto result = service.executePush(operation.workspaceRoot, operation.preview,
                                    context.cancellationToken, [cancellation] { cancellation.markMutationStarted(); });
                                if (result) {
                                    std::lock_guard<std::mutex> lock(*completedPushMutex);
                                    *completedPush = result.value();
                                }
                                return result;
                            }, [self, pollGuard, cancellation, done, completedPush, completedPushMutex](shared::common::TaskOutcome<git::GitPushResult> outcome) mutable {
                                if (pollGuard) { pollGuard->stop(); pollGuard->deleteLater(); }
                                if (!self) return;
                                if (std::holds_alternative<shared::common::OperationCancelled>(outcome)) {
                                    std::optional<git::GitPushResult> observed;
                                    {
                                        std::lock_guard<std::mutex> lock(*completedPushMutex);
                                        observed = *completedPush;
                                    }
                                    if (observed) { done(gitPushToolResult(*observed)); return; }
                                    auto result = failed(QStringLiteral("push_interrupted"));
                                    const bool mutationStarted = cancellation.mutationStarted->load();
                                    result.data.insert(QStringLiteral("outcome"), mutationStarted
                                        ? QStringLiteral("uncertain") : QStringLiteral("cancelled"));
                                    result.data.insert(QStringLiteral("completionUncertain"), mutationStarted);
                                    result.data.insert(QStringLiteral("retryAutomatically"), false);
                                    result.data.insert(QStringLiteral("message"), mutationStarted
                                        ? QStringLiteral("The push was interrupted. The remote may have accepted it; inspect the approved destination and create a new preview before retrying.")
                                        : QStringLiteral("Push was cancelled before Git started contacting the remote."));
                                    done(std::move(result)); return;
                                }
                                auto value = std::get<Result<git::GitPushResult>>(std::move(outcome));
                                if (!value) {
                                    auto result = failed(QStringLiteral("push_failed"));
                                    result.data.insert(QStringLiteral("detail"), value.error().userMessage);
                                    result.data.insert(QStringLiteral("completionUncertain"), cancellation.mutationStarted->load());
                                    if (cancellation.mutationStarted->load()) {
                                        result.data.insert(QStringLiteral("outcome"), QStringLiteral("uncertain"));
                                        result.data.insert(QStringLiteral("retryAutomatically"), false);
                                    }
                                    done(std::move(result)); return;
                                }
                                done(gitPushToolResult(value.value()));
                            });
                        if (cancellation.isCancellationRequested()) (*taskHandle)->cancel();
                        poll->start();
                    });
                return;
            }
            if (name == "devhub_notes_edit") {
                const QString id = call.arguments.value("noteId").toString(), hash = call.arguments.value("expectedHash").toString();
                const QString content = call.arguments.value("content").toString();
                static const QRegularExpression sha(QStringLiteral("^[a-f0-9]{64}$"));
                if (!sha.match(hash).hasMatch() || content.toUtf8().size() > 32768) { done(failed("invalid_arguments")); return; }
                auto validNote = [this, call, id, hash] {
                    if (!m_mutations.noteEditable || !m_mutations.editNote || !m_mutations.noteEditable(call.scope.workspaceId(), id)) return false;
                    const auto nodes = m_notes.list(call.scope.workspaceId(), false);
                    if (!nodes) return false;
                    for (const auto& node : nodes.value())
                        if (node.id == id && node.workspaceId == call.scope.workspaceId() && node.kind == notes::NoteNodeKind::Note
                            && !node.trashed && node.contentHash == hash) return true;
                    return false;
                };
                if (!validNote()) { done(failed("note_conflict")); return; }
                m_approvals.request(call, cancellation, workspaceName, tr("Replace note %1; unsaved edits and recovery copies must be resolved first.").arg(id), content,
                    [this, call, cancellation, validNote, id, hash, content, done](bool allow) {
                        if (!allow) { done(failed("approval_denied")); return; }
                        if (cancellation.isCancellationRequested() || !scopeStillCurrent(call) || !validNote()) { done(failed("note_conflict")); return; }
                        cancellation.markMutationStarted();
                        const auto saved = m_mutations.editNote(call.scope.workspaceId(), id, content, hash);
                        if (!saved) { auto result = failed("note_conflict"); result.data.insert("outcome", "uncertain"); result.data.insert("retryAutomatically", false); done(result); return; }
                        ToolResult result; result.success = true; result.data = {{"noteId", id}, {"contentHash", saved.value()}}; done(result);
                    });
                return;
            }
            if (name == "devhub_project_open") {
                const QString id = call.arguments.value("workspaceId").toString();
                if (!m_mutations.openWorkspace) { done(failed("transition_unavailable")); return; }
                const auto rows = m_workspaces.list();
                if (!rows) { done(failed("workspace_unavailable")); return; }
                for (const auto& target : rows.value()) if (target.id().toString() == id && target.accountId() == m_workspaces.accountId()) {
                    const QString root = target.path().canonicalPath();
                    auto revalidate = [this, call, cancellation, id, root] {
                        if (cancellation.isCancellationRequested() || !scopeStillCurrent(call)) return false;
                        const auto rowsNow = m_workspaces.list(); if (!rowsNow) return false;
                        for (const auto& row : rowsNow.value()) if (row.id().toString() == id && row.path().canonicalPath() == root
                            && row.accountId() == m_workspaces.accountId()) {
                            const auto validated = m_workspaces.validator().validate(row.path().enteredPath());
                            return validated && exactRepositoryRoot(root, validated.value().path.canonicalPath());
                        }
                        return false;
                    };
                    m_approvals.request(call, cancellation, workspaceName,
                        tr("Open workspace %1 after checking pending Notes and Database changes. This ends the current workspace chat scope.").arg(target.displayName()), {},
                        [this, cancellation, id, revalidate, done](bool allow) {
                            if (!allow) { done(failed("approval_denied")); return; }
                            if (!revalidate()) { done(failed("scope_changed")); return; }
                            // The shared workflow calls committed after activation succeeds,
                            // before workspaceChanged revokes the old chat scope.
                            auto committed = std::make_shared<bool>(false);
                            const bool opened = m_mutations.openWorkspace(id, revalidate, [committed, cancellation, id, done] {
                                *committed = true; cancellation.markMutationStarted();
                                ToolResult result; result.success = true; result.data = {{"workspaceId", id}, {"opened", true}}; done(result);
                            });
                            if (!opened || !*committed) done(failed("transition_denied"));
                        });
                    return;
                }
                done(failed("workspace_unavailable")); return;
            }
            const QString id = call.arguments.value("serviceId").toString();
            const auto definitions = m_serviceDefinitions.list(call.scope.workspaceId());
            if (!definitions) { done(failed("service_unavailable")); return; }
            for (const auto& d : definitions.value()) if (d.id == id && d.workspaceId == call.scope.workspaceId()) {
                const auto states = m_serviceCoordinator.states();
                for (const auto& state : states) if (state.definition.id == id
                    && (state.lifecycle == services::ServiceLifecycleState::Starting || state.lifecycle == services::ServiceLifecycleState::Stopping
                        || serviceIdentity(state.definition) != serviceIdentity(d))) { done(failed("service_busy_or_changed")); return; }
                const QString identity = runtimeIdentity(states, id), action = name.mid(QStringLiteral("devhub_services_").size());
                m_approvals.request(call, cancellation, workspaceName,
                    tr("%1 service %2 using its saved definition (restart policy: %3). No command or environment changes.")
                        .arg(action, d.name, d.restartPolicy == domain::services::RestartPolicy::Never ? tr("never")
                            : d.restartPolicy == domain::services::RestartPolicy::Always ? tr("always") : tr("on failure")), {},
                    [this, call, cancellation, d, action, identity, done](bool allow) {
                        if (!allow) { done(failed("approval_denied")); return; }
                        if (cancellation.isCancellationRequested() || !scopeStillCurrent(call)
                            || runtimeIdentity(m_serviceCoordinator.states(), d.id) != identity) { done(failed("service_identity_changed")); return; }
                        const auto current = m_serviceDefinitions.list(call.scope.workspaceId());
                        if (current) for (const auto& row : current.value()) if (row.id == d.id && serviceIdentity(row) == serviceIdentity(d)) {
                            executeServiceAction(call, cancellation, action, d, done); return;
                        }
                        done(failed("service_definition_changed"));
                    });
                return;
            }
            done(failed("service_unavailable"));
        });
        if (!registered) qFatal("Assistant mutation registration failed.");
    }
}


} // namespace devhub::application::assistant
