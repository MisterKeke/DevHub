#pragma once

#include "../presentation/shell/ModuleNavigation.h"
#include "../presentation/workspaces/WorkspaceListModel.h"

#include <QAbstractItemModel>
#include <QObject>
#include <QQmlEngine>
#include <QStandardItemModel>
#include <QVariantList>

namespace devhub::app::runtimecheck {

class RuntimeAuthFlow final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool accountExists MEMBER exists NOTIFY accountModeChanged)
    Q_PROPERTY(QString username MEMBER user CONSTANT)
    Q_PROPERTY(bool keepSessionDefault MEMBER keep CONSTANT)
    Q_PROPERTY(bool busy MEMBER busyValue CONSTANT)
    Q_PROPERTY(int retryRemaining MEMBER retry CONSTANT)
    Q_PROPERTY(QString message MEMBER text CONSTANT)
  public:
    bool exists = true;
    QString user = QStringLiteral("Runtime check");
    bool keep = false;
    bool busyValue = false;
    int retry = 0;
    QString text;
    Q_INVOKABLE void clearMessage() {}
    Q_INVOKABLE void signIn(QString, QString, bool) {}
    Q_INVOKABLE void createAccount(QString, QString, QString) {}
    Q_INVOKABLE void resetProfile(QString) {}
    Q_INVOKABLE void quit() {}
  signals:
    void accountModeChanged();
};

class RuntimeShell final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString shellWorkspaceTitle MEMBER title CONSTANT)
    Q_PROPERTY(QString shellWorkspacePath MEMBER path CONSTANT)
    Q_PROPERTY(QString shellWorkspaceId MEMBER id CONSTANT)
    Q_PROPERTY(QVariantList overviewSections MEMBER sections CONSTANT)
    Q_PROPERTY(QVariantList moduleNavigationItems MEMBER moduleItems CONSTANT)
    Q_PROPERTY(int assistantNavigationRoute MEMBER assistantRoute CONSTANT)
    Q_PROPERTY(int quickModule MEMBER module CONSTANT)
    Q_PROPERTY(bool workspaceRemovalInProgress READ workspaceRemovalInProgress CONSTANT)
    Q_PROPERTY(QString workspaceActionMessage READ workspaceActionMessage CONSTANT)
    Q_PROPERTY(QString workspaceRemovalWorkspaceId READ workspaceRemovalWorkspaceId CONSTANT)
    Q_PROPERTY(QString workspaceActionTone READ workspaceActionTone CONSTANT)
  public:
    QString title = QStringLiteral("Runtime check");
    QString path = QStringLiteral("C:/RuntimeCheck");
    QString id = QStringLiteral("11111111-1111-4111-8111-111111111111");
    QVariantList sections;
    QVariantList moduleItems = presentation::shell::sidebarNavigationItems();
    int module = 0;
    int assistantRoute = presentation::shell::moduleRouteId(presentation::shell::ModuleRoute::Assistant);
    RuntimeShell()
    {
        const QStringList names{QStringLiteral("Git"),      QStringLiteral("Services"),
                                QStringLiteral("Ports"),    QStringLiteral("Logs"),
                                QStringLiteral("Database"), QStringLiteral("Notes")};
        for (qsizetype i = 0; i < names.size(); ++i)
        {
            sections.append(
                QVariantMap{{QStringLiteral("icon"), QStringLiteral("+")},
                            {QStringLiteral("title"), names.at(i)},
                            {QStringLiteral("summary"), QStringLiteral("Runtime available")},
                            {QStringLiteral("status"), QStringLiteral("Ready")},
                            {QStringLiteral("tone"), QStringLiteral("success")},
                            {QStringLiteral("details"), QStringList{QStringLiteral("Smoke test")}},
                            {QStringLiteral("error"), QString()},
                            {QStringLiteral("updated"), QStringLiteral("Current")},
                            {QStringLiteral("loading"), false},
                            {QStringLiteral("action"), QStringLiteral("Open")},
                            {QStringLiteral("module"), static_cast<int>(i + 1)}});
        }
    }
    Q_INVOKABLE void activateQuickWorkspace(QString) {}
    Q_INVOKABLE void selectQuickModule(int) {}
    Q_INVOKABLE void addQuickWorkspace() {}
    Q_INVOKABLE void lockQuickSession() {}
    Q_INVOKABLE void openQuickTerminal() {}
    Q_INVOKABLE void restartQuickServices() {}
    Q_INVOKABLE void openQuickFolder() {}
    Q_INVOKABLE void openQuickSettings() {}
    Q_INVOKABLE void showQuickWorkspaceMenu(QString) {}
    Q_INVOKABLE void manageArchivedWorkspaces() {}
    Q_INVOKABLE void cancelQuickWorkspaceRemoval(QString) {}
    bool workspaceRemovalInProgress() const { return false; }
    QString workspaceActionMessage() const { return {}; }
    QString workspaceRemovalWorkspaceId() const { return {}; }
    QString workspaceActionTone() const { return QStringLiteral("info"); }
};

