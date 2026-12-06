#pragma once

#include "../src/application/planner/PlannerService.h"
#include "../src/application/planner/PlannerActivityService.h"
#include "../src/application/git/GitCommandRunner.h"
#include "../src/application/git/GitService.h"
#include "../src/application/settings/SettingsService.h"
#include "../src/application/tasks/TaskScheduler.h"
#include "../src/application/workspaces/WorkspaceContext.h"
#include "../src/domain/errors/AppError.h"
#include "../src/infrastructure/database/InternalDatabaseManager.h"
#include "../src/infrastructure/planner/SqlPlannerRepository.h"
#include "../src/infrastructure/planner/SqlPlannerActivityRepository.h"
#include "../src/presentation/overview/planner/PlannerController.h"
#include "../src/shared/identifiers/IdGenerator.h"
#include "../src/shared/time/ApplicationClock.h"

#include <QDir>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>
#include <QtTest/QtTest>
#include <algorithm>

using namespace devhub;

class PlannerUiSettings final : public application::settings::ISettingsRepository
{
public:
    shared::common::Result<application::settings::SettingValues> load(
        application::settings::SettingScope scope, const QString& workspaceId = {}) override
    {
        return shared::common::Result<application::settings::SettingValues>::success(
            m_values.value(key(scope, workspaceId)));
    }
    shared::common::Result<void> save(application::settings::SettingScope scope,
        const QString& workspaceId, const QString& id, const QVariant& value) override
    {
        m_values[key(scope, workspaceId)].insert(id, value);
        return shared::common::Result<void>::success();
    }
    shared::common::Result<void> saveBatch(const application::settings::SettingUpdates& updates) override
    {
        for (const auto& update : updates) {
            auto result = save(update.scope, update.workspaceId, update.id, update.value);
            if (!result) return result;
        }
        return shared::common::Result<void>::success();
    }
private:
    static QString key(application::settings::SettingScope scope, const QString& workspaceId)
    { return QString::number(static_cast<int>(scope)) + QLatin1Char(':') + workspaceId; }
    QHash<QString, application::settings::SettingValues> m_values;
};

class PlannerUiTest final : public QObject
{
    Q_OBJECT
private slots:
    void init();

    void cleanup();

    void panelControllerCreatesEditsFiltersAndSelectsCalendarDates();

    void editorSavesTaskAndRelationshipsAtomically();

    void workspaceSwitchSettingsAndSessionBoundary();

    void deletedBranchAssociationIsVisibleAndSafeToRetain();

    void activityTimelineFiltersPlannerAndPullRequestEvents();

    void linkedBranchHistoryExcludesBaseAndReadsTaskReferencesFromCommitBodies();

    void milestoneTimeAndMetadataFiltersUseControllerCommands();

    void linkedServiceStartRequiresConfiguredServiceAndCurrentWorkspace();

    void plannerTaskCanLinkAndExplicitlyRunWorkspaceBuildTestProfile();

    void taskAndPlannerPresentationSettingsPersistAfterReopen();

private:
    domain::workspace::Workspace makeWorkspace(const QString& id, const QString& name) const
    {
        auto workspaceId = domain::workspace::WorkspaceId::fromString(id).value();
        return domain::workspace::Workspace(workspaceId, m_account, name,
            domain::workspace::WorkspacePath(QStringLiteral("C:/%1").arg(name), QStringLiteral("C:/%1").arg(name)),
            domain::workspace::WorkspaceStatus::Ready, false, 0, QDateTime::currentDateTimeUtc());
    }
    void createServices()
    {
        m_repository = std::make_unique<infrastructure::planner::SqlPlannerRepository>(*m_database, m_account);
        m_service = std::make_unique<application::planner::PlannerService>(*m_repository, m_validation, m_ids, m_clock);
        m_activityRepository = std::make_unique<infrastructure::planner::SqlPlannerActivityRepository>(*m_database, m_account);
        m_activityService = std::make_unique<application::planner::PlannerActivityService>(*m_activityRepository, m_clock);
    }
    const QString m_accountId = QStringLiteral("a2222222-2222-4222-8222-222222222222");
    const QString m_workspaceA = QStringLiteral("a1111111-1111-4111-8111-111111111111");
    const QString m_workspaceB = QStringLiteral("b1111111-1111-4111-8111-111111111111");
    std::unique_ptr<QTemporaryDir> m_temp;
    std::unique_ptr<infrastructure::database::InternalDatabaseManager> m_database;
    domain::account::AccountId m_account = domain::account::AccountId::fromString(m_accountId).value();
    shared::identifiers::UuidIdGenerator m_ids;
    shared::time::SystemApplicationClock m_clock;
    application::planner::PlannerValidation m_validation;
    std::unique_ptr<infrastructure::planner::SqlPlannerRepository> m_repository;
    std::unique_ptr<application::planner::PlannerService> m_service;
    std::unique_ptr<infrastructure::planner::SqlPlannerActivityRepository> m_activityRepository;
    std::unique_ptr<application::planner::PlannerActivityService> m_activityService;
    std::unique_ptr<PlannerUiSettings> m_settingsRepository;
    std::unique_ptr<application::settings::SettingsService> m_settingsService;
    std::unique_ptr<application::workspaces::WorkspaceContext> m_context;
    std::unique_ptr<presentation::overview::planner::PlannerController> m_controller;
};
