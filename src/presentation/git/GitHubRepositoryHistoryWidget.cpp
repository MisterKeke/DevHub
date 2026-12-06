#include "GitHubRepositoryHistoryWidget.h"

#include "GitHubPanelFormatting.h"
#include "../../application/github/GitHubService.h"

#include <QDesktopServices>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

namespace devhub::presentation::git {

GitHubRepositoryHistoryWidget::GitHubRepositoryHistoryWidget(
    application::github::GitHubService& service, QWidget* parent)
    : QWidget(parent), m_service(service)
{
    setObjectName(QStringLiteral("githubRepositoryHistoryWidget"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    m_message = new QLabel(tr("Repository workflow runs may not belong to the selected Pull Request."), this);
    m_message->setWordWrap(true);
    m_table = new QTableWidget(this);
    m_table->setObjectName(QStringLiteral("githubWorkflowHistoryTable"));
    m_table->setColumnCount(6);
    m_table->setHorizontalHeaderLabels({tr("Workflow"), tr("Status"), tr("Conclusion"),
        tr("Commit"), tr("Started"), tr("Duration")});
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSortingEnabled(true);
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_table->verticalHeader()->hide();
    m_jobs = new QListWidget(this);
    m_jobs->setObjectName(QStringLiteral("githubWorkflowJobs"));
    m_details = new QPlainTextEdit(this);
    m_details->setReadOnly(true);
    m_details->setPlaceholderText(tr("Select a job to inspect its failed steps, then load its log if needed."));
    m_more = new QPushButton(tr("Load more workflow runs"), this);
    m_more->setObjectName(QStringLiteral("githubWorkflowLoadMore"));
    m_more->setEnabled(false);
    auto* actions = new QHBoxLayout;
    m_loadLogs = new QPushButton(tr("Load selected job log"), this);
    m_loadLogs->setObjectName(QStringLiteral("githubWorkflowLoadJobLog"));
    m_loadLogs->setEnabled(false);
    m_openLink = new QPushButton(tr("Open in GitHub"), this);
    m_openLink->setEnabled(false);
    actions->addWidget(m_loadLogs);
    actions->addWidget(m_openLink);
    actions->addStretch();
    layout->addWidget(m_message);
    layout->addWidget(m_table, 3);
    layout->addWidget(m_jobs, 2);
    layout->addLayout(actions);
    layout->addWidget(m_details, 2);
    layout->addWidget(m_more, 0, Qt::AlignLeft);

    connect(m_more, &QPushButton::clicked, this, &GitHubRepositoryHistoryWidget::loadMore);
    connect(m_table, &QTableWidget::currentCellChanged, this,
        [this](int row, int, int, int) {
            if (row < 0 || !m_table->item(row, 0)) return;
            loadSelectedRun(m_table->item(row, 0)->data(Qt::UserRole).toLongLong());
        });
    connect(m_table, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        if (!m_table->item(row, 0)) return;
        const QUrl url(m_table->item(row, 0)->data(Qt::UserRole + 1).toString(), QUrl::StrictMode);
        if (trustedGitHubWebUrl(url.toString())) QDesktopServices::openUrl(url);
    });
    connect(m_jobs, &QListWidget::currentRowChanged, this,
            &GitHubRepositoryHistoryWidget::selectJob);
    connect(m_loadLogs, &QPushButton::clicked, this, [this] {
        if (!m_repository || m_selectedLogJobId <= 0) return;
        m_requestedLogJobId = m_selectedLogJobId;
        m_details->setPlainText(tr("Downloading a bounded GitHub Actions log…"));
        m_loadLogs->setEnabled(false);
        m_service.loadWorkflowJobLogs(*m_repository, m_requestedLogJobId);
    });
    connect(m_openLink, &QPushButton::clicked, this, [this] {
        const auto* item = m_jobs->currentItem();
        if (!item) return;
        const QUrl url(item->data(Qt::UserRole + 2).toString(), QUrl::StrictMode);
        if (trustedGitHubWebUrl(url.toString())) QDesktopServices::openUrl(url);
    });
    connect(&m_service, &application::github::GitHubService::workflowHistoryLoaded, this,
        [this](QVector<application::github::GitHubWorkflowRun> runs, bool hasMore, int page, QString error) {
            renderHistory(std::move(runs), hasMore, page, error);
        });
    connect(&m_service, &application::github::GitHubService::workflowRunJobsLoaded, this,
        [this](qint64 runId, QVector<application::github::GitHubWorkflowJob> jobs, QString error) {
            renderRunJobs(runId, jobs, error);
        });
    connect(&m_service, &application::github::GitHubService::workflowJobLogsLoaded, this,
        [this](qint64 jobId, const QString& text, bool truncated, const QString& error) {
            renderJobLog(jobId, text, truncated, error);
        });
}

void GitHubRepositoryHistoryWidget::setRepository(
    std::optional<application::github::GitHubRepository> repository)
{
    const auto same = [](const auto& left, const auto& right) {
        return left && right && left->remoteName == right->remoteName
            && left->owner == right->owner && left->name == right->name;
    };
    if (same(m_repository, repository) || (!m_repository && !repository)) return;
    m_repository = std::move(repository);
    clearHistory();
}

void GitHubRepositoryHistoryWidget::clearHistory()
{
    m_page = 0;
    m_hasMore = false;
    m_currentRunId = 0;
    m_selectedLogJobId = 0;
    m_requestedLogJobId = 0;
    m_table->setRowCount(0);
    m_jobs->clear();
    m_details->clear();
    m_more->setEnabled(false);
    m_more->hide();
    m_loadLogs->setEnabled(false);
    m_openLink->setEnabled(false);
    m_message->setText(tr("Repository workflow runs may not belong to the selected Pull Request."));
}

void GitHubRepositoryHistoryWidget::loadIfNeeded()
{
    if (!m_repository || m_page != 0) return;
    m_page = 1;
    m_message->setText(tr("Loading recent repository workflow runs…"));
    m_service.loadWorkflowHistory(*m_repository, m_page);
}

void GitHubRepositoryHistoryWidget::loadMore()
{
    if (!m_hasMore || !m_repository) return;
    ++m_page;
    m_message->setText(tr("Loading more workflow runs…"));
    m_more->setEnabled(false);
    m_service.loadWorkflowHistory(*m_repository, m_page);
}

void GitHubRepositoryHistoryWidget::loadSelectedRun(qint64 runId)
{
    if (!m_repository || runId <= 0) return;
    m_currentRunId = runId;
    m_selectedLogJobId = 0;
    m_requestedLogJobId = 0;
    m_jobs->clear();
    m_details->setPlainText(tr("Loading jobs for workflow run %1…").arg(runId));
    m_loadLogs->setEnabled(false);
    m_openLink->setEnabled(false);
    m_service.loadWorkflowRunJobs(*m_repository, runId);
}

void GitHubRepositoryHistoryWidget::renderHistory(
    QVector<application::github::GitHubWorkflowRun> runs, bool hasMore, int page, const QString& error)
{
    if (page != m_page || !m_repository) return;
    if (!error.isEmpty()) {
        m_message->setText(error);
        m_more->setEnabled(m_hasMore);
        return;
    }
    const bool sorting = m_table->isSortingEnabled();
    m_table->setSortingEnabled(false);
    for (const auto& run : runs) {
        const int row = m_table->rowCount();
        m_table->insertRow(row);
        auto* name = new QTableWidgetItem(run.name);
        name->setData(Qt::UserRole, run.id);
        name->setData(Qt::UserRole + 1, run.htmlUrl);
        m_table->setItem(row, 0, name);
        m_table->setItem(row, 1, new QTableWidgetItem(run.status));
        m_table->setItem(row, 2, new QTableWidgetItem(run.conclusion.isEmpty() ? tr("—") : run.conclusion));
        m_table->setItem(row, 3, new QTableWidgetItem(run.headSha.left(12)));
        m_table->setItem(row, 4, new QTableWidgetItem(dateText(run.startedAtUtc)));
        m_table->setItem(row, 5, new QTableWidgetItem(elapsedText(run.startedAtUtc, run.completedAtUtc)));
    }
    m_table->setSortingEnabled(sorting);
    m_hasMore = hasMore;
    m_more->setEnabled(hasMore);
    m_more->setVisible(hasMore);
    m_message->setText(tr("Repository history: %1 workflow run(s). A run belongs to a Pull Request only when its commit matches that Pull Request's head commit.")
        .arg(m_table->rowCount()));
}

void GitHubRepositoryHistoryWidget::renderRunJobs(
    qint64 runId, const QVector<application::github::GitHubWorkflowJob>& jobs, const QString& error)
{
    if (runId != m_currentRunId) return;
    if (!error.isEmpty()) {
        m_details->setPlainText(error);
        return;
    }
    m_jobs->clear();
    for (const auto& job : jobs) {
        auto* item = new QListWidgetItem(tr("%1 — %2")
            .arg(job.name, application::github::checkRunStatusText(job.status, job.conclusion)), m_jobs);
        QStringList lines{tr("Job: %1").arg(job.name), tr("Status: %1").arg(job.status),
            tr("Conclusion: %1").arg(job.conclusion.isEmpty() ? tr("unknown") : job.conclusion),
            tr("Started: %1").arg(dateText(job.startedAtUtc)),
            tr("Completed: %1").arg(dateText(job.completedAtUtc))};
        for (const auto& step : job.failedSteps) lines << tr("Failed step: %1").arg(step);
        item->setData(Qt::UserRole, lines.join(QLatin1Char('\n')));
        item->setData(Qt::UserRole + 1, job.conclusion == QStringLiteral("failure") ? job.id : 0);
        item->setData(Qt::UserRole + 2, job.htmlUrl);
    }
    if (jobs.isEmpty()) m_details->setPlainText(tr("No jobs were returned for this workflow run."));
    else m_jobs->setCurrentRow(0);
}

void GitHubRepositoryHistoryWidget::selectJob(int row)
{
    m_selectedLogJobId = 0;
    m_requestedLogJobId = 0;
    m_loadLogs->setEnabled(false);
    m_openLink->setEnabled(false);
    if (row < 0) {
        m_details->clear();
        return;
    }
    const auto* item = m_jobs->item(row);
    m_details->setPlainText(item->data(Qt::UserRole).toString());
    m_selectedLogJobId = item->data(Qt::UserRole + 1).toLongLong();
    m_loadLogs->setEnabled(m_selectedLogJobId > 0);
    m_openLink->setEnabled(trustedGitHubWebUrl(item->data(Qt::UserRole + 2).toString()));
}

void GitHubRepositoryHistoryWidget::renderJobLog(
    qint64 jobId, const QString& text, bool truncated, const QString& error)
{
    if (jobId != m_requestedLogJobId || jobId != m_selectedLogJobId) return;
    m_details->setPlainText(!error.isEmpty() ? error
        : text + (truncated ? tr("\n\n[Log excerpt truncated by DevHub's display limit.]\n") : QString{}));
    m_loadLogs->setEnabled(true);
}

} // namespace devhub::presentation::git
