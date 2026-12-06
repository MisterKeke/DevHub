#include "CodexRequestTracker.h"

namespace devhub::infrastructure::codex {

bool CodexRequestTracker::contains(Operation operation) const
{
    for (auto it = m_pending.cbegin(); it != m_pending.cend(); ++it)
        if (it->operation == operation) return true;
    return false;
}

std::optional<CodexRequestTracker::Pending> CodexRequestTracker::find(qint64 id) const
{
    const auto it = m_pending.constFind(id);
    return it == m_pending.cend() ? std::nullopt : std::optional<Pending>(it.value());
}

bool CodexRequestTracker::insert(qint64 id, Pending pending)
{
    if (id < 1 || m_pending.contains(id)) return false;
    m_pending.insert(id, std::move(pending));
    return true;
}

std::optional<CodexRequestTracker::Pending> CodexRequestTracker::take(qint64 id)
{
    auto it = m_pending.find(id);
    if (it == m_pending.end()) return std::nullopt;
    Pending pending = std::move(it.value());
    m_pending.erase(it);
    return pending;
}

QList<QPair<qint64, CodexRequestTracker::Pending>> CodexRequestTracker::takeAll()
{
    QList<QPair<qint64, Pending>> pending;
    pending.reserve(m_pending.size());
    for (auto it = m_pending.cbegin(); it != m_pending.cend(); ++it)
        pending.append(qMakePair(it.key(), it.value()));
    m_pending.clear();
    return pending;
}

QList<QPair<qint64, CodexRequestTracker::Pending>> CodexRequestTracker::take(Operation operation)
{
    QList<qint64> ids;
    for (auto it = m_pending.cbegin(); it != m_pending.cend(); ++it)
        if (it->operation == operation) ids.append(it.key());

    QList<QPair<qint64, Pending>> pending;
    pending.reserve(ids.size());
    for (const qint64 id : ids) {
        if (auto value = take(id)) pending.append(qMakePair(id, std::move(*value)));
    }
    return pending;
}

QList<qint64> CodexRequestTracker::expiredIds(qint64 now) const
{
    QList<qint64> ids;
    for (auto it = m_pending.cbegin(); it != m_pending.cend(); ++it)
        if (it->deadline <= now) ids.append(it.key());
    return ids;
}

} // namespace devhub::infrastructure::codex
