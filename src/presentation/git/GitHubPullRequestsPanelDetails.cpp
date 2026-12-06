#include "GitHubPullRequestsPanel.h"

#include "GitHubRepositoryHistoryWidget.h"

#include "../widgets/SafeMarkdownBrowser.h"

#include <QFrame>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSplitter>
#include <QTableWidget>
#include <QTabWidget>
#include <QVBoxLayout>

namespace devhub::presentation::git {
namespace {
QLabel* statusLabel(QWidget* parent)
{
    auto* label = new QLabel(parent);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->hide();
    return label;
}
} // namespace

void GitHubPullRequestsPanel::buildDetailTabs(QWidget* right, QVBoxLayout* detailLayout)
{
    m_detailTabs = new QTabWidget(right);
    m_detailTabs->setObjectName(QStringLiteral("githubPullRequestDetailTabs"));
    m_detailTabs->setDocumentMode(true);
    auto* overviewPage = new QWidget(m_detailTabs);
    auto* overviewLayout = new QVBoxLayout(overviewPage);
    overviewLayout->setContentsMargins(0, 0, 0, 0);
    m_overview = new presentation::widgets::SafeMarkdownBrowser(overviewPage);
    m_overview->setPlaceholderText(tr("Pull Request details will appear here."));
    auto* plannerLinks = new QWidget(overviewPage);
    auto* plannerLinksLayout = new QHBoxLayout(plannerLinks);
    plannerLinksLayout->setContentsMargins(0, 4, 0, 0);
    auto* plannerLinkLabel = new QLabel(tr("Linked Planner tasks"), plannerLinks);
    m_linkedTasks = new QListWidget(plannerLinks);
    m_linkedTasks->setMaximumHeight(90);
    m_openLinkedTask = new QPushButton(tr("Open task"), plannerLinks);
    m_openLinkedTask->setEnabled(false);
    plannerLinksLayout->addWidget(plannerLinkLabel);
    plannerLinksLayout->addWidget(m_linkedTasks, 1);
    plannerLinksLayout->addWidget(m_openLinkedTask);
    overviewLayout->addWidget(m_overview, 1);
    overviewLayout->addWidget(plannerLinks);
    auto* filesPage = new QWidget(m_detailTabs);
    auto* filesLayout = new QVBoxLayout(filesPage);
    filesLayout->setContentsMargins(0, 0, 0, 0);
    m_filesStatus = statusLabel(filesPage);
    filesLayout->addWidget(m_filesStatus);
    auto* filesSplit = new QSplitter(Qt::Vertical, filesPage);
    m_files = new QListWidget(filesSplit);
    m_files->setObjectName(QStringLiteral("githubPullRequestFiles"));
    m_filePatch = new QPlainTextEdit(filesSplit);
    m_filePatch->setReadOnly(true);
    m_filePatch->setPlaceholderText(tr("Select a changed file to inspect its available patch."));
    filesSplit->addWidget(m_files);
    filesSplit->addWidget(m_filePatch);
    filesLayout->addWidget(filesSplit);
    auto* reviewsPage = new QWidget(m_detailTabs);
    auto* reviewsLayout = new QVBoxLayout(reviewsPage);
    reviewsLayout->setContentsMargins(0, 0, 0, 0);
    m_reviewsStatus = statusLabel(reviewsPage);
    reviewsLayout->addWidget(m_reviewsStatus);
    m_reviews = new QListWidget(reviewsPage);
    m_reviews->setObjectName(QStringLiteral("githubPullRequestReviews"));
    m_reviewBody = new presentation::widgets::SafeMarkdownBrowser(reviewsPage);
    reviewsLayout->addWidget(m_reviews, 1);
    reviewsLayout->addWidget(m_reviewBody, 2);
    auto* checksPage = new QWidget(m_detailTabs);
    auto* checksLayout = new QVBoxLayout(checksPage);
    checksLayout->setContentsMargins(0, 0, 0, 0);
    m_checksStatus = statusLabel(checksPage);
    checksLayout->addWidget(m_checksStatus);
    m_checks = new QListWidget(checksPage);
    m_checks->setObjectName(QStringLiteral("githubPullRequestChecks"));
    m_runJobsStatus = statusLabel(checksPage);
    m_runJobs = new QListWidget(checksPage);
    m_runJobs->setObjectName(QStringLiteral("githubPullRequestRunJobs"));
    m_runJobs->hide();
    m_checkDetails = new QPlainTextEdit(checksPage);
    m_checkDetails->setObjectName(QStringLiteral("githubPullRequestCheckDetails"));
    m_checkDetails->setReadOnly(true);
    auto* checkActions = new QHBoxLayout;
    m_loadJobLogs = new QPushButton(tr("Load selected job log"), checksPage);
    m_loadJobLogs->setObjectName(QStringLiteral("githubPullRequestLoadJobLog"));
    m_loadJobLogs->setEnabled(false);
    m_openCheckLink = new QPushButton(tr("Open in GitHub"), checksPage);
    m_openCheckLink->setEnabled(false);
    checkActions->addWidget(m_loadJobLogs);
    checkActions->addWidget(m_openCheckLink);
    checkActions->addStretch();
    checksLayout->addWidget(m_checks, 1);
    checksLayout->addWidget(m_runJobsStatus);
    checksLayout->addWidget(m_runJobs, 1);
    checksLayout->addLayout(checkActions);
    checksLayout->addWidget(m_checkDetails, 1);
    m_repositoryHistory = new GitHubRepositoryHistoryWidget(m_service, m_detailTabs);
    m_detailTabs->addTab(overviewPage, tr("Overview"));
    m_detailTabs->addTab(filesPage, tr("Files"));
    m_detailTabs->addTab(reviewsPage, tr("Reviews"));
    m_detailTabs->addTab(checksPage, tr("Checks"));
    m_detailTabs->addTab(m_repositoryHistory, tr("CI History"));
    detailLayout->addWidget(m_detailTabs, 1);

}

} // namespace devhub::presentation::git
