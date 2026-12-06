#include "feature_regression_test.h"

void FeatureRegressionTest::projectDatabasePageOpensRealSessionRepeatedly()
{
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto path = root.filePath(QStringLiteral("project.sqlite"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        auto control = std::make_shared<infrastructure::database::SqliteQueryControl>();
        infrastructure::database::NativeSqliteQueryExecutor setup(control);
        QVERIFY(setup.open(path, DatabaseOpenMode::ReadWrite).isEmpty());
        QVERIFY(setup.run({QStringLiteral("CREATE TABLE things(id INTEGER PRIMARY KEY, value TEXT)"),
                          QStringLiteral("INSERT INTO things VALUES(1,'project row')")}, 0).message.isEmpty());
        setup.close();

        References references;
        references.filePath = path;
        infrastructure::database::QtSqlConnectionFactory factory;
        presentation::databases::DatabasePage page(references, factory);
        page.setWorkspace(QStringLiteral("workspace"), root.path());
        auto* open = button(page, QStringLiteral("Open Read-Only"));
        auto* close = button(page, QStringLiteral("Close"));
        auto* tree = page.findChild<QTreeView*>();
        auto* table = page.findChild<QTableView*>(QStringLiteral("databaseDataTable"));
        QVERIFY(open); QVERIFY(close); QVERIFY(tree); QVERIFY(table);
        QSignalSpy failures(&page, &presentation::databases::DatabasePage::databaseOperationFailed);
        const auto connections = QSqlDatabase::connectionNames();
        for (int attempt = 0; attempt < 3; ++attempt) {
            open->click();
            QTRY_COMPARE(tree->model()->rowCount(), 4);
            const auto tables = tree->model()->index(0, 0);
            QTRY_COMPARE(tree->model()->rowCount(tables), 1);
            tree->clicked(tree->model()->index(0, 0, tables));
            QTRY_COMPARE(table->model()->rowCount(), 1);
            QCOMPARE(table->model()->data(table->model()->index(0, 1)).toString(), QStringLiteral("project row"));
            QVERIFY(!(table->model()->flags(table->model()->index(0, 1)) & Qt::ItemIsEditable));
            // Project sessions must not open a second connection in Qt's separate engine.
            QCOMPARE(QSqlDatabase::connectionNames(), connections);
            close->click();
            QCOMPARE(table->model()->rowCount(), 0);
        }
        QCOMPARE(failures.count(), 0);
    }

void FeatureRegressionTest::readOnlyBackupRestoresWriteProtectionAfterSuccessAndFailure()
{
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const auto path = root.filePath(QStringLiteral("project.sqlite"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        auto control = std::make_shared<infrastructure::database::SqliteQueryControl>();
        infrastructure::database::NativeSqliteQueryExecutor setup(control);
        QVERIFY(setup.open(path, DatabaseOpenMode::ReadWrite).isEmpty());
        QVERIFY(setup.run({QStringLiteral("CREATE TABLE things(id INTEGER PRIMARY KEY)"),
                          QStringLiteral("INSERT INTO things VALUES(1)")}, 0).message.isEmpty());
        setup.close();
        infrastructure::database::QtSqlDatabaseWorker worker(QStringLiteral("read-only-backup"));
        QSignalSpy opened(&worker, &infrastructure::database::QtSqlDatabaseWorker::openFinished);
        QSignalSpy backups(&worker, &infrastructure::database::QtSqlDatabaseWorker::backupFinished);
        QSignalSpy queries(&worker, &infrastructure::database::QtSqlDatabaseWorker::queryReady);
        worker.open(path, DatabaseOpenMode::ReadOnly);
        QVERIFY(opened.first().first().toBool());
        const auto backup = root.filePath(QStringLiteral("backup.sqlite"));
        worker.backup(backup);
        QVERIFY2(backups.last().first().toBool(), qPrintable(backups.last().at(1).toString()));
        QVERIFY(setup.open(backup, DatabaseOpenMode::ReadOnly).isEmpty());
        QCOMPARE(setup.run({QStringLiteral("SELECT COUNT(*) FROM things")}, 0).rows.first().first().toInt(), 1);
        setup.close();
        worker.executeQuery(QStringLiteral("DELETE FROM things"), false);
        QVERIFY(!qvariant_cast<DatabaseQueryResult>(queries.last().first()).message.isEmpty());
        worker.backup(root.filePath(QStringLiteral("missing-directory/backup.sqlite")));
        QVERIFY(!backups.last().first().toBool());
        worker.executeQuery(QStringLiteral("PRAGMA query_only"), false);
        QCOMPARE(qvariant_cast<DatabaseQueryResult>(queries.last().first()).rows.first().first().toInt(), 1);
        worker.executeQuery(QStringLiteral("DELETE FROM things"), false);
        QVERIFY(!qvariant_cast<DatabaseQueryResult>(queries.last().first()).message.isEmpty());
        worker.executeQuery(QStringLiteral("SELECT COUNT(*) FROM things"), false);
        QCOMPARE(qvariant_cast<DatabaseQueryResult>(queries.last().first()).rows.first().first().toInt(), 1);
        worker.close();
        worker.open(root.filePath(QStringLiteral("missing.sqlite")), DatabaseOpenMode::ReadOnly);
        QVERIFY(!opened.last().first().toBool());
        QVERIFY(!QFileInfo::exists(root.filePath(QStringLiteral("missing.sqlite"))));
        worker.close();
    }

void FeatureRegressionTest::nativeParametersPreserveSqliteStorageTypes()
{
        auto control = std::make_shared<infrastructure::database::SqliteQueryControl>();
        infrastructure::database::NativeSqliteQueryExecutor executor(control);
        QVERIFY(executor.open(QStringLiteral(":memory:"), DatabaseOpenMode::ReadWrite).isEmpty());
        const QByteArray blob = QByteArray::fromHex("00ff0100");
        const auto result = executor.run({QStringLiteral("SELECT typeof(?), ?, typeof(?), ?, typeof(?), ?, typeof(?), ?")},
            0, {3.25, 3.25, blob, blob, QVariant::fromValue<qint64>(9007199254740993LL),
                QVariant::fromValue<qint64>(9007199254740993LL), QVariant(QMetaType(QMetaType::QString)),
                QVariant(QMetaType(QMetaType::QString))});
        QVERIFY2(result.message.isEmpty(), qPrintable(result.message));
        QCOMPARE(result.rows.size(), 1);
        const auto row = result.rows.first();
        QCOMPARE(row.at(0).toString(), QStringLiteral("real"));
        QCOMPARE(row.at(1).toDouble(), 3.25);
        QCOMPARE(row.at(2).toString(), QStringLiteral("blob"));
        QCOMPARE(row.at(3).toByteArray(), blob);
        QCOMPARE(row.at(4).toString(), QStringLiteral("integer"));
        QCOMPARE(row.at(5).toLongLong(), 9007199254740993LL);
        QCOMPARE(row.at(6).toString(), QStringLiteral("null"));
        QVERIFY(row.at(7).isNull());
    }

void FeatureRegressionTest::pageSizesAndOffsetsAgree()
{
        QTemporaryDir root;
        const auto path = root.filePath(QStringLiteral("test.sqlite"));
        auto control = std::make_shared<infrastructure::database::SqliteQueryControl>();
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        infrastructure::database::NativeSqliteQueryExecutor setup(control);
        QVERIFY(setup.open(path, DatabaseOpenMode::ReadWrite).isEmpty());
        QVERIFY(setup
                    .run({QStringLiteral("CREATE TABLE things(id INTEGER PRIMARY KEY, value TEXT)"),
                          QStringLiteral(
                              "WITH RECURSIVE n(x) AS (VALUES(0) UNION ALL SELECT x+1 FROM n WHERE "
                              "x<1099) INSERT INTO things SELECT x,'original' FROM n")},
                         0)
                    .message.isEmpty());
        setup.close();
        infrastructure::database::QtSqlDatabaseSession session;
        QSignalSpy opened(&session, &IDatabaseSession::openFinished);
        QSignalSpy pages(&session, &IDatabaseSession::pageReady);
        session.open(path, DatabaseOpenMode::ReadOnly);
        QVERIFY(opened.wait());
        QVERIFY(opened.first().first().toBool());
        for (const int size : {25, 50, 100, 250, 500})
        {
            pages.clear();
            session.requestPage(QStringLiteral("things"), size, size);
            QVERIFY(pages.wait());
            const auto page = qvariant_cast<DatabasePageResult>(pages.first().at(1));
            QCOMPARE(page.pageSize, size);
            QCOMPARE(page.rows.size(), size);
            QCOMPARE(page.rows.first().first().toInt(), size);
        }
    }

void FeatureRegressionTest::sqlTimeoutCancellationAndReadOnlySafety()
{
        auto control = std::make_shared<infrastructure::database::SqliteQueryControl>();
        infrastructure::database::NativeSqliteQueryExecutor executor(control);
        QVERIFY(executor.open(QStringLiteral(":memory:"), DatabaseOpenMode::ReadWrite).isEmpty());
        const QString expensive =
            QStringLiteral("WITH RECURSIVE n(x) AS (VALUES(1) UNION ALL SELECT x+1 FROM n WHERE "
                           "x<1000000000) SELECT sum(x) FROM n");
        const auto timed = executor.run({expensive}, 0, {}, 10000, 50);
        QVERIFY(timed.message.contains(QStringLiteral("execution limit")));
        QVERIFY(timed.durationMs < 2000);
        const auto timedScript = executor.run({QStringLiteral("CREATE TABLE before_limit(value INTEGER)"), expensive}, 0, {}, 10000, 50);
        QVERIFY(timedScript.message.contains(QStringLiteral("execution limit")));
        QVERIFY(executor.run({QStringLiteral("SELECT COUNT(*) FROM before_limit")}, 0).message.isEmpty());
        ++control->generation;
        const auto cancelled = executor.run({expensive}, 0);
        QCOMPARE(cancelled.message, QStringLiteral("SQL operation cancelled."));
        const auto result =
            executor.run({QStringLiteral("SELECT NULL, 42, 3.5, 'text', X'0102'")}, 1);
        QVERIFY(result.message.isEmpty());
        QCOMPARE(result.rows.size(), 1);
        QVERIFY(result.rows.first().at(0).isNull());
        QCOMPARE(result.rows.first().at(1).toInt(), 42);
        QCOMPARE(result.rows.first().at(4).toByteArray(), QByteArray::fromHex("0102"));
        QTemporaryDir root;
        const auto path = root.filePath(QStringLiteral("empty.sqlite"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        QVERIFY(executor.open(path, DatabaseOpenMode::ReadOnly).isEmpty());
        QVERIFY(!executor.run({QStringLiteral("CREATE TABLE forbidden(id INTEGER)")}, 1)
                     .message.isEmpty());
        executor.close();
    }

void FeatureRegressionTest::sqliteNativeScriptParsingPreservesCommentsTriggersAndPartialResults()
{
        QTemporaryDir root; QVERIFY(root.isValid());
        const auto path = root.filePath(QStringLiteral("scripts.sqlite"));
        QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly)); file.close();
        auto control = std::make_shared<infrastructure::database::SqliteQueryControl>();
        infrastructure::database::QtSqlDatabaseWorker worker(QStringLiteral("script-parser-regression"), control);
        QSignalSpy opened(&worker, &infrastructure::database::QtSqlDatabaseWorker::openFinished);
        worker.open(path, DatabaseOpenMode::ReadWrite); QCOMPARE(opened.size(), 1); QVERIFY(opened.first().first().toBool());
        QSignalSpy queries(&worker, &infrastructure::database::QtSqlDatabaseWorker::queryReady);
        worker.executeQuery(QStringLiteral("SELECT 1/* ordinary comment */AS n"), false);
        auto result = qvariant_cast<DatabaseQueryResult>(queries.takeFirst().first());
        QVERIFY2(result.message.isEmpty(), qPrintable(result.message)); QCOMPARE(result.rows.first().first().toInt(), 1);
        worker.executeQuery(QStringLiteral("SELECT 'a;b' AS \"c;d\"; -- trailing comment with ;"), false);
        result = qvariant_cast<DatabaseQueryResult>(queries.takeFirst().first());
        QVERIFY2(result.message.isEmpty(), qPrintable(result.message)); QCOMPARE(result.rows.first().first().toString(), QStringLiteral("a;b"));
        worker.executeQuery(QStringLiteral("SELECT 2; SELECT 3"), false);
        result = qvariant_cast<DatabaseQueryResult>(queries.takeFirst().first());
        QVERIFY(result.message.contains(QStringLiteral("multiple statements")));
        const QString triggerScript = QStringLiteral(
            "CREATE TABLE base(value TEXT); CREATE TABLE audit(value TEXT); "
            "CREATE TRIGGER audit_insert AFTER INSERT ON base BEGIN "
            "INSERT INTO audit VALUES('left;right'); INSERT INTO audit VALUES('complete'); END;");
        worker.executeQuery(triggerScript, true);
        result = qvariant_cast<DatabaseQueryResult>(queries.takeFirst().first()); QVERIFY2(result.message.isEmpty(), qPrintable(result.message));
        worker.executeQuery(QStringLiteral("INSERT INTO base VALUES('x'); SELECT COUNT(*) FROM audit"), true);
        result = qvariant_cast<DatabaseQueryResult>(queries.takeFirst().first());
        QVERIFY2(result.message.isEmpty(), qPrintable(result.message)); QCOMPARE(result.rows.first().first().toInt(), 2);
        worker.executeQuery(QStringLiteral("CREATE TABLE partial(value INTEGER UNIQUE); INSERT INTO partial VALUES(1); INSERT INTO partial VALUES(1);"), true);
        result = qvariant_cast<DatabaseQueryResult>(queries.takeFirst().first()); QVERIFY(!result.message.isEmpty());
        worker.executeQuery(QStringLiteral("SELECT COUNT(*) FROM partial"), false);
        result = qvariant_cast<DatabaseQueryResult>(queries.takeFirst().first()); QCOMPARE(result.rows.first().first().toInt(), 1);
        worker.executeQuery(QStringLiteral("CREATE TABLE parse_atomic(value); THIS IS INVALID;"), true);
        result = qvariant_cast<DatabaseQueryResult>(queries.takeFirst().first()); QVERIFY(!result.message.isEmpty());
        worker.executeQuery(QStringLiteral("SELECT COUNT(*) FROM sqlite_master WHERE name='parse_atomic'"), false);
        result = qvariant_cast<DatabaseQueryResult>(queries.takeFirst().first()); QCOMPARE(result.rows.first().first().toInt(), 0);
        worker.executeQuery(QStringLiteral("CREATE TABLE cancelled_script(value); INSERT INTO cancelled_script VALUES(1);"), true, 999);
        result = qvariant_cast<DatabaseQueryResult>(queries.takeFirst().first()); QCOMPARE(result.message, QStringLiteral("SQL operation cancelled."));
        worker.executeQuery(QStringLiteral("SELECT COUNT(*) FROM sqlite_master WHERE name='cancelled_script'"), false);
        result = qvariant_cast<DatabaseQueryResult>(queries.takeFirst().first()); QCOMPARE(result.rows.first().first().toInt(), 0);
        worker.close();
    }

void FeatureRegressionTest::gridPreservesLiteralNullEmptyTextAndExplicitSqlNull()
{
        QTemporaryDir root; QVERIFY(root.isValid());
        const auto path = root.filePath(QStringLiteral("null-values.sqlite"));
        QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly)); file.close();
        auto control = std::make_shared<infrastructure::database::SqliteQueryControl>();
        infrastructure::database::NativeSqliteQueryExecutor setup(control);
        QVERIFY(setup.open(path, DatabaseOpenMode::ReadWrite).isEmpty());
        QVERIFY(setup.run({QStringLiteral("CREATE TABLE things(id INTEGER PRIMARY KEY, value TEXT, number INTEGER)"),
            QStringLiteral("INSERT INTO things VALUES(1, NULL, 42), (2, 'old', 42), (3, 'old', 42)")}, 0).message.isEmpty());
        setup.close();
        infrastructure::database::QtSqlDatabaseWorker worker(QStringLiteral("null-regression"));
        worker.open(path, DatabaseOpenMode::ReadWrite);
        QSignalSpy pages(&worker, &infrastructure::database::QtSqlDatabaseWorker::pageReady);
        worker.loadPage(QStringLiteral("things"), 0, 25, {}, true);
        QCOMPARE(pages.size(), 1);
        presentation::databases::DatabaseTableModel model;
        QVector<DatabaseColumn> columns(3);
        columns[0].name = "id"; columns[0].declaredType = "INTEGER";
        columns[1].name = "value"; columns[1].declaredType = "TEXT";
        columns[2].name = "number"; columns[2].declaredType = "INTEGER";
        model.setPage(QStringLiteral("things"), qvariant_cast<DatabasePageResult>(pages.first().at(1)),
            columns);
        model.setEditMode(true);
        const QVariant sqlNull{QMetaType(QMetaType::QString)};
        QVERIFY(model.setData(model.index(0, 1), QStringLiteral(""), Qt::EditRole));
        QVERIFY(!model.data(model.index(0, 1), Qt::EditRole).isNull());
        for (const auto& text : {QStringLiteral("null"), QStringLiteral("Null"), QStringLiteral("NULL")}) {
            QVERIFY(model.setData(model.index(1, 1), text, Qt::EditRole));
            QCOMPARE(model.data(model.index(1, 1), Qt::EditRole).toString(), text);
            QVERIFY(!model.data(model.index(1, 1), Qt::EditRole).isNull());
        }
        QVERIFY(model.setData(model.index(2, 1), sqlNull, Qt::EditRole));
        QVERIFY(model.setData(model.index(2, 2), sqlNull, Qt::EditRole));
        QVERIFY(model.data(model.index(2, 2), Qt::EditRole).isNull());
        QVERIFY(model.data(model.index(1, 1), Qt::DisplayRole) != model.data(model.index(2, 1), Qt::DisplayRole));
        QVERIFY(!model.setData(model.index(0, 0), 99, Qt::EditRole));
        QSignalSpy commits(&worker, &infrastructure::database::QtSqlDatabaseWorker::commitFinished);
        worker.commit(model.pendingChanges()); QCOMPARE(commits.size(), 1); QVERIFY(commits.first().first().toBool());
        QSignalSpy queries(&worker, &infrastructure::database::QtSqlDatabaseWorker::queryReady);
        worker.executeQuery(QStringLiteral("SELECT value, number FROM things ORDER BY id"), false);
        const auto result = qvariant_cast<DatabaseQueryResult>(queries.first().first());
        QCOMPARE(result.rows.size(), 3);
        QVERIFY(!result.rows.at(0).at(0).isNull()); QCOMPARE(result.rows.at(0).at(0).toString(), QStringLiteral(""));
        QCOMPARE(result.rows.at(1).at(0).toString(), QStringLiteral("NULL"));
        QVERIFY(result.rows.at(2).at(0).isNull()); QVERIFY(result.rows.at(2).at(1).isNull());
        model.appendBlankRow();
        QVERIFY(model.setData(model.index(3, 0), 4, Qt::EditRole));
        QVERIFY(model.setData(model.index(3, 1), sqlNull, Qt::EditRole));
        const auto insert = model.pendingChanges().inserts.first();
        QVERIFY(insert.values.contains("value")); QVERIFY(insert.values.value("value").isNull());
        worker.close();
    }

void FeatureRegressionTest::numericGridValuesRoundTripWithoutPrecisionLoss()
{
        QTemporaryDir root; QVERIFY(root.isValid());
        const auto path = root.filePath(QStringLiteral("numeric.sqlite"));
        QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly)); file.close();
        auto control = std::make_shared<infrastructure::database::SqliteQueryControl>();
        infrastructure::database::NativeSqliteQueryExecutor setup(control);
        QVERIFY(setup.open(path, DatabaseOpenMode::ReadWrite).isEmpty());
        QVERIFY(setup.run({QStringLiteral("CREATE TABLE numbers(id INTEGER PRIMARY KEY, value NUMERIC)"),
            QStringLiteral("INSERT INTO numbers VALUES(1,0),(2,0),(3,0),(4,0),(5,0),(6,0)")}, 0).message.isEmpty());
        setup.close();
        infrastructure::database::QtSqlDatabaseWorker worker(QStringLiteral("numeric-grid-regression"));
        worker.open(path, DatabaseOpenMode::ReadWrite);
        QSignalSpy pages(&worker, &infrastructure::database::QtSqlDatabaseWorker::pageReady);
        worker.loadPage(QStringLiteral("numbers"), 0, 25, {}, true); QCOMPARE(pages.size(), 1);
        presentation::databases::DatabaseTableModel model;
        QVector<DatabaseColumn> columns(2); columns[0].name = QStringLiteral("id"); columns[0].declaredType = QStringLiteral("INTEGER");
        columns[0].primaryKeyOrder = 1; columns[1].name = QStringLiteral("value"); columns[1].declaredType = QStringLiteral("NUMERIC");
        model.setPage(QStringLiteral("numbers"), qvariant_cast<DatabasePageResult>(pages.first().at(1)), columns);
        model.setEditMode(true);
        QVERIFY(model.setData(model.index(0, 1), QStringLiteral("9007199254740993"), Qt::EditRole));
        QCOMPARE(model.pendingChanges().cellEdits.first().value.toLongLong(), qlonglong(9007199254740993LL));
        QVERIFY(model.setData(model.index(1, 1), QStringLiteral("9223372036854775807"), Qt::EditRole));
        QVERIFY(model.setData(model.index(2, 1), QStringLiteral("-9223372036854775808"), Qt::EditRole));
        QVERIFY(model.setData(model.index(3, 1), QStringLiteral("1.25"), Qt::EditRole));
        QVERIFY(model.setData(model.index(4, 1), QStringLiteral(""), Qt::EditRole));
        QVERIFY(!model.setData(model.index(4, 1), QStringLiteral("9223372036854775808"), Qt::EditRole));
        QVERIFY(!model.setData(model.index(4, 1), QStringLiteral("-9223372036854775809"), Qt::EditRole));
        QVERIFY(model.setData(model.index(5, 1), QStringLiteral("NULL"), Qt::EditRole));
        QVERIFY(model.data(model.index(5, 1), Qt::EditRole).isNull());
        QSignalSpy commits(&worker, &infrastructure::database::QtSqlDatabaseWorker::commitFinished);
        worker.commit(model.pendingChanges()); QCOMPARE(commits.size(), 1); QVERIFY2(commits.first().first().toBool(), qPrintable(commits.first().last().toString()));
        QSignalSpy queries(&worker, &infrastructure::database::QtSqlDatabaseWorker::queryReady);
        worker.executeQuery(QStringLiteral("SELECT value, typeof(value) FROM numbers ORDER BY id"), false);
        const auto stored = qvariant_cast<DatabaseQueryResult>(queries.first().first()); QCOMPARE(stored.rows.size(), 6);
        QCOMPARE(stored.rows.at(0).at(0).toLongLong(), qlonglong(9007199254740993LL));
        QCOMPARE(stored.rows.at(1).at(0).toLongLong(), std::numeric_limits<qlonglong>::max());
        QCOMPARE(stored.rows.at(2).at(0).toLongLong(), std::numeric_limits<qlonglong>::min());
        QCOMPARE(stored.rows.at(3).at(0).toDouble(), 1.25); QCOMPARE(stored.rows.at(3).at(1).toString(), QStringLiteral("real"));
        QCOMPARE(stored.rows.at(4).at(0).toString(), QString{}); QCOMPARE(stored.rows.at(4).at(1).toString(), QStringLiteral("text"));
        QVERIFY(stored.rows.at(5).at(0).isNull()); QCOMPARE(stored.rows.at(5).at(1).toString(), QStringLiteral("null"));
        worker.close();
    }

