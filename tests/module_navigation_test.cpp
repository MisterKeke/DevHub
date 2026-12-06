#include "../src/presentation/shell/ModuleNavigationController.h"

#include "../src/presentation/widgets/CurrentPageStack.h"

#include <QDialog>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QVBoxLayout>
#include <QWidget>

#include <memory>

using namespace devhub::presentation::shell;

class ModuleNavigationTest final : public QObject
{
    Q_OBJECT
private:
    struct Shell final {
        QDialog window;
        devhub::presentation::widgets::CurrentPageStack stack{&window};
        QVBoxLayout layout{&window};
        QWidget* overview = nullptr;
        QWidget* git = nullptr;
        QWidget* github = nullptr;
        QWidget* notes = nullptr;
        QWidget* files = nullptr;
        QWidget* buildTest = nullptr;
        ModuleNavigationController navigation{&window, &stack};

        Shell()
        {
            layout.addWidget(&stack);
            overview = addPage();
            git = addPage();
            github = addPage();
            QWidget* services = addPage();
            QWidget* ports = addPage();
            QWidget* logs = addPage();
            QWidget* database = addPage();
            notes = addPage();
            files = addPage();
            QWidget* settings = addPage();
            QWidget* assistant = addPage();
            buildTest = addPage();
            navigation.setPages({
                {moduleRouteId(ModuleRoute::Overview), overview},
                {moduleRouteId(ModuleRoute::Git), git},
                {moduleRouteId(ModuleRoute::GitHub), github},
                {moduleRouteId(ModuleRoute::Services), services},
                {moduleRouteId(ModuleRoute::Ports), ports},
                {moduleRouteId(ModuleRoute::Logs), logs},
                {moduleRouteId(ModuleRoute::Database), database},
                {moduleRouteId(ModuleRoute::Notes), notes},
                {moduleRouteId(ModuleRoute::Files), files},
                {moduleRouteId(ModuleRoute::Settings), settings},
                {moduleRouteId(ModuleRoute::Assistant), assistant},
                {moduleRouteId(ModuleRoute::BuildTest), buildTest}
            });
        }

