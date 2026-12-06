#pragma once

#include "application/assistant/AssistantToolRuntime.h"
#include "application/assistant/AssistantController.h"
#include "application/git/GitExecutableLocator.h"
#include "application/git/GitService.h"
#include "support/AssistantHarness.h"
#include "support/SyntheticSomethingProfile.h"
#include "application/services/ServiceCoordinator.h"
#include "application/workspaces/IWorkspaceRepository.h"
#include "application/workspaces/WorkspaceValidation.h"
#include "shared/identifiers/IdGenerator.h"
#include "shared/time/ApplicationClock.h"

#include <QFile>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QStandardPaths>
#include <QSignalSpy>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QTest>
#include <QCryptographicHash>

using namespace devhub;
using namespace devhub::application;
using namespace devhub::application::assistant;

namespace {
domain::errors::AppError failure()
{
    return domain::errors::AppError::failure(domain::errors::ErrorCode::InvalidArgument,
        domain::errors::ErrorCategory::Internal, QStringLiteral("Not used in this test."), {}, QStringLiteral("test"));
}

class FakeToolClient final : public ICodexClient
{
public:
    using ICodexClient::ICodexClient;
    shared::common::Result<void> launch(const CodexLaunchSpec& spec) override
    { generation = spec.processGeneration; return shared::common::Result<void>::success(); }
    void stop() override {}
    shared::common::Result<qint64> readAccount(bool = false) override { return shared::common::Result<qint64>::failure(failure()); }
    shared::common::Result<qint64> startLogin(CodexLoginMode) override { return shared::common::Result<qint64>::failure(failure()); }
    shared::common::Result<qint64> cancelLogin() override { return shared::common::Result<qint64>::failure(failure()); }
    shared::common::Result<qint64> listModels(const QString& = {}) override { return shared::common::Result<qint64>::failure(failure()); }
    shared::common::Result<qint64> startThread(const QString&) override { return shared::common::Result<qint64>::failure(failure()); }
    shared::common::Result<qint64> resumeThread(const CodexThreadBinding&) override { return shared::common::Result<qint64>::failure(failure()); }
    shared::common::Result<qint64> readThread(const CodexThreadBinding&) override { return shared::common::Result<qint64>::failure(failure()); }
    shared::common::Result<qint64> startTurn(const QString&) override { return shared::common::Result<qint64>::failure(failure()); }
    shared::common::Result<qint64> interruptTurn() override { return shared::common::Result<qint64>::failure(failure()); }
    bool isInitialized() const override { return initialized; }
    bool profileVerified() const override { return verified; }
    bool canStartConversation() const override { return true; }
    bool canSend() const override { return true; }
    CodexAccount account() const override { return accountValue; }
    CodexThreadBinding threadBinding() const override { return binding; }
    QString activeTurnId() const override { return turnId; }
    quint64 processGeneration() const override { return generation; }
    bool configureDynamicTools(QJsonArray value) override { specifications = std::move(value); return true; }
    bool resolveDynamicToolCall(const QJsonValue& id, const QJsonObject& response) override
    { replies.append({id, response}); return true; }
    void call(QJsonValue id, const QString& tool, QJsonObject arguments = {})
    {
        emit dynamicToolCallReceived(id, {{QStringLiteral("threadId"), binding.threadId},
            {QStringLiteral("turnId"), turnId}, {QStringLiteral("callId"), QString::fromLatin1(id.toVariant().toString().toUtf8().toHex())},
            {QStringLiteral("tool"), tool}, {QStringLiteral("arguments"), arguments}}, generation);
    }
    bool initialized = true;
    bool verified = true;
    quint64 generation = 0;
    CodexAccount accountValue = [] {
        CodexAccount value; value.mode = CodexAccountMode::ChatGpt; value.requiresOpenaiAuth = true;
        value.identityFingerprint = QStringLiteral("account-fingerprint"); return value;
    }();
    CodexThreadBinding binding{QStringLiteral("thread-1"), QStringLiteral("account-fingerprint"), QStringLiteral("home"), {}, QStringLiteral("scratch"), QStringLiteral("profile")};
    QString turnId = QStringLiteral("turn-1");
    QJsonArray specifications;
    QList<QPair<QJsonValue, QJsonObject>> replies;
};

class WorkspaceRepo final : public workspaces::IWorkspaceRepository
{
public:
    shared::common::Result<QVector<domain::workspace::Workspace>> listForAccount(const domain::account::AccountId&) override
    { ++listCalls; return shared::common::Result<QVector<domain::workspace::Workspace>>::success(rows); }
    shared::common::Result<QVector<domain::workspace::Workspace>> listArchivedForAccount(const domain::account::AccountId&) override
    { return shared::common::Result<QVector<domain::workspace::Workspace>>::success({}); }
    shared::common::Result<domain::workspace::Workspace> add(const domain::workspace::Workspace&) override { return shared::common::Result<domain::workspace::Workspace>::failure(failure()); }
    shared::common::Result<void> rename(const domain::workspace::WorkspaceId&, const domain::account::AccountId&, const QString&) override { return shared::common::Result<void>::failure(failure()); }
    shared::common::Result<void> setFavorite(const domain::workspace::WorkspaceId&, const domain::account::AccountId&, bool) override { return shared::common::Result<void>::failure(failure()); }
    shared::common::Result<void> updateLocation(const domain::workspace::WorkspaceId&, const domain::account::AccountId&, const domain::workspace::WorkspacePath&) override { return shared::common::Result<void>::failure(failure()); }
    shared::common::Result<void> archive(const domain::workspace::WorkspaceId&, const domain::account::AccountId&) override { return shared::common::Result<void>::failure(failure()); }
    shared::common::Result<void> restore(const domain::workspace::WorkspaceId&, const domain::account::AccountId&) override { return shared::common::Result<void>::failure(failure()); }
    shared::common::Result<void> recordOpened(const domain::workspace::WorkspaceId&, const domain::account::AccountId&, const QDateTime&) override { ++opened; return shared::common::Result<void>::success(); }
    shared::common::Result<void> setRecentOrder(const domain::account::AccountId&, const QVector<domain::workspace::WorkspaceId>&) override { return shared::common::Result<void>::success(); }
    QVector<domain::workspace::Workspace> rows;
    int listCalls = 0;
    int opened = 0;
};

class ServiceRepo final : public services::IServiceDefinitionRepository
{
public:
    shared::common::Result<QVector<domain::services::ServiceDefinition>> list(const QString& id) override
    { ++listCalls; lastWorkspace = id; return shared::common::Result<QVector<domain::services::ServiceDefinition>>::success(rows); }
    shared::common::Result<void> save(const domain::services::ServiceDefinition&) override { ++saves; return shared::common::Result<void>::success(); }
    shared::common::Result<void> remove(const QString&, const QString&) override { return shared::common::Result<void>::success(); }
    QVector<domain::services::ServiceDefinition> rows;
    int listCalls = 0;
    QString lastWorkspace;
    int saves = 0;
};

class ControlledProcess final : public services::IManagedProcess {
public:
    using services::IManagedProcess::IManagedProcess;
    int starts = 0, stops = 0; qint64 pid = 0;
    void start() override { ++starts; }
    void stop(int) override { ++stops; }
    qint64 processId() const override { return pid; }
    void running(qint64 value = 123) { pid = value; emit started(); }
    void exited(int code = 0) { pid = 0; emit finished(code, 0); }
    void failed() { emit processError(QStringLiteral("PRIVATE_PROCESS_ERROR")); }
};
class ProcessLauncher final : public services::IProcessLauncher
{
public:
    services::IManagedProcess* launch(const domain::services::ServiceDefinition&, QObject* owner) override {
        auto* process = new ControlledProcess(owner); processes.append(process); ++launches; return process;
    }
    QList<QPointer<ControlledProcess>> processes; int launches = 0;
};

class NotesRepo final : public notes::INotesRepository
{
public:
    shared::common::Result<QVector<notes::NoteNode>> list(const QString&, bool) override
    { ++listCalls; return shared::common::Result<QVector<notes::NoteNode>>::success(nodes); }
    shared::common::Result<notes::NoteNode> create(const QString&, QString, QString, notes::NoteNodeKind) override { return shared::common::Result<notes::NoteNode>::failure(failure()); }
    shared::common::Result<void> rename(const QString&, const QString&, QString) override { return shared::common::Result<void>::failure(failure()); }
    shared::common::Result<void> move(const QString&, const QString&, QString) override { return shared::common::Result<void>::failure(failure()); }
    shared::common::Result<void> setPinned(const QString&, const QString&, bool) override { return shared::common::Result<void>::failure(failure()); }
    shared::common::Result<void> setTags(const QString&, const QString&, QStringList) override { return shared::common::Result<void>::failure(failure()); }
    shared::common::Result<QString> readContent(const QString&, const QString&) override { return shared::common::Result<QString>::success(content); }
    shared::common::Result<QString> readContentBounded(const QString& workspace, const QString& id, qint64 cap) override
    { ++boundedReads; lastWorkspace = workspace; lastId = id; lastCap = cap; return shared::common::Result<QString>::success(content.left(static_cast<qsizetype>(cap))); }
    shared::common::Result<QString> saveContent(const QString&, const QString& id, const QString& text, const QString& hash) override {
        ++saves;
        if (hash != QString::fromLatin1(QCryptographicHash::hash(content.toUtf8(), QCryptographicHash::Sha256).toHex())) return shared::common::Result<QString>::failure(failure());
        content = text; const auto next = QString::fromLatin1(QCryptographicHash::hash(content.toUtf8(), QCryptographicHash::Sha256).toHex());
        for (auto& node : nodes) if (node.id == id) node.contentHash = next;
        return shared::common::Result<QString>::success(next);
    }
    QString contentPath(const QString&, const QString&) const override { return notePath; }
    shared::common::Result<void> setTrashed(const QString&, const QString&, bool) override { return shared::common::Result<void>::failure(failure()); }
    shared::common::Result<void> permanentlyRemove(const QString&, const QString&) override { return shared::common::Result<void>::failure(failure()); }
    QVector<notes::NoteNode> nodes;
    QString content = QStringLiteral("private note body");
    QString notePath;
    QString lastWorkspace, lastId;
    qint64 lastCap = 0;
    int listCalls = 0, boundedReads = 0;
    int saves = 0;
};

struct MutationFixture {
    devhub::tests::assistant::Harness h;
    domain::account::AccountId account = domain::account::AccountId::fromString("92f343d4-5b1e-41ac-9c83-99f6410e1b3f").value();
    domain::workspace::WorkspaceId workspaceId = domain::workspace::WorkspaceId::fromString("8a0d03aa-6cd0-46b6-941b-2b362053d97f").value();
    domain::workspace::WorkspaceId targetId = domain::workspace::WorkspaceId::fromString("f93e9980-e56d-4e64-b855-5fe97977d0e1").value();
    WorkspaceRepo workspaceRepo; workspaces::WorkspaceValidator validator;
    workspaces::WorkspaceManager manager;
    workspaces::WorkspaceContext context;
    ServiceRepo serviceRepo; ProcessLauncher launcher; services::ServiceCoordinator services;
    NotesRepo notes; tasks::TaskScheduler scheduler;
    AssistantToolRuntime runtime;
    bool dirty = false, transitionAllowed = true; int editRequests = 0, transitionRequests = 0;
    explicit MutationFixture(QString version) : h({}, {}, nullptr, version), manager(workspaceRepo, validator, h.ids, h.clock, account),
        services(serviceRepo, launcher), scheduler(h.ids), runtime(h.client, h.controller, scheduler, manager, context, serviceRepo, services, notes) {
        const auto root = QFileInfo(h.scratch.path()).canonicalFilePath();
        workspaceRepo.rows.append(domain::workspace::Workspace(workspaceId, account, "Current", {root, root}, domain::workspace::WorkspaceStatus::Ready, false, 0, h.clock.utcNow()));
        const auto targetPath = QDir(root).filePath("target"); QDir().mkpath(targetPath);
        workspaceRepo.rows.append(domain::workspace::Workspace(targetId, account, "Target", {targetPath, QFileInfo(targetPath).canonicalFilePath()}, domain::workspace::WorkspaceStatus::Ready, false, 0, h.clock.utcNow()));
        context.activate(workspaceRepo.rows.first());
        h.controller.setPersistenceContext(account.toString(), false);
        h.controller.setContext({workspaceId.toString(), "Current", root});
        QObject::connect(&context, &workspaces::WorkspaceContext::workspaceChanged, &h.controller, [this] {
            const auto& active = context.activeWorkspace();
            h.controller.setContext(active ? AssistantContext{active->id().toString(), active->displayName(), active->path().canonicalPath()} : AssistantContext{});
        });
        notes::NoteNode node; node.id = "note-id"; node.workspaceId = workspaceId.toString(); node.title = "Note";
        node.contentHash = QString::fromLatin1(QCryptographicHash::hash(notes.content.toUtf8(), QCryptographicHash::Sha256).toHex()); notes.nodes.append(node);
        domain::services::ServiceDefinition definition; definition.id = "service-id"; definition.workspaceId = workspaceId.toString();
        definition.name = "Test service"; definition.program = QCoreApplication::applicationFilePath(); definition.workingDirectory = root; serviceRepo.rows.append(definition);
        runtime.setMutationIntegration({[this](const QString& ws, const QString& id) { return !dirty && ws == workspaceId.toString() && id == "note-id"; },
            [this](const QString& ws, const QString& id, const QString& text, const QString& hash) { ++editRequests; return notes.saveContent(ws, id, text, hash); },
            [this](const QString& id, auto revalidate, auto committed) {
                ++transitionRequests;
                if (!transitionAllowed || !revalidate()) return false;
                const auto activated = manager.activate(domain::workspace::WorkspaceId::fromString(id).value());
                if (!activated) return false;
                committed(); context.activate(activated.value()); return true;
            }});
    }
    bool ready() { return h.readyController() && h.sendAndAccept(); }
    QJsonObject arguments(const QString& tool) const {
        if (tool == "devhub_notes_edit") return {{"noteId", "note-id"}, {"expectedHash", notes.nodes.first().contentHash}, {"content", "PROPOSED_PRIVATE_CONTENT"}};
        if (tool == "devhub_project_open") return {{"workspaceId", targetId.toString()}};
        return {{"serviceId", "service-id"}};
    }
    void call(const QString& tool, const QJsonObject& args, QString id = "first", QString callId = "action") {
        h.transport.deliver({{"id", id}, {"method", "item/tool/call"}, {"params", QJsonObject{
            {"threadId", "thread-1"}, {"turnId", "turn-1"}, {"callId", callId}, {"tool", tool}, {"arguments", args}}}});
    }
    QJsonObject response(QString id = "first") const {
        for (const auto& message : h.transport.sent) if (message.value("id") == id && message.contains("result")) {
            auto result = message.value("result").toObject();
            return QJsonDocument::fromJson(result.value("contentItems").toArray().first().toObject().value("text").toString().toUtf8()).object();
        }
        return {};
    }
};

[[maybe_unused]] QJsonObject responseBody(const QList<QPair<QJsonValue, QJsonObject>>& replies, int index = -1)
{
    if (index < 0) index = static_cast<int>(replies.size()) - 1;
    const auto content = replies.at(index).second.value(QStringLiteral("contentItems")).toArray().first().toObject().value(QStringLiteral("text")).toString();
    return QJsonDocument::fromJson(content.toUtf8()).object();
}

// Observe existing GitService command diagnostics; use the production service
// and runner rather than replacing either implementation with a test double.
class GitInvocationObserver final {
public:
    GitInvocationObserver() { current = this; previous = qInstallMessageHandler(message); }
    ~GitInvocationObserver() { qInstallMessageHandler(previous); current = nullptr; }
    std::atomic_int status{0}, branches{0}, history{0};
private:
    static inline GitInvocationObserver* current = nullptr;
    QtMessageHandler previous = nullptr;
    static void message(QtMsgType type, const QMessageLogContext& context, const QString& text) {
        if (current) {
            if (text.startsWith("Git operation=status ")) ++current->status;
            if (text.startsWith("Git operation=branch-list ")) ++current->branches;
            if (text.startsWith("Git operation=history ")) ++current->history;
            if (current->previous) current->previous(type, context, text);
        }
    }
};
}

class AssistantToolRuntimeTest final : public QObject
{
    Q_OBJECT
private slots:
    void revokedTaskLookupsDoNotPublishLateStatus_data();

    void revokedTaskLookupsDoNotPublishLateStatus();

    void failedTaskSchedulingNeverReportsRetrieved_data();

    void failedTaskSchedulingNeverReportsRetrieved();

    void taskDataDisclosureRevocationRejectsAndDiscardsResults();

    void advertisedInventoryMatchesNativeAlphaEvidence();
    void selectedMutations_data();
    void selectedMutations();

    void assistantGitPushBindsApprovalToPreparedStateAndConsumesItOnce();

    void revalidateMutations_data();
    void revalidateMutations();
    void allReadHandlersExecuteExistingCapabilitiesOnce_data();

    void allReadHandlersExecuteExistingCapabilitiesOnce();

    void integratedReadLifecycle_data();

    void integratedReadLifecycle();

    void ownerHandlersReuseRepositoriesAndStripSecrets();

    void explicitFileDisclosureUsesSharedBoundedService();

    void gitStatusUsesExistingServiceAndRejectsParentRepositoryExpansion();
};
