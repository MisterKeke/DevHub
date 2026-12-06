#include "ModuleNavigationController.h"

#include "../../presentation/widgets/CurrentPageStack.h"
#include "../assistant/AssistantPage.h"

#include <QDialog>
#include <QMetaType>
#include <QScreen>
#include <QSettings>
#include <QVariant>
#include <QWidget>

#include <array>

namespace devhub::presentation::shell {
namespace {

constexpr auto LastModuleRouteKey = "window/lastModuleRoute";
constexpr auto LegacyLastPageKey = "window/lastPage";

bool isSupportedRoute(int routeId) noexcept
{
    return routeId >= moduleRouteId(ModuleRoute::Overview)
        && routeId <= moduleRouteId(ModuleRoute::GitHub);
}

int restorableRoute(int routeId) noexcept
{
    return isRestorableModuleRoute(routeId) || routeId == moduleRouteId(ModuleRoute::Overview)
        ? routeId : moduleRouteId(ModuleRoute::Overview);
}

} // namespace

ModuleNavigationController::ModuleNavigationController(
    QDialog* moduleWindow, devhub::presentation::widgets::CurrentPageStack* pageHost, QObject* parent)
    : QObject(parent), m_moduleWindow(moduleWindow), m_pageHost(pageHost)
{
    if (m_moduleWindow) {
        connect(m_moduleWindow, &QDialog::finished, this,
                [this](int) { emit moduleWindowClosed(); });
    }
}

void ModuleNavigationController::setPages(QHash<int, QWidget*> pages)
{
    m_pages = std::move(pages);
}

void ModuleNavigationController::setNotesRefreshHandler(std::function<void()> handler)
{
    m_notesRefreshHandler = std::move(handler);
}

void ModuleNavigationController::setAssistantActivationHandler(std::function<void()> handler)
{
    m_assistantActivationHandler = std::move(handler);
}

int ModuleNavigationController::readRouteSetting(const QVariant& value, bool* valid)
{
    *valid = false;
    const int type = value.metaType().id();
    if (type != QMetaType::Int && type != QMetaType::UInt && type != QMetaType::LongLong
        && type != QMetaType::ULongLong && type != QMetaType::QString && type != QMetaType::QByteArray)
        return moduleRouteId(ModuleRoute::Overview);

    bool converted = false;
    const int routeId = value.toInt(&converted);
    *valid = converted && isSupportedRoute(routeId);
    return *valid ? restorableRoute(routeId) : moduleRouteId(ModuleRoute::Overview);
}

int ModuleNavigationController::readLegacyStackIndex(const QVariant& value, bool* valid)
{
    // window/lastPage was written by both route selection and clean shutdown.
    // Without provenance, interpret it as the verified stack index from the
    // layout that wrote it. GitHub was inserted at index 2, before Services.
    static constexpr std::array<int, 12> LegacyStackRoutes{
        moduleRouteId(ModuleRoute::Overview), moduleRouteId(ModuleRoute::Git),
        moduleRouteId(ModuleRoute::GitHub), moduleRouteId(ModuleRoute::Services),
        moduleRouteId(ModuleRoute::Ports), moduleRouteId(ModuleRoute::Logs),
        moduleRouteId(ModuleRoute::Database), moduleRouteId(ModuleRoute::Notes),
        moduleRouteId(ModuleRoute::Files), moduleRouteId(ModuleRoute::Settings),
        moduleRouteId(ModuleRoute::Assistant), moduleRouteId(ModuleRoute::BuildTest)
    };

    *valid = false;
    const int type = value.metaType().id();
    if (type != QMetaType::Int && type != QMetaType::UInt && type != QMetaType::LongLong
        && type != QMetaType::ULongLong && type != QMetaType::QString && type != QMetaType::QByteArray)
        return moduleRouteId(ModuleRoute::Overview);

    bool converted = false;
    const int stackIndex = value.toInt(&converted);
    *valid = converted && stackIndex >= 0 && stackIndex < static_cast<int>(LegacyStackRoutes.size());
    return *valid ? restorableRoute(LegacyStackRoutes.at(static_cast<size_t>(stackIndex)))
                  : moduleRouteId(ModuleRoute::Overview);
}

int ModuleNavigationController::restore(QSettings& settings, bool enabled)
{
    int routeId = moduleRouteId(ModuleRoute::Overview);
    if (enabled) {
        if (settings.contains(QLatin1String(LastModuleRouteKey))) {
            bool valid = false;
            routeId = readRouteSetting(settings.value(QLatin1String(LastModuleRouteKey)), &valid);
            if (!valid) routeId = moduleRouteId(ModuleRoute::Overview);
        } else if (settings.contains(QLatin1String(LegacyLastPageKey))) {
            bool valid = false;
            routeId = readLegacyStackIndex(settings.value(QLatin1String(LegacyLastPageKey)), &valid);
            if (valid) {
                settings.setValue(QLatin1String(LastModuleRouteKey), routeId);
                settings.remove(QLatin1String(LegacyLastPageKey));
            }
        }
    }

    m_lastSelectedRoute = restorableRoute(routeId);
    showRoute(m_lastSelectedRoute);
    emit routeSelected(m_lastSelectedRoute);
    return m_lastSelectedRoute;
}

bool ModuleNavigationController::select(int routeId)
{
    if (!isSupportedRoute(routeId) || !m_pages.contains(routeId)) return false;
    const auto route = static_cast<ModuleRoute>(routeId);
    if (route == ModuleRoute::Settings) {
        emit settingsRequested();
        return true;
    }

    m_lastSelectedRoute = routeId;
    QSettings settings;
    persist(settings);
    showRoute(routeId);
    emit routeSelected(routeId);
    return true;
}

void ModuleNavigationController::persist(QSettings& settings) const
{
    const int routeId = restorableRoute(m_lastSelectedRoute);
    settings.setValue(QLatin1String(LastModuleRouteKey), routeId);
    settings.remove(QLatin1String(LegacyLastPageKey));
}

void ModuleNavigationController::showRoute(int routeId)
{
    if (!m_moduleWindow || !m_pageHost || !m_pages.contains(routeId)) return;
    const auto route = static_cast<ModuleRoute>(routeId);
    if (route == ModuleRoute::Overview) {
        m_moduleWindow->hide();
        return;
    }

    m_pageHost->setCurrentWidget(m_pages.value(routeId));
    if (route == ModuleRoute::Notes && m_notesRefreshHandler) m_notesRefreshHandler();
    if (route == ModuleRoute::Assistant && m_assistantActivationHandler)
        m_assistantActivationHandler();
    m_moduleWindow->setWindowTitle(tr("DevHub — %1").arg(QCoreApplication::translate(
        "devhub::presentation::shell::MainWindow",
        ModuleNavigationEntries.at(static_cast<size_t>(routeId)).title)));
    m_moduleWindow->show();

    // Clamp the complete decorated window to the current monitor's work area.
    if (auto* targetScreen = m_moduleWindow->screen()) {
        const QRect available = targetScreen->availableGeometry();
        const QSize decoration = m_moduleWindow->frameGeometry().size() - m_moduleWindow->size();
        const QSize limit = available.size() - decoration;
        m_moduleWindow->resize(m_moduleWindow->size().boundedTo(limit));
        const QSize frame = m_moduleWindow->frameGeometry().size();
        const QPoint position(qBound(available.left(), m_moduleWindow->frameGeometry().left(),
                                     qMax(available.left(), available.right() - frame.width() + 1)),
                              qBound(available.top(), m_moduleWindow->frameGeometry().top(),
                                     qMax(available.top(), available.bottom() - frame.height() + 1)));
        m_moduleWindow->move(position);
    }
    m_moduleWindow->raise();
    m_moduleWindow->activateWindow();
}

} // namespace devhub::presentation::shell
