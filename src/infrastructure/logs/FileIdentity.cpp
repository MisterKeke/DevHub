#include "FileIdentity.h"

#include <QFile>

#ifdef Q_OS_WIN
#include <io.h>
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace devhub::infrastructure::logs {
namespace {

#ifdef Q_OS_WIN
FileIdentity identityFromHandle(HANDLE handle)
{
    if (handle == INVALID_HANDLE_VALUE) return {};
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle, &info)) return {};
    return {QStringLiteral("%1:%2:%3")
        .arg(info.dwVolumeSerialNumber, 8, 16, QLatin1Char('0'))
        .arg(info.nFileIndexHigh, 8, 16, QLatin1Char('0'))
        .arg(info.nFileIndexLow, 8, 16, QLatin1Char('0'))};
}
#else
FileIdentity identityFromStat(const struct stat& info)
{
    if (!S_ISREG(info.st_mode)) return {};
    return {QStringLiteral("%1:%2").arg(qulonglong(info.st_dev)).arg(qulonglong(info.st_ino))};
}
#endif

} // namespace

FileIdentity identifyFile(const QString& path)
{
#ifdef Q_OS_WIN
    const HANDLE handle = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return {};
    const auto identity = identityFromHandle(handle);
    CloseHandle(handle);
    return identity;
#else
    struct stat info{};
    return ::stat(QFile::encodeName(path).constData(), &info) == 0 ? identityFromStat(info) : FileIdentity{};
#endif
}

FileIdentity identifyOpenFile(const QFile& file)
{
    const int fd = file.handle();
    if (fd < 0) return {};
#ifdef Q_OS_WIN
    return identityFromHandle(reinterpret_cast<HANDLE>(_get_osfhandle(fd)));
#else
    struct stat info{};
    return ::fstat(fd, &info) == 0 ? identityFromStat(info) : FileIdentity{};
#endif
}

} // namespace devhub::infrastructure::logs
