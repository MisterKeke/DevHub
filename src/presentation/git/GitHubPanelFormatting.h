#pragma once

#include <QDateTime>
#include <QLocale>
#include <QUrl>

namespace devhub::presentation::git {

inline bool trustedGitHubWebUrl(const QString& value)
{
    const QUrl url(value, QUrl::StrictMode);
    return url.isValid() && url.scheme() == QStringLiteral("https")
        && url.host().compare(QStringLiteral("github.com"), Qt::CaseInsensitive) == 0
        && url.userInfo().isEmpty() && (url.port(-1) == -1 || url.port() == 443);
}

inline QString dateText(const QDateTime& value)
{
    return value.isValid() ? QLocale().toString(value.toLocalTime(), QLocale::ShortFormat)
                           : QObject::tr("Unknown");
}

inline QString elapsedText(const QDateTime& started, const QDateTime& completed)
{
    if (!started.isValid()) return QObject::tr("Duration unavailable");
    const qint64 seconds = qMax<qint64>(0,
        started.secsTo(completed.isValid() ? completed : QDateTime::currentDateTimeUtc()));
    return QObject::tr("%1m %2s").arg(seconds / 60).arg(seconds % 60, 2, 10, QLatin1Char('0'));
}

} // namespace devhub::presentation::git
