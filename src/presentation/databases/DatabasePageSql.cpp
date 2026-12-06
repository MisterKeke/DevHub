#include "DatabasePage.h"

#include "../../application/databases/IDatabaseSession.h"

#include <QDateTime>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QStandardItemModel>

#include <QComboBox>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableView>
namespace devhub::presentation::databases {
using namespace application::databases;
namespace {
bool appearsReadOnly(const QString& sql)
{
    QString statement = sql.trimmed();
    while (statement.startsWith(QLatin1Char('-')) || statement.startsWith(QLatin1Char('/'))) {
        if (statement.startsWith(QStringLiteral("--"))) {
            const qsizetype end = statement.indexOf(QLatin1Char('\n'));
            if (end < 0) return true;
            statement.remove(0, end + 1);
        } else if (statement.startsWith(QStringLiteral("/*"))) {
            const qsizetype end = statement.indexOf(QStringLiteral("*/"), 2);
            if (end < 0) return false;
            statement.remove(0, end + 2);
        } else break;
        statement = statement.trimmed();
    }
    const QString first = statement.section(QRegularExpression(QStringLiteral("\\s+|;")), 0, 0).toUpper();
    return first == QStringLiteral("SELECT") || first == QStringLiteral("EXPLAIN");
}
}

void DatabasePage::runQuery(bool script)
{
    if (!m_session || !m_sessionOpen) return;
    const QString sql = m_sqlEditor->textCursor().hasSelection() ? m_sqlEditor->textCursor().selectedText() : m_sqlEditor->toPlainText();
    if (sql.trimmed().isEmpty()) return;
    const bool readOnly = appearsReadOnly(sql);
    if (script && QMessageBox::warning(this, tr("Run SQL script"),
            tr("A script can change or delete data and schema. Continue?"), QMessageBox::Yes | QMessageBox::Cancel) != QMessageBox::Yes) return;
    if (!script && !readOnly && QMessageBox::warning(this, tr("Potentially mutating SQL"),
            tr("This statement may change data or schema. Continue?"), QMessageBox::Yes | QMessageBox::Cancel) != QMessageBox::Yes) return;
    if (m_queryHistoryEnabled) {
        m_queryHistoryEntries.removeAll(sql);
        m_queryHistoryEntries.prepend(sql);
        while (m_queryHistoryEntries.size() > m_queryHistoryLimit) m_queryHistoryEntries.removeLast();
        const QSignalBlocker blocker(m_queryHistory);
        m_queryHistory->clear(); m_queryHistory->addItems(m_queryHistoryEntries); m_queryHistory->setCurrentIndex(0);
    }
    m_session->requestQuery(sql, script);
}

void DatabasePage::enableEditMode()
{
    if (!m_sessionOpen || !m_currentReference || m_selectedTable.isEmpty()) return;
    if (m_withoutRowId && m_tableModel->hasStableIdentity() == false) {
        QMessageBox::information(this, tr("Stable identity required"), tr("This table has no declared primary key. Editing is disabled to prevent ambiguous updates.")); return;
    }
    if (!m_tableModel->hasStableIdentity()) {
        QMessageBox::information(this, tr("Stable identity required"), tr("This table has no declared primary key. Editing is disabled to prevent ambiguous updates.")); return;
    }
    if (m_readWrite) { m_tableModel->setEditMode(true); updateModeUi(); return; }
    const QFileInfo file(m_currentReference->filePath);
    const QString suggestion = file.dir().filePath(file.completeBaseName() + QStringLiteral("-pre-edit-")
        + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")) + QStringLiteral(".sqlite"));
    const QString backup = QFileDialog::getSaveFileName(this, tr("Create pre-edit backup"), suggestion, tr("SQLite database (*.sqlite *.db)"));
    if (backup.isEmpty()) return;
    if (QFileInfo::exists(backup)) { QMessageBox::warning(this, tr("Backup already exists"), tr("Choose a new backup file path; existing files are not overwritten.")); return; }
    m_status->setText(tr("Creating backup before enabling edits…"));
    m_session->requestBackup(backup);
}

void DatabasePage::leaveEditMode()
{
    m_tableModel->setEditMode(false);
    if (m_tableModel->hasPendingChanges()) requestPage(m_tableModel->pageOffset(), true);
    updateModeUi();
}

void DatabasePage::updateModeUi()
{
    const bool busy = m_loadingTable || m_commitPending;
    m_table->setEnabled(!busy);
    const bool canEdit = m_sessionOpen && !busy && !m_selectedTable.isEmpty() && m_tableModel->hasStableIdentity();
    m_modeBadge->setText(!m_sessionOpen ? tr("Closed") : m_readWrite ? tr("Read/Write") : tr("Read-Only"));
    m_editModeButton->setEnabled(canEdit);
    m_editModeButton->setText(m_tableModel->hasEditMode() ? tr("Disable Edit Mode") : tr("Enable Edit Mode…"));
    m_addRowButton->setEnabled(m_tableModel->hasEditMode() && canEdit);
    m_deleteRowsButton->setEnabled(m_tableModel->hasEditMode() && canEdit && !m_table->selectionModel()->selectedRows().isEmpty());
    m_commitButton->setEnabled(m_sessionOpen && !busy && m_readWrite && m_tableModel->hasPendingChanges());
    m_rollbackButton->setEnabled(!busy && m_tableModel->hasPendingChanges());
    m_previousPage->setEnabled(m_sessionOpen && !busy && m_tableModel->pageOffset() > 0);
    m_nextPage->setEnabled(m_sessionOpen && !busy && m_tableModel->hasMore());
    m_pageSize->setEnabled(m_sessionOpen && !busy);
    m_databaseCombo->setEnabled(!m_sessionOpen || !m_currentReference);
}

bool DatabasePage::confirmDiscardPendingChanges()
{
    if (m_commitPending) {
        m_status->setText(tr("Wait for the current commit to finish before leaving this table."));
        return false;
    }
    if (!m_tableModel->hasPendingChanges()) return true;
    return QMessageBox::warning(this, tr("Discard pending database changes?"),
        tr("This action will discard your pending edits, inserts, and deletes. Commit them first to keep them."),
        QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Discard;
}


} // namespace devhub::presentation::databases
