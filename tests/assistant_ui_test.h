#pragma once

#include "support/AssistantHarness.h"
#include "presentation/assistant/AssistantPage.h"
#include "application/assistant/AssistantApprovalCoordinator.h"
#include "application/assistant/AssistantToolRuntime.h"
#include "application/commands/ICommandSearchProvider.h"
#include "infrastructure/codex/CodexProcess.h"
#include "infrastructure/codex/CodexExecutableLocator.h"
#include "presentation/assistant/AssistantNavigation.h"
#include "presentation/widgets/SafeMarkdownBrowser.h"
#include "presentation/widgets/CurrentPageStack.h"
#include "presentation/theme/ThemeManager.h"
#include <QApplication>
#include <QClipboard>
#include <QCryptographicHash>
#include <QCheckBox>
#include <QDialog>
#include <QVBoxLayout>
#include <QFontDatabase>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalSpy>
#include <QSettings>
#include <QTextCursor>
#include <QTest>
using namespace devhub::application::assistant;
using namespace devhub::tests::assistant;
using namespace devhub::tests::codex;
using devhub::presentation::assistant::AssistantPage;
using devhub::presentation::widgets::SafeMarkdownBrowser;
class AssistantUiTest final : public QObject {
    Q_OBJECT
    QTemporaryDir m_settingsRoot;
    std::unique_ptr<devhub::presentation::theme::ThemeManager> m_theme;
private slots:
    void restoredConversationKeepsComposerVisible_data();
    void restoredConversationKeepsComposerVisible();
    void messageLayoutKeepsComposerVisible_data();
    void messageLayoutKeepsComposerVisible();
    void reconnectReplacesUncertainMessageCardsWithoutDuplicates();
    void installedNativeReconnectWithVisibleChat();
    void alphaFixtureReadyEnablesSend();
    void hiddenModulesDoNotPushComposerOffscreen();
    void pendingPreviewsScrollWithoutDisplacingComposer();
    void approvalsAreExplicitAndHidingDenies();
    void initTestCase();
    void draftUntilTurnAdmission();
    void threadFailureKeepsDraft();
    void editingDuringAdmissionPreservesNewDraft();
    void lockedSessionDisablesActionsAndPreservesDraft();
    void readDisclosureControlsAndToolActivityAreExplicit();
    void shiftEnterAndIme();
    void keyboardFocusAndActions();
    void markdownResourceAndLinkPolicy();
    void selectionSurvivesUpdateAndPlainUserText();
    void streamedPageCopyScrollAndSnapshot();
    void visualSample();
    void inputCapAndDisconnectedState();
    void navigationAndSessionOnlyRecents();
    void plannerPaletteSearchHonorsWorkspaceAvailabilityAndPayload();
};