class RuntimePlanner final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QAbstractItemModel* tasks READ tasks CONSTANT)
    Q_PROPERTY(QAbstractItemModel* listModel READ listModel CONSTANT)
    Q_PROPERTY(QAbstractItemModel* calendarModel READ calendarModel CONSTANT)
    Q_PROPERTY(QAbstractItemModel* undatedModel READ undatedModel CONSTANT)
    Q_PROPERTY(QString workspaceId MEMBER id CONSTANT)
    Q_PROPERTY(QString workspaceName MEMBER name CONSTANT)
    Q_PROPERTY(bool hasWorkspace MEMBER hasWorkspaceValue CONSTANT)
    Q_PROPERTY(bool loading MEMBER loadingValue CONSTANT)
    Q_PROPERTY(QString error MEMBER errorValue CONSTANT)
    Q_PROPERTY(QString view MEMBER viewValue CONSTANT)
    Q_PROPERTY(bool collapsed MEMBER collapsedValue CONSTANT)
    Q_PROPERTY(int totalCount MEMBER totalValue CONSTANT)
    Q_PROPERTY(int inProgressCount MEMBER progressValue CONSTANT)
    Q_PROPERTY(int completedCount MEMBER completedValue CONSTANT)
    Q_PROPERTY(int overdueCount MEMBER overdueValue CONSTANT)
    Q_PROPERTY(int progressPercent MEMBER percentValue CONSTANT)
    Q_PROPERTY(QString nearestDeadline MEMBER deadlineValue CONSTANT)
    Q_PROPERTY(QString selectedDate MEMBER selectedDateValue CONSTANT)
    Q_PROPERTY(QVariantList milestones MEMBER milestoneValues CONSTANT)
    Q_PROPERTY(QVariantList branchOptions MEMBER branchOptionValues CONSTANT)
    Q_PROPERTY(QVariantList serviceOptions MEMBER serviceOptionValues CONSTANT)
    Q_PROPERTY(bool branchLoading MEMBER branchLoadingValue CONSTANT)
    Q_PROPERTY(QString branchStatus MEMBER branchStatusValue CONSTANT)
    Q_PROPERTY(QString milestoneFilter MEMBER milestoneFilterValue CONSTANT)
    Q_PROPERTY(QString gitBranchFilter MEMBER gitBranchFilterValue CONSTANT)
    Q_PROPERTY(int blockedFilter MEMBER blockedFilterValue CONSTANT)
    Q_PROPERTY(int overdueFilter MEMBER overdueFilterValue CONSTANT)
    Q_PROPERTY(QString originFilter MEMBER originFilterValue CONSTANT)
