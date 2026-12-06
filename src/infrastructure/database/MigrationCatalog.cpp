#include "MigrationCatalog.h"

#include "SqlErrorMapper.h"
#include "../../domain/errors/AppError.h"

#include <QDir>
#include <QFile>
#include <QHash>
#include <QRegularExpression>
#include <QSqlError>
#include <QSqlQuery>
#include <QSet>

#include <algorithm>
#include <utility>

namespace devhub::infrastructure::database::migration {
namespace {
using ErrorCode = domain::errors::ErrorCode;
using ErrorCategory = domain::errors::ErrorCategory;
using AppError = domain::errors::AppError;

shared::common::Result<void> failure(ErrorCode code, ErrorCategory category, const QString& userMessage,
    const QString& details, const QString& operation)
{
    return shared::common::Result<void>::failure(AppError::failure(code, category, userMessage, details, operation));
}

} // namespace

QStringList splitStatements(const QString& source)
{
    QStringList statements;
    QString current;
    bool singleQuoted = false;
    bool doubleQuoted = false;
    bool backtickQuoted = false;
    bool bracketQuoted = false;
    bool lineComment = false;
    bool blockComment = false;
    bool triggerStatement = false;
    int triggerBlockDepth = 0;
    int triggerCaseDepth = 0;
    QString token;
    const auto finishToken = [&] {
        if (token.isEmpty()) return;
        const QString word = token.toUpper();
        if (!triggerStatement && word == QStringLiteral("TRIGGER")
            && QRegularExpression(QStringLiteral("^\\s*CREATE\\s+(?:TEMP\\s+)?TRIGGER\\b"), QRegularExpression::CaseInsensitiveOption)
                .match(current).hasMatch())
            triggerStatement = true;
        if (triggerStatement) {
            if (word == QStringLiteral("BEGIN")) triggerBlockDepth = 1;
            else if (word == QStringLiteral("CASE") && triggerBlockDepth > 0) ++triggerCaseDepth;
            else if (word == QStringLiteral("END") && triggerBlockDepth > 0) {
                if (triggerCaseDepth > 0) --triggerCaseDepth;
                else --triggerBlockDepth;
            }
        }
        token.clear();
    };

    for (qsizetype index = 0; index < source.size(); ++index) {
        const QChar character = source.at(index);
        const QChar next = index + 1 < source.size() ? source.at(index + 1) : QChar();
        if (lineComment) {
            if (character == QLatin1Char('\n')) {
                lineComment = false;
                current.append(QLatin1Char('\n'));
            }
            continue;
        }
        if (blockComment) {
            if (character == QLatin1Char('*') && next == QLatin1Char('/')) {
                blockComment = false;
                ++index;
                current.append(QLatin1Char(' '));
            }
            continue;
        }
        if (!singleQuoted && !doubleQuoted && !backtickQuoted && !bracketQuoted
            && (character.isLetterOrNumber() || character == QLatin1Char('_'))) {
            token.append(character);
            current.append(character);
            continue;
        }
        if (!singleQuoted && !doubleQuoted && !backtickQuoted && !bracketQuoted)
            finishToken();
        if (!singleQuoted && !doubleQuoted && !backtickQuoted && !bracketQuoted) {
            if (character == QLatin1Char('-') && next == QLatin1Char('-')) {
                lineComment = true;
                ++index;
                continue;
            }
            if (character == QLatin1Char('/') && next == QLatin1Char('*')) {
                blockComment = true;
                ++index;
                continue;
            }
            if (character == QLatin1Char(';')) {
                if (triggerStatement && triggerBlockDepth > 0) {
                    current.append(character);
                    continue;
                }
                if (!current.trimmed().isEmpty()) {
                    statements.append(current.trimmed());
                }
                current.clear();
                triggerStatement = false;
                triggerBlockDepth = 0;
                triggerCaseDepth = 0;
                continue;
            }
        }
        if (character == QLatin1Char('\'') && !doubleQuoted && !backtickQuoted && !bracketQuoted) {
            if (singleQuoted && next == QLatin1Char('\'')) {
                current.append(character);
                current.append(next);
                ++index;
                continue;
            }
            singleQuoted = !singleQuoted;
        } else if (character == QLatin1Char('"') && !singleQuoted && !backtickQuoted && !bracketQuoted) {
            doubleQuoted = !doubleQuoted;
        } else if (character == QLatin1Char('`') && !singleQuoted && !doubleQuoted && !bracketQuoted) {
            backtickQuoted = !backtickQuoted;
        } else if (character == QLatin1Char('[') && !singleQuoted && !doubleQuoted && !backtickQuoted) {
            bracketQuoted = true;
        } else if (character == QLatin1Char(']') && bracketQuoted) {
            bracketQuoted = false;
        }
        current.append(character);
    }
    finishToken();
    if (!current.trimmed().isEmpty()) {
        statements.append(current.trimmed());
    }
    return statements;
}

shared::common::Result<QVector<Migration>> discoverMigrations(const QString& directoryPath)
{
    const QDir directory(directoryPath);
    if (!directory.exists()) {
        return shared::common::Result<QVector<Migration>>::failure(AppError::failure(
            ErrorCode::MigrationFailed,
            ErrorCategory::Migration,
            QStringLiteral("DevHub could not load its database updates."),
            QStringLiteral("Migration resource directory does not exist: %1").arg(directoryPath),
            QStringLiteral("discover database migrations")));
    }

    static const QRegularExpression pattern(QStringLiteral("^(\\d{4})_([a-z0-9_]+)\\.sql$"));
    QVector<Migration> migrations;
    QSet<int> versions;
    const QStringList files = directory.entryList({QStringLiteral("*.sql")}, QDir::Files, QDir::Name);
    for (const QString& fileName : files) {
        const QRegularExpressionMatch match = pattern.match(fileName);
        if (!match.hasMatch()) {
            return shared::common::Result<QVector<Migration>>::failure(AppError::failure(
                ErrorCode::MigrationFailed,
                ErrorCategory::Migration,
                QStringLiteral("DevHub found a database update with an invalid name."),
                QStringLiteral("Migration file must use NNNN_lower_snake_case.sql: %1").arg(fileName),
                QStringLiteral("discover database migrations")));
        }
        bool versionOk = false;
        const int version = match.captured(1).toInt(&versionOk);
        if (!versionOk || version < 1 || versions.contains(version)) {
            return shared::common::Result<QVector<Migration>>::failure(AppError::failure(
                ErrorCode::MigrationFailed,
                ErrorCategory::Migration,
                QStringLiteral("DevHub found duplicate or invalid database update versions."),
                QStringLiteral("Duplicate or invalid migration version in %1.").arg(fileName),
                QStringLiteral("discover database migrations")));
        }
        QFile file(directory.filePath(fileName));
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            return shared::common::Result<QVector<Migration>>::failure(AppError::failure(
                ErrorCode::MigrationFailed,
                ErrorCategory::Migration,
                QStringLiteral("DevHub could not read a database update."),
                QStringLiteral("Unable to read %1: %2").arg(fileName, file.errorString()),
                QStringLiteral("discover database migrations")));
        }
        const QString contents = QString::fromUtf8(file.readAll());
        if (contents.trimmed().isEmpty() || splitStatements(contents).isEmpty()) {
            return shared::common::Result<QVector<Migration>>::failure(AppError::failure(
                ErrorCode::MigrationFailed,
                ErrorCategory::Migration,
                QStringLiteral("DevHub found an empty database update."),
                QStringLiteral("Migration %1 has no SQL statements.").arg(fileName),
                QStringLiteral("discover database migrations")));
        }
        versions.insert(version);
        migrations.append({version, match.captured(2), contents,
                           contents.contains(QStringLiteral("-- devhub:backup-required"))});
    }
    std::sort(migrations.begin(), migrations.end(), [](const Migration& left, const Migration& right) {
        return left.version < right.version;
    });
    return shared::common::Result<QVector<Migration>>::success(std::move(migrations));
}

