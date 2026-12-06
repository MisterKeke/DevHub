#include "PlannerImportStreamer.h"

#include <QMetaObject>
#include <QMutex>
#include <QMutexLocker>
#include <QWaitCondition>

#include <memory>
#include <utility>

namespace devhub::presentation::overview::planner {

infrastructure::planner::SomethingQtImportStream PlannerImportStreamer::stream(
    const QPointer<QObject>& owningObject, const QString& path, const QString& identity,
    const infrastructure::planner::SomethingQtImportSelection& selection,
    const application::tasks::CancellationToken& cancellation,
    const CommitTask& commitTask, const Progress& progress)
{
    return infrastructure::planner::SomethingQtImportReader::forEachTask(
        path, identity, selection, cancellation,
        [receiver = owningObject, commitTask, cancellation](domain::planner::PlannerTask task) mutable {
            if (!receiver || cancellation.isCancellationRequested()) return false;
            struct Ack final {
                QMutex mutex;
                QWaitCondition ready;
                bool done = false;
                bool keepGoing = false;
            };
            auto ack = std::make_shared<Ack>();
            const bool invoked = QMetaObject::invokeMethod(receiver.data(),
                [receiver, ack, task = std::move(task), commitTask, cancellation]() mutable {
                    const bool keepGoing = receiver && commitTask(std::move(task), cancellation);
                    QMutexLocker lock(&ack->mutex);
                    ack->keepGoing = keepGoing;
                    ack->done = true;
                    ack->ready.wakeAll();
                }, Qt::QueuedConnection);
            if (!invoked) return false;
            QMutexLocker lock(&ack->mutex);
            while (!ack->done && !cancellation.isCancellationRequested())
                ack->ready.wait(&ack->mutex, 50);
            return ack->done && ack->keepGoing;
        },
        [receiver = owningObject, progress](qint64 current, qint64 total) {
            if (!receiver) return;
            QMetaObject::invokeMethod(receiver.data(), [receiver, progress, current, total] {
                if (receiver && progress) progress(current, total);
            }, Qt::QueuedConnection);
        });
}

} // namespace devhub::presentation::overview::planner
