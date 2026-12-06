#include "reliability_test.h"

void ReliabilityTest::failedSaveAndRecoveryKeepWorkspaceAndEditor_data()
{
        QTest::addColumn<bool>("blockJournalFile");
        QTest::newRow("cannot-create-recovery-directory") << false;
        QTest::newRow("cannot-open-recovery-file") << true;
    }

void ReliabilityTest::failedSaveAndRecoveryKeepWorkspaceAndEditor()
{
        QFETCH(bool, blockJournalFile);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString blocked = temp.filePath(QStringLiteral("blocked"));
        if (blockJournalFile)
            QVERIFY(QDir().mkpath(
                QDir(blocked).filePath(QStringLiteral(".recovery/account/workspace/note.md"))));
        else
            QVERIFY(writeFile(blocked, "not a directory"));
        NotesRepository repository;
        presentation::notes::NotesPage page(repository, QStringLiteral("account"), blocked);
        QVERIFY(page.setWorkspace(QStringLiteral("workspace")));
        auto *tree = page.findChild<QTreeWidget *>(QStringLiteral("notesTree"));
        auto *editor = page.findChild<QPlainTextEdit *>(QStringLiteral("markdownEditor"));
        QVERIFY(tree && editor);
        tree->setCurrentItem(tree->topLevelItem(0)->child(0));
        QCOMPARE(editor->toPlainText(), QStringLiteral("Original"));
        editor->setPlainText(QStringLiteral("Pending edits"));
        repository.failSave = true;
        QVERIFY(!page.prepareForTransition());
        QVERIFY(!page.setWorkspace(QStringLiteral("another-workspace")));
        QCOMPARE(editor->toPlainText(), QStringLiteral("Pending edits"));
        QVERIFY(tree->currentItem());
        QCOMPARE(repository.contents.value(QStringLiteral("note")), QStringLiteral("Original"));
        repository.failSave = false;
        QVERIFY(page.setWorkspace(QStringLiteral("another-workspace")));
        QCOMPARE(repository.contents.value(QStringLiteral("note")),
                 QStringLiteral("Pending edits"));
        QVERIFY(editor->toPlainText().isEmpty());
    }

void ReliabilityTest::recoveryPreservesEditsAcrossWorkspaceTransition()
{
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        NotesRepository repository;
        presentation::notes::NotesPage page(repository, QStringLiteral("account"), temp.path());
        QVERIFY(page.setWorkspace(QStringLiteral("workspace")));
        auto *tree = page.findChild<QTreeWidget *>(QStringLiteral("notesTree"));
        auto *editor = page.findChild<QPlainTextEdit *>(QStringLiteral("markdownEditor"));
        tree->setCurrentItem(tree->topLevelItem(0)->child(0));
        const QString edits = QStringLiteral("Unsaved notes \u2014 recover me");
        editor->setPlainText(edits);
        repository.failSave = true;
        QVERIFY(!page.flushPendingSave());
        QVERIFY(page.prepareForTransition());
        const QString journal =
            temp.filePath(QStringLiteral(".recovery/account/workspace/note.md"));
        QCOMPARE(readFile(journal), edits.toUtf8());
        QVERIFY(page.setWorkspace(QStringLiteral("another-workspace")));
        QVERIFY(editor->toPlainText().isEmpty());
        QCOMPARE(readFile(journal), edits.toUtf8());
        QCOMPARE(repository.contents.value(QStringLiteral("note")), QStringLiteral("Original"));
    }

void ReliabilityTest::successfulRetryRemovesRecovery()
{
        QTemporaryDir temp;
        NotesRepository repository;
        presentation::notes::NotesPage page(repository, QStringLiteral("account"), temp.path());
        QVERIFY(page.setWorkspace(QStringLiteral("workspace")));
        auto *tree = page.findChild<QTreeWidget *>(QStringLiteral("notesTree"));
        tree->setCurrentItem(tree->topLevelItem(0)->child(0));
        page.findChild<QPlainTextEdit *>(QStringLiteral("markdownEditor"))
            ->setPlainText(QStringLiteral("New text"));
        repository.failSave = true;
        QVERIFY(page.prepareForTransition());
        const QString journal =
            temp.filePath(QStringLiteral(".recovery/account/workspace/note.md"));
        QVERIFY(QFileInfo::exists(journal));
        repository.failSave = false;
        QVERIFY(page.flushPendingSave());
        QVERIFY(!QFileInfo::exists(journal));
        QCOMPARE(repository.contents.value(QStringLiteral("note")), QStringLiteral("New text"));
    }

