#pragma once

#include "../src/application/planner/PlannerService.h"
#include "../src/application/planner/PlannerActivityService.h"
#include "../src/infrastructure/database/InternalDatabaseManager.h"
#include "../src/infrastructure/planner/SqlPlannerRepository.h"
#include "../src/infrastructure/planner/SqlPlannerActivityRepository.h"
#include "../src/shared/identifiers/IdGenerator.h"
#include "../src/shared/time/ApplicationClock.h"
#include "../src/infrastructure/planner/SomethingQtImportReader.h"
#include "../src/presentation/overview/planner/PlannerTaskModel.h"
#include "support/SyntheticSomethingProfile.h"

#include <QDir>
#include <QElapsedTimer>
#include <QSqlError>
#include <QSqlQuery>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest/QtTest>
#include <algorithm>
#include <memory>

using namespace devhub;

// NOLINTBEGIN(readability-convert-member-functions-to-static,readability-function-cognitive-complexity)
class PlannerTest final : public QObject
{
    Q_OBJECT

  private slots:
    void init();

    void cleanup();

    void freshMigrationCreatesPlannerTablesAndIndexes();

    void plannerListScaleProfile();

    void activityHistoryTracksPersistedChangesAndReviewedGitLinks();

    void taskCrudTagsSubtasksUnicodeAndPagination();

    void statusRevisionMilestoneDependenciesAndWorkspaceIsolation();

    void timeEntriesMilestoneProgressAndDevelopmentFiltersSurviveRestart();

    void linkedServiceActionsKeepBoundedWorkspaceScopedHistory();

    void importProvenanceKeepsWideIdentifiersAndArchiveRetainsData();

    void importedTaskFailureRollsBackTaskTagsSubtasksAndProvenance();

    void importedCopySurvivesSourceDeletionAndCancellationStopsAtTaskBoundary();

    void failedTagWriteRollsBackAndDatabaseCanReopen();

    void deletingTaskCascadesRelationsAndUsesOptimisticRevision();

  private:
    const QString m_accountId = QStringLiteral("a1111111-1111-4111-8111-111111111111");
    const QString m_workspaceA = QStringLiteral("b1111111-1111-4111-8111-111111111111");
    const QString m_workspaceB = QStringLiteral("b2222222-2222-4222-8222-222222222222");
    std::unique_ptr<QTemporaryDir> m_temporary;
    std::unique_ptr<infrastructure::database::InternalDatabaseManager> m_database;
    std::unique_ptr<infrastructure::planner::SqlPlannerRepository> m_repository;
    std::unique_ptr<infrastructure::planner::SqlPlannerActivityRepository> m_activityRepository;
    application::planner::PlannerValidation m_validation;
    shared::identifiers::UuidIdGenerator m_ids;
    shared::time::SystemApplicationClock m_clock;
    std::unique_ptr<application::planner::PlannerService> m_service;
    std::unique_ptr<application::planner::PlannerActivityService> m_activityService;
};
