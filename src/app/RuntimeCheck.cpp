#include "RuntimeCheck.h"
#include "RuntimeCheckFixtures.h"

#include "../presentation/shell/ModuleNavigation.h"
#include "../presentation/theme/ThemeManager.h"
#include "../presentation/workspaces/WorkspaceListModel.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlError>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QQmlEngine>
#include <QAbstractItemModel>
#include <QStandardItemModel>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>

#include <array>

namespace devhub::app
{
namespace
{
// The smoke controllers have the presentation contract but cannot authenticate,
// launch processes, or mutate user data. Populate delegates as well as roots.
bool hasObjectName(QQuickItem* item, const QString& objectName)
{
    if (item->objectName() == objectName) return true;
    for (auto* child : item->childItems()) if (hasObjectName(child, objectName)) return true;
    return false;
}

void polishItems(QQuickItem *item)
{
    item->ensurePolished();
    const auto children = item->childItems();
    for (auto *child : children)
        polishItems(child);
}

void countDelegates(QQuickItem *item, int &workspaceCount, int &overviewCount)
{
    if (!item->property("workspaceId").toString().isEmpty())
        ++workspaceCount;
    if (item->property("modelData").toMap().contains(QStringLiteral("summary")))
        ++overviewCount;
    for (auto *child : item->childItems())
        countDelegates(child, workspaceCount, overviewCount);
}
int countAssistantNavigation(QQuickItem* item)
{
    const QVariantMap model = item->property("modelData").toMap();
    int count = item->property("moduleIndex").isValid()
        && item->property("moduleIndex").toInt()
            == presentation::shell::moduleRouteId(presentation::shell::ModuleRoute::Assistant)
        && model.value(QStringLiteral("title")).toString() == QStringLiteral("Assistant") ? 1 : 0;
    for (auto* child : item->childItems()) count += countAssistantNavigation(child);
    return count;
}
int countBuildTestNavigation(QQuickItem* item)
{
    const QVariantMap model = item->property("modelData").toMap();
    int count = item->property("moduleIndex").isValid()
        && item->property("moduleIndex").toInt()
            == presentation::shell::moduleRouteId(presentation::shell::ModuleRoute::BuildTest)
        && model.value(QStringLiteral("title")).toString() == QStringLiteral("Build & Test") ? 1 : 0;
    for (auto* child : item->childItems()) count += countBuildTestNavigation(child);
    return count;
}

void collectModuleNavigation(QQuickItem* item, QVariantList* actual)
{
    if (item->property("moduleIndex").isValid())
        actual->append(item->property("modelData").toMap());
    for (auto* child : item->childItems()) collectModuleNavigation(child, actual);
}

bool moduleNavigationMatchesBaseline(QQuickItem* item)
{
    QVariantList actual;
    collectModuleNavigation(item, &actual);
    constexpr std::array expectedRoutes{0, 1, 2, 3, 4, 5, 6, 7, 9, 10, 11};
    if (actual != presentation::shell::sidebarNavigationItems()
        || actual.size() != static_cast<qsizetype>(expectedRoutes.size())) {
        return false;
    }

    for (std::size_t index = 0; index < expectedRoutes.size(); ++index) {
        if (actual.at(static_cast<qsizetype>(index)).toMap().value(QStringLiteral("routeId")).toInt()
            != expectedRoutes[index]) {
            return false;
        }
    }
    return true;
}
} // namespace

int checkRuntime(QApplication &application, const QString &reportPath, const QString &qmlRoot)
{
    QStringList diagnostics;
    bool success = true;
    const QString connection =
        QStringLiteral("devhub-runtime-check-%1").arg(QUuid::createUuid().toString());
    {
        auto database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        database.setDatabaseName(QStringLiteral(":memory:"));
        const bool opened = database.open();
        QSqlQuery query(database);
        if (!opened || !query.exec(QStringLiteral("SELECT 1")) || !query.next() ||
            query.value(0).toInt() != 1)
        {
            diagnostics.append(QStringLiteral("SQLite runtime failed: %1 %2")
                                   .arg(database.lastError().text(), query.lastError().text()));
            success = false;
        }
        else
            diagnostics.append(QStringLiteral("PASS: SQLite in-memory connection and query"));
    }
    QSqlDatabase::removeDatabase(connection);
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    presentation::theme::ThemeManager theme(application);
    runtimecheck::RuntimeAuthFlow auth;
    runtimecheck::RuntimeShell shell;
    runtimecheck::RuntimePlanner planner;
    presentation::workspaces::WorkspaceListModel workspaces;
    auto workspaceId = domain::workspace::WorkspaceId::fromString(shell.id);
    auto accountId = domain::account::AccountId::fromString(
        QStringLiteral("22222222-2222-4222-8222-222222222222"));
    if (!workspaceId || !accountId)
        return 2;
    workspaces.setWorkspaces({domain::workspace::Workspace(
        workspaceId.value(), accountId.value(), shell.title,
        domain::workspace::WorkspacePath(shell.path, shell.path),
        domain::workspace::WorkspaceStatus::Ready, true, 0, QDateTime::currentDateTimeUtc())});
    const auto source = [&qmlRoot](const QString &file)
    {
        return qmlRoot.isEmpty() ? QUrl(QStringLiteral("qrc:/qt/qml/DevHub/") + file)
                                 : QUrl::fromLocalFile(QDir(qmlRoot).absoluteFilePath(file));
    };
    bool qmlFailed = false;
    {
        QQuickWindow shellWindow;
        QQmlApplicationEngine engine;
        QObject::connect(&engine, &QQmlEngine::warnings, &engine,
                         [&](const QList<QQmlError> &errors)
                         {
                             qmlFailed = true;
                             for (const auto &error : errors)
                                 diagnostics.append(error.toString());
                         });
        auto *context = engine.rootContext();
        context->setContextProperty(QStringLiteral("themeController"), &theme);
        context->setContextProperty(QStringLiteral("authFlow"), &auth);
        context->setContextProperty(QStringLiteral("shellController"), &shell);
        context->setContextProperty(QStringLiteral("workspaceModel"), &workspaces);
        context->setContextProperty(QStringLiteral("plannerController"), &planner);
        engine.load(source(QStringLiteral("Authentication.qml")));
        if (engine.rootObjects().size() != 1 ||
            !qobject_cast<QQuickWindow *>(engine.rootObjects().value(0)))
        {
            diagnostics.append(QStringLiteral("FAIL: Authentication.qml did not create a window"));
            qmlFailed = true;
        }
        else
        {
            auth.exists = false;
            emit auth.accountModeChanged();
            polishItems(qobject_cast<QQuickWindow *>(engine.rootObjects().first())->contentItem());
            application.processEvents();
            diagnostics.append(
                QStringLiteral("PASS: Authentication.qml sign-in and account-creation views"));
        }
        const qsizetype before = engine.rootObjects().size();
        engine.load(source(QStringLiteral("MainShell.qml")));
        auto *item = engine.rootObjects().size() == before + 1
                         ? qobject_cast<QQuickItem *>(engine.rootObjects().constLast())
                         : nullptr;
        if (!item)
        {
            diagnostics.append(QStringLiteral("FAIL: MainShell.qml did not create an item"));
            qmlFailed = true;
        }
        else
        {
            shellWindow.resize(1160, 820);
            item->setParentItem(shellWindow.contentItem());
            item->setWidth(1160);
            item->setHeight(820);
            polishItems(item);
            application.processEvents();
            polishItems(item);
            int workspaceCount = 0;
            int overviewCount = 0;
            countDelegates(item, workspaceCount, overviewCount);
            if (workspaceCount < 1 || overviewCount != shell.sections.size())
            {
                diagnostics.append(
                    QStringLiteral(
                        "FAIL: MainShell.qml created %1 workspace and %2 overview delegates")
                        .arg(workspaceCount)
                        .arg(overviewCount));
                qmlFailed = true;
            }
            else
                diagnostics.append(
                    QStringLiteral("PASS: MainShell.qml with workspace and overview delegates"));
            if (!hasObjectName(item, QStringLiteral("workspacePlannerPanel"))) {
                diagnostics.append(QStringLiteral("FAIL: MainShell.qml did not create the embedded Planner panel"));
                qmlFailed = true;
            } else diagnostics.append(QStringLiteral("PASS: embedded Planner panel construction"));
            if (shell.assistantRoute != 9) {
                diagnostics.append(QStringLiteral("FAIL: Assistant shortcut route must remain module route 9"));
                qmlFailed = true;
            }
            if (!moduleNavigationMatchesBaseline(item)) {
                diagnostics.append(QStringLiteral("FAIL: module sidebar labels, icons, divider, or routes changed"));
                qmlFailed = true;
            }
            if (countAssistantNavigation(item) != 1) {
                diagnostics.append(QStringLiteral("FAIL: Assistant navigation must occupy module index 9 exactly once"));
                qmlFailed = true;
            } else diagnostics.append(QStringLiteral("PASS: Assistant navigation at module index 9"));
            if (countBuildTestNavigation(item) != 1) {
                diagnostics.append(QStringLiteral("FAIL: Build & Test navigation must occupy module index 10 exactly once"));
                qmlFailed = true;
            } else diagnostics.append(QStringLiteral("PASS: Build & Test navigation at module index 10"));
        }
    }
    success = success && !qmlFailed;
    diagnostics.append(success ? QStringLiteral("PASS: packaged runtime")
                               : QStringLiteral("FAIL: packaged runtime"));
    const QByteArray output = diagnostics.join(QLatin1Char('\n')).toUtf8() + '\n';
    if (!reportPath.isEmpty())
    {
        QFile report(reportPath);
        if (!report.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
            report.write(output) != output.size())
            return 3;
    }
    if (!success)
        qCritical().noquote() << QString::fromUtf8(output);
    return success ? 0 : 2;
}
} // namespace devhub::app
