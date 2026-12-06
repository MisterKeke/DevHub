#pragma once

#include <QString>

namespace devhub::infrastructure::database {

// SQLite assigns declared column types an affinity using these ordered rules.
// Both SomethingQt readers inspect the same schema and require the same mapping.
inline QString sqliteTypeAffinity(QString declaredType)
{
    declaredType = declaredType.toUpper();
    if (declaredType.contains(QStringLiteral("INT"))) return QStringLiteral("INTEGER");
    if (declaredType.contains(QStringLiteral("CHAR")) || declaredType.contains(QStringLiteral("CLOB"))
        || declaredType.contains(QStringLiteral("TEXT"))) return QStringLiteral("TEXT");
    if (declaredType.contains(QStringLiteral("BLOB")) || declaredType.isEmpty()) return QStringLiteral("BLOB");
    if (declaredType.contains(QStringLiteral("REAL")) || declaredType.contains(QStringLiteral("FLOA"))
        || declaredType.contains(QStringLiteral("DOUB"))) return QStringLiteral("REAL");
    return QStringLiteral("NUMERIC");
}

} // namespace devhub::infrastructure::database
