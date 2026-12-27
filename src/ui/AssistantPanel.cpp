#include "ui/AssistantPanel.h"

#include "assistant/Conversation.h"
#include "assistant/DemoServer.h"
#include "core/Settings.h"
#include "mcp/Headless.h"
#include "ui/MainWindow.h"

#include <QApplication>
#include <QDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <spdlog/spdlog.h>

namespace bl::ui {
namespace {

class WindowTools final : public mcp::Backend {
public:
    explicit WindowTools(MainWindow& window) : m_window(window) {}
    mcp::Reply python(const QString& code) override { return m_window.runForAssistant(code, false); }
    mcp::Reply picture(const mcp::Shot& shot) override { return m_window.pictureForAssistant(shot); }
    QString where() const override { return QObject::tr("in the active window"); }

private:
    MainWindow& m_window;
};

QLabel* plain(const QString& text) {
    auto* label = new QLabel;
    label->setTextFormat(Qt::PlainText);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    label->setWordWrap(true);
    label->setText(text);
    label->setMinimumWidth(1);
    label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    return label;
}

} // namespace

struct AssistantPanel::Data {
    WindowTools backend;
    mcp::Server tools;
    assistant::Connection transport;
    assistant::Conversation chat;
    assistant::Config config;
    AssistantPanel& panel;
    QLabel *setup = nullptr, *answer = nullptr;
    QPushButton *send, *stop, *reset, *options;
    QPlainTextEdit* input;
    QVBoxLayout* list;
    QScrollArea* area;
    bool demo = false;

    Data(MainWindow& window, AssistantPanel& owner)
        : backend(window), tools(backend, mcp::pythonReference()), chat(transport, tools), panel(owner) {}

    void busy(bool value) {
        input->setEnabled(!value);
        stop->setEnabled(value);
        send->setEnabled(!value && config.problem().isEmpty());
        reset->setEnabled(!value);
        options->setEnabled(!value);
        if (!value && panel.isVisible()) input->setFocus();
    }

    void clear() {
        if (chat.busy()) return;
        chat.clear();
        answer = nullptr;
        while (auto* item = list->takeAt(0)) {
            item->widget()->deleteLater();
            delete item;
        }
        input->clear();
    }

    bool consent() {
        auto& settings = Settings::global();
        const auto previous = config.consent(settings);
        if (previous == 1) return true;
        if (previous == -1) {
            setup->setText(tr("Sharing is off. In Options, select Ask again before sharing with this server."));
            setup->show();
            return false;
        }
        QMessageBox box(QMessageBox::Question, tr("Send conversation?"),
            tr("The conversation and anything the assistant reads from open documents will be sent to %1.")
                .arg(config.base.toDisplayString()), QMessageBox::Cancel, &panel);
        box.setTextFormat(Qt::PlainText);
        auto* proceed = box.addButton(tr("Continue"), QMessageBox::AcceptRole);
        box.setDefaultButton(QMessageBox::Cancel);
        box.exec();
        const bool allowed = box.clickedButton() == proceed;
        config.remember(settings, allowed ? 1 : -1);
        settings.save();
        return allowed;
    }

    void submit() {
        if (chat.busy()) return;
        if (!demo) panel.refresh();
        const auto text = input->toPlainText().trimmed();
        if (text.isEmpty() || !config.problem().isEmpty() || !consent()) return;
        list->addWidget(plain(tr("You") + "\n" + text));
        input->clear();
        answer = nullptr;
        busy(true);
        chat.send(config, text);
    }

