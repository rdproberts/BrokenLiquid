#include "ui/HelpWindow.h"

#include "ui/KeyNames.h"
#include "ui/Theme.h"

#include <QAbstractTextDocumentLayout>
#include <QDesktopServices>
#include <QFile>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QScrollBar>
#include <QSplitter>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextTable>
#include <QUrl>
#include <QVBoxLayout>

namespace bl::ui {
namespace {

// What a heading is called in a link: "Without the window" is #without-the-window.
QString anchorOf(const QString& heading) {
    QString anchor;
    for (const QChar c : heading.toLower()) {
        if (c.isLetterOrNumber() || c == QLatin1Char('-') || c == QLatin1Char('_')) {
            anchor += c;
        } else if (c == QLatin1Char(' ')) {
            anchor += QLatin1Char('-');
        }
    }
    return anchor;
}

void styleTables(QTextFrame* frame, const QColor& line) {
    for (QTextFrame* child : frame->childFrames()) {
        if (auto* table = qobject_cast<QTextTable*>(child)) {
            QTextTableFormat format = table->format();
            format.setBorder(1);
            format.setBorderCollapse(true);
            format.setBorderBrush(line);
            format.setBorderStyle(QTextFrameFormat::BorderStyle_Solid);
            format.setCellPadding(6);
            format.setCellSpacing(0);
            format.setBottomMargin(10);
            table->setFormat(format);
        }
        styleTables(child, line);
    }
}

// Markdown comes in without any spacing or colours of its own.
void decorate(QTextDocument& document) {
    const ThemeColors colors = themeColors(currentTheme());
    const bool dark = currentTheme() == ThemeKind::Dark;
    const QColor box = dark ? QColor(0x1C, 0x23, 0x2B) : QColor(0xEE, 0xF3, 0xF7);
    const QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    QTextCursor cursor(&document);
    cursor.beginEditBlock();
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        cursor.setPosition(block.position());
        QTextBlockFormat format = block.blockFormat();
        if (format.hasProperty(QTextFormat::BlockCodeFence) || format.hasProperty(QTextFormat::BlockCodeLanguage)) {
            const auto inCode = [](const QTextBlock& b) {
                return b.isValid() && (b.blockFormat().hasProperty(QTextFormat::BlockCodeFence) ||
                                       b.blockFormat().hasProperty(QTextFormat::BlockCodeLanguage));
            };
            format.setBackground(box);
            format.setLeftMargin(8);
            format.setTopMargin(inCode(block.previous()) ? 0 : 6);
            format.setBottomMargin(inCode(block.next()) ? 0 : 12);
            cursor.setBlockFormat(format);
            continue;
        }
        if (format.headingLevel() > 0) {
            format.setTopMargin(block.blockNumber() == 0 ? 0 : 20 - 2 * format.headingLevel());
            format.setBottomMargin(6);
            cursor.setBlockFormat(format);
        } else if (!cursor.currentTable()) {
            format.setBottomMargin(block.textList() ? 4 : 10);
            format.setLineHeight(118, QTextBlockFormat::ProportionalHeight);
            cursor.setBlockFormat(format);
        }
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment part = it.fragment();
            QTextCharFormat text = part.charFormat();
            if (!text.fontFixedPitch() && !text.isAnchor()) {
                continue;
            }
            QTextCursor range(&document);
            range.setPosition(part.position());
            range.setPosition(part.position() + part.length(), QTextCursor::KeepAnchor);
            if (text.isAnchor()) {
                text.setForeground(dark ? colors.accent : QColor(0x0B, 0x6F, 0xA4));
            }
            if (text.fontFixedPitch()) {
                text.setFontFamilies({mono.family()});
                text.setBackground(box);
            }
            range.setCharFormat(text);
        }
    }
    cursor.endEditBlock();
    styleTables(document.rootFrame(), dark ? QColor(0x3A, 0x46, 0x54) : QColor(0xC9, 0xD3, 0xDE));
}

} // namespace

