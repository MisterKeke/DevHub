#pragma once

#include "infrastructure/codex/CodexClient.h"
#include "infrastructure/codex/CodexRuntimeProfile.h"
#include "infrastructure/codex/CodexProcess.h"
#include "infrastructure/codex/CodexVersionSupport.h"
#include "infrastructure/codex/CodexExecutableLocator.h"
#include "infrastructure/codex/CodexSchemaInspector.h"
#include "application/assistant/AssistantToolRuntime.h"
#include "support/MemoryCodexTransport.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QStandardPaths>
#include <QScopeGuard>
#include <QTest>

using namespace devhub::application::assistant;
using namespace devhub::infrastructure::codex;
using devhub::domain::errors::ErrorCode;
#include "support/CodexTestSession.h"
using namespace devhub::tests::codex;

namespace {
class ScopedEnvironmentVariable final {
public:
    explicit ScopedEnvironmentVariable(QByteArray name)
        : m_name(std::move(name)), m_wasSet(qEnvironmentVariableIsSet(m_name.constData())),
          m_previous(qgetenv(m_name.constData()))
    {
    }

    ~ScopedEnvironmentVariable()
    {
        if (m_wasSet) qputenv(m_name.constData(), m_previous);
        else qunsetenv(m_name.constData());
    }

    void set(const QByteArray& value) { qputenv(m_name.constData(), value); }

private:
    QByteArray m_name;
    bool m_wasSet;
    QByteArray m_previous;
};
} // namespace

class AssistantClientTest final : public QObject {
    Q_OBJECT
private slots:
    void nativeOfflineProtectedEvidenceRead();
    void nativeOfflineEmbeddedBehaviorVerification();
    void nativeAlphaOfflineInheritedProfile();
    void nativeAlphaOfflineProfile();

    void handshakeAndRequiredFields();
    void alphaContractsAndSemanticConversationBinding();
    void failedInitializeNeverSendsInitialized();
    void malformedRequiredResponse();
    void authModes_data();
    void authModes();
    void noRoutingNoRestoreOrSend();
    void profileCannotBeAdmittedByInitializeOrCallerFlags();
    void productionBuildCannotEnableLiveValidationFromEnvironmentOrSettings();
    void admissionRejectsUnsafeProfiles_data();
    void nativeLaunchCannotUseVersionOrForgedReportAsEvidence();
    void desktopPreferencesDoNotAttachCapabilities_data();
    void desktopPreferencesDoNotAttachCapabilities();
    void inheritedMcpRequestsRestrictedRelaunch_data();
    void inheritedMcpRequestsRestrictedRelaunch();
    void mcpInventoryAndConfigReplyOrder_data();
    void mcpInventoryAndConfigReplyOrder();
    void localSystemLayerAndLoginConstraints_data();
    void localSystemLayerAndLoginConstraints();
    void admissionRejectsUnsafeProfiles();
    void launchOverrideValidationAndMcpQuoting();
    void threadAndTurnExactRequests();
    void experimentalDynamicToolCallUsesPinnedSchemaAndTypedRequestIds_data();
    void experimentalDynamicToolCallUsesPinnedSchemaAndTypedRequestIds();

    void persistedDynamicToolInventoryCannotRestoreUnderDifferentRegistry();

    void dynamicToolCallsFailClosedForUnknownMalformedAndStaleScope();
    void idCollisionDirectionsAndTypes();
    void duplicateAndConflictingServerRequest();
    void disabledServerRequests_data();
    void disabledServerRequests();
    void earlyTurnEventsWaitForAcknowledgement();
    void multipleItemsFinalTextAndMismatches();
    void terminalStatuses_data();
    void terminalStatuses();
    void returnedThreadDirectoryScope_data();
    void returnedThreadDirectoryScope();
    void persistedEnvironmentAssignments_data();
    void persistedEnvironmentAssignments();
    void alphaResumeCompletePageAndScratchEnvironment_data();
    void alphaResumeCompletePageAndScratchEnvironment();
    void scopedResumeReadHistoryAndAccountChanges();
    void historyAndProfileCaps_data();
    void historyAndProfileCaps();
    void loginFlows_data();
    void loginFlows();
    void earlyLoginCompletionAndCancellation();
    void loginChallengeExpiryAndHostValidation();
    void modelsAreAvailabilityNotEntitlement();
    void deadlinesLateRepliesAndNoReplay();
    void processGenerationLossAndRestart();
    void staleAccountResponseCannotRestoreReadiness();
    void eventCapsAndDisabledItemCannotContinue_data();
    void eventCapsAndDisabledItemCannotContinue();
    void synchronousFakeResponseAndDestruction();
    void rejectedAccountCheckRevokesSend();
    void accountReadIdentityChangeInvalidatesInFlightThread();
    void accountChangeDuringActiveTurn_data();
    void accountChangeDuringActiveTurn();
    void unknownNotificationsAndEarlyThreadEventsHaveNoOwnership();
    void unchangedAccountRefreshDefersTurnAcknowledgementAndStreaming_data();
    void unchangedAccountRefreshDefersTurnAcknowledgementAndStreaming();
    void accountRefreshRevocationDropsBufferedTraffic_data();
    void accountRefreshRevocationDropsBufferedTraffic();
    void accountRefreshDefersDynamicToolInvocation();
    void alphaLiveUnloadedTurnsRetainStreamedItems_data();
    void accountRefreshHoldsToolResultsUntilIdentityIsVerified_data();
    void accountRefreshHoldsToolResultsUntilIdentityIsVerified();
    void alphaLiveUnloadedTurnsRetainStreamedItems();
    void unloadedTurnsRemainStrictOutsideLiveAlpha_data();
    void alphaSuccessfulSummaryMergesFinalAnswer_data();
    void alphaSuccessfulSummaryMergesFinalAnswer();
    void alphaSummaryStillRejectsInvalidTerminalPayloads_data();
    void alphaSummaryStillRejectsInvalidTerminalPayloads();
    void unloadedTurnsRemainStrictOutsideLiveAlpha();
    void completionCallbackCanStartAnotherTurn();
    void writeRejectionAndServerRequestCap();
    void acknowledgementTimeouts_data();
    void acknowledgementTimeouts();
    void expiredResponseBeforeTimerDispatch_data();
    void expiredResponseBeforeTimerDispatch();
    void earlyBytesAndStreamingTextCaps_data();
    void earlyBytesAndStreamingTextCaps();
    void terminalResponseOnlyAndFailedAckWithEarlyEvents();
    void environmentAllowlistAndProfileIdentity();
    void timeoutCallbackCanReconnectWithoutKillingNewGeneration();
    void retryErrorNotificationDoesNotFinalizeTurn();
};
