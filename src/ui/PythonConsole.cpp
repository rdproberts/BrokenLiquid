#include "ui/PythonConsole.h"

#include "ui/Icons.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QClipboard>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QScrollBar>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace bl::ui {

ConsoleInput::ConsoleInput(QWidget* parent) : QLineEdit(parent) { setFrame(false); }

void ConsoleInput::remember(const QString& line) {
    if (!line.trimmed().isEmpty() && (m_history.isEmpty() || m_history.back() != line)) {
        m_history << line;
    }
    m_at = m_history.size();
    m_typed.clear();
}

bool ConsoleInput::event(QEvent* event) {
    if (event->type() == QEvent::ShortcutOverride) { // Escape is the console's while it has the focus
        if (static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
            event->accept();
            return true;
        }
    }
    if (event->type() == QEvent::KeyPress) { // before Tab moves the focus
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Tab) {
            const QString before = text().left(cursorPosition());
            if (before.trimmed().isEmpty()) {
                insert(QStringLiteral("    "));
            } else {
                emit completionRequested(before);
            }
            return true;
        }
    }
    return QLineEdit::event(event);
}

void ConsoleInput::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Up || event->key() == Qt::Key_Down) {
        if (m_at == m_history.size()) {
            m_typed = text();
        }
        m_at = std::clamp<qsizetype>(m_at + (event->key() == Qt::Key_Up ? -1 : 1), 0, m_history.size());
        setText(m_at == m_history.size() ? m_typed : m_history[m_at]);
        return;
    }
    if (event->key() == Qt::Key_Escape) {
        clear();
        emit abandoned();
        return;
    }
    if (event->matches(QKeySequence::Paste)) {
        QString pasting = QApplication::clipboard()->text();
        pasting.remove(QLatin1Char('\r'));
        if (pasting.contains(QLatin1Char('\n'))) {
            emit pasted(pasting.split(QLatin1Char('\n')));
            return;
        }
    }
    QLineEdit::keyPressEvent(event);
}

PythonConsole::PythonConsole(QWidget* parent) : QWidget(parent) {
    const QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    m_output = new QPlainTextEdit(this);
    m_output->setObjectName(QStringLiteral("ConsoleOutput"));
    m_output->setReadOnly(true);
    m_output->setAccessibleName(tr("Python output"));
    m_output->setFont(mono);
    m_output->setFrameShape(QFrame::NoFrame);
    m_output->setMaximumBlockCount(5000);
    m_prompt = new QLabel(QStringLiteral(">>>"), this);
    m_prompt->setFont(mono);
    m_input = new ConsoleInput(this);
    m_input->setObjectName(QStringLiteral("ConsoleInput"));
    m_input->setFont(mono);
    m_input->setAccessibleName(tr("Python"));
    m_input->setPlaceholderText(tr("bl.active() is the document in front; Tab completes names, help(bl.Part) explains"));

    const auto button = [this](const char* iconName, const QString& tip, auto handler) {
        auto* b = new QToolButton(this);
        b->setAutoRaise(true);
        b->setIcon(icon(QString::fromLatin1(iconName), tip));
        b->setToolTip(tip);
        b->setAccessibleName(tip);
        connect(b, &QToolButton::clicked, this, handler);
        return b;
    };
    auto* side = new QVBoxLayout;
    side->setContentsMargins(0, 0, 0, 0);
    side->setSpacing(2);
    side->addWidget(button("run-script", tr("Run a script"), [this] { emit runScriptRequested(); }));
    side->addWidget(button("delete", tr("Clear"), [this] { clear(); }));
    side->addWidget(button("help", tr("The Python guide"), [this] { emit guideRequested(); }));
    side->addStretch();
    auto* line = new QHBoxLayout;
    line->setContentsMargins(4, 0, 0, 0);
    line->addWidget(m_prompt);
    line->addWidget(m_input);
    auto* text = new QVBoxLayout;
    text->setContentsMargins(0, 0, 0, 0);
    text->setSpacing(2);
    text->addWidget(m_output);
    text->addLayout(line);
    auto* all = new QHBoxLayout(this);
    all->setContentsMargins(4, 4, 4, 4);
    all->addLayout(side);
    all->addLayout(text);
    setFocusProxy(m_input);

    connect(m_input, &QLineEdit::returnPressed, this, [this] { enter(m_input->text()); });
    connect(m_input, &ConsoleInput::pasted, this, [this](const QStringList& lines) {
        for (qsizetype i = 0; i < lines.size(); ++i) {
            if (i + 1 < lines.size()) {
                enter((i == 0 ? m_input->text() : QString()) + lines[i]);
                m_input->clear(); // the indentation offered: the pasted lines have their own
            } else {
                m_input->setText(lines[i]);
            }
        }
    });
    connect(m_input, &ConsoleInput::abandoned, this, [this] {
        setMore(false);
        emit statementAbandoned();
    });
    connect(m_input, &ConsoleInput::completionRequested, this, &PythonConsole::completionRequested);
}

void PythonConsole::enter(const QString& line) {
    write(m_prompt->text() + QLatin1Char(' ') + line + QLatin1Char('\n'), false);
    m_input->remember(line);
    m_input->clear();
    m_last = line;
    emit lineEntered(line);
}

void PythonConsole::write(const QString& text, bool error) {
    QScrollBar* bar = m_output->verticalScrollBar();
    const bool atEnd = bar->value() >= bar->maximum() - 2;
    QTextCursor cursor(m_output->document());
    cursor.movePosition(QTextCursor::End);
    QTextCharFormat format;
    if (error) {
        const QColor orange = themeColors(currentTheme()).warning;
        format.setForeground(currentTheme() == ThemeKind::Light ? orange.darker(140) : orange); // readable on white
    }
    cursor.insertText(text, format);
    if (atEnd) {
        bar->setValue(bar->maximum());
    }
}

void PythonConsole::clear() { m_output->clear(); }

void PythonConsole::focusInput() { m_input->setFocus(); }

void PythonConsole::setMore(bool more) {
    m_prompt->setText(more ? QStringLiteral("...") : QStringLiteral(">>>"));
    if (more) {
        static const QRegularExpression indent(QStringLiteral("^\\s*"));
        QString spaces = indent.match(m_last).captured();
        if (m_last.trimmed().endsWith(QLatin1Char(':'))) {
            spaces += QStringLiteral("    ");
        }
        m_input->setText(m_last.trimmed().isEmpty() ? QString() : spaces);
    }
}

void PythonConsole::showCompletions(const QStringList& names) {
    if (names.isEmpty()) {
        return;
    }
    // As much as they have in common is typed; the rest is shown to choose from.
    QString common = names.front();
    for (const QString& name : names) {
        while (!name.startsWith(common)) {
            common.chop(1);
        }
    }
    static const QRegularExpression word(QStringLiteral("[\\w.]*$"));
    const QString before = m_input->text().left(m_input->cursorPosition());
    const QString typed = word.match(before).captured();
    if (common.size() > typed.size()) {
        m_input->setSelection(static_cast<int>(before.size() - typed.size()), static_cast<int>(typed.size()));
        m_input->insert(common);
    }
    if (names.size() > 1) {
        QStringList shown;
        for (const QString& name : names) {
            shown << name.section(QLatin1Char('.'), -1);
        }
        write(shown.join(QStringLiteral("  ")) + QLatin1Char('\n'), false);
    }
}

} // namespace bl::ui
