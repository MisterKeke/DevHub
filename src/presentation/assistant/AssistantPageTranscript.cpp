#include "AssistantPage.h"

#include "presentation/widgets/SafeMarkdownBrowser.h"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QClipboard>
#include <QScopedValueRollback>
#include <QDesktopServices>
#include <QFrame>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSizePolicy>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QTimer>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QtMath>

namespace devhub::presentation::assistant {
using namespace application::assistant;

bool AssistantPage::shouldFollow() const
{
    for (const auto& card : m_cards) if (card.body->textCursor().hasSelection()) return false;
    return m_followLatest;
}
void AssistantPage::restoreScroll(bool follow, int previous)
{
    const auto generation = ++m_scrollGeneration;
    const auto revision = m_scrollRevision;
    QTimer::singleShot(0, this, [this, follow, previous, generation, revision] {
        if (generation != m_scrollGeneration) return;
        m_scroll->widget()->layout()->activate();
        bool followNow = follow && m_followLatest;
        for (const auto& card : m_cards) if (card.body->textCursor().hasSelection()) followNow = false;
        // Leave valueChanged connected to QScrollArea so the content, not just
        // the scrollbar thumb, actually moves. Ignore only our own flag update.
        const QScopedValueRollback<bool> adjusting(m_adjustingScroll, true);
        if (followNow) { m_scroll->verticalScrollBar()->setValue(m_scroll->verticalScrollBar()->maximum()); m_latest->hide(); }
        else { if (revision == m_scrollRevision) m_scroll->verticalScrollBar()->setValue(previous); m_latest->show(); }
    });
}
void AssistantPage::addMessage(const QUuid& id)
{
    if (m_cards.contains(id)) return;
    const auto* value = m_controller.message(id); if (!value) return;
    const bool follow = shouldFollow(); const int previous = m_scroll->verticalScrollBar()->value();
    const bool userMessage = value->role == AssistantRole::User;
    auto* card = new QWidget(m_scroll->widget());
    card->setObjectName(userMessage ? QStringLiteral("assistantMessageUser") : QStringLiteral("assistantMessageAssistant"));
    card->setAttribute(Qt::WA_StyledBackground, true);
    card->setMaximumWidth(userMessage ? 840 : 1120);
    // A card's height follows its document, never the spare viewport height.
    // Keeping the vertical policy fixed also prevents detached-window layout
    // negotiations from stretching the header around a one-line body.
    card->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto* layout = new QVBoxLayout(card); layout->setContentsMargins(14, 11, 14, 11); layout->setSpacing(6);
    auto* heading = new QHBoxLayout;
    auto* role = new QLabel(userMessage ? tr("You") : tr("Assistant"), card); role->setTextFormat(Qt::PlainText);
    role->setObjectName(userMessage ? QStringLiteral("assistantMessageRoleUser") : QStringLiteral("assistantMessageRoleAssistant"));
    auto* timestamp = new QLabel(value->createdAtUtc.toLocalTime().toString(QStringLiteral("HH:mm")), card);
    timestamp->setObjectName(QStringLiteral("assistantMessageTimestamp"));
    heading->addWidget(role); heading->addWidget(timestamp); heading->addStretch();
    auto* copy = new QPushButton(tr("Copy"), card); copy->setAccessibleName(tr("Copy message source")); heading->addWidget(copy);
    auto* retry = new QPushButton(tr("Retry"), card); retry->setVisible(value->role == AssistantRole::User); heading->addWidget(retry); layout->addLayout(heading);
    auto* body = new widgets::SafeMarkdownBrowser(card); body->setAccessibleName(role->text()); body->setObjectName(id.toString(QUuid::WithoutBraces)); body->setFrameShape(QFrame::NoFrame); body->setMinimumHeight(42); body->setMaximumHeight(760); body->setStyleSheet(QStringLiteral("background: transparent; border: none; padding: 0;")); layout->addWidget(body);
    body->setFixedHeight(42);
    connect(body->document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged, this, [this, body](const QSizeF& size) {
        if (m_rendering) return;
        const int height = qBound(42, qCeil(size.height()) + 12, 760);
        if (body->height() != height) body->setFixedHeight(height);
    });
    connect(body, &QTextEdit::selectionChanged, this, [this] {
        if (m_rendering) return;
        for (const auto& message : m_cards) if (message.body->textCursor().hasSelection()) { m_followLatest = false; return; }
        const auto* bar = m_scroll->verticalScrollBar(); m_followLatest = bar->maximum() - bar->value() <= 24;
    });
    auto* status = new QLabel(card); status->setObjectName(QStringLiteral("assistantMessageStatus")); status->setTextFormat(Qt::PlainText); layout->addWidget(status);
    m_messages->insertWidget(m_messages->count() - 1, card, 0, userMessage ? Qt::AlignRight : Qt::Alignment{}); m_cards.insert(id, {card, body, status, retry});
    connect(copy, &QPushButton::clicked, this, [this, id] { if (const auto* message = m_controller.message(id)) QApplication::clipboard()->setText(message->source); });
    connect(retry, &QPushButton::clicked, this, [this, id] { m_controller.retry(id); });
    connect(body, &QTextBrowser::anchorClicked, this, [this](const QUrl& url) {
        if (widgets::SafeMarkdownBrowser::acceptsLink(url) && !QDesktopServices::openUrl(url)) m_error->setText(tr("The system could not open this link."));
    });
    updateMessage(id); restoreScroll(follow, previous);
}
void AssistantPage::updateMessage(const QUuid& id)
{
    const auto found = m_cards.find(id); const auto* value = m_controller.message(id); if (found == m_cards.end() || !value) return;
    const bool follow = shouldFollow(); const int previous = m_scroll->verticalScrollBar()->value();
    m_rendering = true;
    found->body->setSourceText(value->source, value->role == AssistantRole::Assistant);
    m_rendering = false;
    found->body->setFixedHeight(qBound(42, qCeil(found->body->document()->size().height()) + 12, 760));
    const QString status = value->truncated ? tr("Text limit reached · partial answer retained")
        : value->delivery == AssistantDelivery::NotSent ? tr("Not sent") : value->delivery == AssistantDelivery::Queued ? tr("Awaiting acknowledgement")
        : value->delivery == AssistantDelivery::Accepted ? tr("Responding…") : value->delivery == AssistantDelivery::Failed ? tr("Failed")
        : value->delivery == AssistantDelivery::Interrupted ? tr("Interrupted · partial text retained") : value->delivery == AssistantDelivery::Uncertain ? tr("Delivery uncertain") : QString{};
    found->status->setText(status); found->status->setVisible(!status.isEmpty()); refreshState(); restoreScroll(follow, previous);
}
} // namespace devhub::presentation::assistant
