#include "PlannerController.h"

#include "PlannerGitActivityCoordinator.h"
#include "PlannerTaskEditorPayload.h"
#include "../../../application/git/GitExecutableLocator.h"
#include "../../../application/git/GitService.h"
#include "../../../application/settings/SettingsService.h"
#include "../../../application/workspaces/WorkspaceContext.h"
#include "../../../domain/planner/PlannerRules.h"

#include <QDate>
#include <QDesktopServices>
#include <QQmlEngine>
#include <QUrl>
#include <QSet>
#include <QRegularExpression>
#include <QUuid>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>

namespace devhub::presentation::overview::planner {
using domain::planner::PlannerStatus;
using domain::planner::PlannerTask;
using domain::planner::PlannerTaskFilter;

namespace {
const std::array<PlannerStatus, 5> Statuses{PlannerStatus::Backlog, PlannerStatus::Todo,
    PlannerStatus::InProgress, PlannerStatus::InReview, PlannerStatus::Done};
QString statusName(PlannerStatus status) { return domain::planner::plannerStatusName(status); }
QDate parseDate(const QVariant& value)
{ return PlannerTaskEditorPayload::parseDate(value); }
QString errorText(const auto& result)
{ return result.error().userMessage.isEmpty() ? QObject::tr("The Planner change could not be saved.") : result.error().userMessage; }

}

PlannerController::PlannerController(application::planner::PlannerService& service,
    application::settings::SettingsService& settings,
    application::workspaces::WorkspaceContext& workspaceContext, QObject* parent,
    application::tasks::TaskScheduler* scheduler,
    application::planner::TaskNoteLinkService* taskNoteLinks,
    application::planner::PlannerActivityService* activityService)
    : QObject(parent), m_service(service), m_settings(settings), m_workspaceContext(workspaceContext),
      m_scheduler(scheduler), m_taskNoteLinks(taskNoteLinks), m_activityService(activityService),
      m_tasks(), m_list(), m_calendar(), m_undated()
{
    // These models are value members (or QObject children) owned by this controller.
    // In particular, boardModel() returns a model through an invokable; Qt otherwise
    // may treat an unparented returned QObject as JavaScript-owned.
    QQmlEngine::setObjectOwnership(&m_tasks, QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(&m_list, QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(&m_calendar, QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(&m_undated, QQmlEngine::CppOwnership);
    m_list.setSourceModel(&m_tasks);
    m_calendar.setSourceModel(&m_tasks);
    m_undated.setSourceModel(&m_tasks);
    m_calendar.setDateFilter(QDate::currentDate().toString(Qt::ISODate));
    m_undated.setDateFilter({}, true);
    for (std::size_t i = 0; i < Statuses.size(); ++i) {
        m_board[i] = new PlannerTaskFilterModel(this);
        QQmlEngine::setObjectOwnership(m_board[i], QQmlEngine::CppOwnership);
        m_board[i]->setSourceModel(&m_tasks);
        m_board[i]->setStatusFilter(statusName(Statuses[i]));
    }
    m_gitActivityCoordinator = new PlannerGitActivityCoordinator(
        m_service, m_scheduler, m_activityService,
        [this]() -> std::optional<PlannerGitActivityWorkspace> {
            if (!hasWorkspace()) return std::nullopt;
            const auto& active = m_workspaceContext.activeWorkspace();
            if (!active) return std::nullopt;
            return PlannerGitActivityWorkspace{active->id().toString(), active->path().canonicalPath()};
        }, this);
    connect(m_gitActivityCoordinator, &PlannerGitActivityCoordinator::changed,
            this, &PlannerController::changed);
    connect(m_gitActivityCoordinator, &PlannerGitActivityCoordinator::failureRaised,
            this, &PlannerController::setFailure);
    connect(m_gitActivityCoordinator, &PlannerGitActivityCoordinator::activityChanged,
            this, &PlannerController::activityChanged);
    connect(&m_workspaceContext, &application::workspaces::WorkspaceContext::workspaceChanged,
            this, &PlannerController::workspaceChanged);
    m_filterReloadTimer.setSingleShot(true);
    m_filterReloadTimer.setInterval(160);
    connect(&m_filterReloadTimer, &QTimer::timeout, this, &PlannerController::reloadAfterMutation);
    if (m_workspaceContext.activeWorkspace()) {
        loadWorkspace(m_workspaceContext.activeWorkspace()->id().toString(),
                      m_workspaceContext.activeWorkspace()->displayName());
        m_workspacePath = m_workspaceContext.activeWorkspace()->path().canonicalPath();
        loadBranches();
    }
}

QString PlannerController::gitActivityStatus() const
{ return m_gitActivityCoordinator ? m_gitActivityCoordinator->status() : QString{}; }

QVariantList PlannerController::gitCommitSuggestions() const
{ return m_gitActivityCoordinator ? m_gitActivityCoordinator->suggestions() : QVariantList{}; }

std::optional<PlannerStatus> PlannerController::parseStatus(const QString& value)
{ return domain::planner::plannerStatusFromName(value); }

void PlannerController::workspaceChanged(const QString& id, const QString& absolutePath)
{
    m_branchTask.cancel();
    m_gitActivityCoordinator->clear(false);
    m_localBranches.clear();
    m_branchOptions.clear();
    m_branchStatus.clear();
    m_workspacePath = absolutePath;
    const auto active = m_workspaceContext.activeWorkspace();
    loadWorkspace(id, id.isEmpty() || !active ? QString{} : active->displayName());
    loadBranches();
}

void PlannerController::loadWorkspace(const QString& id, const QString& name)
{
    m_filterReloadTimer.stop();
    ++m_loadGeneration;
    m_tasks.clear();
    m_milestones.clear();
    m_error.clear();
    m_workspaceId = m_sessionAllowed ? id : QString{};
    m_workspaceName = m_sessionAllowed ? name : QString{};
    m_view = m_workspaceId.isEmpty() ? QStringLiteral("board")
        : m_settings.value(QStringLiteral("planner/view"), m_workspaceId).toString();
    if (m_view != QStringLiteral("board") && m_view != QStringLiteral("list") && m_view != QStringLiteral("calendar"))
        m_view = QStringLiteral("board");
    m_collapsed = !m_workspaceId.isEmpty() && m_settings.value(QStringLiteral("planner/collapsed"), m_workspaceId).toBool();
    if (!m_workspaceId.isEmpty()) reloadAfterMutation();
    emit changed();
}

void PlannerController::reloadAfterMutation()
{
    m_filterReloadTimer.stop();
    if (m_workspaceId.isEmpty() || !m_sessionAllowed) { m_tasks.clear(); emit changed(); return; }
    const QString workspace = m_workspaceId;
    const auto generation = m_loadGeneration;
    m_loading = true;
    emit changed();
    QVector<PlannerTask> all;
    PlannerTaskFilter filter;
    filter.searchText = m_searchText.trimmed();
    if (!m_statusFilter.isEmpty()) filter.status = parseStatus(m_statusFilter);
    if (!m_priorityFilter.isEmpty()) filter.priority = m_priorityFilter;
    if (m_completionFilter >= 0) filter.completed = m_completionFilter == 1;
    filter.milestoneId = m_milestoneFilter;
    filter.gitBranch = m_gitBranchFilter;
    filter.sourceType = m_originFilter;
    if (m_blockedFilter >= 0) filter.blocked = m_blockedFilter == 1;
    if (m_overdueFilter >= 0) filter.overdue = m_overdueFilter == 1;
    filter.tag = m_tagFilter.trimmed().toCaseFolded();
    filter.sort = domain::planner::PlannerSortField::BoardPosition;
    filter.limit = 200;
    int offset = 0;
    while (true) {
        filter.offset = offset;
        auto page = m_service.listTasks(workspace, filter);
        if (!page) { setFailure(errorText(page)); m_loading = false; emit changed(); return; }
        const int received = static_cast<int>(page.value().size());
        all += page.value();
        if (received < filter.limit) break;
        offset += received;
    }
    if (generation != m_loadGeneration || workspace != m_workspaceId) return;
    m_tasks.setTasks(std::move(all));
    loadMilestones();
    m_loading = false;
    m_error.clear();
    emit changed();
}

void PlannerController::loadMilestones()
{
    m_milestones.clear();
    if (m_workspaceId.isEmpty()) return;
    const auto result = m_service.listMilestones(m_workspaceId);
    if (!result) { setFailure(errorText(result)); return; }
    for (const auto& milestone : result.value()) {
        const int taskCount = milestone.taskCount;
        const int completedCount = milestone.completedTaskCount;
        m_milestones.append(QVariantMap{
            {QStringLiteral("id"), milestone.id}, {QStringLiteral("title"), milestone.title},
            {QStringLiteral("description"), milestone.description},
            {QStringLiteral("startDate"), milestone.startDate.isValid() ? milestone.startDate.toString(Qt::ISODate) : QString{}},
            {QStringLiteral("dueDate"), milestone.dueDate.isValid() ? milestone.dueDate.toString(Qt::ISODate) : QString{}},
            {QStringLiteral("completed"), milestone.completed}, {QStringLiteral("revision"), milestone.revision},
            {QStringLiteral("taskCount"), taskCount}, {QStringLiteral("completedTaskCount"), completedCount},
            {QStringLiteral("progress"), taskCount == 0 ? 0 : completedCount * 100 / taskCount}});
    }
}

void PlannerController::loadBranches()
{
    m_branchTask.cancel();
    const quint64 generation = ++m_branchGeneration;
    m_localBranches.clear();
    m_branchOptions.clear();
    m_branchLoading = false;
    m_branchStatus.clear();
    if (m_workspaceId.isEmpty() || m_workspacePath.isEmpty()) { emit changed(); return; }
    if (!m_scheduler) {
        m_branchStatus = tr("Git branch lookup is unavailable.");
        emit changed();
        return;
    }
    const QString path = m_workspacePath;
    const QString workspace = m_workspaceId;
    application::tasks::TaskRequest request;
    request.moduleKey = QStringLiteral("planner-git-branches");
    const QUuid workspaceUuid(workspace);
    if (!workspaceUuid.isNull()) request.workspaceId = workspaceUuid;
    request.generation = generation;
    m_branchLoading = true;
    m_branchStatus = tr("Reading local Git branches…");
    emit changed();
    m_branchTask = m_scheduler->submit<QStringList>(request,
        [path](const application::tasks::TaskContext& context) {
            application::git::GitExecutableLocator locator;
            auto executable = locator.locate();
            if (!executable)
                return shared::common::Result<QStringList>::failure(executable.error());
            application::git::GitService service{
                application::git::GitCommandRunner(executable.value().path)};
            auto branches = service.branches(path, false, context.cancellationToken);
            if (!branches)
                return shared::common::Result<QStringList>::failure(branches.error());
            QStringList names;
            for (const auto& branch : branches.value()) names.append(branch.name);
            names.removeDuplicates();
            names.sort(Qt::CaseInsensitive);
            return shared::common::Result<QStringList>::success(std::move(names));
        }, [this, generation, workspace](shared::common::TaskOutcome<QStringList> outcome) {
            if (generation != m_branchGeneration || workspace != m_workspaceId) return;
            m_branchLoading = false;
            if (std::holds_alternative<shared::common::OperationCancelled>(outcome)) {
                m_branchStatus = tr("Branch lookup cancelled.");
                emit changed();
                return;
            }
            auto result = std::get<shared::common::Result<QStringList>>(std::move(outcome));
            if (!result) {
                m_branchStatus = result.error().userMessage.isEmpty()
                    ? tr("Could not read Git branches.") : result.error().userMessage;
            } else {
                m_localBranches = std::move(result).value();
                for (const QString& branch : m_localBranches)
                    m_branchOptions.append(QVariantMap{{QStringLiteral("name"), branch},
                        {QStringLiteral("displayName"), branch}, {QStringLiteral("exists"), true}});
                m_branchStatus = m_localBranches.isEmpty()
                    ? tr("No local branches found.") : tr("%1 local branch(es) available.").arg(m_localBranches.size());
            }
            emit changed();
        });
}

void PlannerController::setSessionAllowed(bool allowed)
{
    if (m_sessionAllowed == allowed) return;
    m_sessionAllowed = allowed;
    ++m_loadGeneration;
    if (!allowed) {
        m_branchTask.cancel();
        m_gitActivityCoordinator->clear(false);
        ++m_branchGeneration;
        m_localBranches.clear(); m_branchOptions.clear(); m_branchStatus.clear(); m_branchLoading = false;
        m_tasks.clear(); m_workspaceId.clear(); m_workspaceName.clear(); m_milestones.clear();
        m_loading = false; m_error.clear(); emit changed(); return;
    }
    const auto active = m_workspaceContext.activeWorkspace();
    if (active) m_workspacePath = active->path().canonicalPath();
    loadWorkspace(active ? active->id().toString() : QString{}, active ? active->displayName() : QString{});
    loadBranches();
}

int PlannerController::totalCount() const { return static_cast<int>(m_tasks.tasks().size()); }
int PlannerController::inProgressCount() const
{ return static_cast<int>(std::count_if(m_tasks.tasks().cbegin(), m_tasks.tasks().cend(), [](const auto& task) { return task.status == PlannerStatus::InProgress; })); }
int PlannerController::completedCount() const
{ return static_cast<int>(std::count_if(m_tasks.tasks().cbegin(), m_tasks.tasks().cend(), [](const auto& task) { return task.completed; })); }
int PlannerController::overdueCount() const
{ return static_cast<int>(std::count_if(m_tasks.tasks().cbegin(), m_tasks.tasks().cend(), [](const auto& task) { return !task.completed && task.dueDate.isValid() && task.dueDate < QDate::currentDate(); })); }
int PlannerController::progressPercent() const { return totalCount() == 0 ? 0 : (completedCount() * 100 / totalCount()); }
QString PlannerController::nearestDeadline() const
{
    QDate nearest;
    for (const auto& task : m_tasks.tasks()) if (!task.completed && task.dueDate.isValid()
        && task.dueDate >= QDate::currentDate() && (!nearest.isValid() || task.dueDate < nearest)) nearest = task.dueDate;
    return nearest.isValid() ? nearest.toString(QStringLiteral("d MMM yyyy")) : tr("No upcoming deadline");
}

QAbstractItemModel* PlannerController::boardModel(const QString& status) const
{
    const auto parsed = parseStatus(status);
    if (!parsed) return nullptr;
    const auto index = std::find(Statuses.cbegin(), Statuses.cend(), *parsed);
    return index == Statuses.cend() ? nullptr : m_board[static_cast<std::size_t>(std::distance(Statuses.cbegin(), index))];
}
int PlannerController::statusCount(const QString& status) const
{
    const auto parsed = parseStatus(status); if (!parsed) return 0;
    return static_cast<int>(std::count_if(m_tasks.tasks().cbegin(), m_tasks.tasks().cend(), [parsed](const auto& task) { return task.status == *parsed; }));
}

void PlannerController::applyProxyFilters()
{
    auto apply = [&](PlannerTaskFilterModel* model) {
        model->setStatusFilter(m_statusFilter); model->setSearchText(m_searchText); model->setPriorityFilter(m_priorityFilter);
        model->setTagFilter(m_tagFilter); model->setCompletionFilter(m_completionFilter);
    };
    apply(&m_list); apply(&m_calendar); apply(&m_undated);
    for (auto* model : m_board) {
        model->setSearchText(m_searchText); model->setPriorityFilter(m_priorityFilter);
        model->setTagFilter(m_tagFilter); model->setCompletionFilter(m_completionFilter);
    }
    m_calendar.setDateFilter(m_selectedDate);
    m_undated.setDateFilter({}, true);
}

void PlannerController::scheduleFilterReload()
{
    if (!m_workspaceId.isEmpty() && m_sessionAllowed) m_filterReloadTimer.start();
}

void PlannerController::setView(const QString& value)
{
    if (value != QStringLiteral("board") && value != QStringLiteral("list") && value != QStringLiteral("calendar")) return;
    m_view = value;
    if (!m_workspaceId.isEmpty()) {
        const auto result = m_settings.setValue(QStringLiteral("planner/view"), value, m_workspaceId);
        if (!result) setFailure(errorText(result));
    }
    emit changed();
}
void PlannerController::setCollapsed(bool value)
{
    m_collapsed = value;
    if (!m_workspaceId.isEmpty()) {
        const auto result = m_settings.setValue(QStringLiteral("planner/collapsed"), value, m_workspaceId);
        if (!result) setFailure(errorText(result));
    }
    emit changed();
}
void PlannerController::setSearchText(const QString& value) { m_searchText = value; applyProxyFilters(); scheduleFilterReload(); }
void PlannerController::setStatusFilter(const QString& value) { m_statusFilter = value; applyProxyFilters(); scheduleFilterReload(); }
void PlannerController::setPriorityFilter(const QString& value) { m_priorityFilter = value; applyProxyFilters(); scheduleFilterReload(); }
void PlannerController::setCompletionFilter(int value) { m_completionFilter = value; applyProxyFilters(); scheduleFilterReload(); }
void PlannerController::setTagFilter(const QString& value) { m_tagFilter = value; applyProxyFilters(); scheduleFilterReload(); }
void PlannerController::setMilestoneFilter(const QString& value) { m_milestoneFilter = value; scheduleFilterReload(); }
void PlannerController::setGitBranchFilter(const QString& value) { m_gitBranchFilter = value; scheduleFilterReload(); }
void PlannerController::setBlockedFilter(int value) { m_blockedFilter = value; scheduleFilterReload(); }
void PlannerController::setOverdueFilter(int value) { m_overdueFilter = value; scheduleFilterReload(); }
void PlannerController::setOriginFilter(const QString& value) { m_originFilter = value; scheduleFilterReload(); }
void PlannerController::setSelectedDate(const QString& value)
{
    const auto date = QDate::fromString(value, Qt::ISODate);
    if (!date.isValid()) return;
    m_selectedDate = date.toString(Qt::ISODate); m_calendar.setDateFilter(m_selectedDate); emit changed();
}
void PlannerController::sortList(const QString& field, bool descending)
{
    const QHash<QString, int> roles{{QStringLiteral("title"),PlannerTaskModel::TitleRole},
        {QStringLiteral("priority"),PlannerTaskModel::PriorityRole}, {QStringLiteral("dueDate"),PlannerTaskModel::DueDateRole},
        {QStringLiteral("status"),PlannerTaskModel::StatusRole}, {QStringLiteral("difficulty"),PlannerTaskModel::DifficultyRole},
        {QStringLiteral("createdAt"),PlannerTaskModel::CreatedAtRole},
        {QStringLiteral("completed"),PlannerTaskModel::CompletedRole}};
    if (roles.contains(field)) m_list.setSortField(roles.value(field), descending ? Qt::DescendingOrder : Qt::AscendingOrder);
}

QVariantMap PlannerController::taskDetails(const QString& id) const
{
    const int row = [&] { for (int i = 0; i < m_tasks.rowCount(); ++i) if (m_tasks.index(i,0).data(PlannerTaskModel::IdRole).toString() == id) return i; return -1; }();
    const auto* task = taskById(id);
    if (!task) return {};
    PlannerTaskModel detached;
    const PlannerTaskModel* model = &m_tasks;
    int modelRow = row;
    if (row < 0) {
        detached.setTasks({*task});
        model = &detached;
        modelRow = 0;
    }
    const auto index = model->index(modelRow, 0);
    QVariantMap values;
    const auto roleNames = model->roleNames();
    for (auto it = roleNames.cbegin(); it != roleNames.cend(); ++it)
        values.insert(QString::fromUtf8(it.value()), index.data(it.key()));
    values.insert(QStringLiteral("workspaceId"), task->workspaceId);
    values.insert(QStringLiteral("gitBranchExists"), branchExists(values.value(QStringLiteral("gitBranch")).toString()));
    values.insert(QStringLiteral("serviceName"), QString{});
    values.insert(QStringLiteral("linkedServiceAvailable"), false);
    for (const QVariant& option : m_serviceOptions) {
        const QVariantMap service = option.toMap();
        if (service.value(QStringLiteral("id")).toString() == task->linkedServiceId) {
            values.insert(QStringLiteral("serviceName"), service.value(QStringLiteral("name")).toString());
            values.insert(QStringLiteral("linkedServiceAvailable"), hasWorkspace()
                && task->workspaceId == m_workspaceId);
            break;
        }
    }
    values.insert(QStringLiteral("buildProfileName"), QString{});
    values.insert(QStringLiteral("linkedBuildProfileAvailable"), false);
    for (const QVariant& option : m_buildProfileOptions) {
        const QVariantMap profile = option.toMap();
        if (profile.value(QStringLiteral("id")).toString() == task->linkedBuildProfileId
            && !profile.value(QStringLiteral("testAction")).toBool()) {
            values.insert(QStringLiteral("buildProfileName"), profile.value(QStringLiteral("name")).toString());
            values.insert(QStringLiteral("linkedBuildProfileAvailable"), hasWorkspace()
                && task->workspaceId == m_workspaceId);
            break;
        }
    }
    values.insert(QStringLiteral("testProfileName"), QString{});
    values.insert(QStringLiteral("linkedTestProfileAvailable"), false);
    for (const QVariant& option : m_buildProfileOptions) {
        const QVariantMap profile = option.toMap();
        if (profile.value(QStringLiteral("id")).toString() == task->linkedTestProfileId
            && profile.value(QStringLiteral("testAction")).toBool()) {
            values.insert(QStringLiteral("testProfileName"), profile.value(QStringLiteral("name")).toString());
            values.insert(QStringLiteral("linkedTestProfileAvailable"), hasWorkspace()
                && task->workspaceId == m_workspaceId);
            break;
        }
    }
    values.insert(QStringLiteral("actionRuns"), actionRuns(id));
    return values;
}

QString PlannerController::taskReferenceForTask(const QString& taskId) const
{
    if (!hasWorkspace()) return {};
    const auto* task = taskById(taskId);
    return task && task->workspaceId == m_workspaceId
        ? application::planner::PlannerActivityService::taskReference(taskId) : QString{};
}

QVariantList PlannerController::activityEvents(const QString& taskId, const QString& filter) const
{
    if (!hasWorkspace() || !m_activityService || !taskById(taskId) || taskById(taskId)->workspaceId != m_workspaceId)
        return {};
    auto events = m_activityService->listEvents(m_workspaceId, taskId, 100, 0);
    if (!events) return {};
    QVariantList rows;
    auto matches = [&filter](const QString& type, const QString& origin) {
        if (filter == QStringLiteral("git")) return type.startsWith(QStringLiteral("git.")) || type.startsWith(QStringLiteral("pr."));
        if (filter == QStringLiteral("task")) return type.startsWith(QStringLiteral("task.")) || type.startsWith(QStringLiteral("note."));
        if (filter == QStringLiteral("services")) return origin == QStringLiteral("service");
        if (filter == QStringLiteral("builds")) return type.startsWith(QStringLiteral("build."))
            || type.startsWith(QStringLiteral("test.")) || type.startsWith(QStringLiteral("buildtest."));
        return true;
    };
    for (const auto& event : events.value()) {
        if (!matches(event.eventType, event.origin)) continue;
        rows.append(QVariantMap{{QStringLiteral("id"), event.id}, {QStringLiteral("eventType"), event.eventType},
            {QStringLiteral("occurredAt"), event.occurredAtUtc.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))},
            {QStringLiteral("observedAt"), event.observedAtUtc.isValid() ? event.observedAtUtc.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")) : QString{}},
            {QStringLiteral("origin"), event.origin}, {QStringLiteral("description"), event.description},
            {QStringLiteral("metadata"), event.metadataJson}, {QStringLiteral("externalRefType"), event.externalRefType},
            {QStringLiteral("externalRefId"), event.externalRefId}});
    }
    if (filter == QStringLiteral("all") || filter == QStringLiteral("services")) {
        const auto runs = m_service.listActionRuns(m_workspaceId, taskId, 20);
        if (runs) for (const auto& run : runs.value()) {
            const QString status = !run.finishedAtUtc.isValid() ? tr("Starting")
                : run.succeeded.value_or(false) ? tr("Succeeded") : tr("Failed");
            const QString when = (run.finishedAtUtc.isValid() ? run.finishedAtUtc : run.startedAtUtc)
                .toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
            rows.append(QVariantMap{{QStringLiteral("id"), QStringLiteral("service:%1").arg(run.id)},
                {QStringLiteral("eventType"), QStringLiteral("service.action")},
                {QStringLiteral("occurredAt"), when}, {QStringLiteral("origin"), QStringLiteral("service")},
                {QStringLiteral("description"), tr("Saved service action · %1 · %2").arg(run.actionId, status)},
                {QStringLiteral("metadata"), run.errorSummary}, {QStringLiteral("externalRefType"), QStringLiteral("service")},
                {QStringLiteral("externalRefId"), run.actionId}, {QStringLiteral("logReference"), run.logReference}});
        }
    }
    std::sort(rows.begin(), rows.end(), [](const QVariant& left, const QVariant& right) {
        return left.toMap().value(QStringLiteral("occurredAt")).toString()
            > right.toMap().value(QStringLiteral("occurredAt")).toString();
    });
    if (rows.size() > 50) rows = rows.mid(0, 50);
    return rows;
}

QVariantList PlannerController::gitCommitAssociations(const QString& taskId) const
{
    if (!hasWorkspace() || !m_activityService || !taskById(taskId) || taskById(taskId)->workspaceId != m_workspaceId)
        return {};
    const auto links = m_activityService->listGitCommits(m_workspaceId, taskId);
    if (!links) return {};
    QVariantList rows;
    for (const auto& link : links.value())
        rows.append(QVariantMap{{QStringLiteral("sha"),link.commitSha},
            {QStringLiteral("shortSha"),link.commitSha.left(12)}, {QStringLiteral("subject"),link.subject},
            {QStringLiteral("source"),link.associationSource}, {QStringLiteral("branch"),link.branchName},
            {QStringLiteral("authoredAt"),link.authoredAtUtc.isValid() ? link.authoredAtUtc.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")) : QString{}},
            {QStringLiteral("committedAt"),link.committedAtUtc.isValid() ? link.committedAtUtc.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")) : QString{}},
            {QStringLiteral("observedAt"),link.observedAtUtc.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))},
            {QStringLiteral("availability"),link.availability}});
    return rows;
}

void PlannerController::refreshGitActivity(const QString& taskId, bool browseLocalCommits)
{
    if (m_gitActivityCoordinator) m_gitActivityCoordinator->refresh(taskId, browseLocalCommits);
}

bool PlannerController::linkSuggestedGitCommit(const QString& taskId, const QString& sha)
{
    return m_gitActivityCoordinator
        && m_gitActivityCoordinator->linkSuggestedCommit(taskId, sha);
}

bool PlannerController::linkSuggestedGitCommits(const QString& taskId, const QVariantList& shas)
{
    if (shas.isEmpty()) return false;
    for (const QVariant& value : shas) {
        if (!linkSuggestedGitCommit(taskId, value.toString())) return false;
    }
    return true;
}

bool PlannerController::unlinkGitCommit(const QString& taskId, const QString& sha)
{
    return m_gitActivityCoordinator && m_gitActivityCoordinator->unlinkCommit(taskId, sha);
}

void PlannerController::openGitCommit(const QString& taskId, const QString& sha)
{
    if (!hasWorkspace() || sha.isEmpty() || !taskById(taskId) || taskById(taskId)->workspaceId != m_workspaceId) return;
    const auto links = m_activityService ? m_activityService->listGitCommits(m_workspaceId, taskId)
        : shared::common::Result<QVector<domain::planner::PlannerGitCommitAssociation>>::failure(
            domain::errors::AppError::failure(domain::errors::ErrorCode::InvalidArgument,
                domain::errors::ErrorCategory::Workspace, tr("Git commit history is unavailable."), {},
                QStringLiteral("open Planner Git commit")));
    if (!links || std::none_of(links.value().cbegin(), links.value().cend(),
        [&sha](const auto& row) { return row.commitSha == sha; })) return;
    emit openGitCommitRequested(sha);
}

QVariantList PlannerController::linkedNotes(const QString& taskId)
{
    if (!hasWorkspace() || !m_taskNoteLinks) return {};
    const auto result = m_taskNoteLinks->linkedNotesForTask(m_workspaceId, taskId);
    if (!result) { setFailure(errorText(result)); return {}; }
    QVariantList values;
    for (const auto& note : result.value()) {
        values.append(QVariantMap{{QStringLiteral("noteId"), note.noteId},
            {QStringLiteral("title"), note.title}, {QStringLiteral("folderPath"), note.folderPath},
            {QStringLiteral("tags"), note.tags}, {QStringLiteral("trashed"), note.trashed},
            {QStringLiteral("available"), !note.trashed}});
    }
    return values;
}

QVariantList PlannerController::searchNotesForLink(const QString& taskId, const QString& query)
{
    if (!hasWorkspace() || !m_taskNoteLinks) return {};
    const auto result = m_taskNoteLinks->searchNotes(m_workspaceId, taskId, query);
    if (!result) { setFailure(errorText(result)); return {}; }
    QVariantList values;
    for (const auto& note : result.value()) {
        values.append(QVariantMap{{QStringLiteral("noteId"), note.noteId},
            {QStringLiteral("title"), note.title}, {QStringLiteral("folderPath"), note.folderPath},
            {QStringLiteral("tags"), note.tags}, {QStringLiteral("alreadyLinked"), note.alreadyLinked},
            {QStringLiteral("available"), true}});
    }
    return values;
}

bool PlannerController::linkNoteToTask(const QString& taskId, const QString& noteId)
{
    if (!hasWorkspace() || !m_taskNoteLinks || !taskById(taskId)) {
        setFailure(tr("Sign in and select the task's workspace before linking a note."));
        return false;
    }
    const auto result = m_taskNoteLinks->link(m_workspaceId, taskId, noteId);
    if (!result) { setFailure(errorText(result)); return false; }
    clearError();
    emit taskNoteLinksChanged(m_workspaceId, taskId, noteId);
    emit changed();
    return true;
}

bool PlannerController::unlinkNoteFromTask(const QString& taskId, const QString& noteId)
{
    if (!hasWorkspace() || !m_taskNoteLinks || !taskById(taskId)) {
        setFailure(tr("Sign in and select the task's workspace before unlinking a note."));
        return false;
    }
    const auto result = m_taskNoteLinks->unlink(m_workspaceId, taskId, noteId);
    if (!result) { setFailure(errorText(result)); return false; }
    clearError();
    emit taskNoteLinksChanged(m_workspaceId, taskId, noteId);
    emit changed();
    return true;
}

bool PlannerController::openLinkedNote(const QString& taskId, const QString& noteId)
{
    if (!hasWorkspace() || !m_taskNoteLinks || !taskById(taskId)) {
        setFailure(tr("Sign in and select the task's workspace before opening its note."));
        return false;
    }
    const auto linked = m_taskNoteLinks->linkedNotesForTask(m_workspaceId, taskId);
    if (!linked) { setFailure(errorText(linked)); return false; }
    const auto found = std::find_if(linked.value().cbegin(), linked.value().cend(),
        [&noteId](const application::planner::LinkedNote& note) { return note.noteId == noteId; });
    if (found == linked.value().cend()) {
        setFailure(tr("This note is no longer linked to the selected task."));
        return false;
    }
    if (found->trashed) {
        setFailure(tr("Restore this note from Notes trash before opening it."));
        return false;
    }
    clearError();
    emit openLinkedNoteRequested(m_workspaceId, taskId, noteId);
    return true;
}

void PlannerController::requestCreateAndLinkNote(const QString& taskId)
{
    if (!hasWorkspace() || !taskById(taskId)) {
        setFailure(tr("Sign in and select the task's workspace before creating a linked note."));
        return;
    }
    clearError();
    emit createAndLinkNoteRequested(m_workspaceId, taskId);
}

void PlannerController::setServiceOptions(QVariantList options)
{
    QVariantList safe;
    QSet<QString> ids;
    for (const QVariant& value : options) {
        const QVariantMap row = value.toMap();
        const QString id = row.value(QStringLiteral("id")).toString().trimmed();
        const QString name = row.value(QStringLiteral("name")).toString().trimmed();
        if (id.isEmpty() || QUuid::fromString(id).isNull() || name.isEmpty() || ids.contains(id)) continue;
        ids.insert(id);
        safe.append(QVariantMap{{QStringLiteral("id"), id}, {QStringLiteral("name"), name}});
        if (safe.size() >= 100) break;
    }
    m_serviceOptions = std::move(safe);
    emit changed();
}

void PlannerController::setBuildProfileOptions(QVariantList options)
{
    QVariantList safe;
    QSet<QString> ids;
    for (const QVariant& value : options) {
        const QVariantMap row = value.toMap();
        const QString id = row.value(QStringLiteral("id")).toString().trimmed();
        const QString name = row.value(QStringLiteral("name")).toString().trimmed();
        if (id.isEmpty() || QUuid::fromString(id).isNull() || name.isEmpty() || ids.contains(id)) continue;
        ids.insert(id);
        safe.append(QVariantMap{{QStringLiteral("id"), id}, {QStringLiteral("name"), name},
            {QStringLiteral("testAction"), row.value(QStringLiteral("testAction")).toBool()},
            {QStringLiteral("runner"), row.value(QStringLiteral("runner")).toInt()}});
        if (safe.size() >= 100) break;
    }
    m_buildProfileOptions = std::move(safe);
    emit changed();
}

void PlannerController::recordBuildTestActivity(const QString& workspaceId, const QString& taskId,
                                                const QString& runId, const QVariantMap& runMetadata)
{
    if (!m_activityService || workspaceId.isEmpty() || taskId.isEmpty() || runId.isEmpty()) return;
    const QString status = runMetadata.value(QStringLiteral("status")).toString();
    const QString profile = runMetadata.value(QStringLiteral("profileName")).toString();
    const QString summary = runMetadata.value(QStringLiteral("summary")).toString().left(1000);
    domain::planner::PlannerActivityEvent event;
    event.workspaceId = workspaceId;
    event.taskId = taskId;
    event.eventType = QStringLiteral("buildtest.completed");
    event.origin = QStringLiteral("buildtest");
    event.description = tr("%1 · %2").arg(profile, status).left(512);
    event.metadataJson = QString::fromUtf8(QJsonDocument(QJsonObject::fromVariantMap({
        {QStringLiteral("profileName"), profile},
        {QStringLiteral("runner"), runMetadata.value(QStringLiteral("runner"))},
        {QStringLiteral("status"), status},
        {QStringLiteral("exitCode"), runMetadata.value(QStringLiteral("exitCode"))},
        {QStringLiteral("durationMilliseconds"), runMetadata.value(QStringLiteral("durationMilliseconds"))},
        {QStringLiteral("totalTests"), runMetadata.value(QStringLiteral("totalTests"))},
        {QStringLiteral("passedTests"), runMetadata.value(QStringLiteral("passedTests"))},
        {QStringLiteral("failedTests"), runMetadata.value(QStringLiteral("failedTests"))},
        {QStringLiteral("skippedTests"), runMetadata.value(QStringLiteral("skippedTests"))},
        {QStringLiteral("summary"), summary}})).toJson(QJsonDocument::Compact));
    event.externalRefType = QStringLiteral("buildtest-run");
    event.externalRefId = runId;
    const auto recorded = m_activityService->recordEvent(std::move(event));
    if (recorded && workspaceId == m_workspaceId)
        emit activityChanged(taskId);
}

void PlannerController::notifyTaskNoteLinkChanged(const QString& workspaceId,
    const QString& taskId, const QString& noteId)
{
    if (hasWorkspace() && workspaceId == m_workspaceId)
        emit taskNoteLinksChanged(workspaceId, taskId, noteId);
}

void PlannerController::notifyWorkspaceNotesChanged(const QString& workspaceId)
{
    if (hasWorkspace() && workspaceId == m_workspaceId)
        emit workspaceNoteMetadataChanged(workspaceId);
}

QVariantList PlannerController::actionRuns(const QString& taskId) const
{
    if (!hasWorkspace() || taskId.isEmpty()) return {};
    const auto runs = m_service.listActionRuns(m_workspaceId, taskId, 20);
    if (!runs) return {};
    QVariantList rows;
    for (const auto& run : runs.value()) {
        const QString status = !run.finishedAtUtc.isValid() ? tr("Starting")
            : run.succeeded.value_or(false) ? tr("Started") : tr("Failed");
        rows.append(QVariantMap{{QStringLiteral("id"), run.id},
            {QStringLiteral("actionId"), run.actionId}, {QStringLiteral("status"), status},
            {QStringLiteral("succeeded"), run.succeeded.value_or(false)},
            {QStringLiteral("finished"), run.finishedAtUtc.isValid()},
            {QStringLiteral("startedAt"), run.startedAtUtc.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))},
            {QStringLiteral("durationMs"), run.durationMilliseconds},
            {QStringLiteral("errorSummary"), run.errorSummary},
            {QStringLiteral("logReference"), run.logReference}});
    }
    return rows;
}

void PlannerController::openWorkspaceFolder()
{ if (hasWorkspace()) emit openWorkspaceFolderRequested(m_workspaceId); }
void PlannerController::openWorkspaceNotes()
{ if (hasWorkspace()) emit openWorkspaceNotesRequested(m_workspaceId); }
void PlannerController::openGitModule()
{ if (hasWorkspace()) emit openGitModuleRequested(m_workspaceId); }

void PlannerController::openLinkedService(const QString& taskId)
{
    const auto* task = hasWorkspace() ? taskById(taskId) : nullptr;
    if (!task || task->workspaceId != m_workspaceId || task->linkedServiceId.isEmpty()) return;
    for (const QVariant& value : m_serviceOptions)
        if (value.toMap().value(QStringLiteral("id")).toString() == task->linkedServiceId) {
            emit openLinkedServiceRequested(m_workspaceId, task->linkedServiceId); return;
        }
    setFailure(tr("The linked service is unavailable in this workspace. Choose a configured service in task details."));
}

void PlannerController::openLinkedServiceLogs(const QString& taskId)
{
    const auto* task = hasWorkspace() ? taskById(taskId) : nullptr;
    if (!task || task->workspaceId != m_workspaceId || task->linkedServiceId.isEmpty()) return;
    for (const QVariant& value : m_serviceOptions)
        if (value.toMap().value(QStringLiteral("id")).toString() == task->linkedServiceId) {
            emit openLinkedServiceLogsRequested(m_workspaceId, task->linkedServiceId); return;
        }
    setFailure(tr("The linked service is unavailable in this workspace."));
}

void PlannerController::startLinkedService(const QString& taskId)
{
    const auto* task = hasWorkspace() ? taskById(taskId) : nullptr;
    if (!task || task->workspaceId != m_workspaceId || task->linkedServiceId.isEmpty()) {
        setFailure(tr("This task has no available configured service.")); return;
    }
    const QString serviceId = task->linkedServiceId;
    const bool configured = std::any_of(m_serviceOptions.cbegin(), m_serviceOptions.cend(), [&serviceId](const QVariant& value) {
        return value.toMap().value(QStringLiteral("id")).toString() == serviceId;
    });
    if (!configured) { setFailure(tr("The linked service is unavailable in this workspace.")); return; }
    emit startLinkedServiceRequested(m_workspaceId, taskId, serviceId);
}

void PlannerController::cancelLinkedServiceStart(const QString& taskId)
{
    const auto* task = hasWorkspace() ? taskById(taskId) : nullptr;
    if (task && task->workspaceId == m_workspaceId && !task->linkedServiceId.isEmpty())
        emit cancelLinkedServiceStartRequested(m_workspaceId, taskId, task->linkedServiceId);
}

void PlannerController::runLinkedBuildProfile(const QString& taskId)
{
    const auto* task = hasWorkspace() ? taskById(taskId) : nullptr;
    if (!task || task->workspaceId != m_workspaceId || task->linkedBuildProfileId.isEmpty()) {
        setFailure(tr("This task has no linked build profile.")); return;
    }
    for (const QVariant& value : m_buildProfileOptions) {
        const QVariantMap profile = value.toMap();
        if (profile.value(QStringLiteral("id")).toString() != task->linkedBuildProfileId) continue;
        if (profile.value(QStringLiteral("testAction")).toBool()) {
            setFailure(tr("The linked profile is a test profile. Use Run Associated Tests.")); return;
        }
        emit runLinkedBuildProfileRequested(m_workspaceId, taskId, task->linkedBuildProfileId, false);
        return;
    }
    setFailure(tr("The linked build profile is unavailable in the active workspace."));
}

void PlannerController::runLinkedTestProfile(const QString& taskId)
{
    const auto* task = hasWorkspace() ? taskById(taskId) : nullptr;
    if (!task || task->workspaceId != m_workspaceId || task->linkedTestProfileId.isEmpty()) {
        setFailure(tr("This task has no linked test profile.")); return;
    }
    for (const QVariant& value : m_buildProfileOptions) {
        const QVariantMap profile = value.toMap();
        if (profile.value(QStringLiteral("id")).toString() != task->linkedTestProfileId) continue;
        if (!profile.value(QStringLiteral("testAction")).toBool()) {
            setFailure(tr("The linked profile is a build profile. Choose a test profile in the task editor.")); return;
        }
        emit runLinkedBuildProfileRequested(m_workspaceId, taskId, task->linkedTestProfileId, true);
        return;
    }
    setFailure(tr("The linked test profile is unavailable in the active workspace."));
}

void PlannerController::viewLastBuildTestResult(const QString& taskId)
{
    const auto* task = hasWorkspace() ? taskById(taskId) : nullptr;
    if (!task || task->workspaceId != m_workspaceId
        || (task->linkedBuildProfileId.isEmpty() && task->linkedTestProfileId.isEmpty())) {
        setFailure(tr("This task has no linked build or test profile.")); return;
    }
    emit viewLastBuildTestResultRequested(m_workspaceId, taskId);
}

std::optional<domain::planner::PlannerActionRun> PlannerController::beginLinkedServiceAction(
    const QString& taskId, const QString& serviceId, const QString& logReference)
{
    if (!hasWorkspace()) { setFailure(tr("Sign in and select a workspace before starting a Planner service.")); return std::nullopt; }
    const auto* task = taskById(taskId);
    if (!task || task->workspaceId != m_workspaceId || task->linkedServiceId != serviceId) {
        setFailure(tr("The task or linked service changed. Reload task details and try again.")); return std::nullopt;
    }
    const bool configured = std::any_of(m_serviceOptions.cbegin(), m_serviceOptions.cend(), [&serviceId](const QVariant& value) {
        return value.toMap().value(QStringLiteral("id")).toString() == serviceId;
    });
    if (!configured) { setFailure(tr("The linked service is unavailable in this workspace.")); return std::nullopt; }
    auto result = m_service.beginActionRun(m_workspaceId, taskId,
        QStringLiteral("service.start:%1").arg(serviceId), logReference);
    if (!result) { setFailure(errorText(result)); return std::nullopt; }
    return std::move(result).value();
}

bool PlannerController::finishActionRun(const domain::planner::PlannerActionRun& run, bool succeeded,
                                        const QString& errorSummary)
{
    const auto result = m_service.finishActionRun(run.workspaceId, run.taskId, run.id, succeeded, errorSummary);
    if (!result) { setFailure(errorText(result)); return false; }
    emit actionRunsChanged(run.taskId);
    if (run.workspaceId == m_workspaceId) emit changed();
    return true;
}

void PlannerController::requestCreateTask()
{ if (hasWorkspace()) emit createTaskRequested(); }
void PlannerController::requestFocusSearch()
{ if (hasWorkspace()) emit focusSearchRequested(); }
void PlannerController::requestOpenTask(const QString& taskId)
{ if (hasWorkspace() && taskById(taskId)) emit openTaskDetailsRequested(taskId); }

bool PlannerController::branchExists(const QString& branch) const
{
    return !branch.isEmpty() && m_localBranches.contains(branch);
}

QVariantList PlannerController::branchOptionsForTask(const QString& taskId) const
{
    QVariantList options{QVariantMap{{QStringLiteral("name"), QString{}},
        {QStringLiteral("displayName"), tr("No branch")}, {QStringLiteral("exists"), true}}};
    for (const QString& branch : m_localBranches)
        options.append(QVariantMap{{QStringLiteral("name"), branch},
            {QStringLiteral("displayName"), branch}, {QStringLiteral("exists"), true}});
    const auto* task = taskById(taskId);
    if (task && !task->gitBranch.isEmpty() && !m_localBranches.contains(task->gitBranch))
        options.append(QVariantMap{{QStringLiteral("name"), task->gitBranch},
            {QStringLiteral("displayName"), tr("%1 (missing)").arg(task->gitBranch)},
            {QStringLiteral("exists"), false}});
    return options;
}

void PlannerController::openGitBranch(const QString& branch)
{
    if (branch.trimmed().isEmpty()) return;
    if (!branchExists(branch))
        m_branchStatus = tr("Branch ‘%1’ is not present in this workspace.").arg(branch);
    emit openGitBranchRequested(branch);
    emit changed();
}

bool PlannerController::openGitHubUrl(const QString& url)
{
    const auto valid = m_service.validateGitHubUrl(url.trimmed());
    if (!valid) { setFailure(errorText(valid)); return false; }
    if (url.trimmed().isEmpty()) return false;
    if (!QDesktopServices::openUrl(QUrl(url.trimmed(), QUrl::StrictMode))) {
        setFailure(tr("DevHub could not open this GitHub link."));
        return false;
    }
    m_error.clear();
    emit changed();
    return true;
}

QVariantList PlannerController::dependencyChoices(const QString& exclude) const
{
    QVariantList choices;
    if (m_workspaceId.isEmpty()) return choices;
    PlannerTaskFilter filter;
    filter.limit = 200;
    int offset = 0;
    while (true) {
        filter.offset = offset;
        const auto page = m_service.listTasks(m_workspaceId, filter);
        if (!page) return {};
        for (const auto& task : page.value()) if (task.id != exclude)
            choices.append(QVariantMap{{QStringLiteral("taskId"), task.id},
                {QStringLiteral("title"), task.completed ? tr("%1 (complete)").arg(task.title) : task.title}});
        const int received = static_cast<int>(page.value().size());
        if (received < filter.limit) break;
        offset += received;
    }
    return choices;
}

int PlannerController::countForDate(const QString& isoDate) const
{
    if (!QDate::fromString(isoDate, Qt::ISODate).isValid()) return 0;
    int count = 0;
    for (const auto& task : m_tasks.tasks()) {
        if (task.dueDate.toString(Qt::ISODate) != isoDate) continue;
        if (!m_statusFilter.isEmpty() && statusName(task.status) != m_statusFilter) continue;
        if (!m_priorityFilter.isEmpty() && task.priority != m_priorityFilter) continue;
        if (m_completionFilter >= 0 && task.completed != (m_completionFilter == 1)) continue;
        if (!m_tagFilter.isEmpty() && std::none_of(task.tags.cbegin(), task.tags.cend(), [this](const auto& tag) { return tag.toCaseFolded().contains(m_tagFilter.trimmed().toCaseFolded()); })) continue;
        if (!m_searchText.trimmed().isEmpty()) {
            const auto search = m_searchText.trimmed().toCaseFolded();
            bool found = task.title.toCaseFolded().contains(search) || task.description.toCaseFolded().contains(search)
                || task.gitBranch.toCaseFolded().contains(search);
            for (const auto& tag : task.tags) found = found || tag.toCaseFolded().contains(search);
            if (!found) continue;
        }
        ++count;
    }
    return count;
}

const PlannerTask* PlannerController::taskById(const QString& id) const
{
    if (const auto* loaded = m_tasks.taskById(id)) return loaded;
    if (m_workspaceId.isEmpty() || id.isEmpty()) return nullptr;
    auto task = m_service.getTask(m_workspaceId, id);
    if (!task) return nullptr;
    m_taskScratch = std::move(task).value();
    return &m_taskScratch;
}
void PlannerController::setFailure(const QString& message) { m_error = message; emit changed(); }
void PlannerController::clearError() { if (!m_error.isEmpty()) { m_error.clear(); emit changed(); } }
void PlannerController::refresh() { reloadAfterMutation(); }

bool PlannerController::saveTask(const QVariantMap& values)
{
    if (!hasWorkspace()) { setFailure(tr("Select a workspace before editing Planner tasks.")); return false; }
    const QString id = values.value(QStringLiteral("taskId")).toString();
    const PlannerTask* existing = id.isEmpty() ? nullptr : taskById(id);
    if (!id.isEmpty() && !existing) { setFailure(tr("This task is no longer available. Reload the workspace and try again.")); return false; }
    QString conversionError;
    auto payload = PlannerTaskEditorPayload::convert(values, existing, m_serviceOptions,
        m_buildProfileOptions, [this](const QString& branch) { return branchExists(branch); }, conversionError);
    if (!payload) { setFailure(conversionError); return false; }
    const auto saved = m_service.saveTask(m_workspaceId, std::move(payload->task), payload->expectedRevision);
    if (!saved) { setFailure(errorText(saved)); return false; }
    reloadAfterMutation();
    emit activityChanged(saved.value().id);
    return true;
}

bool PlannerController::removeTask(const QString& id)
{
    const auto* task = taskById(id);
    if (!task || !hasWorkspace()) return false;
    auto result = m_service.removeTask(m_workspaceId, id, task->revision);
    if (!result) { setFailure(errorText(result)); reloadAfterMutation(); return false; }
    m_error.clear(); reloadAfterMutation(); return true;
}

bool PlannerController::setTaskCompleted(const QString& id, bool completed)
{
    const auto* task = taskById(id);
    if (!task || !hasWorkspace()) return false;
    auto result = m_service.setCompleted(m_workspaceId, id, task->revision, completed);
    if (!result) { setFailure(errorText(result)); reloadAfterMutation(); return false; }
    m_error.clear(); reloadAfterMutation(); return true;
}

bool PlannerController::reorderStatus(const QString& status, const QString& movedToEnd)
{
    const auto parsed = parseStatus(status); if (!parsed) return false;
    QVector<const PlannerTask*> group;
    for (const auto& task : m_tasks.tasks()) if (task.status == *parsed && task.id != movedToEnd) group.append(&task);
    std::sort(group.begin(), group.end(), [](const auto* a, const auto* b) { return a->boardPosition == b->boardPosition ? a->createdAtUtc < b->createdAtUtc : a->boardPosition < b->boardPosition; });
    QStringList ids; QVector<qint64> revisions;
    for (const auto* task : group) { ids.append(task->id); revisions.append(task->revision); }
    if (!movedToEnd.isEmpty()) {
        const auto* moved = taskById(movedToEnd); if (!moved || moved->status != *parsed) return false;
        ids.append(moved->id); revisions.append(moved->revision);
    }
    auto result = m_service.reorderTasks(m_workspaceId, ids, revisions, *parsed);
    if (!result) { setFailure(errorText(result)); reloadAfterMutation(); return false; }
    reloadAfterMutation(); return true;
}

bool PlannerController::moveTask(const QString& id, const QString& status)
{
    const auto* task = taskById(id); const auto parsed = parseStatus(status);
    if (!task || !parsed || !hasWorkspace()) return false;
    if (task->status == *parsed) return true;
    auto moved = m_service.moveTask(m_workspaceId, id, task->revision, *parsed);
    if (!moved) { setFailure(errorText(moved)); reloadAfterMutation(); return false; }
    reloadAfterMutation(); return reorderStatus(statusName(*parsed), id);
}

bool PlannerController::shiftTaskOrder(const QString& id, int direction)
{
    const auto* task = taskById(id); if (!task || !hasWorkspace() || direction == 0) return false;
    QVector<const PlannerTask*> group;
    for (const auto& item : m_tasks.tasks()) if (item.status == task->status) group.append(&item);
    std::sort(group.begin(), group.end(), [](const auto* a, const auto* b) { return a->boardPosition < b->boardPosition; });
    const auto it = std::find_if(group.begin(), group.end(), [&id](const auto* item) { return item->id == id; });
    if (it == group.end()) return false;
    const int index = static_cast<int>(std::distance(group.begin(), it)), next = index + (direction < 0 ? -1 : 1);
    if (next < 0 || next >= group.size()) return false;
    std::swap(group[index], group[next]);
    QStringList ids; QVector<qint64> revisions;
    for (const auto* item : group) { ids.append(item->id); revisions.append(item->revision); }
    auto result = m_service.reorderTasks(m_workspaceId, ids, revisions, task->status);
    if (!result) { setFailure(errorText(result)); reloadAfterMutation(); return false; }
    m_error.clear(); reloadAfterMutation(); return true;
}

bool PlannerController::createMilestone(const QString& title, const QString& dueDate)
{
    return saveMilestone({{QStringLiteral("title"), title}, {QStringLiteral("dueDate"), dueDate}});
}

bool PlannerController::saveMilestone(const QVariantMap& values)
{
    if (!hasWorkspace()) { setFailure(tr("Select a workspace before editing milestones.")); return false; }
    const QString id = values.value(QStringLiteral("id")).toString();
    const QString title = values.value(QStringLiteral("title")).toString().trimmed();
    const QString startText = values.value(QStringLiteral("startDate")).toString().trimmed();
    const QString dueText = values.value(QStringLiteral("dueDate")).toString().trimmed();
    const QDate startDate = parseDate(startText);
    const QDate dueDate = parseDate(dueText);
    if (title.isEmpty() || (!startText.isEmpty() && !startDate.isValid()) ||
        (!dueText.isEmpty() && !dueDate.isValid())) {
        setFailure(tr("Enter a milestone title and valid YYYY-MM-DD dates."));
        return false;
    }
    domain::planner::PlannerMilestone milestone;
    milestone.id = id;
    milestone.workspaceId = m_workspaceId;
    milestone.title = title;
    milestone.description = values.value(QStringLiteral("description")).toString();
    milestone.startDate = startDate;
    milestone.dueDate = dueDate;
    milestone.completed = values.value(QStringLiteral("completed")).toBool();
    if (id.isEmpty()) {
        auto result = m_service.createMilestone(m_workspaceId, milestone);
        if (!result) { setFailure(errorText(result)); return false; }
    } else {
        const auto existing = std::find_if(m_milestones.cbegin(), m_milestones.cend(),
            [&id](const QVariant& value) { return value.toMap().value(QStringLiteral("id")).toString() == id; });
        if (existing == m_milestones.cend()) {
            setFailure(tr("This milestone is no longer available in the active workspace."));
            return false;
        }
        const qint64 revision = existing->toMap().value(QStringLiteral("revision")).toLongLong();
        auto result = m_service.updateMilestone(milestone, revision);
        if (!result) { setFailure(errorText(result)); loadMilestones(); return false; }
    }
    loadMilestones();
    m_error.clear();
    emit changed();
    return true;
}

bool PlannerController::removeMilestone(const QString& milestoneId)
{
    if (!hasWorkspace()) return false;
    const auto existing = std::find_if(m_milestones.cbegin(), m_milestones.cend(),
        [&milestoneId](const QVariant& value) { return value.toMap().value(QStringLiteral("id")).toString() == milestoneId; });
    if (existing == m_milestones.cend()) return false;
    const qint64 revision = existing->toMap().value(QStringLiteral("revision")).toLongLong();
    auto result = m_service.removeMilestone(m_workspaceId, milestoneId, revision);
    if (!result) { setFailure(errorText(result)); return false; }
    if (m_milestoneFilter == milestoneId) m_milestoneFilter.clear();
    reloadAfterMutation();
    m_error.clear();
    return true;
}

QVariantList PlannerController::timeEntries(const QString& taskId)
{
    QVariantList entries;
    if (!hasWorkspace() || !taskById(taskId)) return entries;
    const auto result = m_service.listTimeEntries(m_workspaceId, taskId);
    if (!result) { setFailure(errorText(result)); return entries; }
    for (const auto& entry : result.value())
        entries.append(QVariantMap{{QStringLiteral("id"), entry.id},
            {QStringLiteral("durationMinutes"), entry.durationMinutes},
            {QStringLiteral("note"), entry.note},
            {QStringLiteral("recordedAt"), entry.recordedAtUtc.toLocalTime().toString(Qt::ISODate)}});
    return entries;
}

bool PlannerController::addTimeEntry(const QString& taskId, const QString& minutes, const QString& note)
{
    const auto* task = taskById(taskId);
    if (!hasWorkspace() || !task) return false;
    bool ok = false;
    const qint64 duration = minutes.trimmed().toLongLong(&ok);
    if (!ok || duration <= 0) { setFailure(tr("Enter a time entry duration greater than zero minutes.")); return false; }
    auto result = m_service.addTimeEntry(m_workspaceId, taskId, duration, note.trimmed(), task->revision);
    if (!result) { setFailure(errorText(result)); reloadAfterMutation(); return false; }
    m_error.clear();
    reloadAfterMutation();
    return true;
}

bool PlannerController::removeTimeEntry(const QString& taskId, const QString& entryId)
{
    const auto* task = taskById(taskId);
    if (!hasWorkspace() || !task) return false;
    auto result = m_service.removeTimeEntry(m_workspaceId, taskId, entryId, task->revision);
    if (!result) { setFailure(errorText(result)); reloadAfterMutation(); return false; }
    m_error.clear();
    reloadAfterMutation();
    return true;
}

} // namespace devhub::presentation::overview::planner
