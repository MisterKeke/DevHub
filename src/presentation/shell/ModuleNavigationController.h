#pragma once

#include "ModuleNavigation.h"

#include <QHash>
#include <QObject>
#include <QVariant>

#include <functional>

class QDialog;
class QSettings;
class QWidget;

namespace devhub::presentation::widgets { class CurrentPageStack; }

namespace devhub::presentation::shell {

class ModuleNavigationController final : public QObject
{
    Q_OBJECT
public:
    explicit ModuleNavigationController(QDialog* moduleWindow,
                                        devhub::presentation::widgets::CurrentPageStack* pageHost,
                                        QObject* parent = nullptr);

    void setPages(QHash<int, QWidget*> pages);
    void setNotesRefreshHandler(std::function<void()> handler);
    void setAssistantActivationHandler(std::function<void()> handler);

    [[nodiscard]] int restore(QSettings& settings, bool enabled);
    [[nodiscard]] int lastSelectedRoute() const noexcept { return m_lastSelectedRoute; }
    [[nodiscard]] bool select(int routeId);
    void persist(QSettings& settings) const;

signals:
    void routeSelected(int routeId);
    void moduleWindowClosed();
    void settingsRequested();

private:
    [[nodiscard]] static int readRouteSetting(const QVariant& value, bool* valid);
    [[nodiscard]] static int readLegacyStackIndex(const QVariant& value, bool* valid);
    void showRoute(int routeId);

    QDialog* m_moduleWindow = nullptr;
    devhub::presentation::widgets::CurrentPageStack* m_pageHost = nullptr;
    QHash<int, QWidget*> m_pages;
    std::function<void()> m_notesRefreshHandler;
    std::function<void()> m_assistantActivationHandler;
    int m_lastSelectedRoute = moduleRouteId(ModuleRoute::Overview);
};

} // namespace devhub::presentation::shell
