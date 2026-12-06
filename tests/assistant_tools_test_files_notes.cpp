#include "assistant_tools_test.h"

void AssistantToolsTest::utf8RangesUseByteOffsetsAndNeverSplitCharacters()
{
        QTemporaryDir root; QVERIFY(root.isValid());
        QFile file(root.filePath("utf8.txt")); QVERIFY(file.open(QIODevice::WriteOnly));
        const QByteArray source = QStringLiteral("Aé🙂中Z").toUtf8();
        QCOMPARE(file.write(QByteArray::fromHex("efbbbf") + source), source.size() + 3);
        file.close();
        WorkspaceFileService service{WorkspaceFilePolicy(root.path())};
        auto range = service.readRange("utf8.txt", 3, 4);
        QVERIFY(range.readable); QCOMPARE(range.bytes, QStringLiteral("🙂").toUtf8()); QVERIFY(range.truncated);
        range = service.readRange("utf8.txt", 2, 5);
        QCOMPARE(range.bytes, QStringLiteral("🙂").toUtf8()); QVERIFY(range.truncated);
        QCOMPARE(service.readRange("utf8.txt", 1, 1).bytes, QByteArray{});
        QCOMPARE(service.readRange("utf8.txt", 3, 4, 3).bytes, QByteArray{});
        range = service.readRange("utf8.txt", 7, 4);
        QCOMPARE(range.bytes, QStringLiteral("中Z").toUtf8()); QVERIFY(!range.truncated);
        range = service.readRange("utf8.txt", source.size(), 10);
        QVERIFY(range.readable); QVERIFY(range.bytes.isEmpty()); QVERIFY(!range.truncated);
        QVERIFY(service.readRange("utf8.txt", 0, 0).bytes.isEmpty());
        QVERIFY(!service.readRange("utf8.txt", -1, 1).readable);
        QVERIFY(!service.readRange("missing.txt", 0, 1).readable);
        // Every possible bounded range is a valid UTF-8 subsequence.
        for (int offset = 0; offset <= source.size() + 1; ++offset)
            for (int length = 0; length <= source.size() + 1; ++length) {
                const auto bytes = service.readRange("utf8.txt", offset, length, 5).bytes;
                QCOMPARE(QString::fromUtf8(bytes).toUtf8(), bytes);
                QVERIFY(bytes.size() <= qMin(length, 5));
            }
    }

void AssistantToolsTest::boundedNoteHandlerUsesRepositoryOwnershipBoundaryOnce()
{
        NotesSpy repository;
        QHash<QString, ToolResult> resolved;
        AssistantToolRegistry registry([&](const QString& route, const ToolResult& result) { resolved.insert(route, result); });
        QVERIFY(registerBoundedNoteReadTool(registry, repository));
        ToolCall call{QStringLiteral("note-route"), QStringLiteral("note-call"), QStringLiteral("notes_read"),
            {{QStringLiteral("noteId"), QStringLiteral("09a97323-0c21-44bd-988e-288dc642735a")}},
            ToolScope(QStringLiteral("scope-a"), QStringLiteral("account-internal"), QStringLiteral("workspace-a"),
                QStringLiteral("C:/private/workspace"), 4, 7, true,
                {QStringLiteral("09a97323-0c21-44bd-988e-288dc642735a")}), 0};
        QVERIFY(registry.invoke(call)); QTRY_VERIFY(resolved.contains(QStringLiteral("note-route")));
        QCOMPARE(repository.boundedReads, 1);
        QCOMPARE(repository.workspace, QStringLiteral("workspace-a"));
        QCOMPARE(repository.id, QStringLiteral("09a97323-0c21-44bd-988e-288dc642735a"));
        QCOMPARE(repository.cap, qint64(2 * 1024 * 1024));
        QVERIFY(resolved.value(QStringLiteral("note-route")).success);
        ToolCall undisclosed = call; undisclosed.routeId = QStringLiteral("undisclosed-route"); undisclosed.callId = QStringLiteral("undisclosed-call");
        undisclosed.scope = authorizedScope();
        QVERIFY(registry.invoke(undisclosed));
        QCOMPARE(resolved.value(QStringLiteral("undisclosed-route")).errorCode, QStringLiteral("scope_denied"));
        QCOMPARE(repository.boundedReads, 1);
        ToolCall forged = call; forged.routeId = QStringLiteral("forged-route"); forged.callId = QStringLiteral("forged-call");
        forged.arguments.insert(QStringLiteral("account_id"), QStringLiteral("another-account"));
        QVERIFY(registry.invoke(forged));
        QCOMPARE(resolved.value(QStringLiteral("forged-route")).errorCode, QStringLiteral("invalid_arguments"));
        QCOMPARE(repository.boundedReads, 1);
    }