void ReliabilityTest::exportCollisions_data()
{
        QTest::addColumn<QString>("first");
        QTest::addColumn<QString>("second");
        QTest::addColumn<bool>("folder");
        QTest::newRow("duplicate") << QStringLiteral("Plan") << QStringLiteral("Plan") << false;
        QTest::newRow("case") << QStringLiteral("Plan") << QStringLiteral("plan") << false;
        QTest::newRow("sanitized") << QStringLiteral("a:b") << QStringLiteral("a?b") << false;
        QTest::newRow("folder-file") << QStringLiteral("Plan") << QStringLiteral("Plan.md") << true;
        QTest::newRow("trailing-dot") << QStringLiteral("Plan") << QStringLiteral("Plan.") << false;
    }

void ReliabilityTest::exportCollisions()
{
        QFETCH(QString, first);
        QFETCH(QString, second);
        QFETCH(bool, folder);
        QTemporaryDir temp;
        NotesRepository repository;
        repository.nodes = {
            node(QStringLiteral("root"), QStringLiteral("Export"), {}, NoteNodeKind::Folder),
            node(QStringLiteral("a"), first, QStringLiteral("root")),
            node(QStringLiteral("b"), second, QStringLiteral("root"),
                 folder ? NoteNodeKind::Folder : NoteNodeKind::Note)};
        auto result = exportNoteFolder(repository, QStringLiteral("workspace"),
                                       QStringLiteral("root"), temp.path());
        QVERIFY(!result);
        QVERIFY(result.error().userMessage.contains(QStringLiteral("Multiple note items")));
        QVERIFY(QDir(temp.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty());
    }

void ReliabilityTest::exportCreatesTreeAndRefusesExistingDestination()
{
        QTemporaryDir temp;
        NotesRepository repository;
        repository.nodes = {
            node(QStringLiteral("root"), QStringLiteral("Export"), {}, NoteNodeKind::Folder),
            node(QStringLiteral("child"), QStringLiteral("CON"), QStringLiteral("root"),
                 NoteNodeKind::Folder),
            node(QStringLiteral("a"), QStringLiteral("a:b"), QStringLiteral("child")),
            node(QStringLiteral("b"), QStringLiteral("Other"), QStringLiteral("root"))};
        repository.contents = {{QStringLiteral("a"), QStringLiteral("First content")},
                               {QStringLiteral("b"), QStringLiteral("Second content")}};
        auto result = exportNoteFolder(repository, QStringLiteral("workspace"),
                                       QStringLiteral("root"), temp.path());
        QVERIFY(result);
        QCOMPARE(readFile(temp.filePath(QStringLiteral("Export/_CON/a_b.md"))),
                 QByteArray("First content"));
        QCOMPARE(readFile(temp.filePath(QStringLiteral("Export/Other.md"))),
                 QByteArray("Second content"));
        repository.contents[QStringLiteral("b")] = QStringLiteral("Overwrite attempt");
        QVERIFY(!exportNoteFolder(repository, QStringLiteral("workspace"), QStringLiteral("root"),
                                  temp.path()));
        QCOMPARE(readFile(temp.filePath(QStringLiteral("Export/Other.md"))),
                 QByteArray("Second content"));
    }

void ReliabilityTest::preservationFailureRollback_data()
{
        QTest::addColumn<bool>("failRestore");
        QTest::newRow("successful-rollback") << false;
        QTest::newRow("failed-rollback-keeps-archive") << true;
    }

void ReliabilityTest::preservationFailureRollback()
{
        QFETCH(bool, failRestore);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto accountId = domain::account::AccountId::fromString(
            QStringLiteral("22222222-2222-4222-8222-222222222222"));
        QVERIFY(accountId);
        const QString users = temp.filePath(QStringLiteral("users"));
        const QString user = QDir(users).filePath(accountId.value().toString());
        QVERIFY(QDir().mkpath(user));
        QVERIFY(writeFile(QDir(user).filePath(QStringLiteral("note.md")), "valuable notes"));
        InternalDatabaseManager database(temp.filePath(QStringLiteral("devhub.db")),
                                         temp.filePath(QStringLiteral("backups")));
        QVERIFY(database.open());
        QVERIFY(database.migrate());
        LocalProfileResetter resetter(temp.path(), users, database,
                                      [&](const QString &from, const QString &to)
                                      {
                                          if (from == database.databaseFilePath())
                                              return false;
                                          if (failRestore && to == user)
                                              return false;
                                          return movePath(from, to);
                                      });
        const auto result = resetter.resetProfile(accountId.value());
        QVERIFY(!result);
        QDir recovery(temp.filePath(QStringLiteral("recovery")));
        const auto archives = recovery.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        if (failRestore)
        {
            QCOMPARE(archives.size(), 1);
            const QString archive = recovery.filePath(archives.first());
            QCOMPARE(readFile(QDir(archive).filePath(
                         QStringLiteral("user-%1/note.md").arg(accountId.value().toString()))),
                     QByteArray("valuable notes"));
            QVERIFY(result.error().userMessage.contains(archive));
            QVERIFY(!database.database().isOpen());
            QVERIFY(!QFileInfo::exists(user));
        }
        else
        {
            QVERIFY(archives.isEmpty());
            QCOMPARE(readFile(QDir(user).filePath(QStringLiteral("note.md"))),
                     QByteArray("valuable notes"));
            QVERIFY(database.database().isOpen());
            QCOMPARE(database.currentSchemaVersion(), database.latestSchemaVersion());
        }
    }

void ReliabilityTest::failedNewSchemaRollback_data()
{
        QTest::addColumn<bool>("failRestore");
        QTest::newRow("restores-database-without-sidecars") << false;
        QTest::newRow("keeps-database-on-restore-failure") << true;
    }

void ReliabilityTest::failedNewSchemaRollback()
{
        QFETCH(bool, failRestore);
        QTemporaryDir temp;
        const auto accountId = domain::account::AccountId::fromString(
            QStringLiteral("22222222-2222-4222-8222-222222222222"));
        QVERIFY(accountId);
        const QString migrations = temp.filePath(QStringLiteral("migrations"));
        QVERIFY(QDir().mkpath(migrations));
        const QString migration = QDir(migrations).filePath(QStringLiteral("0001_fixture.sql"));
        QVERIFY(writeFile(
            migration,
            "CREATE TABLE preserved (value TEXT); INSERT INTO preserved VALUES ('original');"));
        InternalDatabaseManager database(temp.filePath(QStringLiteral("devhub.db")),
                                         temp.filePath(QStringLiteral("backups")), migrations);
        QVERIFY(database.open());
        QVERIFY(database.migrate());
        const QString users = temp.filePath(QStringLiteral("users"));
        const QString user = QDir(users).filePath(accountId.value().toString());
        QVERIFY(QDir().mkpath(user));
        QVERIFY(writeFile(QDir(user).filePath(QStringLiteral("note.md")), "valuable notes"));
        QVERIFY(writeFile(migration, "INVALID SQL;"));
        LocalProfileResetter resetter(temp.path(), users, database,
                                      [&](const QString &from, const QString &to)
                                      {
                                          if (failRestore && to == database.databaseFilePath())
                                              return false;
                                          return movePath(from, to);
                                      });
        const auto result = resetter.resetProfile(accountId.value());
        QVERIFY(!result);
        QCOMPARE(readFile(QDir(user).filePath(QStringLiteral("note.md"))),
                 QByteArray("valuable notes"));
        const QDir recovery(temp.filePath(QStringLiteral("recovery")));
        if (failRestore)
        {
            const auto archives = recovery.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
            QCOMPARE(archives.size(), 1);
            const QString archive = recovery.filePath(archives.first());
            QVERIFY(QFileInfo(QDir(archive).filePath(QStringLiteral("devhub.db"))).size() > 0);
            QVERIFY(result.error().userMessage.contains(archive));
            QVERIFY(!database.database().isOpen());
            QVERIFY(!QFileInfo::exists(database.databaseFilePath()));
            return;
        }
        QVERIFY(database.database().isOpen());
        QSqlQuery query(database.database());
        QVERIFY(query.exec(QStringLiteral("SELECT value FROM preserved")));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toString(), QStringLiteral("original"));
        QVERIFY(recovery.entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty());
    }

