#pragma once

#include <QHash>
#include <QList>
#include <QPair>
#include <QString>
#include <QtGlobal>

#include <optional>

namespace devhub::infrastructure::codex {

class CodexRequestTracker final
{
public:
    enum class Operation {
        Initialize, Account, LoginStart, LoginCancel, Models, Config, Requirements, Features, Hooks, Mcp, Plugins,
        ThreadStart, ThreadResume, ThreadRead, TurnStart, TurnInterrupt
    };

    struct Pending final {
        Operation operation;
        qint64 deadline;
        quint64 generation;
        quint64 accountEpoch;
        QString expectedThread;
        QString argument;
    };

    [[nodiscard]] int size() const noexcept { return static_cast<int>(m_pending.size()); }
    [[nodiscard]] bool empty() const noexcept { return m_pending.isEmpty(); }
    [[nodiscard]] bool contains(qint64 id) const { return m_pending.contains(id); }
    [[nodiscard]] bool contains(Operation operation) const;
    [[nodiscard]] std::optional<Pending> find(qint64 id) const;
    [[nodiscard]] bool insert(qint64 id, Pending pending);
    [[nodiscard]] std::optional<Pending> take(qint64 id);
    [[nodiscard]] QList<QPair<qint64, Pending>> takeAll();
    [[nodiscard]] QList<QPair<qint64, Pending>> take(Operation operation);
    [[nodiscard]] QList<qint64> expiredIds(qint64 now) const;

private:
    QHash<qint64, Pending> m_pending;
};

} // namespace devhub::infrastructure::codex