        QWidget* addPage()
        {
            auto* page = new QWidget(&stack);
            stack.addWidget(page);
            return page;
        }
    };

private slots:
    void initTestCase()
    {
        m_root = std::make_unique<QTemporaryDir>();
        QVERIFY(m_root->isValid());
        QCoreApplication::setOrganizationName(QStringLiteral("DevHubModuleNavigationTests"));
        QCoreApplication::setApplicationName(QStringLiteral("ModuleNavigation"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_root->path());
    }

private:
    std::unique_ptr<QSettings> settings() const
    {
        auto result = std::make_unique<QSettings>();
        result->clear();
        result->sync();
        return result;
    }

private slots:
    void notesSelectionSurvivesAcceptedCloseAndReconstruction()
    {
        auto store = settings();
        {
            Shell shell;
            QVERIFY(shell.navigation.select(moduleRouteId(ModuleRoute::Notes)));
            QCOMPARE(shell.stack.currentIndex(), 7);
            store->sync();
            QCOMPARE(store->value(QStringLiteral("window/lastModuleRoute")).toInt(),
                     moduleRouteId(ModuleRoute::Notes));
            QVERIFY(!store->contains(QStringLiteral("window/lastPage")));

            // MainWindow calls this only after all close guards accept shutdown.
            shell.navigation.persist(*store);
        }

        Shell reopened;
        QCOMPARE(reopened.navigation.restore(*store, true), moduleRouteId(ModuleRoute::Notes));
        QCOMPARE(reopened.stack.currentWidget(), reopened.notes);
        QVERIFY(reopened.stack.currentWidget() != reopened.files);
    }

    void githubAndBuildTestUseStableRouteIds()
    {
        auto store = settings();
        Shell shell;
        QVERIFY(shell.navigation.select(moduleRouteId(ModuleRoute::GitHub)));
        QCOMPARE(shell.stack.currentIndex(), 2);
        store->sync();
        QCOMPARE(store->value(QStringLiteral("window/lastModuleRoute")).toInt(),
                 moduleRouteId(ModuleRoute::GitHub));
        QVERIFY(shell.navigation.select(moduleRouteId(ModuleRoute::BuildTest)));
        QCOMPARE(shell.stack.currentIndex(), 11);
        store->sync();
        QCOMPARE(store->value(QStringLiteral("window/lastModuleRoute")).toInt(),
                 moduleRouteId(ModuleRoute::BuildTest));
    }

    void overviewIsRestorableAndSettingsIsTransient()
    {
        auto store = settings();
        Shell shell;
        QVERIFY(shell.navigation.select(moduleRouteId(ModuleRoute::Notes)));
        QSignalSpy settingsRequested(&shell.navigation, &ModuleNavigationController::settingsRequested);
        QVERIFY(shell.navigation.select(moduleRouteId(ModuleRoute::Settings)));
        QCOMPARE(settingsRequested.size(), 1);
        QCOMPARE(shell.navigation.lastSelectedRoute(), moduleRouteId(ModuleRoute::Notes));
        store->sync();
        QCOMPARE(store->value(QStringLiteral("window/lastModuleRoute")).toInt(),
                 moduleRouteId(ModuleRoute::Notes));

        QVERIFY(shell.navigation.select(moduleRouteId(ModuleRoute::Overview)));
        store->sync();
        QCOMPARE(store->value(QStringLiteral("window/lastModuleRoute")).toInt(),
                 moduleRouteId(ModuleRoute::Overview));
        Shell reopened;
        QCOMPARE(reopened.navigation.restore(*store, true), moduleRouteId(ModuleRoute::Overview));
        QVERIFY(!reopened.window.isVisible());
    }

    void disabledRestorationStartsAtOverview()
    {
        auto store = settings();
        store->setValue(QStringLiteral("window/lastModuleRoute"), moduleRouteId(ModuleRoute::Notes));
        Shell shell;
        QCOMPARE(shell.navigation.restore(*store, false), moduleRouteId(ModuleRoute::Overview));
        QCOMPARE(shell.stack.currentWidget(), shell.overview);
        QVERIFY(!shell.window.isVisible());
    }

    void malformedUnknownAndNonRestorableRoutesFallBackToOverview()
    {
        for (const QVariant& value : {QVariant(QStringLiteral("bad")), QVariant(42),
                                      QVariant(moduleRouteId(ModuleRoute::Settings))}) {
            auto store = settings();
            store->setValue(QStringLiteral("window/lastModuleRoute"), value);
            Shell shell;
            QCOMPARE(shell.navigation.restore(*store, true), moduleRouteId(ModuleRoute::Overview));
            QCOMPARE(shell.stack.currentWidget(), shell.overview);
        }
    }

    void legacyStackIndicesMigrateUsingHistoricalLayout()
    {
        const QList<QPair<int, int>> cases{
            {7, moduleRouteId(ModuleRoute::Notes)},
            {2, moduleRouteId(ModuleRoute::GitHub)},
            {11, moduleRouteId(ModuleRoute::BuildTest)},
            {9, moduleRouteId(ModuleRoute::Overview)}
        };
        for (const auto& [legacyIndex, expectedRoute] : cases) {
            auto store = settings();
            store->setValue(QStringLiteral("window/lastPage"), legacyIndex);
            Shell shell;
            QCOMPARE(shell.navigation.restore(*store, true), expectedRoute);
            store->sync();
            QCOMPARE(store->value(QStringLiteral("window/lastModuleRoute")).toInt(), expectedRoute);
            QVERIFY(!store->contains(QStringLiteral("window/lastPage")));
        }
    }

    void aNewSettingTakesPrecedenceOverLegacyState()
    {
        auto store = settings();
        store->setValue(QStringLiteral("window/lastModuleRoute"), moduleRouteId(ModuleRoute::Notes));
        store->setValue(QStringLiteral("window/lastPage"), 8);
        Shell shell;
        QCOMPARE(shell.navigation.restore(*store, true), moduleRouteId(ModuleRoute::Notes));
        QCOMPARE(store->value(QStringLiteral("window/lastPage")).toInt(), 8);
    }

private:
    std::unique_ptr<QTemporaryDir> m_root;
};

QTEST_MAIN(ModuleNavigationTest)
#include "module_navigation_test.moc"
