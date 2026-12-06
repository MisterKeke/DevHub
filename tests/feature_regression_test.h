#pragma once

#include "application/services/ServiceCoordinator.h"
#include "application/git/GitService.h"
#include "application/services/ManagedProcess.h"
#include "application/settings/SettingsService.h"
#include "application/support/SupportBundleBuilder.h"
#include "infrastructure/database/NativeSqliteQueryExecutor.h"
#include "infrastructure/database/QtSqlDatabaseSession.h"
#include "infrastructure/database/QtSqlDatabaseWorker.h"
#include "infrastructure/database/QtSqlConnectionFactory.h"
#include "presentation/databases/DatabasePage.h"

#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalSpy>
#include <QProcess>
#include <QStandardPaths>
#include <QSqlQuery>
#include <QTableView>
#include <QTemporaryDir>
#include <QTimer>
#include <QTreeView>
#include <QUrl>
#include <atomic>
#include <chrono>
#include <future>
#include <limits>
#include <QtEndian>
#include <thread>
#include <QtTest/QtTest>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

using namespace devhub;
using namespace application::databases;
using namespace application::services;
template <class T> using Result = shared::common::Result<T>;

namespace
{
class ServiceRepository final : public IServiceDefinitionRepository
{
  public:
    Result<QVector<domain::services::ServiceDefinition>> list(const QString &) override
    {
        return Result<QVector<domain::services::ServiceDefinition>>::success({});
    }
    Result<void> save(const domain::services::ServiceDefinition &) override
    {
        return Result<void>::success();
    }
    Result<void> remove(const QString &, const QString &) override
    {
        return Result<void>::success();
    }
};

class FakeProcess final : public IManagedProcess
{
  public:
    FakeProcess(bool autoStart, QObject *parent) : IManagedProcess(parent), m_autoStart(autoStart)
    {
    }
    void start() override
    {
        if (m_autoStart)
            QTimer::singleShot(0, this, [this] { emit started(); });
    }
    void stop(int) override
    {
        QTimer::singleShot(0, this, [this] { emit finished(0, 0); });
    }
    qint64 processId() const override
    {
        return m_autoStart ? 123 : 0;
    }

