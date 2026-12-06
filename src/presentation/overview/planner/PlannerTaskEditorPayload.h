#pragma once

#include "../../../domain/planner/PlannerTypes.h"

#include <QDate>
#include <QVariantMap>

#include <functional>
#include <optional>

namespace devhub::presentation::overview::planner {

struct PlannerTaskEditorPayload final {
    domain::planner::PlannerTask task;
    std::optional<qint64> expectedRevision;

    [[nodiscard]] static std::optional<PlannerTaskEditorPayload> convert(
        const QVariantMap& values,
        const domain::planner::PlannerTask* existing,
        const QVariantList& serviceOptions,
        const QVariantList& buildProfileOptions,
        const std::function<bool(const QString&)>& branchExists,
        QString& error);
    [[nodiscard]] static QDate parseDate(const QVariant& value);
};

} // namespace devhub::presentation::overview::planner
