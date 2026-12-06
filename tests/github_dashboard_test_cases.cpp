#include "github_test.h"

void GitHubTests::dashboardLoadsPullRequestSectionsOnDemand()
{
    using devhub::presentation::git::GitHubPullRequestsPanel;
    FakeGitHubNetwork network;
    MemoryCredentialStore* stored = nullptr;
    auto store = makeStore(&stored);
    stored->present = true;
    const QString clientId = QStringLiteral("Iv1.testClientId");
    stored->value.clientId = clientId;
    stored->value.accessToken = QStringLiteral("valid-access");
    stored->value.accessTokenExpiresAtUtc = QDateTime::currentDateTimeUtc().addSecs(3600);
    const QString workspaceId = QStringLiteral("12345678-1234-1234-1234-123456789abc");
    GitHubService service(clientId, workspaceId, std::move(store), nullptr, &network);
    service.recheckConnection();
    QTRY_COMPARE(service.connection().state, GitHubConnection::State::Connected);

    const QString root = QStringLiteral("/repos/octocat/Hello-World");
    const QString pulls = root + QStringLiteral("/pulls");
    const QString pr42 = pulls + QStringLiteral("/42");
    const QString pr43 = pulls + QStringLiteral("/43");
    const QString files42 = pr42 + QStringLiteral("/files");
    const QString files43 = pr43 + QStringLiteral("/files");
    const QString reviews = pr42 + QStringLiteral("/reviews");
    const QString comments = root + QStringLiteral("/issues/42/comments");
    const QString sha(40, QLatin1Char('a'));
    const QString checks = root + QStringLiteral("/commits/%1/check-runs").arg(sha);
    const QString runs = root + QStringLiteral("/actions/runs?head_sha=%1&per_page=100").arg(sha);
    const QString history = root + QStringLiteral("/actions/runs?per_page=50&page=1");
    const QString jobs7 = root + QStringLiteral("/actions/runs/7/jobs");
    const QString jobs8 = root + QStringLiteral("/actions/runs/8/jobs");
    const QString logs = root + QStringLiteral("/actions/jobs/70/logs");
    const auto prJson = [&sha](int number) {
        const QJsonObject pr{
            {QStringLiteral("number"), number}, {QStringLiteral("title"), QStringLiteral("Fixture %1").arg(number)},
            {QStringLiteral("html_url"), QStringLiteral("https://github.com/octocat/Hello-World/pull/%1").arg(number)},
            {QStringLiteral("body"), QStringLiteral("Overview body")},
            {QStringLiteral("head"), QJsonObject{{QStringLiteral("sha"), sha}}}
        };
        return QJsonDocument(pr).toJson(QJsonDocument::Compact);
    };
    network.responses.insert(pulls, {QByteArray("[") + prJson(42) + "," + prJson(43) + "]"});
    network.responses.insert(pr42, {prJson(42), 200, true});
    network.responses.insert(pr43, {prJson(43), 200, true});
    network.responses.insert(files42, {R"([{"filename":"first.cpp","patch":"+first"}])", 200, true});
    network.responses.insert(files43, {R"([{"filename":"old.cpp"}])", 200, true});
    network.responses.insert(reviews, {R"([{"state":"APPROVED","user":{"login":"reviewer"},"body":"Looks good"}])",
                                       200, true});
    network.responses.insert(comments, {"{}", 500, true});
    network.responses.insert(checks, {"{}", 500, true});
    network.responses.insert(runs, {R"({"workflow_runs":[
        {"id":7,"name":"First run","head_sha":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","status":"completed","conclusion":"failure"},
        {"id":8,"name":"Second run","head_sha":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","status":"completed","conclusion":"failure"},
        {"id":9,"name":"Unrelated","head_sha":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","status":"completed","conclusion":"failure"}
    ]})", 200, true});
    network.responses.insert(jobs7, {R"({"jobs":[
        {"id":70,"name":"Build","conclusion":"failure","steps":[{"name":"Compile","conclusion":"failure"}]},
        {"id":71,"name":"Setup","conclusion":"success"}
    ]})", 200, true});
    network.responses.insert(jobs8, {R"({"jobs":[]})", 200, true});
    network.responses.insert(logs, {"", 302, false, "https://fixture.blob.core.windows.net/job.log"});
    network.responses.insert(QStringLiteral("/job.log"), {"fixture log"});

    GitHubPullRequestsPanel panel(service, nullptr, nullptr);
    panel.setWorkspace(QUuid(workspaceId));
    panel.setRepositories({{QStringLiteral("origin"), QStringLiteral("octocat"), QStringLiteral("Hello-World")}});
    auto* table = panel.findChild<QTableWidget*>(QStringLiteral("githubPullRequestTable"));
    auto* tabs = panel.findChild<QTabWidget*>(QStringLiteral("githubPullRequestDetailTabs"));
    auto* heading = panel.findChild<QLabel*>(QStringLiteral("githubDetailHeading"));
    auto* files = panel.findChild<QListWidget*>(QStringLiteral("githubPullRequestFiles"));
    auto* reviewItems = panel.findChild<QListWidget*>(QStringLiteral("githubPullRequestReviews"));
    auto* checkItems = panel.findChild<QListWidget*>(QStringLiteral("githubPullRequestChecks"));
    auto* jobItems = panel.findChild<QListWidget*>(QStringLiteral("githubPullRequestRunJobs"));
    auto* jobDetails = panel.findChild<QPlainTextEdit*>(QStringLiteral("githubPullRequestCheckDetails"));
    auto* loadLog = panel.findChild<QPushButton*>(QStringLiteral("githubPullRequestLoadJobLog"));
    QVERIFY(table && tabs && heading && files && reviewItems && checkItems && jobItems && jobDetails && loadLog);
    auto* overview = tabs->widget(0)->findChild<QTextBrowser*>();
    QVERIFY(overview);
    const auto rowFor = [table](int number) {
        for (int row = 0; row < table->rowCount(); ++row)
            if (table->item(row, 0)->data(Qt::UserRole).toInt() == number) return row;
        return -1;
    };
    const auto reply = [&network](const QString& endpoint, qsizetype index = 0) {
        return network.pending.value(endpoint).value(index);
    };
    QTRY_COMPARE(table->rowCount(), 2);
    table->setCurrentCell(rowFor(42), 0);
    QCOMPARE(network.count(pr42), 1);
    QCOMPARE(table->item(rowFor(42), 5)->text(), QStringLiteral("Unknown"));
    QCOMPARE(table->item(rowFor(42), 6)->text(), QStringLiteral("Unknown"));
    QVERIFY(reply(pr42));
    reply(pr42)->finishResponse();
    QVERIFY(heading->text().contains(QStringLiteral("Fixture 42")));
    QVERIFY(overview->toPlainText().contains(QStringLiteral("Overview body")));
    for (const auto& path : {files42, reviews, comments, checks, runs, jobs7, history})
        QCOMPARE(network.count(path), 0);

    tabs->setCurrentIndex(1);
    QVERIFY(tabs->widget(1)->findChild<QLabel*>()->text().contains(QStringLiteral("Loading")));
    QCOMPARE(network.count(files42), 1);
    tabs->setCurrentIndex(2);
    QCOMPARE(network.count(reviews), 1);
    QCOMPARE(network.count(comments), 1);
    tabs->setCurrentIndex(1);
    QCOMPARE(network.count(files42), 1);
    QVERIFY(reply(comments) && reply(reviews) && reply(files42));
    reply(comments)->finishResponse();
    reply(files42)->finishResponse();
    reply(reviews)->finishResponse();
    QCOMPARE(files->count(), 1);
    QCOMPARE(reviewItems->count(), 1);
    QCOMPARE(table->item(rowFor(42), 5)->text(), QStringLiteral("Approved"));
    QVERIFY(tabs->widget(2)->findChild<QLabel*>()->text().contains(QStringLiteral("comments were not available")));
    tabs->setCurrentIndex(2);
    QCOMPARE(network.count(reviews), 1);

    tabs->setCurrentIndex(3);
    QCOMPARE(network.count(checks), 1);
    QCOMPARE(network.count(runs), 1);
    QVERIFY(reply(checks) && reply(runs));
    reply(runs)->finishResponse();
    reply(checks)->finishResponse();
    QCOMPARE(checkItems->count(), 2);
    QVERIFY(overview->toPlainText().contains(QStringLiteral("Overview body")));
    QCOMPARE(files->count(), 1);
    QCOMPARE(reviewItems->count(), 1);
    QCOMPARE(network.count(jobs7), 0);
    QCOMPARE(network.count(jobs8), 0);
    QCOMPARE(table->item(rowFor(42), 6)->text(), QStringLiteral("Failure"));
    checkItems->setCurrentRow(0);
    checkItems->setCurrentRow(1);
    QCOMPARE(network.count(jobs7), 1);
    QCOMPARE(network.count(jobs8), 1);
    QVERIFY(reply(jobs7) && reply(jobs8));
    reply(jobs8)->finishResponse();
    reply(jobs7)->finishResponse();
    QCOMPARE(jobItems->count(), 0);
    checkItems->setCurrentRow(0);
    QCOMPARE(network.count(jobs7), 1);
    QCOMPARE(jobItems->count(), 1);
    jobItems->setCurrentRow(0);
    QVERIFY(jobDetails->toPlainText().contains(QStringLiteral("Failed step: Compile")));
    loadLog->click();
    QTRY_COMPARE(jobDetails->toPlainText(), QStringLiteral("fixture log"));
    QCOMPARE(network.count(logs), 1);
    QVERIFY(network.requests.last().authorization.isEmpty());

    tabs->setCurrentIndex(4);
    auto* historyTable = panel.findChild<QTableWidget*>(QStringLiteral("githubWorkflowHistoryTable"));
    QVERIFY(historyTable);
    QTRY_COMPARE(historyTable->rowCount(), 1);
    QCOMPARE(network.count(history), 1);
    historyTable->setCurrentCell(0, 0);
    QCOMPARE(network.count(jobs7), 2);
    QVERIFY(reply(jobs7, 1));
    reply(jobs7, 1)->finishResponse();
    QCOMPARE(panel.findChild<QListWidget*>(QStringLiteral("githubWorkflowJobs"))->count(), 2);
    tabs->setCurrentIndex(1);
    QCOMPARE(network.count(files42), 1);
    table->setCurrentCell(rowFor(43), 0);
    QCOMPARE(network.count(pr43), 1);
    QCOMPARE(network.count(files43), 0);
    QVERIFY(reply(pr43));
    reply(pr43)->finishResponse();
    QCOMPARE(network.count(files43), 1);
    QCOMPARE(historyTable->rowCount(), 1);

    network.responses[files43].body = R"([{"filename":"refreshed.cpp"}])";
    panel.refresh();
    QCOMPARE(network.count(pr43), 2);
    QVERIFY(reply(files43) && reply(files43)->aborted);
    QVERIFY(reply(pr43, 1));
    reply(pr43, 1)->finishResponse();
    QCOMPARE(network.count(files43), 2);
    QVERIFY(reply(files43, 1));
    reply(files43, 1)->finishResponse();
    reply(files43)->finishResponse();
    QTRY_COMPARE(table->rowCount(), 2);
    QCOMPARE(table->currentRow(), rowFor(43));
    QCOMPARE(files->count(), 1);
    QVERIFY(files->item(0)->text().contains(QStringLiteral("refreshed.cpp")));

    table->setCurrentCell(rowFor(42), 0);
    table->setCurrentCell(rowFor(43), 0);
    QVERIFY(reply(pr42, 1) && reply(pr43, 2));
    QVERIFY(reply(pr42, 1)->aborted);
    reply(pr43, 2)->finishResponse();
    reply(pr42, 1)->finishResponse();
    QVERIFY(heading->text().contains(QStringLiteral("Fixture 43")));
    QCOMPARE(network.count(files42), 1);
    QCOMPARE(network.count(files43), 3);
    QVERIFY(reply(files43, 2));

    panel.setWorkspace(QUuid::createUuid());
    QVERIFY(reply(files43, 2)->aborted);
    QCOMPARE(table->rowCount(), 0);
    panel.setRepositories({{QStringLiteral("origin"), QStringLiteral("octocat"), QStringLiteral("Hello-World")}});
    QTRY_COMPARE(table->rowCount(), 2);
    table->setCurrentCell(rowFor(43), 0);
    QVERIFY(reply(pr43, 3));
    network.responses[files43].body = "[]";
    reply(pr43, 3)->finishResponse();
    QCOMPARE(network.count(files43), 4);
    reply(files43, 2)->finishResponse();
    QCOMPARE(files->count(), 0);
    QVERIFY(reply(files43, 3));
    reply(files43, 3)->finishResponse();
    QVERIFY(tabs->widget(1)->findChild<QLabel*>()->text().contains(QStringLiteral("No changed-file details")));

    const QString staleHistory = R"({"workflow_runs":[
        {"id":10,"name":"Workspace-bound run","head_sha":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
         "status":"completed","conclusion":"failure",
         "html_url":"https://github.com/octocat/Hello-World/actions/runs/10"}
    ]})";
    network.responses.insert(history, {staleHistory.toUtf8(), 200, true});
    panel.setWorkspace(QUuid::createUuid());
    panel.setRepositories({{QStringLiteral("origin"), QStringLiteral("octocat"), QStringLiteral("Hello-World")}});
    QTRY_COMPARE(table->rowCount(), 2);
    const qsizetype staleHistoryIndex = network.pending.value(history).size();
    tabs->setCurrentIndex(4);
    auto staleHistoryReply = reply(history, staleHistoryIndex);
    QVERIFY(staleHistoryReply);
    panel.setWorkspace(QUuid::createUuid());
    QVERIFY(staleHistoryReply->aborted);
    staleHistoryReply->finishResponse();
    QCOMPARE(historyTable->rowCount(), 0);

    network.responses[history].deferred = false;
    const QString jobs10 = root + QStringLiteral("/actions/runs/10/jobs");
    const QString logs100 = root + QStringLiteral("/actions/jobs/100/logs");
    network.responses.insert(jobs10, {R"({"jobs":[
        {"id":100,"name":"Build","conclusion":"failure","steps":[]}
    ]})"});
    network.responses.insert(logs100, {{}, 302, true, "https://fixture.blob.core.windows.net/job-100.log"});
    panel.setRepositories({{QStringLiteral("origin"), QStringLiteral("octocat"), QStringLiteral("Hello-World")}});
    QTRY_COMPARE(historyTable->rowCount(), 1);
    historyTable->setCurrentCell(0, 0);
    auto* historyJobs = panel.findChild<QListWidget*>(QStringLiteral("githubWorkflowJobs"));
    auto* historyLoadLogs = panel.findChild<QPushButton*>(QStringLiteral("githubWorkflowLoadJobLog"));
    QTRY_COMPARE(historyJobs->count(), 1);
    QVERIFY(historyJobs->currentItem());
    const qsizetype staleLogIndex = network.pending.value(logs100).size();
    historyLoadLogs->click();
    auto staleLogReply = reply(logs100, staleLogIndex);
    QVERIFY(staleLogReply);
    panel.setWorkspace(QUuid::createUuid());
    QVERIFY(staleLogReply->aborted);
    staleLogReply->finishResponse();
    QCOMPARE(historyTable->rowCount(), 0);

    panel.setRepositories({{QStringLiteral("origin"), QStringLiteral("octocat"), QStringLiteral("Hello-World")}});
    QTRY_COMPARE(table->rowCount(), 2);
    const qsizetype sessionPrIndex = network.pending.value(pr42).size();
    table->setCurrentCell(rowFor(42), 0);
    auto sessionPrReply = reply(pr42, sessionPrIndex);
    QVERIFY(sessionPrReply);
    service.setSessionActive(false);
    QVERIFY(sessionPrReply->aborted);
    sessionPrReply->finishResponse();
    QCOMPARE(files->count(), 0);
    QCOMPARE(table->rowCount(), 0);
}

