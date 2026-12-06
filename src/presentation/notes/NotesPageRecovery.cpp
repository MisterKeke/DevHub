#include "NotesPage.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QPlainTextEdit>
#include <QSaveFile>
#include <QTime>

namespace devhub::presentation::notes {
using namespace application::notes;

bool NotesPage::flushPendingSave()
{
    m_saveTimer.stop();
    if (!m_dirty) return true;
    return saveNow();
}

bool NotesPage::prepareForTransition()
{
    if (flushPendingSave()) return true;
    return writeRecoveryJournal();
}


void NotesPage::scheduleSave()
{
    if (m_loading || m_currentNoteId.isEmpty()) return;
    m_dirty = true; updatePreview(); m_saveTimer.start(); m_journalTimer.start();
    m_status->setText(tr("Unsaved changes — autosaving…"));
}

QString NotesPage::journalPath(const QString& noteId) const
{
    return QDir(m_recoveryRoot).filePath(QStringLiteral(".recovery/%1/%2/%3.md").arg(m_accountId, m_workspaceId, noteId));
}


bool NotesPage::writeRecoveryJournal()
{
    if (!m_dirty || m_currentNoteId.isEmpty()) return true;
    const QString path = journalPath(m_currentNoteId);
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        m_status->setText(tr("Could not create a note recovery copy. Keep this workspace open and retry saving."));
        return false;
    }
    QSaveFile file(path);
    const QByteArray bytes = m_editor->toPlainText().toUtf8();
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        m_status->setText(tr("Could not write the note recovery copy: %1. Keep this workspace open.").arg(file.errorString()));
        return false;
    }
    return true;
}

bool NotesPage::saveNow()
{
    if (!m_dirty || m_currentNoteId.isEmpty()) return true;
    const auto result = m_repository.saveContent(m_workspaceId, m_currentNoteId, m_editor->toPlainText(), m_currentContentHash);
    if (!result) {
        if (writeRecoveryJournal()) m_status->setText(result.error().userMessage + tr(" Pending edits are preserved in a recovery copy."));
        return false;
    }
    m_currentContentHash = result.value(); m_dirty = false; QFile::remove(journalPath(m_currentNoteId));
    if (m_nodes.contains(m_currentNoteId)) m_nodes[m_currentNoteId].contentHash = m_currentContentHash;
    m_status->setText(tr("Saved at %1").arg(QTime::currentTime().toString())); return true;
}


} // namespace devhub::presentation::notes
