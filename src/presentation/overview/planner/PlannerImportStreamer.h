#pragma once

#include "../../../application/tasks/Cancellation.h"
#include "../../../infrastructure/planner/SomethingQtImportReader.h"

#include <QObject>
#include <QPointer>
#include <functional>

namespace devhub::presentation::overview::planner {

class PlannerImportStreamer final {
public:
    using CommitTask = std::function<bool(domain::planner::PlannerTask,
        const application::tasks::CancellationToken&)>;
    using Progress = infrastructure::planner::SomethingQtImportReader::ProgressCallback;

    [[nodiscard]] static infrastructure::planner::SomethingQtImportStream stream(
        const QPointer<QObject>& owningObject, const QString& path, const QString& identity,
        const infrastructure::planner::SomethingQtImportSelection& selection,
        const application::tasks::CancellationToken& cancellation,
        const CommitTask& commitTask, const Progress& progress);
};

} // namespace devhub::presentation::overview::planner
