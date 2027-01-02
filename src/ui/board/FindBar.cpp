#include "ui/board/FindBar.h"

#include "board/BoardDocument.h"
#include "ui/Icons.h"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QToolButton>

namespace bl::ui {

FindBar::FindBar(board::BoardDocument* document, QWidget* parent)
    : QFrame(parent), m_document(document), m_text(new QLineEdit(this)), m_said(new QLabel(this)), m_before(new QToolButton(this)), m_after(new QToolButton(this)) {
    setObjectName(QStringLiteral("FindBar"));
    setFrameShape(QFrame::StyledPanel);
    m_text->setPlaceholderText(tr("Reference, value, net or pin: R12, 10k, SDA, U1.5"));
    m_text->setClearButtonEnabled(true);
    m_text->setMinimumWidth(260);
    m_text->setMaximumWidth(420);
    m_text->installEventFilter(this);
    m_said->setTextFormat(Qt::PlainText);
    auto* close = new QToolButton(this);
    const auto make = [this](QToolButton* button, Qt::ArrowType arrow, const QString& tip, int by) {
        button->setArrowType(arrow);
        button->setToolTip(tip);
        button->setAutoRaise(true);
        connect(button, &QToolButton::clicked, this, [this, by] { step(by); });
    };
    make(m_before, Qt::UpArrow, tr("The one before (Shift+Enter)"), -1);
    make(m_after, Qt::DownArrow, tr("The next one (Enter)"), 1);
    close->setIcon(icon(QStringLiteral("close")));
    close->setToolTip(tr("Close (Esc)"));
    close->setAutoRaise(true);
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(8, 4, 4, 4);
    row->addWidget(m_text, 2);
    row->addWidget(m_before);
    row->addWidget(m_after);
    row->addWidget(m_said, 3);
    row->addWidget(close);
    connect(m_text, &QLineEdit::textEdited, this, [this] { search(true); });
    connect(m_text, &QLineEdit::textChanged, this, [this](const QString& text) {
        if (text.isEmpty()) { // by its button
            search(false);
        }
    });
    connect(close, &QToolButton::clicked, this, &FindBar::closed);
    connect(document, &doc::DocumentBase::modelChanged, this, [this] {
        if (isVisible()) {
            search(false);
        }
    });
    tell();
}

void FindBar::start() {
    show();
    m_text->setFocus(Qt::ShortcutFocusReason);
    m_text->selectAll();
    search(false);
}

void FindBar::look(const QString& text) {
    m_text->setText(text);
    search(true);
}

void FindBar::search(bool go) {
    const QString before = !go && current() ? current()->name : QString();
    m_found = m_document ? board::find(m_document->design(), m_text->text()) : std::vector<board::Found>();
    const auto same = std::ranges::find(m_found, before, &board::Found::name);
    m_at = before.isEmpty() || same == m_found.end() ? 0 : static_cast<std::size_t>(same - m_found.begin());
    tell();
    if (go && current()) {
        emit found(current()->chosen);
    }
}

void FindBar::step(int by) {
    if (m_found.empty()) {
        return;
    }
    const auto count = static_cast<std::ptrdiff_t>(m_found.size());
    m_at = static_cast<std::size_t>((static_cast<std::ptrdiff_t>(m_at) + by + count) % count);
    tell();
    emit found(current()->chosen);
}

void FindBar::tell() {
    QString said;
    if (const board::Found* f = current()) {
        said = tr("%1 of %2:   %3").arg(m_at + 1).arg(m_found.size()).arg(f->name);
        if (!f->detail.isEmpty()) {
            said += QStringLiteral("   ") + f->detail;
        }
        if (const QStringList missing = m_document ? board::notPlaced(m_document->design(), f->chosen) : QStringList(); !missing.isEmpty()) {
            said += QStringLiteral("   ") + tr("(not on the board yet)");
        }
    } else if (!m_text->text().trimmed().isEmpty()) {
        said = tr("Nothing is called that");
    }
    m_said->setText(said);
    m_before->setEnabled(m_found.size() > 1);
    m_after->setEnabled(m_found.size() > 1);
}

void FindBar::keyPressEvent(QKeyEvent* event) {
    switch (event->key()) {
    case Qt::Key_Escape: emit closed(); return;
    case Qt::Key_Return:
    case Qt::Key_Enter: step(event->modifiers() & Qt::ShiftModifier ? -1 : 1); return;
    default: QFrame::keyPressEvent(event);
    }
}

bool FindBar::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_text && event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent*>(event)->key();
        if (key == Qt::Key_Up || key == Qt::Key_Down) {
            step(key == Qt::Key_Up ? -1 : 1);
            return true;
        }
    }
    return QFrame::eventFilter(watched, event);
}

} // namespace bl::ui