    void appendTool(const QString& name, const QString& args, const QString& result, const QByteArray& png) {
        answer = nullptr;
        auto* fold = new QToolButton;
        fold->setArrowType(Qt::RightArrow);
        fold->setCheckable(true);
        fold->setText(name);
        fold->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        list->addWidget(fold);
        auto* detail = plain(args + "\n\n" + result);
        detail->hide();
        list->addWidget(detail);
        connect(fold, &QToolButton::toggled, detail, [fold, detail](bool visible) {
            detail->setVisible(visible);
            fold->setArrowType(visible ? Qt::DownArrow : Qt::RightArrow);
        });
        QPixmap image;
        if (image.loadFromData(png, "PNG")) {
            auto* picture = new QToolButton;
            picture->setIcon(QIcon(image));
            picture->setIconSize(image.size().scaled(220, 160, Qt::KeepAspectRatio));
            picture->setToolTip(tr("Show full size"));
            picture->setAccessibleName(tr("Picture: show full size"));
            list->addWidget(picture);
            connect(picture, &QToolButton::clicked, &panel, [this, image] {
                auto* full = new QScrollArea(&panel);
                full->setWindowFlag(Qt::Window);
                full->setAttribute(Qt::WA_DeleteOnClose);
                auto* label = new QLabel;
                label->setPixmap(image);
                full->setWidget(label);
                full->resize(image.size().boundedTo(QSize(1000, 800)) + QSize(10, 10));
                full->show();
            });
        }
        if (demo && name == "inspect" && result.contains("24000")) {
            spdlog::info("assistant-panel: inspect confirmed box volume 24000 mm3");
        }
    }
};

AssistantPanel::AssistantPanel(MainWindow& window, std::function<void()> configure)
    : QDockWidget(tr("Assistant"), &window), m(std::make_unique<Data>(window, *this)) {
    setObjectName(QStringLiteral("AssistantPanel"));
    auto* body = new QWidget;
    auto* column = new QVBoxLayout(body);
    m->setup = plain({});
    column->addWidget(m->setup);
    m->area = new QScrollArea;
    m->area->setAccessibleName(tr("Conversation"));
    auto* transcript = new QWidget;
    m->list = new QVBoxLayout(transcript);
    m->list->setAlignment(Qt::AlignTop);
    m->area->setWidget(transcript);
    m->area->setWidgetResizable(true);
    column->addWidget(m->area, 1);
    auto* bar = m->area->verticalScrollBar();
    connect(bar, &QScrollBar::rangeChanged, this, [bar](int, int high) { bar->setValue(high); });
    m->input = new QPlainTextEdit;
    m->input->setPlaceholderText(tr("Enter to send, Shift+Enter for a new line"));
    m->input->setAccessibleName(tr("Message"));
    m->input->setMaximumHeight(100);
    column->addWidget(m->input);
    auto* row = new QHBoxLayout;
    column->addLayout(row);
    const auto button = [row](const QString& text) {
        auto* b = new QPushButton(text);
        row->addWidget(b);
        return b;
    };
    m->send = button(tr("Send"));
    m->stop = button(tr("Stop"));
    m->reset = button(tr("New conversation"));
    m->options = button(tr("Options…"));
    setWidget(body);
    connect(m->send, &QPushButton::clicked, this, [this] { m->submit(); });
    connect(m->stop, &QPushButton::clicked, this, [this] { m->chat.stop(); });
    connect(m->reset, &QPushButton::clicked, this, [this] { m->clear(); });
    connect(m->options, &QPushButton::clicked, this, configure);
    m->chat.piece = [this](const QString& text) {
        if (!m->answer) {
            m->answer = plain(tr("Assistant") + "\n");
            m->list->addWidget(m->answer);
        }
        m->answer->setText(m->answer->text() + text);
    };
    m->chat.tool = [this](const auto&... args) { m->appendTool(args...); };
    m->chat.finished = [this](const QString& reason) {
        if (!reason.isEmpty()) m->list->addWidget(plain(reason));
        m->busy(false);
    };
    m->chat.ask = [this](const QString& what) {
        QMessageBox box(QMessageBox::Question, tr("Allow this operation?"), what, QMessageBox::NoButton, this);
        box.setTextFormat(Qt::PlainText);
        auto* once = box.addButton(tr("Allow once"), QMessageBox::AcceptRole);
        auto* always = box.addButton(tr("Allow for this conversation"), QMessageBox::AcceptRole);
        auto* deny = box.addButton(tr("Deny"), QMessageBox::RejectRole);
        box.setDefaultButton(deny);
        box.setEscapeButton(deny);
        box.exec();
        if (box.clickedButton() == once) return python::Permission::Once;
        if (box.clickedButton() == always) return python::Permission::Conversation;
        return python::Permission::Deny;
    };
    m->chat.pump = [] { QCoreApplication::processEvents(QEventLoop::AllEvents, 5); };
    qApp->installEventFilter(this);
    refresh();
}

AssistantPanel::~AssistantPanel() { qApp->removeEventFilter(this); }

void AssistantPanel::refresh() {
    if (m->chat.busy() || m->demo) return;
    const auto c = assistant::Config::read(Settings::global());
    if (m->config.base != c.base || m->config.model != c.model || m->config.pictures != c.pictures) {
        const auto draft = m->input->toPlainText();
        m->clear();
        m->input->setPlainText(draft);
    }
    m->config = c;
    m->setup->setText(c.problem());
    m->setup->setVisible(!c.problem().isEmpty());
    m->busy(false);
}

void AssistantPanel::ask(const QString& text) {
    // What was begun here is kept: the new text goes below it, and the user sends both.
    const QString draft = m->input->toPlainText().trimmed();
    m->input->setPlainText(draft.isEmpty() ? text : draft + QLatin1Char('\n') + text);
    if (draft.isEmpty()) {
        m->submit();
    }
}

bool AssistantPanel::eventFilter(QObject* target, QEvent* event) {
    if (QApplication::activeModalWidget()) return false;
    if (event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (m->chat.busy() && key->key() == Qt::Key_Escape) {
            m->chat.stop();
            return true;
        }
        if (target == m->input && (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) &&
            !key->modifiers().testFlag(Qt::ShiftModifier)) {
            m->submit();
            return true;
        }
    }
    if (m->chat.runningTool() && target != m->stop) {
        return event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease ||
               event->type() == QEvent::KeyPress || event->type() == QEvent::Shortcut ||
               event->type() == QEvent::Close;
    }
    return false;
}

void AssistantPanel::demo() {
    auto* server = new assistant::DemoServer(this);
    server->box();
    m->demo = true;
    m->config = {server->address(), QStringLiteral("test")};
    m->setup->hide();
    m->input->setPlainText(tr("Make a 40 × 30 × 20 mm box and check its volume."));
    m->submit();
}

} // namespace bl::ui
