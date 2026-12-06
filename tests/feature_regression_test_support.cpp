#include "feature_regression_test.h"

void FeatureRegressionTest::supportBundleHasValidCentralDirectory()
{
        QTemporaryDir root(QDir::current().filePath(QStringLiteral("support-bundle-XXXXXX")));
        QVERIFY(root.isValid());
        SettingsRepository repository;
        application::settings::SettingsService settings(repository);
        shared::security::RedactionService redactor;
        application::support::SupportBundleBuilder builder(root.path(), settings, redactor);
        QFile log(root.filePath(QStringLiteral("devhub.log")));
        QVERIFY2(log.open(QIODevice::WriteOnly | QIODevice::Text), qPrintable(log.errorString()));
        const QByteArray planted = QByteArrayLiteral("PLANTED_ASSISTANT_TRANSCRIPT_SECRET_7f83c4");
        log.write("2026-10-10 INFO [devhub.assistant] transcript="); log.write(planted); log.write("\n");
        log.write("2026-10-10 INFO [devhub.codex.protocol] state="); log.write(planted); log.write("\n");
        log.write("2026-10-10 INFO [devhub.workspace] status=ready\n"); log.close();
        const auto path = root.filePath(QStringLiteral("support.zip"));
        QVERIFY(builder.write(path, {}, {QStringLiteral("Healthy"), QString::fromLatin1(planted),
            QStringLiteral("Codex state: ") + QString::fromLatin1(planted)}));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray bytes = file.readAll();
        QVERIFY(!bytes.contains(planted));
        QVERIFY(builder.previewCategories({}).join(QLatin1Char('\n')).contains(QStringLiteral("Assistant transcripts, and Codex state")));
        const qsizetype central = bytes.indexOf(QByteArray::fromHex("504b0102"));
        QVERIFY(central >= 0);
        const auto u16 = [&bytes](qsizetype at)
        { return qFromLittleEndian<quint16>(bytes.constData() + at); };
        const auto u32 = [&bytes](qsizetype at)
        { return qFromLittleEndian<quint32>(bytes.constData() + at); };
        QCOMPARE(bytes.mid(central + 46, u16(central + 28)), QByteArray("about.txt"));
        QCOMPARE(u32(central + 42), 0U);
        const qsizetype next =
            central + 46 + u16(central + 28) + u16(central + 30) + u16(central + 32);
        QCOMPARE(bytes.mid(next, 4), QByteArray::fromHex("504b0102"));
        const auto fixture = qEnvironmentVariable("DEVHUB_SUPPORT_ZIP_FIXTURE");
        if (!fixture.isEmpty())
        {
            QVERIFY(QFile::copy(path, fixture));
        }
    }

