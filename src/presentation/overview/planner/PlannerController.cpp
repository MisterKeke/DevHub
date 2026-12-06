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

#include "PlannerControllerPrivate.h"

namespace devhub::presentation::overview::planner {
using domain::planner::PlannerStatus;
using domain::planner::PlannerTask;
using domain::planner::PlannerTaskFilter;
using namespace planner_controller_detail;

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


} // namespace devhub::presentation::overview::planner