public:
    RuntimePlanner()
    {
        // boardModel() crosses an invokable boundary and must remain owned by this
        // stack fixture rather than being collected by the QML engine.
        QQmlEngine::setObjectOwnership(&empty, QQmlEngine::CppOwnership);
    }
    QString id = QStringLiteral("11111111-1111-4111-8111-111111111111");
    QString name = QStringLiteral("Runtime check");
    bool hasWorkspaceValue = true;
    bool loadingValue = false;
    QString errorValue;
    QString viewValue = QStringLiteral("board");
    bool collapsedValue = false;
    int totalValue = 0, progressValue = 0, completedValue = 0, overdueValue = 0, percentValue = 0;
    QString deadlineValue = QStringLiteral("No upcoming deadline");
    QString selectedDateValue;
    QVariantList milestoneValues;
    QVariantList branchOptionValues;
    QVariantList serviceOptionValues;
    bool branchLoadingValue = false;
    QString branchStatusValue;
    QString milestoneFilterValue;
    QString gitBranchFilterValue;
    int blockedFilterValue = -1;
    int overdueFilterValue = -1;
    QString originFilterValue;
    QStandardItemModel empty;
    QAbstractItemModel* tasks() { return &empty; }
    QAbstractItemModel* listModel() { return &empty; }
    QAbstractItemModel* calendarModel() { return &empty; }
    QAbstractItemModel* undatedModel() { return &empty; }
    Q_INVOKABLE QAbstractItemModel* boardModel(const QString&) { return &empty; }
    Q_INVOKABLE int statusCount(const QString&) const { return 0; }
    Q_INVOKABLE QVariantMap taskDetails(const QString&) const { return {}; }
    Q_INVOKABLE QVariantList dependencyChoices(const QString&) const { return {}; }
    Q_INVOKABLE int countForDate(const QString&) const { return 0; }
    Q_INVOKABLE void setView(const QString&) {}
    Q_INVOKABLE void setCollapsed(bool) {}
    Q_INVOKABLE void setSearchText(const QString&) {}
    Q_INVOKABLE void setStatusFilter(const QString&) {}
    Q_INVOKABLE void setPriorityFilter(const QString&) {}
    Q_INVOKABLE void setCompletionFilter(int) {}
    Q_INVOKABLE void setTagFilter(const QString&) {}
    Q_INVOKABLE void setMilestoneFilter(const QString&) {}
    Q_INVOKABLE void setGitBranchFilter(const QString&) {}
    Q_INVOKABLE void setBlockedFilter(int) {}
    Q_INVOKABLE void setOverdueFilter(int) {}
    Q_INVOKABLE void setOriginFilter(const QString&) {}
    Q_INVOKABLE void setSelectedDate(const QString&) {}
    Q_INVOKABLE void sortList(const QString&, bool) {}
    Q_INVOKABLE bool saveTask(const QVariantMap&) { return false; }
    Q_INVOKABLE bool removeTask(const QString&) { return false; }
    Q_INVOKABLE bool setTaskCompleted(const QString&, bool) { return false; }
    Q_INVOKABLE bool moveTask(const QString&, const QString&) { return false; }
    Q_INVOKABLE bool shiftTaskOrder(const QString&, int) { return false; }
    Q_INVOKABLE QVariantList timeEntries(const QString&) const { return {}; }
    Q_INVOKABLE QVariantList linkedNotes(const QString&) const { return {}; }
    Q_INVOKABLE QVariantList searchNotesForLink(const QString&, const QString&) const { return {}; }
    Q_INVOKABLE bool linkNoteToTask(const QString&, const QString&) { return false; }
    Q_INVOKABLE bool unlinkNoteFromTask(const QString&, const QString&) { return false; }
    Q_INVOKABLE bool openLinkedNote(const QString&, const QString&) { return false; }
    Q_INVOKABLE void requestCreateAndLinkNote(const QString&) {}
    Q_INVOKABLE bool addTimeEntry(const QString&, const QString&, const QString&) { return false; }
    Q_INVOKABLE bool removeTimeEntry(const QString&, const QString&) { return false; }
    Q_INVOKABLE bool removeMilestone(const QString&) { return false; }
    Q_INVOKABLE bool saveMilestone(const QVariantMap&) { return false; }
    Q_INVOKABLE bool branchExists(const QString&) const { return false; }
    Q_INVOKABLE QVariantList branchOptionsForTask(const QString&) const { return {}; }
    Q_INVOKABLE void openGitBranch(const QString&) {}
    Q_INVOKABLE bool openGitHubUrl(const QString&) { return false; }
    Q_INVOKABLE void openWorkspaceFolder() {}
    Q_INVOKABLE void openWorkspaceNotes() {}
    Q_INVOKABLE void openGitModule() {}
    Q_INVOKABLE void openLinkedService(const QString&) {}
    Q_INVOKABLE void openLinkedServiceLogs(const QString&) {}
    Q_INVOKABLE void startLinkedService(const QString&) {}
    Q_INVOKABLE void cancelLinkedServiceStart(const QString&) {}
    Q_INVOKABLE QVariantList actionRuns(const QString&) const { return {}; }
    Q_INVOKABLE void requestCreateTask() {}
    Q_INVOKABLE void requestFocusSearch() {}
    Q_INVOKABLE void requestOpenTask(const QString&) {}
    Q_INVOKABLE bool createMilestone(const QString&, const QString&) { return false; }
    Q_INVOKABLE void clearError() {}
signals:
    void changed();
    void createTaskRequested();
    void focusSearchRequested();
    void openTaskDetailsRequested(QString taskId);
    void actionRunsChanged(QString taskId);
    void taskNoteLinksChanged(QString workspaceId, QString taskId, QString noteId);
    void workspaceNoteMetadataChanged(QString workspaceId);
};


} // namespace devhub::app::runtimecheck