void FeatureRegressionTest::visualCommitsAndSqlQueriesShareFileChanges()
{
        QTemporaryDir root;
        const auto path = root.filePath(QStringLiteral("test.sqlite"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        auto control = std::make_shared<infrastructure::database::SqliteQueryControl>();
        infrastructure::database::NativeSqliteQueryExecutor setup(control);
        QVERIFY(setup.open(path, DatabaseOpenMode::ReadWrite).isEmpty());
        QVERIFY(setup
                    .run({QStringLiteral("CREATE TABLE things(id INTEGER PRIMARY KEY, value TEXT)"),
                          QStringLiteral("INSERT INTO things VALUES(1,'original')")},
                         0)
                    .message.isEmpty());
        setup.close();
        infrastructure::database::QtSqlDatabaseWorker worker(QStringLiteral("commit-regression"));
        worker.open(path, DatabaseOpenMode::ReadWrite);
        QSignalSpy commits(&worker, &infrastructure::database::QtSqlDatabaseWorker::commitFinished);
        PendingChanges changes;
        changes.tableName = QStringLiteral("things");
        changes.cellEdits.append(
            {{1}, QStringLiteral("value"), QStringLiteral("edited"), QStringLiteral("original")});
        worker.commit(changes);
        QCOMPARE(commits.size(), 1);
        QVERIFY(commits.first().first().toBool());
        QSignalSpy queries(&worker, &infrastructure::database::QtSqlDatabaseWorker::queryReady);
        worker.executeQuery(QStringLiteral("SELECT value FROM things"), false);
        QCOMPARE(qvariant_cast<DatabaseQueryResult>(queries.first().first())
                     .rows.first()
                     .first()
                     .toString(),
                 QStringLiteral("edited"));
        worker.executeQuery(QStringLiteral("UPDATE things SET value='external'"), false);
        QSignalSpy pages(&worker, &infrastructure::database::QtSqlDatabaseWorker::pageReady);
        worker.loadPage(QStringLiteral("things"), 0, 25, {}, true);
        QCOMPARE(
            qvariant_cast<DatabasePageResult>(pages.first().at(1)).rows.first().at(1).toString(),
            QStringLiteral("external"));
        commits.clear();
        worker.commit(changes);
        QVERIFY(!commits.first().first().toBool());
        QSignalSpy backups(&worker, &infrastructure::database::QtSqlDatabaseWorker::backupFinished);
        worker.backup(root.filePath(QStringLiteral("backup.sqlite")));
        QVERIFY(backups.first().first().toBool());
        worker.close();
    }

void FeatureRegressionTest::staleGridDeletesRefuseChangedMissingAndReplacedRows()
{
        struct Outcome { bool setup = false; bool committed = false; qint64 remaining = -1; qsizetype fingerprintSize = 0; QString message; };
        auto runScenario = [](const QString& fileName, const QString& schema, const QString& insert,
                              const QStringList& externalSql, const QString& table,
                              const QVector<DatabaseColumn>& columns) {
            Outcome outcome;
            QTemporaryDir root; if (!root.isValid()) return outcome;
            const QString path = root.filePath(fileName);
            QFile file(path); if (!file.open(QIODevice::WriteOnly)) return outcome; file.close();
            auto control = std::make_shared<infrastructure::database::SqliteQueryControl>();
            infrastructure::database::NativeSqliteQueryExecutor setup(control);
            if (!setup.open(path, DatabaseOpenMode::ReadWrite).isEmpty()) return outcome;
            const auto initialized = setup.run({schema, insert}, 0); setup.close(); if (!initialized.message.isEmpty()) return outcome;
            infrastructure::database::QtSqlDatabaseWorker worker(QStringLiteral("delete-snapshot-") + fileName);
            QSignalSpy opened(&worker, &infrastructure::database::QtSqlDatabaseWorker::openFinished);
            worker.open(path, DatabaseOpenMode::ReadWrite);
            if (opened.isEmpty() || !opened.first().first().toBool()) return outcome;
            QSignalSpy pages(&worker, &infrastructure::database::QtSqlDatabaseWorker::pageReady);
            worker.loadPage(table, 0, 25, {}, true);
            if (pages.isEmpty()) { worker.close(); return outcome; }
            presentation::databases::DatabaseTableModel model;
            model.setPage(table, qvariant_cast<DatabasePageResult>(pages.first().at(1)), columns);
            model.setEditMode(true);
            model.deleteRows({model.index(0, 0)});
            const auto pending = model.pendingChanges();
            if (pending.deletes.isEmpty()) { worker.close(); return outcome; }
            outcome.fingerprintSize = pending.deletes.first().originalFingerprint.size();
            if (!externalSql.isEmpty()) {
                infrastructure::database::NativeSqliteQueryExecutor external(control);
                if (!external.open(path, DatabaseOpenMode::ReadWrite).isEmpty()) { worker.close(); return outcome; }
                const auto changed = external.run(externalSql, 0); external.close();
                if (!changed.message.isEmpty()) { worker.close(); return outcome; }
            }
            QSignalSpy commits(&worker, &infrastructure::database::QtSqlDatabaseWorker::commitFinished);
            worker.commit(pending);
            if (!commits.isEmpty()) { outcome.committed = commits.first().first().toBool(); outcome.message = commits.first().last().toString(); }
            QSignalSpy queries(&worker, &infrastructure::database::QtSqlDatabaseWorker::queryReady);
            worker.executeQuery(QStringLiteral("SELECT COUNT(*) FROM %1").arg(table), false);
            if (!queries.isEmpty()) {
                const auto result = qvariant_cast<DatabaseQueryResult>(queries.first().first());
                if (!result.rows.isEmpty()) outcome.remaining = result.rows.first().first().toLongLong();
            }
            worker.close(); outcome.setup = true; return outcome;
        };
        QVector<DatabaseColumn> simple(2); simple[0].name = QStringLiteral("id"); simple[0].declaredType = QStringLiteral("INTEGER"); simple[0].primaryKeyOrder = 1;
        simple[1].name = QStringLiteral("value"); simple[1].declaredType = QStringLiteral("TEXT");
        const auto unchanged = runScenario(QStringLiteral("unchanged.sqlite"), QStringLiteral("CREATE TABLE things(id INTEGER PRIMARY KEY, value TEXT)"),
            QStringLiteral("INSERT INTO things VALUES(1,'original')"), {}, QStringLiteral("things"), simple);
        QVERIFY(unchanged.setup); QCOMPARE(unchanged.fingerprintSize, 32); QVERIFY2(unchanged.committed, qPrintable(unchanged.message)); QCOMPARE(unchanged.remaining, 0);
        const auto modified = runScenario(QStringLiteral("modified.sqlite"), QStringLiteral("CREATE TABLE things(id INTEGER PRIMARY KEY, value TEXT)"),
            QStringLiteral("INSERT INTO things VALUES(1,'original')"), {QStringLiteral("UPDATE things SET value='changed' WHERE id=1")}, QStringLiteral("things"), simple);
        QVERIFY(modified.setup); QVERIFY(!modified.committed); QCOMPARE(modified.remaining, 1);
        const auto replaced = runScenario(QStringLiteral("replaced.sqlite"), QStringLiteral("CREATE TABLE things(id INTEGER PRIMARY KEY, value TEXT)"),
            QStringLiteral("INSERT INTO things VALUES(1,'original')"), {QStringLiteral("DELETE FROM things WHERE id=1"), QStringLiteral("INSERT INTO things VALUES(1,'replacement')")}, QStringLiteral("things"), simple);
        QVERIFY(replaced.setup); QVERIFY(!replaced.committed); QCOMPARE(replaced.remaining, 1);
        const auto missing = runScenario(QStringLiteral("missing.sqlite"), QStringLiteral("CREATE TABLE things(id INTEGER PRIMARY KEY, value TEXT)"),
            QStringLiteral("INSERT INTO things VALUES(1,'original')"), {QStringLiteral("DELETE FROM things WHERE id=1")}, QStringLiteral("things"), simple);
        QVERIFY(missing.setup); QVERIFY(!missing.committed); QCOMPARE(missing.remaining, 0);
        QVector<DatabaseColumn> composite(3);
        composite[0].name = QStringLiteral("left_key"); composite[0].primaryKeyOrder = 1;
        composite[1].name = QStringLiteral("right_key"); composite[1].primaryKeyOrder = 2;
        composite[2].name = QStringLiteral("value"); composite[2].declaredType = QStringLiteral("TEXT");
        const auto compositeRow = runScenario(QStringLiteral("composite.sqlite"),
            QStringLiteral("CREATE TABLE things(left_key TEXT, right_key INTEGER, value TEXT, PRIMARY KEY(left_key,right_key))"),
            QStringLiteral("INSERT INTO things VALUES('a',7,'original')"), {}, QStringLiteral("things"), composite);
        QVERIFY(compositeRow.setup); QVERIFY(compositeRow.committed); QCOMPARE(compositeRow.remaining, 0);
    }

void FeatureRegressionTest::closingSessionInterruptsRunningQuery()
{
        QTemporaryDir root;
        const auto path = root.filePath(QStringLiteral("empty.sqlite"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        auto session = std::make_unique<infrastructure::database::QtSqlDatabaseSession>();
        QSignalSpy opened(session.get(), &IDatabaseSession::openFinished);
        session->open(path, DatabaseOpenMode::ReadOnly);
        QVERIFY(opened.wait());
        session->requestQuery(
            QStringLiteral("WITH RECURSIVE n(x) AS (VALUES(1) UNION ALL SELECT x+1 FROM n WHERE "
                           "x<1000000000) SELECT sum(x) FROM n"));
        QTest::qWait(50);
        QElapsedTimer timer;
        timer.start();
        session.reset();
        QVERIFY(timer.elapsed() < 2000);
    }

void FeatureRegressionTest::gridEditEnablesCommitAndCancelledNavigationKeepsChanges()
{
        References references;
        FakeFactory factory;
        presentation::databases::DatabasePage page(references, factory, nullptr, 25);
        page.setWorkspace(QStringLiteral("workspace"), QStringLiteral("root"));
        auto *open = button(page, QStringLiteral("Open Read-Only"));
        QVERIFY(open);
        open->click();
        auto *tree = page.findChild<QTreeView *>();
        QVERIFY(tree);
        QTRY_VERIFY(tree->model()->rowCount() > 0);
        tree->clicked(tree->model()->index(0, 0, tree->model()->index(0, 0)));
        auto *table = page.findChild<QTableView *>(QStringLiteral("databaseDataTable"));
        QVERIFY(table);
        QTRY_COMPARE(table->model()->rowCount(), 25);
        QVERIFY(table->model()->setData(table->model()->index(0, 1), QStringLiteral("changed"),
                                        Qt::EditRole));
        auto *commit = button(page, QStringLiteral("Commit Changes"));
        QVERIFY(commit);
        QVERIFY(commit->isEnabled());
        const int before = factory.session->pageRequests;
        answerDialog(QMessageBox::Cancel);
        button(page, QStringLiteral("Next"))->click();
        QCOMPARE(factory.session->pageRequests, before);
        QCOMPARE(table->model()->data(table->model()->index(0, 1), Qt::DisplayRole).toString(),
                 QStringLiteral("changed"));
        answerDialog(QMessageBox::Cancel);
        button(page, QStringLiteral("Close"))->click();
        QVERIFY(!factory.session->wasClosed);
        answerDialog(QMessageBox::Discard);
        button(page, QStringLiteral("Next"))->click();
        QTRY_COMPARE(factory.session->pageRequests, before + 1);
        QTRY_COMPARE(table->model()->data(table->model()->index(0, 0), Qt::DisplayRole).toInt(),
                     25);
        QVERIFY(!commit->isEnabled());
    }

