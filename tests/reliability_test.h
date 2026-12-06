#pragma once

#include "../src/application/notes/NoteFolderExporter.h"
#include "../src/application/ports/PortMonitorService.h"
#include "../src/application/security/PasswordTaskService.h"
#include "../src/application/tasks/TaskScheduler.h"
#include "../src/infrastructure/database/InternalDatabaseManager.h"
#include "../src/infrastructure/filesystem/LocalProfileResetter.h"
#include "../src/infrastructure/logs/FileLogReader.h"
#include "../src/presentation/notes/NotesPage.h"
#include "../src/shared/identifiers/IdGenerator.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QPlainTextEdit>
#include <QSemaphore>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QTreeWidget>
#include <QtTest>
#include <atomic>
#include <chrono>
#include <thread>

using namespace devhub;
using namespace application::notes;
using infrastructure::database::InternalDatabaseManager;
using infrastructure::filesystem::LocalProfileResetter;
using shared::common::Result;

namespace
{
domain::errors::AppError ioError()
{
    return domain::errors::AppError::failure(domain::errors::ErrorCode::IoFailure,
                                             domain::errors::ErrorCategory::FileSystem,
                                             QStringLiteral("Injected write failure"), {}, {});
}

NoteNode node(QString id, QString title, QString parent = {},
              NoteNodeKind kind = NoteNodeKind::Note)
{
    NoteNode result;
    result.id = std::move(id);
    result.title = std::move(title);
    result.parentId = std::move(parent);
    result.kind = kind;
    result.workspaceId = QStringLiteral("workspace");
    return result;
}

class NotesRepository final : public INotesRepository
{
  public:
    QVector<NoteNode> nodes{node(QStringLiteral("note"), QStringLiteral("Note"))};
    QHash<QString, QString> contents{{QStringLiteral("note"), QStringLiteral("Original")}};
    bool failSave = false;
    Result<QVector<NoteNode>> list(const QString &, bool) override
    {
        return Result<QVector<NoteNode>>::success(nodes);
    }
    Result<NoteNode> create(const QString &, QString, QString, NoteNodeKind) override
    {
        return Result<NoteNode>::failure(ioError());
    }
    Result<void> rename(const QString &, const QString &, QString) override
    {
        return Result<void>::success();
    }
    Result<void> move(const QString &, const QString &, QString) override
    {
        return Result<void>::success();
    }
    Result<void> setPinned(const QString &, const QString &, bool) override
    {
        return Result<void>::success();
    }
    Result<void> setTags(const QString &, const QString &, QStringList) override
    {
        return Result<void>::success();
    }
    Result<QString> readContent(const QString &, const QString &id) override
    {
        return Result<QString>::success(contents.value(id));
    }
    Result<QString> readContentBounded(const QString& workspace, const QString& id, qint64 maximumBytes) override
    {
        auto value = readContent(workspace, id);
        if (!value) return value;
        if (value.value().toUtf8().size() > maximumBytes) return Result<QString>::failure({});
        return value;
    }
    Result<QString> saveContent(const QString &, const QString &id, const QString &text,
                                const QString &) override
    {
        if (failSave)
            return Result<QString>::failure(ioError());
        contents[id] = text;
        return Result<QString>::success(QString::fromLatin1(
            QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256).toHex()));
    }
    QString contentPath(const QString &, const QString &) const override
    {
        return {};
    }
    Result<void> setTrashed(const QString &, const QString &, bool) override
    {
        return Result<void>::success();
    }
    Result<void> permanentlyRemove(const QString &, const QString &) override
    {
        return Result<void>::success();
    }
};

[[maybe_unused]] bool writeFile(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
           file.write(bytes) == bytes.size();
}
[[maybe_unused]] QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}
[[maybe_unused]] bool movePath(const QString &from, const QString &to)
{
    return QFileInfo(from).isDir() ? QDir().rename(from, to) : QFile::rename(from, to);
}
} // namespace

class ReliabilityTest final : public QObject
{
    Q_OBJECT
  private slots:
    void logIdentityFailuresRetryOnPollAndRecoverAcrossRotation();

    void logReaderTailsThenFollowsTruncationAndReappearance();

    void workspaceRemovalCancelsLateTasksAndBlocksNewWork();

    void failedSaveAndRecoveryKeepWorkspaceAndEditor_data();
    void failedSaveAndRecoveryKeepWorkspaceAndEditor();

    void recoveryPreservesEditsAcrossWorkspaceTransition();

    void successfulRetryRemovesRecovery();

    void exportCollisions_data();
    void exportCollisions();

    void exportCreatesTreeAndRefusesExistingDestination();

    void preservationFailureRollback_data();
    void preservationFailureRollback();

    void failedNewSchemaRollback_data();
    void failedNewSchemaRollback();

    void portMonitorDestructionWaitsForProvider();

    void shutdownWaitsForPasswordWorkerAndDropsCallback_data();
    void shutdownWaitsForPasswordWorkerAndDropsCallback();
};
