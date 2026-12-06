#pragma once

#include "../src/application/assistant/AssistantToolRegistry.h"
#include "../src/application/assistant/AssistantApprovalCoordinator.h"
#include "../src/application/assistant/AssistantToolHandlers.h"
#include "../src/application/files/WorkspaceFileService.h"
#include "../src/application/notes/NoteSearchService.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QProcess>
#include <QtTest>

using namespace devhub::application::assistant;
using namespace devhub::application::files;

namespace {
template<typename T> devhub::shared::common::Result<T> failureResult()
{
    return devhub::shared::common::Result<T>::failure(devhub::domain::errors::AppError::failure(
        devhub::domain::errors::ErrorCode::IoFailure, devhub::domain::errors::ErrorCategory::FileSystem,
        QStringLiteral("Unavailable"), {}, QStringLiteral("test")));
}
class NotesSpy final : public devhub::application::notes::INotesRepository {
public:
    int boundedReads = 0;
    QString workspace;
    QString id;
    qint64 cap = 0;
    devhub::shared::common::Result<QVector<devhub::application::notes::NoteNode>> list(const QString&, bool) override { return devhub::shared::common::Result<QVector<devhub::application::notes::NoteNode>>::success({}); }
    devhub::shared::common::Result<devhub::application::notes::NoteNode> create(const QString&, QString, QString, devhub::application::notes::NoteNodeKind) override { return failureResult<devhub::application::notes::NoteNode>(); }
    devhub::shared::common::Result<void> rename(const QString&, const QString&, QString) override { return devhub::shared::common::Result<void>::success(); }
    devhub::shared::common::Result<void> move(const QString&, const QString&, QString) override { return devhub::shared::common::Result<void>::success(); }
    devhub::shared::common::Result<void> setPinned(const QString&, const QString&, bool) override { return devhub::shared::common::Result<void>::success(); }
    devhub::shared::common::Result<void> setTags(const QString&, const QString&, QStringList) override { return devhub::shared::common::Result<void>::success(); }
    devhub::shared::common::Result<QString> readContent(const QString&, const QString&) override { return failureResult<QString>(); }
    devhub::shared::common::Result<QString> readContentBounded(const QString& ws, const QString& noteId, qint64 maximum) override {
        ++boundedReads; workspace = ws; id = noteId; cap = maximum;
        return devhub::shared::common::Result<QString>::success(QStringLiteral("authorized text"));
    }
    devhub::shared::common::Result<QString> saveContent(const QString&, const QString&, const QString&, const QString&) override { return failureResult<QString>(); }
    QString contentPath(const QString&, const QString&) const override { return {}; }
    devhub::shared::common::Result<void> setTrashed(const QString&, const QString&, bool) override { return devhub::shared::common::Result<void>::success(); }
    devhub::shared::common::Result<void> permanentlyRemove(const QString&, const QString&) override { return devhub::shared::common::Result<void>::success(); }
};
[[maybe_unused]] bool writeFile(const QString& path, const QByteArray& bytes)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}
[[maybe_unused]] ToolScope authorizedScope(QString scope = QStringLiteral("scope-a"), quint64 access = 4, quint64 process = 7)
{
    return ToolScope(std::move(scope), QStringLiteral("account-internal"), QStringLiteral("workspace-a"),
                     QStringLiteral("C:/private/workspace"), access, process, true);
}
}

class AssistantToolsTest final : public QObject
{
    Q_OBJECT
private slots:
    void utf8RangesUseByteOffsetsAndNeverSplitCharacters();
    void approvalExpiryToleratesReentrantRevocation();
    void mutationsKeepOutcomesBeyondReadCacheAndNeverReplayCancelledWork();

    void synchronousScopeRevocationPreventsHandlerEntry();
    void registryStrictArgumentsAndReadOnlyAdmission();

    void registryDuplicateExpiryCancellationAndStaleCompletion();

    void identicalCallIdsInDifferentScopesKeepIndependentResults();

    void registryDeduplicatesCompletedCallAndCapsOutput();

    void boundedNoteHandlerUsesRepositoryOwnershipBoundaryOnce();

    void destroyedRegistryDropsLateWorkerCallback();

    void filePolicyRejectsTraversalAdsAndSecrets();

    void filePreviewUtf8BomBinaryLimitAndRanges();

    void filenameSearchBoundsPrunesSecretsAndCancels();

    void workspaceLinksCannotExpandSearchOrReadScope();

    void noteSearchHasSourceCapAndCancellation();
};
