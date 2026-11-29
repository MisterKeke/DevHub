#include "FileLogReader.h"

#include <QDir>
#include <QFileInfo>

#ifdef Q_OS_WIN
#include <cerrno>
#include <cstdint>
#include <fcntl.h>
#include <io.h>
#include <system_error>
#include <windows.h>
#endif

namespace devhub::infrastructure::logs {
namespace {
constexpr qint64 InitialTailBytes = 1024 * 1024;
constexpr qint64 MaximumBytesPerPoll = 1024 * 1024;
constexpr qint64 ChunkSize = 64 * 1024;

bool openLogFile(QFile& file, QString& error)
{
#ifdef Q_OS_WIN
    // Keep the read handle open across polls without preventing the writer from rotating the file.
    const auto path = QDir::toNativeSeparators(file.fileName());
    const HANDLE handle = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const auto message = std::system_category().message(static_cast<int>(GetLastError()));
        error = QString::fromLocal8Bit(message.c_str());
        return false;
    }
    const int fd = _open_osfhandle(reinterpret_cast<std::intptr_t>(handle), _O_RDONLY | _O_BINARY);
    if (fd < 0) {
        const auto message = std::generic_category().message(errno);
        error = QString::fromLocal8Bit(message.c_str());
        CloseHandle(handle);
        return false;
    }
    if (file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) return true;
    _close(fd);
#else
    if (file.open(QIODevice::ReadOnly)) return true;
#endif
    error = file.errorString();
    return false;
}
}

FileLogReader::FileLogReader(QObject* parent, std::function<FileIdentity(const QFile&)> openFileIdentity)
    : QObject(parent), m_openFileIdentity(std::move(openFileIdentity))
{
    m_pollTimer.setInterval(1000);
    connect(&m_pollTimer, &QTimer::timeout, this, [this] {
        m_waitingForIdentity = false;
        poll();
    });
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [this] { poll(); updateWatcher(); });
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this] { poll(); updateWatcher(); });
}

void FileLogReader::start(QString path)
{
    stop();
    m_path = std::move(path);
    poll();
    m_pollTimer.start();
    updateWatcher();
}

void FileLogReader::stop()
{
    m_pollTimer.stop();
    const QStringList files = m_watcher.files();
    if (!files.isEmpty()) m_watcher.removePaths(files);
    const QStringList directories = m_watcher.directories();
    if (!directories.isEmpty()) m_watcher.removePaths(directories);
    m_file.reset();
    m_path.clear();
    m_identity = {};
    m_partialLine.clear();
    m_offset = 0;
    m_discardFirstLine = false;
    m_initialTail = true;
    m_waitingForIdentity = false;
    m_missing = false;
    m_decoder.reset();
}

bool FileLogReader::openCurrentFile()
{
    auto opened = std::make_unique<QFile>(m_path);
    QString error;
    if (!openLogFile(*opened, error)) {
        emit readFailed(std::move(error));
        return false;
    }
    const FileIdentity nextIdentity = m_openFileIdentity(*opened);
    // The path may have rotated while the file was opening.
    if (!nextIdentity.isValid() || identifyFile(m_path) != nextIdentity) {
        m_waitingForIdentity = true;
        return false;
    }
    const bool rotated = m_identity.isValid() && nextIdentity != m_identity;
    const qint64 start = m_initialTail ? qMax(qint64{0}, opened->size() - InitialTailBytes)
                                     : rotated ? 0 : m_offset;
    if (!opened->seek(start)) {
        emit readFailed(opened->errorString());
        return false;
    }
    m_file = std::move(opened);
    m_identity = nextIdentity;
    if (m_initialTail || rotated) {
        m_offset = start;
        m_discardFirstLine = start > 0;
        m_partialLine.clear();
        m_decoder.reset();
    }
    m_initialTail = false;
    if (rotated) emit sourceRotated();
    return true;
}

void FileLogReader::poll()
{
    if (m_path.isEmpty() || m_waitingForIdentity) return;
    const FileIdentity currentIdentity = identifyFile(m_path);
    if (!currentIdentity.isValid()) {
        if (!QFileInfo::exists(m_path)) {
            m_initialTail = false;
            if (!m_missing) {
                m_missing = true;
                emit sourceMissing(true);
            }
            return;
        }
        if (m_file) {
            m_waitingForIdentity = true;
            return;
        }
    }
    if (!m_file || currentIdentity != m_identity) {
        if (!openCurrentFile()) return;
        updateWatcher();
    }
    if (m_missing) {
        m_missing = false;
        updateWatcher();
        emit sourceMissing(false);
    }
    if (!m_file) return;
    if (m_file->size() < m_offset) {
        if (!m_file->seek(0)) {
            emit readFailed(m_file->errorString());
            return;
        }
        m_offset = 0;
        m_discardFirstLine = false;
        m_partialLine.clear();
        m_decoder.reset();
        emit sourceRotated();
    }
    if (!m_file) return;
    QByteArray batch;
    qint64 readThisPoll = 0;
    while (readThisPoll < MaximumBytesPerPoll) {
        const QByteArray chunk = m_file->read(qMin(ChunkSize, MaximumBytesPerPoll - readThisPoll));
        if (chunk.isEmpty()) break;
        m_offset += chunk.size();
        readThisPoll += chunk.size();
        batch.append(chunk);
    }
    if (!batch.isEmpty()) consume(batch);
}

void FileLogReader::consume(const QByteArray& bytes)
{
    m_partialLine.append(m_decoder.decode(bytes));
    constexpr qsizetype partialLimit = 1024 * 1024;
    if (m_partialLine.size() > partialLimit) m_partialLine = QStringLiteral("[long line compacted] ") + m_partialLine.right(partialLimit);
    emitCompleteLines();
}

void FileLogReader::emitCompleteLines()
{
    QVector<QString> lines;
    qsizetype start = 0;
    for (qsizetype index = 0; index < m_partialLine.size(); ++index) {
        if (m_partialLine.at(index) != QLatin1Char('\n')) continue;
        QString line = m_partialLine.mid(start, index - start);
        if (line.endsWith(QLatin1Char('\r'))) line.chop(1);
        if (m_discardFirstLine) m_discardFirstLine = false;
        else lines.append(std::move(line));
        start = index + 1;
    }
    if (start > 0) m_partialLine.remove(0, start);
    if (!lines.isEmpty()) emit linesAvailable(std::move(lines));
}

void FileLogReader::updateWatcher()
{
    if (m_path.isEmpty()) return;
    if (QFileInfo::exists(m_path) && !m_watcher.files().contains(m_path)) m_watcher.addPath(m_path);
    const QString directory = QFileInfo(m_path).absolutePath();
    if (QFileInfo(directory).isDir() && !m_watcher.directories().contains(directory)) m_watcher.addPath(directory);
}

} // namespace devhub::infrastructure::logs
