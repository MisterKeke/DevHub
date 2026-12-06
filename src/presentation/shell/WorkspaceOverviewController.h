#pragma once

#include <QObject>
#include <QStringList>
#include <QVector>

#include <functional>

namespace devhub::application::overview { class OverviewStateComposer; }
namespace devhub::application::workspaces { class WorkspaceContext; }
namespace devhub::application::services {
class ServiceCoordinator;
struct ServiceRuntimeState;
}
namespace devhub::application::ports { class PortMonitorService; struct PortRecord; }
namespace devhub::presentation::git { class GitPage; }
namespace devhub::shared::security { class RedactionService; }

namespace devhub::presentation::shell {

class WorkspaceOverviewController final : public QObject
{
public:
    using ServiceStateHandler = std::function<void(
        const QString&, const application::services::ServiceRuntimeState&)>;

    WorkspaceOverviewController(application::overview::OverviewStateComposer& composer,
                                application::workspaces::WorkspaceContext& workspaceContext,
                                application::services::ServiceCoordinator& services,
                                application::ports::PortMonitorService& ports,
                                const shared::security::RedactionService& redactor,
                                QObject* parent = nullptr);

    void setWorkspace(const QString& id, const QString& name, const QString& path, bool active);
    void setDatabaseAndNotes(bool active, int databaseCount, QStringList databaseNames,
                             int noteCount, QStringList notePreviews);
    void connectModuleUpdates(presentation::git::GitPage& gitPage,
                              ServiceStateHandler serviceStateHandler);

private:
    void updateServices();
    void updatePorts(const QVector<application::ports::PortRecord>& records);

    application::overview::OverviewStateComposer& m_composer;
    application::workspaces::WorkspaceContext& m_workspaceContext;
    application::services::ServiceCoordinator& m_services;
    application::ports::PortMonitorService& m_ports;
    const shared::security::RedactionService& m_redactor;
    qint64 m_observedLogBytes = 0;
    QStringList m_recentLogLines;
};

} // namespace devhub::presentation::shell