void GitHubTests::loadsPullRequestsWithPaginationAndASeparateStatus()
{
    FakeGitHubNetwork network;
    MemoryCredentialStore* stored = nullptr;
    auto store = makeStore(&stored);
    stored->present = true;
    stored->value.clientId = QStringLiteral("Iv1.testClientId");
    stored->value.accessToken = QStringLiteral("active-access");
    stored->value.accessTokenExpiresAtUtc = QDateTime::currentDateTimeUtc().addSecs(3600);
    stored->value.login = QStringLiteral("old-login");
    GitHubService service(QStringLiteral("Iv1.testClientId"), QStringLiteral("12345678-1234-1234-1234-123456789abc"),
        std::move(store), nullptr, &network);
    service.recheckConnection();
    QTRY_COMPARE_WITH_TIMEOUT(service.connection().state, GitHubConnection::State::Connected, 3000);
    QSignalSpy loaded(&service, &GitHubService::pullRequestsLoaded);
    service.loadPullRequests({QStringLiteral("origin"), QStringLiteral("octocat"), QStringLiteral("Hello-World")},
        QStringLiteral("open"), 1);
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 3000);
    const auto requests = loaded.takeFirst();
    const auto pullRequests = qvariant_cast<QVector<GitHubPullRequest>>(requests.at(0));
    QCOMPARE(pullRequests.size(), 1);
    QCOMPARE(pullRequests.first().number, 42);
    QVERIFY(pullRequests.first().draft);
    QVERIFY(!pullRequests.first().merged);
    QVERIFY(requests.at(1).toBool());
    QCOMPARE(requests.at(2).toInt(), 1);
    QVERIFY(std::any_of(network.requests.cbegin(), network.requests.cend(), [](const auto& request) {
        return request.url.path() == QStringLiteral("/repos/octocat/Hello-World/pulls")
            && request.authorization == QByteArrayLiteral("Bearer active-access");
    }));
}
