#pragma once

#include "infrastructure/codex/CodexSchemaSurface.h"
#include "infrastructure/codex/CodexSchemaInspector.h"
#include "infrastructure/codex/CodexRuntimeProfile.h"
#include "infrastructure/codex/CodexWireContract.h"
#include "infrastructure/codex/CodexBehaviorVerifier.h"
#include "support/CodexTestSession.h"
#include <QFile>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QTest>
#include <QSignalSpy>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

using namespace devhub::application::assistant;
using namespace devhub::infrastructure::codex;
using namespace devhub::tests::codex;

namespace {
[[maybe_unused]] QJsonObject bundle(const QString& version = "0.162.0-alpha.17.2")
{
    return {{"projection.json", CodexWireContract(version).snapshot()}};
}
[[maybe_unused]] void changeDefinition(QJsonObject& files, const QString& name, const std::function<void(QJsonObject&)>& edit)
{
    auto snapshot = files.value("projection.json").toObject();
    auto definitions = snapshot.value("definitions").toObject(); auto definition = definitions.value(name).toObject();
    edit(definition); definitions.insert(name, definition); snapshot.insert("definitions", definitions); files.insert("projection.json", snapshot);
}
}
class AssistantCompatibilityTest final : public QObject {
    Q_OBJECT
private slots:
    void behaviorEvidenceBindsEveryRelevantIdentity();
    void behaviorFailuresExposeReviewedCheckLabelsOnly();
    void previouslyGeneratedBundle();
    void generatedStandaloneLayoutUsesSharedDefinitions();
    void adaptersAreSelectedBySurface();
    void compatibleNewReleaseUsesExistingAdapter();
    void additionsDoNotRequireWholeBundleEquality();
    void comparesOnlyTheTextVariantForUserInput();
    void newAccountModesCannotAuthorizeChat();
    void incompatibleResumeStillAllowsNewChats();
    void automaticVerificationAttemptsOnceAndLeavesSendGatedWithoutEvidence();
    void missingOrChangedRequirementsFail();
    void definitionsAndFileReferencesNormalize();
    void executableReplacementAndUntrustedAssertions();
    void sameSizeRewriteWithPreservedMetadataRevokesIdentity();
    void legacyBindingMigratesOnlyAfterScopedResume();
    void semanticBindingSurvivesAnAdapterCompatibleUpgrade();
    void runtimeInventoriesFailClosed();
    void disabledMcpInventoryRequiresCorroboration_data();
    void disabledMcpInventoryRequiresCorroboration();
    void stableExecutionBackendDoesNotEnableShellTools();
};
