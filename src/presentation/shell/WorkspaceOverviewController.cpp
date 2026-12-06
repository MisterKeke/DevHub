#include "WorkspaceOverviewController.h"

#include "../git/GitPage.h"
#include "../../application/overview/OverviewStateComposer.h"
#include "../../application/ports/PortMonitorService.h"
#include "../../application/ports/PortTypes.h"
#include "../../application/services/ServiceCoordinator.h"
#include "../../application/services/ServiceTypes.h"
#include "../../application/workspaces/WorkspaceContext.h"
#include "../../shared/security/RedactionService.h"

#include <QCoreApplication>

namespace devhub::presentation::shell {
namespace {
QString mainWindowText(const char* text)
{
    return QCoreApplication::translate("devhub::presentation::shell::MainWindow", text);
}

application::overview::OverviewSection section(
    QString id, QString title, QString summary, QStringList actions = {},
    QString error = {}, QStringList details = {}, QString status = {}, QString tone = {})
{
    application::overview::OverviewSection value;
    value.id = std::move(id);
    value.title = std::move(title);
    value.summary = std::move(summary);
    value.actions = std::move(actions);
    value.error = std::move(error);
    value.details = std::move(details);
    value.statusLabel = std::move(status);
    value.statusTone = std::move(tone);
    return value;
}

QString serviceLifecycleText(application::services::ServiceLifecycleState state)
{
    using State = application::services::ServiceLifecycleState;
    switch (state) {
    case State::Starting: return mainWindowText("Starting");
    case State::Running: return mainWindowText("Running");
    case State::Stopping: return mainWindowText("Stopping");
    case State::Failed: return mainWindowText("Failed");
    case State::Stopped: return mainWindowText("Stopped");
    }
    return mainWindowText("Stopped");
}
} // namespace

WorkspaceOverviewController::WorkspaceOverviewController(
    application::overview::OverviewStateComposer& composer,
    application::workspaces::WorkspaceContext& workspaceContext,
    application::services::ServiceCoordinator& services,
    application::ports::PortMonitorService& ports,
    const shared::security::RedactionService& redactor,
    QObject* parent)
    : QObject(parent), m_composer(composer), m_workspaceContext(workspaceContext),
      m_services(services), m_ports(ports), m_redactor(redactor)
{
}

void WorkspaceOverviewController::setWorkspace(
    const QString& id, const QString& name, const QString& path, bool active)
{
    m_observedLogBytes = 0;
    m_recentLogLines.clear();
    m_composer.setWorkspace(id, name, path);
    if (!active) {
        for (const QString& sectionId : {QStringLiteral("git"), QStringLiteral("services"),
                QStringLiteral("ports"), QStringLiteral("logs"), QStringLiteral("database"),
                QStringLiteral("notes")}) {
            m_composer.removeSection(sectionId);
        }
        return;
    }

    m_composer.updateSection(section(QStringLiteral("git"), mainWindowText("Git status"),
        mainWindowText("Refresh Git to inspect the current branch and working tree."),
        {QStringLiteral("nav.git")}, {},
        {mainWindowText("Branch, sync, and changed files appear after refresh.")},
        mainWindowText("Needs refresh"), QStringLiteral("info")));
    updateServices();
    updatePorts(m_ports.records());
    m_composer.updateSection(section(QStringLiteral("logs"), mainWindowText("Recent logs"),
        mainWindowText("%1 bytes of service output received this session.").arg(m_observedLogBytes),
        {QStringLiteral("nav.logs")}, {}, m_recentLogLines,
        m_recentLogLines.isEmpty() ? mainWindowText("Waiting") : mainWindowText("Live"),
        m_recentLogLines.isEmpty() ? QStringLiteral("info") : QStringLiteral("success")));
}

void WorkspaceOverviewController::setDatabaseAndNotes(
    bool active, int databaseCount, QStringList databaseNames, int noteCount, QStringList notePreviews)
{
    if (!active) return;
    m_composer.updateSection(section(QStringLiteral("database"), mainWindowText("Database"),
        mainWindowText("%1 saved database reference(s).").arg(databaseCount),
        {QStringLiteral("nav.database")}, {}, std::move(databaseNames),
        databaseCount > 0 ? mainWindowText("SQLite") : mainWindowText("No database"),
        databaseCount > 0 ? QStringLiteral("success") : QStringLiteral("info")));
    m_composer.updateSection(section(QStringLiteral("notes"), mainWindowText("Notes"),
        mainWindowText("%1 notes and folders available.").arg(noteCount),
        {QStringLiteral("nav.notes")}, {}, std::move(notePreviews),
        noteCount > 0 ? mainWindowText("Available") : mainWindowText("Empty"),
        noteCount > 0 ? QStringLiteral("success") : QStringLiteral("info")));
}

void WorkspaceOverviewController::connectModuleUpdates(
    presentation::git::GitPage& gitPage, ServiceStateHandler serviceStateHandler)
{
    connect(&gitPage, &presentation::git::GitPage::overviewUpdated, this,
        [this](const QString& summary, const QStringList& details,
               const QString& status, const QString& tone) {
            if (!m_workspaceContext.activeWorkspace()) return;
            m_composer.updateSection(section(QStringLiteral("git"), mainWindowText("Git status"), summary,
                {QStringLiteral("nav.git")}, {}, details, status, tone));
        });

    connect(&m_services, &application::services::ServiceCoordinator::stateChanged, this,
        [this, serviceStateHandler = std::move(serviceStateHandler)](
                const QString& serviceId, const application::services::ServiceRuntimeState& state) {
            if (serviceStateHandler) serviceStateHandler(serviceId, state);
            if (!m_workspaceContext.activeWorkspace()) return;
            updateServices();
        });
    connect(&m_ports, &application::ports::PortMonitorService::recordsChanged, this,
        [this](const QVector<application::ports::PortRecord>& records) {
            if (!m_workspaceContext.activeWorkspace()) return;
            updatePorts(records);
        });
    connect(&m_ports, &application::ports::PortMonitorService::refreshStarted, this, [this] {
        if (!m_workspaceContext.activeWorkspace()) return;
        auto value = section(QStringLiteral("ports"), mainWindowText("Open ports"),
            mainWindowText("Refreshing open ports…"),
            {QStringLiteral("nav.ports"), QStringLiteral("ports.refresh")}, {}, {},
            mainWindowText("Scanning"), QStringLiteral("info"));
        value.loading = true;
        m_composer.updateSection(std::move(value));
    });
    connect(&m_services, &application::services::ServiceCoordinator::outputAvailable, this,
        [this](const QString&, const QByteArray& bytes, bool) {
            m_observedLogBytes += bytes.size();
            const auto lines = QString::fromUtf8(bytes).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
            for (QString line : lines) {
                line = m_redactor.redact(line.trimmed());
                if (line.isEmpty()) continue;
                m_recentLogLines.append(line.left(180));
            }
            while (m_recentLogLines.size() > 4) m_recentLogLines.removeFirst();
            if (!m_workspaceContext.activeWorkspace()) return;
            m_composer.updateSection(section(QStringLiteral("logs"), mainWindowText("Recent logs"),
                mainWindowText("%1 bytes of service output received this session.").arg(m_observedLogBytes),
                {QStringLiteral("nav.logs")}, {}, m_recentLogLines,
                mainWindowText("Live"), QStringLiteral("success")));
        });
    connect(&m_ports, &application::ports::PortMonitorService::refreshFailed, this,
        [this](const QString& message) {
            if (!m_workspaceContext.activeWorkspace()) return;
            auto value = section(QStringLiteral("ports"), mainWindowText("Open ports"),
                mainWindowText("The latest scan failed; showing the previous cached results."),
                {QStringLiteral("nav.ports"), QStringLiteral("ports.refresh")}, message, {},
                mainWindowText("Scan failed"), QStringLiteral("error"));
            m_composer.updateSection(std::move(value));
        });
}

void WorkspaceOverviewController::updateServices()
{
    const auto states = m_services.states();
    int running = 0;
    int failed = 0;
    QStringList details;
    for (const auto& state : states) {
        running += state.lifecycle == application::services::ServiceLifecycleState::Running ? 1 : 0;
        failed += state.lifecycle == application::services::ServiceLifecycleState::Failed ? 1 : 0;
        if (details.size() < 4)
            details.append(mainWindowText("%1  ·  %2").arg(state.definition.name, serviceLifecycleText(state.lifecycle)));
    }
    m_composer.updateSection(section(QStringLiteral("services"), mainWindowText("Services and run"),
        mainWindowText("%1 running · %2 failed · %3 tracked").arg(running).arg(failed).arg(states.size()),
        {QStringLiteral("nav.services"), QStringLiteral("workspace.terminal")}, {}, details,
        failed > 0 ? mainWindowText("Attention")
                   : running > 0 ? mainWindowText("Running") : mainWindowText("Stopped"),
        failed > 0 ? QStringLiteral("error")
                   : running > 0 ? QStringLiteral("success") : QStringLiteral("warning")));
}

void WorkspaceOverviewController::updatePorts(const QVector<application::ports::PortRecord>& records)
{
    QStringList details;
    for (const auto& record : records) {
        if (details.size() >= 4) break;
        const QString processName = record.processName.isEmpty()
            ? mainWindowText("Unknown process") : record.processName;
        details.append(mainWindowText("%1  ·  %2  ·  %3").arg(record.localPort)
            .arg(application::ports::protocolName(record.protocol), processName));
    }
    m_composer.updateSection(section(QStringLiteral("ports"), mainWindowText("Open ports"),
        mainWindowText("%1 open port record(s) in the latest scan.").arg(records.size()),
        {QStringLiteral("nav.ports"), QStringLiteral("ports.refresh")}, {}, details,
        records.isEmpty() ? mainWindowText("Clear") : mainWindowText("Listening"),
        records.isEmpty() ? QStringLiteral("info") : QStringLiteral("success")));
}

} // namespace devhub::presentation::shell
