#include "DatabasePage.h"

#include "../../application/databases/IDatabaseSession.h"

#include <QLabel>
#include <QMessageBox>
#include <QMetaType>
#include <QStandardItemModel>

namespace devhub::presentation::databases {
using namespace application::databases;

void DatabasePage::connectSession()
{
    connect(m_session, &IDatabaseSession::operationFailed, this, [this](const QString& message) {
        if (m_loadingTable) {
            m_selectedTable = m_tableModel->tableName();
            m_currentColumns = m_tableModel->columnMetadata();
        }
        m_loadingTable = false;
        updateModeUi();
        m_status->setText(message);
        emit databaseOperationFailed(message);
    });
    connect(m_session, &IDatabaseSession::openFinished, this, [this](bool success, const QString& message, DatabaseOpenMode mode) {
        m_sessionOpen = success;
        m_readWrite = success && mode == DatabaseOpenMode::ReadWrite;
        if (m_readWrite) m_tableModel->setEditMode(true);
        m_status->setText(message);
        if (success) m_session->requestSchema();
        updateModeUi();
    });
    connect(m_session, &IDatabaseSession::schemaReady, this, &DatabasePage::loadSchema);
    connect(m_session, &IDatabaseSession::columnsReady, this, [this](const QString& table, const QVector<DatabaseColumn>& columns, bool withoutRowId) {
        if (table != m_selectedTable) return;
        m_currentColumns = columns; m_withoutRowId = withoutRowId; requestPage(0, true);
    });
    connect(m_session, &IDatabaseSession::pageReady, this, [this](const QString& table, const DatabasePageResult& page) {
        if (table != m_selectedTable) return;
        m_tableModel->setPage(table, page, m_currentColumns);
        m_loadingTable = false;
        if (page.primaryKeyColumns.isEmpty())
            m_status->setText(page.withoutRowId
                ? tr("Page loaded. This table has no stable row key; paging can shift when another application changes it.")
                : tr("Page loaded using SQLite rowid. External writes can shift offset-based pages."));
        else m_status->setText(tr("Loaded %1 rows from offset %2.").arg(page.rows.size()).arg(page.offset));
        updateModeUi();
    });
    connect(m_session, &IDatabaseSession::rowCountReady, this, [this](const QString&, qint64 count) { m_status->setText(tr("Row count: %1").arg(count)); });
    connect(m_session, &IDatabaseSession::queryReady, this, [this](const DatabaseQueryResult& result) {
        m_queryModel->clear();
        m_queryModel->setHorizontalHeaderLabels(result.columns);
        for (const auto& row : result.rows) {
            QList<QStandardItem*> items;
            for (const auto& value : row) items.append(new QStandardItem(!value.isValid() || value.isNull() ? QStringLiteral("NULL")
                : value.metaType().id() == QMetaType::QByteArray ? tr("[BLOB, %1 bytes]").arg(value.toByteArray().size()) : value.toString()));
            m_queryModel->appendRow(items);
        }
        m_status->setText(result.message.isEmpty() ? tr("Query completed in %1 ms; %2 rows returned%3.").arg(result.durationMs).arg(result.rows.size()).arg(result.truncated ? tr(" (result capped)") : QString()) : result.message);
    });
    connect(m_session, &IDatabaseSession::backupFinished, this, [this](bool success, const QString& message, const QString&) {
        if (!success) { m_status->setText(message); QMessageBox::warning(this, tr("Backup failed"), message); return; }
        m_status->setText(message);
        connect(m_session, &IDatabaseSession::closed, this, [this] {
            m_sessionOpen = false;
            m_session->open(m_currentReference->filePath, DatabaseOpenMode::ReadWrite);
        }, Qt::SingleShotConnection);
        m_session->close();
    });
    connect(m_session, &IDatabaseSession::commitFinished, this, [this](bool success, const QString& message) {
        m_commitPending = false;
        m_status->setText(message);
        if (success && !m_selectedTable.isEmpty()) {
            m_loadingTable = true;
            m_session->requestSchema(); m_session->requestColumns(m_selectedTable);
        }
        updateModeUi();
    });
}

void DatabasePage::closeSession()
{
    if (m_session) {
        disconnect(m_session, nullptr, this, nullptr);
        m_session->close();
        m_session->deleteLater();
        m_session = nullptr;
    }
    m_sessionOpen = false; m_readWrite = false; m_currentReference.reset(); m_selectedTable.clear();
    m_loadingTable = false; m_commitPending = false;
    m_tableModel->setEditMode(false);
    m_schemaModel->clear(); m_tableModel->setPage({}, {}, {}); m_queryModel->clear();
    m_status->setText(tr("Database connection closed."));
    updateModeUi();
}


} // namespace devhub::presentation::databases
