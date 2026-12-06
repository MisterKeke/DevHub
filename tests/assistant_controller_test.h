#pragma once

#include "support/AssistantHarness.h"
#include "application/events/ApplicationEventHub.h"
#include "application/lifecycle/ApplicationLifecycle.h"
#include "application/lifecycle/ShutdownCoordinator.h"
#include "application/tasks/TaskScheduler.h"
#include <QCryptographicHash>
#include <QCoreApplication>
#include <QSignalSpy>
#include <QTimer>
#include <QTest>
using namespace devhub::application::assistant;
namespace application = devhub::application;
using namespace devhub::tests::assistant;
using namespace devhub::tests::codex;
using devhub::domain::errors::ErrorCode;
using devhub::domain::errors::AppError;
using devhub::domain::errors::ErrorCategory;
class AssistantControllerTest final : public QObject {
    Q_OBJECT
private slots:
    void newChatClearsTaskDataDisclosure();

    void reconnectReconcilesExistingTranscript_data();
    void reconnectReconcilesExistingTranscript();
    void reconnectRetainsTranscriptWhenHistoryCannotReconcile_data();
    void reconnectRetainsTranscriptWhenHistoryCannotReconcile();
    void scopeFailureStaysVisibleAndReconnectRecovers();
    void initializationRejectionLeavesStartingAndCanReconnect();
    void accountRefreshAndNativeUnloadedTurnDoNotMakeDeliveryUncertain();
    void newChatRecoversFailedResumeWithoutRestoringAgain();
    void startupDeadlineStopsUnresponsiveBackendAndRecovers();
    void reconnectWhileStartingInvalidatesOldDeadlineAndResponse();
    void inheritedMcpIsDisabledInBoundedChildRelaunch();
    void profileRetryCannotReopenLockedSession();
    void profileRejectionExplainsChecksWithoutConfigurationValues();
    void shutdownCoordinatorWaitsForParticipantAndBoundsTimeout();
    void lazyProbeAndThread();
    void metadataSavedAfterThreadIsConfirmedAndSqlFailureKeepsChatLive();
    void restoreHydratesThreadHistoryOnceAndRejectsIncompatibleProfile();
    void savedConversationNeverAttachesToAnotherWorkspace();
    void partiallyAcceptedSendPersistsUncertaintyWithoutReplay();
    void nativeGateBeforeThreadCreation();
    void featureInventoryFailureNamesTheFailedRestriction();
    void synchronousTransportCompletion();
    void rejectedAdmissionAndPreacceptRetry();
    void coalescesItemsAndReconcilesFinal();
    void completionBeforeAcknowledgement();
    void separateItemsAndHiddenReasoning();
    void caps_data();
    void caps();
    void stopFinalRaceAndNewChat();
    void historyBeforeAcceptedRetry();
    void crashNoAutomaticReplay();
    void contextChangeAndSessionRevocation();
    void shutdownInterruptsBeforeStoppingAndRejectsLateWork();
    void lockRevokesAssistantWithoutDeletingCodexAssociation();
    void cancellationWatchdog();
    void sessionOnlyHistoryAndStaleProbe();
};
