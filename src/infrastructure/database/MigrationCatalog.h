#pragma once

#include "../../shared/common/Result.h"

#include <QSqlDatabase>
#include <QStringList>
#include <QVector>

namespace devhub::infrastructure::database::migration {

struct Migration final
{
    int version = 0;
    QString name;
    QString contents;
    bool requiresBackup = false;
};

[[nodiscard]] QStringList splitStatements(const QString& source);
[[nodiscard]] shared::common::Result<QVector<Migration>> discoverMigrations(const QString& directoryPath);
[[nodiscard]] shared::common::Result<int> schemaVersion(QSqlDatabase database);
[[nodiscard]] shared::common::Result<void> validateMigrationLedger(
    QSqlDatabase& database, const QVector<Migration>& migrations, int currentVersion);

} // namespace devhub::infrastructure::database::migration
