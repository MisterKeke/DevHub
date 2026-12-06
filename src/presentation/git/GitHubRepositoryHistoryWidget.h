#pragma once

#include "../../application/github/GitHubTypes.h"

#include <QWidget>

#include <optional>

class QLabel;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;

namespace devhub::application::github { class GitHubService; }

namespace devhub::presentation::git {

class GitHubRepositoryHistoryWidget final : public QWidget
{
public:
    explicit GitHubRepositoryHistoryWidget(application::github::GitHubService& service,
                                           QWidget* parent = nullptr);

    void setRepository(std::optional<application::github::GitHubRepository> repository);
    void clearHistory();
    void loadIfNeeded();

private:
    void loadMore();
    void loadSelectedRun(qint64 runId);
    void renderHistory(QVector<application::github::GitHubWorkflowRun> runs,
                       bool hasMore, int page, const QString& error);
    void renderRunJobs(qint64 runId,
                       const QVector<application::github::GitHubWorkflowJob>& jobs,
                       const QString& error);
    void renderJobLog(qint64 jobId, const QString& text, bool truncated, const QString& error);
    void selectJob(int row);

    application::github::GitHubService& m_service;
    std::optional<application::github::GitHubRepository> m_repository;
    QLabel* m_message = nullptr;
    QTableWidget* m_table = nullptr;
    QListWidget* m_jobs = nullptr;
    QPlainTextEdit* m_details = nullptr;
    QPushButton* m_more = nullptr;
    QPushButton* m_loadLogs = nullptr;
    QPushButton* m_openLink = nullptr;
    int m_page = 0;
    bool m_hasMore = false;
    qint64 m_currentRunId = 0;
    qint64 m_selectedLogJobId = 0;
    qint64 m_requestedLogJobId = 0;
};

} // namespace devhub::presentation::git