shared::common::Result<int> schemaVersion(QSqlDatabase database)
{
    QSqlQuery query(database);
    if (!query.exec(QStringLiteral("SELECT COALESCE(MAX(version), 0) FROM schema_migrations"))
        || !query.next()) {
        return shared::common::Result<int>::failure(SqlErrorMapper::fromSqlError(
            query.lastError(), QStringLiteral("read database schema version"), true));
    }
    return shared::common::Result<int>::success(query.value(0).toInt());
}

shared::common::Result<void> validateMigrationLedger(QSqlDatabase& database,
                                                     const QVector<Migration>& migrations,
                                                     int currentVersion)
{
    QHash<int, QString> knownMigrations;
    for (const Migration& migration : migrations) {
        knownMigrations.insert(migration.version, migration.name);
    }
    QSet<int> appliedVersions;
    QSqlQuery query(database);
    if (!query.exec(QStringLiteral("SELECT version, name FROM schema_migrations ORDER BY version"))) {
        return shared::common::Result<void>::failure(SqlErrorMapper::fromSqlError(
            query.lastError(), QStringLiteral("validate migration ledger"), true));
    }
    while (query.next()) {
        const int version = query.value(0).toInt();
        const QString name = query.value(1).toString();
        if (!knownMigrations.contains(version) || knownMigrations.value(version) != name) {
            return failure(ErrorCode::MigrationFailed,
                           ErrorCategory::Migration,
                           QStringLiteral("DevHub could not verify this database’s migration history."),
                           QStringLiteral("Migration ledger entry %1 (%2) does not match bundled migrations.")
                               .arg(version).arg(name),
                           QStringLiteral("validate migration ledger"));
        }
        appliedVersions.insert(version);
    }
    for (const Migration& migration : migrations) {
        if (migration.version <= currentVersion && !appliedVersions.contains(migration.version)) {
            return failure(ErrorCode::MigrationFailed,
                           ErrorCategory::Migration,
                           QStringLiteral("DevHub could not verify this database’s migration history."),
                           QStringLiteral("Migration ledger is missing applied version %1.")
                               .arg(migration.version),
                           QStringLiteral("validate migration ledger"));
        }
    }
    return shared::common::Result<void>::success();
}


} // namespace devhub::infrastructure::database::migration