  private:
    bool m_autoStart;
};

class FakeLauncher final : public IProcessLauncher
{
  public:
    bool autoStart = true;
    int launches = 0;
    IManagedProcess *launch(const domain::services::ServiceDefinition &, QObject *parent) override
    {
        ++launches;
        auto *process = new FakeProcess(autoStart, parent);
        return process;
    }
};

[[maybe_unused]] domain::services::ServiceDefinition definition(const QString &id, const QString &root)
{
    domain::services::ServiceDefinition value;
    value.id = id;
    value.name = id;
    value.program = QStringLiteral("devhub-regression-missing-executable");
    value.workingDirectory = root;
    return value;
}

class References final : public IDatabaseReferenceRepository
{
  public:
    QString filePath = QStringLiteral("unused.sqlite");
    Result<QVector<DatabaseReference>> list(const QString &workspace) override
    {
        return Result<QVector<DatabaseReference>>::success(
            {{QStringLiteral("db"), workspace, QStringLiteral("Test"),
              filePath}});
    }
    Result<void> add(const DatabaseReference &) override
    {
        return Result<void>::success();
    }
    Result<void> remove(const QString &, const QString &) override
    {
        return Result<void>::success();
    }
};

class FakeSession final : public IDatabaseSession
{
  public:
    using IDatabaseSession::IDatabaseSession;
    int pageRequests = 0;
    bool wasClosed = false;
    void open(QString, DatabaseOpenMode) override
    {
        QTimer::singleShot(0, this,
                           [this] { emit openFinished(true, {}, DatabaseOpenMode::ReadWrite); });
    }
    void requestSchema() override
    {
        emit schemaReady({{DatabaseObjectKind::Table, QStringLiteral("things"), {}, {}}});
    }
    void requestColumns(QString name) override
    {
        QVector<DatabaseColumn> columns(2);
        columns[0].name = QStringLiteral("id");
        columns[0].primaryKeyOrder = 1;
        columns[1].name = QStringLiteral("value");
        columns[1].declaredType = QStringLiteral("TEXT");
        emit columnsReady(name, columns, false);
    }
    void requestPage(QString name, int offset, int size, QString, bool) override
    {
        ++pageRequests;
        QTimer::singleShot(0, this,
                           [this, name, offset, size]
                           {
                               DatabasePageResult page;
                               page.columns = {QStringLiteral("id"), QStringLiteral("value")};
                               page.primaryKeyColumns = {0};
                               page.offset = offset;
                               page.pageSize = size;
                               page.hasMore = true;
                               for (int i = 0; i < size; ++i)
                                   page.rows.append({offset + i, QStringLiteral("original")});
                               emit pageReady(name, page);
                           });
    }
    void requestCountRows(QString) override {}
    void requestQuery(QString, bool) override {}
    void requestBackup(QString) override {}
    void requestCommit(PendingChanges) override {}
    void cancelQuery() override {}
    void close() override
    {
        wasClosed = true;
    }
};

class FakeFactory final : public ISqliteConnectionFactory
{
  public:
    FakeSession *session = nullptr;
    IDatabaseSession *createSession(QObject *parent) override
    {
        session = new FakeSession(parent);
        return session;
    }
};

[[maybe_unused]] QPushButton *button(QWidget &page, const QString &text)
{
    for (auto *value : page.findChildren<QPushButton *>())
        if (value->text() == text)
            return value;
    return nullptr;
}

[[maybe_unused]] void answerDialog(QMessageBox::StandardButton answer)
{
    QTimer::singleShot(0,
                       [answer]
                       {
                           for (auto *widget : QApplication::topLevelWidgets())
                           {
                               if (auto *box = qobject_cast<QMessageBox *>(widget))
                                   box->button(answer)->click();
                           }
                       });
}

class SettingsRepository final : public application::settings::ISettingsRepository
{
  public:
    Result<application::settings::SettingValues> load(application::settings::SettingScope,
                                                      const QString &) override
    {
        return Result<application::settings::SettingValues>::success({});
    }
    Result<void> save(application::settings::SettingScope, const QString &, const QString &,
                      const QVariant &) override
    {
        return Result<void>::success();
    }
};
} // namespace

class FeatureRegressionTest final : public QObject
{
    Q_OBJECT
  private slots:
    void failedLaunchCanRetryAndStop();

    void startAllStartsEveryLongRunningService();

    void stoppingBeforeLaunchFailsDoesNotHang();

    void stopAllCancelsQueuedStarts();

    void stopCancelsScheduledRestart();

    void gitTypedMutationsRejectOptionInputsInDisposableRepository();

    void gitPushPreviewPinsFirstPublicationAndRejectsExpandedOrStalePlans();

    void gitPushUsesApprovedDestinationBeforeCommitRefspec_data();

    void gitPushUsesApprovedDestinationBeforeCommitRefspec();

    void gitPushPorcelainResultsClassifyFailuresAndRedactCredentials();

    void gitPushCancellationAfterRemoteUpdateIsReconciled();

    void gitPushSerializesAgainstOtherRepositoryMutations();

    void windowsManagedServiceStopsSpawnedChildren();

    void projectDatabasePageOpensRealSessionRepeatedly();

    void readOnlyBackupRestoresWriteProtectionAfterSuccessAndFailure();

    void nativeParametersPreserveSqliteStorageTypes();

    void pageSizesAndOffsetsAgree();

    void sqlTimeoutCancellationAndReadOnlySafety();

    void sqliteNativeScriptParsingPreservesCommentsTriggersAndPartialResults();

    void gridPreservesLiteralNullEmptyTextAndExplicitSqlNull();

    void numericGridValuesRoundTripWithoutPrecisionLoss();

    void visualCommitsAndSqlQueriesShareFileChanges();

    void staleGridDeletesRefuseChangedMissingAndReplacedRows();

    void closingSessionInterruptsRunningQuery();

    void gridEditEnablesCommitAndCancelledNavigationKeepsChanges();

    void supportBundleHasValidCentralDirectory();
};