QString helpText(const QString& resource) {
    QFile file(QStringLiteral(":/help/") + resource);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

HelpWindow::HelpWindow(std::vector<Page> pages, QWidget* parent) : QWidget(parent, Qt::Window), m_pages(std::move(pages)) {
    setWindowTitle(tr("BrokenLiquid Help"));
    setObjectName(QStringLiteral("HelpWindow"));
    resize(980, 720);

    auto* split = new QSplitter(this);
    m_list = new QListWidget(split);
    m_list->setObjectName(QStringLiteral("HelpList"));
    m_list->setAccessibleName(tr("Help pages"));
    for (const Page& page : m_pages) {
        m_list->addItem(page.title);
    }
    auto* right = new QWidget(split);
    auto* column = new QVBoxLayout(right);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    m_find = new QLineEdit(right);
    m_find->setObjectName(QStringLiteral("HelpFind"));
    m_find->setPlaceholderText(keyNames(tr("Find in this page (Ctrl+F)")));
    m_find->setClearButtonEnabled(true);
    m_text = new QTextBrowser(right);
    m_text->setObjectName(QStringLiteral("HelpText"));
    m_text->setFrameShape(QFrame::NoFrame);
    m_text->setOpenLinks(false);
    m_text->document()->setDocumentMargin(22);
    m_text->setAccessibleName(tr("Help text"));
    auto* top = new QHBoxLayout();
    top->setContentsMargins(10, 8, 10, 8);
    top->addStretch(1);
    top->addWidget(m_find, 1);
    column->addLayout(top);
    column->addWidget(m_text, 1);
    split->addWidget(m_list);
    split->addWidget(right);
    split->setStretchFactor(1, 1);
    split->setSizes({190, 790});
    split->setHandleWidth(1);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(split);

    connect(m_list, &QListWidget::currentRowChanged, this, &HelpWindow::load);
    connect(m_text, &QTextBrowser::anchorClicked, this, &HelpWindow::follow);
    connect(m_find, &QLineEdit::returnPressed, this, [this] { findNext(); });
    connect(m_find, &QLineEdit::textEdited, this, [this] {
        m_text->moveCursor(QTextCursor::Start);
        findNext();
    });
}

void HelpWindow::showPage(const QString& id) {
    show();
    for (int i = 0; i < static_cast<int>(m_pages.size()); ++i) {
        if (m_pages[i].id == id) {
            m_list->setCurrentRow(i);
            break;
        }
    }
    raise();
    activateWindow();
}

void HelpWindow::load(int page) {
    if (page < 0 || page >= static_cast<int>(m_pages.size())) {
        return;
    }
    m_shown = page;
    m_text->setMarkdown(keyNames(m_pages[page].markdown()));
    decorate(*m_text->document());
    m_text->moveCursor(QTextCursor::Start);
    m_text->verticalScrollBar()->setValue(0);
}

void HelpWindow::follow(const QUrl& url) {
    if (url.scheme() == QLatin1String("help")) {
        showPage(url.path());
    } else if (url.scheme() == QLatin1String("command")) {
        emit commandRequested(url.path());
    } else if (!url.scheme().isEmpty()) {
        QDesktopServices::openUrl(url);
    } else if (url.hasFragment()) {
        for (QTextBlock block = m_text->document()->begin(); block.isValid(); block = block.next()) {
            if (block.blockFormat().headingLevel() > 0 && anchorOf(block.text()) == url.fragment()) {
                m_text->verticalScrollBar()->setValue(
                    static_cast<int>(m_text->document()->documentLayout()->blockBoundingRect(block).top()) - 12);
                break;
            }
        }
    }
}

void HelpWindow::findNext(bool backwards) {
    const QTextDocument::FindFlags flags = backwards ? QTextDocument::FindBackward : QTextDocument::FindFlags();
    const bool found = m_find->text().isEmpty() || m_text->find(m_find->text(), flags);
    if (!found) { // round again
        m_text->moveCursor(backwards ? QTextCursor::End : QTextCursor::Start);
        m_text->find(m_find->text(), flags);
    }
}

void HelpWindow::keyPressEvent(QKeyEvent* event) {
    if (event->matches(QKeySequence::Find)) {
        m_find->setFocus();
        m_find->selectAll();
    } else if (event->key() == Qt::Key_F3) {
        findNext(event->modifiers() & Qt::ShiftModifier);
    } else if (event->key() == Qt::Key_Escape) {
        close();
    } else {
        QWidget::keyPressEvent(event);
    }
}

void HelpWindow::changeEvent(QEvent* event) {
    QWidget::changeEvent(event);
    if (event->type() == QEvent::PaletteChange && m_shown >= 0) { // the theme
        load(m_shown);
    }
}

} // namespace bl::ui