void AssistantToolsTest::filePolicyRejectsTraversalAdsAndSecrets()
{
        QTemporaryDir temp(QDir::current().filePath(QStringLiteral("phase7-tools-XXXXXX"))); QVERIFY(temp.isValid());
        WorkspaceFilePolicy policy(temp.path());
        QString error;
        QVERIFY(!policy.resolveReadPath(QStringLiteral("../outside"), &error));
        QVERIFY(!policy.resolveReadPath(QStringLiteral("folder/../../outside"), &error));
        QVERIFY(!policy.resolveReadPath(QStringLiteral("file.txt:secret"), &error));
        QVERIFY(!policy.resolveReadPath(QStringLiteral(".ssh/id_ed25519"), &error));
        QVERIFY(!policy.resolveReadPath(QStringLiteral(".env.local"), &error));
        QVERIFY(!policy.resolveReadPath(QStringLiteral("C:/outside"), &error));
        QVERIFY(policy.resolveReadPath(QStringLiteral("safe.txt"), &error).has_value());
        QVERIFY(!policy.isInsideWorkspace(QDir(temp.path()).filePath(QStringLiteral("../lookalike")), false));
    }

void AssistantToolsTest::filePreviewUtf8BomBinaryLimitAndRanges()
{
        QTemporaryDir temp(QDir::current().filePath(QStringLiteral("phase7-tools-XXXXXX"))); QVERIFY(temp.isValid());
        QVERIFY(writeFile(QDir(temp.path()).filePath(QStringLiteral("bom.txt")), QByteArray::fromHex("efbbbf") + QStringLiteral("héllo").toUtf8()));
        QVERIFY(writeFile(QDir(temp.path()).filePath(QStringLiteral("binary.bin")), QByteArray("a\0b", 3)));
        QVERIFY(writeFile(QDir(temp.path()).filePath(QStringLiteral("large.txt")), QByteArray(1024 * 1024 + 1, 'a')));
        WorkspaceFileService service{WorkspaceFilePolicy(temp.path())};
        const auto preview = service.readPreview(QStringLiteral("bom.txt")); QVERIFY(preview.readable); QCOMPARE(preview.text, QStringLiteral("héllo"));
        QVERIFY(service.readPreview(QStringLiteral("binary.bin")).binary);
        QVERIFY(service.readPreview(QStringLiteral("large.txt")).tooLarge);
        const auto range = service.readRange(QStringLiteral("bom.txt"), 0, 5, 3); QCOMPARE(range.bytes.size(), 3); QVERIFY(range.truncated);
        QVERIFY(service.readRange(QStringLiteral("bom.txt"), -1, 1).bytes.isEmpty());
    }

void AssistantToolsTest::filenameSearchBoundsPrunesSecretsAndCancels()
{
        QTemporaryDir temp(QDir::current().filePath(QStringLiteral("phase7-tools-XXXXXX"))); QVERIFY(temp.isValid());
        QVERIFY(writeFile(QDir(temp.path()).filePath(QStringLiteral("src/needle.cpp")), "source"));
        QVERIFY(writeFile(QDir(temp.path()).filePath(QStringLiteral(".ssh/needle-secret")), "private"));
        QVERIFY(writeFile(QDir(temp.path()).filePath(QStringLiteral(".git/needle-object")), "object"));
        WorkspaceFileService service{WorkspaceFilePolicy(temp.path())};
        const auto found = service.searchNames(QStringLiteral("needle"));
        QCOMPARE(found.relativePaths, QStringList{QStringLiteral("src/needle.cpp")});
        QVERIFY(service.searchNames(QStringLiteral("src/needle.cpp")).relativePaths.contains(QStringLiteral("src/needle.cpp")));
        for (int index = 0; index < 105; ++index) {
            const QString name = QStringLiteral("many/needle-%1.txt").arg(index, 3, 10, QLatin1Char('0'));
            QVERIFY(writeFile(QDir(temp.path()).filePath(name), "x"));
        }
        WorkspaceFileSearchLimits raised;
        raised.maximumResults = 10000; raised.maximumEntries = 100000; raised.maximumDepth = 100;
        raised.maximumMilliseconds = 10000;
        QCOMPARE(service.searchNames(QStringLiteral("needle"), {}, raised).relativePaths.size(), 100);
        WorkspaceFileSearchLimits limits; limits.maximumEntries = 1;
        const auto bounded = service.searchNames(QStringLiteral("missing"), {}, limits);
        QVERIFY(bounded.entriesVisited <= 1);
        auto cancellation = std::make_shared<std::atomic_bool>(true);
        QVERIFY(service.searchNames(QStringLiteral("needle"), cancellation).cancelled);
    }

