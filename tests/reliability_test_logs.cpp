#include "reliability_test.h"

void ReliabilityTest::logIdentityFailuresRetryOnPollAndRecoverAcrossRotation()
{
        using namespace infrastructure::logs;
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto path = temp.filePath(QStringLiteral("current.log"));
        const auto rotatedPath = temp.filePath(QStringLiteral("previous.log"));
        const auto racedPath = temp.filePath(QStringLiteral("raced.log"));
        const QByteArray initial("first\npartial \xe2\x82");
        QVERIFY(writeFile(path, initial));

        bool failIdentity = true;
        bool sawOpenHandle = false;
        bool replaceWhileIdentifying = false;
        bool replaced = false;
        int identityAttempts = 0;
        FileLogReader reader(nullptr, [&](const QFile& opened) {
            ++identityAttempts;
            sawOpenHandle = opened.isOpen();
            if (failIdentity) return FileIdentity{};
            const auto identity = identifyOpenFile(opened);
            if (replaceWhileIdentifying) {
                replaceWhileIdentifying = false;
                replaced = QFile::rename(path, racedPath) && writeFile(path, QByteArrayLiteral("new line\n"));
            }
            return identity;
        });
        QStringList lines;
        connect(&reader, &FileLogReader::linesAvailable, this, [&](const QVector<QString>& batch) {
            lines.append(batch);
        });
        QSignalSpy rotations(&reader, &FileLogReader::sourceRotated);
        reader.start(path);
        QCOMPARE(identityAttempts, 1);
        QVERIFY(sawOpenHandle);
        QCOMPARE(reader.byteOffset(), 0);
        bool yielded = false;
        QTimer::singleShot(0, &reader, [&] { yielded = true; });
        QTRY_VERIFY(yielded);
        QTRY_VERIFY_WITH_TIMEOUT(identityAttempts > 1, 2500);
        QVERIFY(lines.isEmpty());

        failIdentity = false;
        QTRY_COMPARE_WITH_TIMEOUT(lines, QStringList{QStringLiteral("first")}, 2500);
        QCOMPARE(reader.byteOffset(), initial.size());
        QFile append(path);
        QVERIFY(append.open(QIODevice::WriteOnly | QIODevice::Append));
        const QByteArray suffix("\xac\nold partial");
        QCOMPARE(append.write(suffix), suffix.size());
        append.close();
        QTRY_COMPARE_WITH_TIMEOUT(lines.size(), 2, 2500);
        QCOMPARE(lines.last(), QStringLiteral("partial \u20ac"));

        const auto previousOffset = reader.byteOffset();
        const int previousAttempts = identityAttempts;
        failIdentity = true;
        QVERIFY(QFile::rename(path, rotatedPath));
        QVERIFY(writeFile(path, QByteArrayLiteral("intermediate line\n")));
        QTRY_VERIFY_WITH_TIMEOUT(identityAttempts > previousAttempts, 2500);
        QCOMPARE(rotations.size(), 0);
        QCOMPARE(reader.byteOffset(), previousOffset);
        QCOMPARE(lines.size(), 2);

        replaceWhileIdentifying = true;
        failIdentity = false;
        QTRY_COMPARE_WITH_TIMEOUT(lines.size(), 3, 2500);
        QVERIFY(replaced);
        QCOMPARE(rotations.size(), 1);
        QCOMPARE(lines, (QStringList{QStringLiteral("first"), QStringLiteral("partial \u20ac"),
                                    QStringLiteral("new line")}));
        QCOMPARE(reader.byteOffset(), 9);
    }

void ReliabilityTest::logReaderTailsThenFollowsTruncationAndReappearance()
{
        using infrastructure::logs::FileLogReader;
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto path = temp.filePath(QStringLiteral("current.log"));
        const auto parkedPath = temp.filePath(QStringLiteral("parked.log"));
        constexpr qsizetype pollLimit = 1024 * 1024;
        QVERIFY(writeFile(path, QByteArray(pollLimit, 'x') + "\ninitial\n"));

        FileLogReader reader;
        QStringList lines;
        QVector<qint64> offsets;
        connect(&reader, &FileLogReader::linesAvailable, this, [&](const QVector<QString>& batch) {
            lines.append(batch);
            offsets.append(reader.byteOffset());
        });
        QSignalSpy rotations(&reader, &FileLogReader::sourceRotated);
        QSignalSpy missing(&reader, &FileLogReader::sourceMissing);
        reader.start(path);
        QCOMPARE(lines, QStringList{QStringLiteral("initial")});
        const auto tailOffset = reader.byteOffset();

        QByteArray bulk("append\n");
        bulk.append(QByteArray(pollLimit, 'y'));
        bulk.append("\nlast\n");
        QFile append(path);
        QVERIFY(append.open(QIODevice::WriteOnly | QIODevice::Append));
        QCOMPARE(append.write(bulk), bulk.size());
        append.close();
        QTRY_COMPARE_WITH_TIMEOUT(lines.size(), 4, 2500);
        QCOMPARE(offsets[1] - tailOffset, pollLimit);
        QCOMPARE(lines.last(), QStringLiteral("last"));

        QVERIFY(writeFile(path, QByteArrayLiteral("truncated\npart")));
        QTRY_COMPARE_WITH_TIMEOUT(lines.size(), 5, 2500);
        QCOMPARE(lines.last(), QStringLiteral("truncated"));
        QCOMPARE(rotations.size(), 1);

        QVERIFY(QFile::rename(path, parkedPath));
        QTRY_COMPARE_WITH_TIMEOUT(missing.size(), 1, 2500);
        QCOMPARE(missing.at(0).at(0).toBool(), true);
        QVERIFY(QFile::rename(parkedPath, path));
        QVERIFY(append.open(QIODevice::WriteOnly | QIODevice::Append));
        QCOMPARE(append.write("ial\n"), 4);
        append.close();
        QTRY_COMPARE_WITH_TIMEOUT(lines.size(), 6, 2500);
        QCOMPARE(lines.last(), QStringLiteral("partial"));
        QCOMPARE(missing.size(), 2);
        QCOMPARE(missing.at(1).at(0).toBool(), false);
        QCOMPARE(rotations.size(), 1);
    }

