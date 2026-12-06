#pragma once

#include <QCoreApplication>
#include <QVariantList>

#include <array>

namespace devhub::presentation::shell {

enum class ModuleRoute : int {
    Overview = 0,
    Git = 1,
    Services = 2,
    Ports = 3,
    Logs = 4,
    Database = 5,
    Notes = 6,
    Files = 7,
    Settings = 8,
    Assistant = 9,
    BuildTest = 10,
    GitHub = 11
};

constexpr int moduleRouteId(ModuleRoute route) noexcept
{
    return static_cast<int>(route);
}

struct ModuleNavigationEntry final {
    ModuleRoute route;
    const char* commandId;
    const char* title;
    const char* sidebarTitle;
    const char16_t* sidebarIcon;
    bool sidebarVisible;
    bool dividerBefore;
};

inline constexpr std::array<ModuleNavigationEntry, 12> ModuleNavigationEntries{{
    {ModuleRoute::Overview, "nav.overview", QT_TRANSLATE_NOOP("devhub::presentation::shell::MainWindow", "Overview"), QT_TRANSLATE_NOOP("MainShell", "Overview"), u"\u2302", true, false},
    {ModuleRoute::Git, "nav.git", QT_TRANSLATE_NOOP("devhub::presentation::shell::MainWindow", "Git"), QT_TRANSLATE_NOOP("MainShell", "Git"), u"\u2442", true, false},
    {ModuleRoute::Services, "nav.services", QT_TRANSLATE_NOOP("devhub::presentation::shell::MainWindow", "Services"), QT_TRANSLATE_NOOP("MainShell", "Services"), u"\u25b7", true, false},
    {ModuleRoute::Ports, "nav.ports", QT_TRANSLATE_NOOP("devhub::presentation::shell::MainWindow", "Ports"), QT_TRANSLATE_NOOP("MainShell", "Ports"), u"\u25c9", true, false},
    {ModuleRoute::Logs, "nav.logs", QT_TRANSLATE_NOOP("devhub::presentation::shell::MainWindow", "Logs"), QT_TRANSLATE_NOOP("MainShell", "Logs"), u"\u2261", true, false},
    {ModuleRoute::Database, "nav.database", QT_TRANSLATE_NOOP("devhub::presentation::shell::MainWindow", "Database"), QT_TRANSLATE_NOOP("MainShell", "Database"), u"\u25a4", true, false},
    {ModuleRoute::Notes, "nav.notes", QT_TRANSLATE_NOOP("devhub::presentation::shell::MainWindow", "Notes"), QT_TRANSLATE_NOOP("MainShell", "Notes"), u"\u25a7", true, false},
    {ModuleRoute::Files, "nav.files", QT_TRANSLATE_NOOP("devhub::presentation::shell::MainWindow", "Files"), QT_TRANSLATE_NOOP("MainShell", "Files"), u"\u25b1", true, false},
    {ModuleRoute::Settings, "nav.settings", QT_TRANSLATE_NOOP("devhub::presentation::shell::MainWindow", "Settings"), QT_TRANSLATE_NOOP("MainShell", "Settings"), u"", false, false},
    {ModuleRoute::Assistant, "nav.assistant", QT_TRANSLATE_NOOP("devhub::presentation::shell::MainWindow", "Assistant"), QT_TRANSLATE_NOOP("MainShell", "Assistant"), u"\u2726", true, true},
    {ModuleRoute::BuildTest, "nav.build-test", QT_TRANSLATE_NOOP("devhub::presentation::shell::MainWindow", "Build & Test"), QT_TRANSLATE_NOOP("MainShell", "Build & Test"), u"\u2692", true, false},
    {ModuleRoute::GitHub, "nav.github", QT_TRANSLATE_NOOP("devhub::presentation::shell::MainWindow", "GitHub"), QT_TRANSLATE_NOOP("MainShell", "GitHub"), u"\u21c4", true, false}
}};

inline QVariantList sidebarNavigationItems()
{
    QVariantList items;
    for (const auto& entry : ModuleNavigationEntries) {
        if (entry.sidebarVisible) {
            items.append(QVariantMap{
                {QStringLiteral("title"), QCoreApplication::translate("MainShell", entry.sidebarTitle)},
                {QStringLiteral("routeId"), moduleRouteId(entry.route)},
                {QStringLiteral("icon"), QString::fromUtf16(entry.sidebarIcon)},
                {QStringLiteral("dividerBefore"), entry.dividerBefore}
            });
        }
    }
    return items;
}

constexpr bool isRestorableModuleRoute(int routeId) noexcept
{
    return (routeId > moduleRouteId(ModuleRoute::Overview)
            && routeId < moduleRouteId(ModuleRoute::Settings))
        || (routeId > moduleRouteId(ModuleRoute::Settings)
            && routeId <= moduleRouteId(ModuleRoute::GitHub));
}

} // namespace devhub::presentation::shell