void AssistantToolsTest::workspaceLinksCannotExpandSearchOrReadScope()
{
        QTemporaryDir root(QDir::current().filePath(QStringLiteral("phase7-tools-XXXXXX")));
        QTemporaryDir external(QDir::current().filePath(QStringLiteral("phase7-outside-XXXXXX")));
        QVERIFY(root.isValid() && external.isValid());
        QVERIFY(QDir().mkpath(QDir(external.path()).filePath(QStringLiteral("nested"))));
        const QString secret = QDir(external.path()).filePath(QStringLiteral("nested/needle-outside.txt"));
        QVERIFY(writeFile(secret, "outside"));
        const QString link = QDir(root.path()).filePath(QStringLiteral("linked-folder"));
        QProcess createJunction;
        const QString command = QStringLiteral("mklink /J %1 %2")
            .arg(QDir::toNativeSeparators(link), QDir::toNativeSeparators(external.path()));
        createJunction.start(QStringLiteral("cmd.exe"), {QStringLiteral("/d"), QStringLiteral("/c"), command});
        const bool started = createJunction.waitForStarted(2000);
        const bool finished = started && createJunction.waitForFinished(5000);
        const bool junction = QFileInfo(link).isJunction();
        if (!finished || createJunction.exitCode() != 0 || !junction)
            QSKIP(qPrintable(QStringLiteral("Temporary junction unavailable (started=%1 finished=%2 exit=%3 detected=%4).")
                .arg(started).arg(finished).arg(createJunction.exitCode()).arg(junction)));
        WorkspaceFilePolicy policy(root.path());
        QVERIFY(!policy.resolveReadPath(QStringLiteral("linked-folder/nested/needle-outside.txt")));
        WorkspaceFileService service(policy);
        QVERIFY(service.searchNames(QStringLiteral("needle")).relativePaths.isEmpty());
        const auto notePath = QDir(link).filePath(QStringLiteral("nested/needle-outside.txt"));
        QVERIFY(devhub::application::notes::NoteSearchService().search({{QStringLiteral("outside-note"), notePath}}, QStringLiteral("outside")).noteIds.isEmpty());
        QVERIFY(QDir().rmdir(link));
    }

void AssistantToolsTest::noteSearchHasSourceCapAndCancellation()
{
        QTemporaryDir temp(QDir::current().filePath(QStringLiteral("phase7-tools-XXXXXX"))); QVERIFY(temp.isValid());
        QVERIFY(writeFile(QDir(temp.path()).filePath(QStringLiteral("ok.md")), QStringLiteral("prefix Needle suffix").toUtf8()));
        QVERIFY(writeFile(QDir(temp.path()).filePath(QStringLiteral("large.md")), QByteArray(2 * 1024 * 1024 + 1, 'x')));
        const QList<devhub::application::notes::AuthorizedNoteSource> sources{{QStringLiteral("ok"), QDir(temp.path()).filePath(QStringLiteral("ok.md"))},
            {QStringLiteral("large"), QDir(temp.path()).filePath(QStringLiteral("large.md"))}};
        const auto result = devhub::application::notes::NoteSearchService().search(sources, QStringLiteral("needle"));
        QCOMPARE(result.noteIds, QStringList{QStringLiteral("ok")}); QCOMPARE(result.filesRead, 1);
        auto cancellation = std::make_shared<std::atomic_bool>(true);
        QVERIFY(devhub::application::notes::NoteSearchService().search(sources, QStringLiteral("needle"), cancellation).cancelled);
    }

