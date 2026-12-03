// Help: the pages that come with the app, and what it is made of.

#include "ui/MainWindow.h"

#include "bl/Version.h"
#include "ui/CommandRegistry.h"
#include "ui/HelpWindow.h"

#include <spdlog/spdlog.h>

#include <QRegularExpression>

namespace bl::ui {
namespace {

QString keyRow(const QString& key, const QString& what) {
    return QStringLiteral("| **%1** | %2 |\n").arg(QString(key).replace(QLatin1Char('|'), QLatin1String("\\|")), what);
}

// Every shortcut the commands have now, and what the mouse and the other keys do.
QString keyboardPage(const CommandRegistry& registry) {
    const QString head = QStringLiteral("| %1 | %2 |\n| --- | --- |\n").arg(QObject::tr("Key"), QObject::tr("What it does"));
    QString text = QStringLiteral("# %1\n\n## %2\n\n").arg(QObject::tr("Keyboard and mouse"), QObject::tr("Mouse"));
    text += head;
    text += keyRow(QObject::tr("Middle drag"), QObject::tr("Turn the view"));
    text += keyRow(QObject::tr("Ctrl + middle drag"), QObject::tr("Move the view sideways"));
    text += keyRow(QObject::tr("Shift + middle drag"), QObject::tr("Zoom"));
    text += keyRow(QObject::tr("Wheel"), QObject::tr("Zoom at the pointer (Options can turn it round)"));
    text += keyRow(QObject::tr("Click"), QObject::tr("Select; with Ctrl, add to or take from the selection"));
    text += keyRow(QObject::tr("Right click"), QObject::tr("What can be done with the thing under the pointer"));
    text += keyRow(QObject::tr("Double click"), QObject::tr("Change a feature, sketch, dimension or note"));

    text += QStringLiteral("\n## %1\n\n").arg(QObject::tr("While a command is open")) + head;
    text += keyRow(QObject::tr("Enter"), QObject::tr("OK; with no command open, the last command again"));
    text += keyRow(QObject::tr("Esc"), QObject::tr("Cancel; in a sketch, put the tool away"));
    text += keyRow(QObject::tr("D"), QObject::tr("Bring OK and Cancel to the pointer"));
    text += keyRow(QObject::tr("Delete"), QObject::tr("Delete what is selected"));
    text += keyRow(QObject::tr("F2"), QObject::tr("Rename what is selected in the tree"));
    text += keyRow(QObject::tr("Ctrl+K"), QObject::tr("Search the commands"));

    const std::pair<QString, QStringList> groups[] = {
        {QObject::tr("Files and editing"), {QStringLiteral("file."), QStringLiteral("edit."), QStringLiteral("window.")}},
        {QObject::tr("View"), {QStringLiteral("view.")}},
        {QObject::tr("Sketching"), {QStringLiteral("sketch.")}},
        {QObject::tr("Everything else"), {}}};
    QStringList left = registry.ids();
    for (const auto& [title, prefixes] : groups) {
        QString rows;
        for (const QString& id : QStringList(left)) {
            const QAction* action = registry.action(id);
            const bool here = prefixes.isEmpty() ||
                              std::any_of(prefixes.begin(), prefixes.end(), [&](const QString& p) { return id.startsWith(p); });
            if (!here || action->shortcut().isEmpty()) {
                continue;
            }
            left.removeOne(id);
            rows += keyRow(action->shortcut().toString(QKeySequence::NativeText),
                           QStringLiteral("[%1](command:%2)").arg(registry.spec(id)->label, id));
        }
        if (!rows.isEmpty()) {
            text += QStringLiteral("\n## %1\n\n").arg(title) + head + rows;
        }
    }
    return text;
}

} // namespace

void MainWindow::registerHelpCommands() {
    const auto command = [this](const char* id, const QString& label, const char* iconName, const QKeySequence& key, const QString& tip,
                                std::function<void()> fn) {
        CommandSpec s;
        s.id = QString::fromLatin1(id);
        s.label = label;
        s.icon = QString::fromLatin1(iconName);
        s.shortcut = key;
        s.tooltip = tip;
        m_registry->add(s, std::move(fn));
    };
    command("help.basics", tr("Getting Started"), "help", QKeySequence::HelpContents, tr("How to make a part, an assembly and a drawing"),
            [this] { showHelp(QStringLiteral("basics")); });
    command("help.keys", tr("Keyboard and Mouse"), "keyboard", QKeySequence(), tr("What every key and mouse button does"),
            [this] { showHelp(QStringLiteral("keys")); });
    command("help.python", tr("Python Guide"), "console", QKeySequence(), tr("Scripts, plugins and everything the brokenliquid module has"),
            [this] { showHelp(QStringLiteral("python")); });
    command("help.about", tr("About BrokenLiquid"), "about", QKeySequence(), tr("Version and licences"), [this] { showAbout(); });
}

void MainWindow::showHelp(const QString& page) {
    if (!m_help) {
        std::vector<HelpWindow::Page> pages;
        pages.push_back({QStringLiteral("basics"), tr("Getting started"), [] { return helpText(QStringLiteral("basics.md")); }});
        pages.push_back({QStringLiteral("keys"), tr("Keyboard and mouse"), [this] { return keyboardPage(*m_registry); }});
        pages.push_back({QStringLiteral("python"), tr("Python"), [] { return helpText(QStringLiteral("PYTHON.md")); }});
        m_help = new HelpWindow(std::move(pages), this);
        connect(m_help, &HelpWindow::commandRequested, this, [this](const QString& id) {
            activateWindow();
            if (!m_registry->trigger(id)) {
                const CommandSpec* spec = m_registry->spec(id);
                showStatus(spec ? tr("%1 cannot be used here.").arg(spec->label) : tr("There is no command %1.").arg(id));
            }
        });
    }
    m_help->showPage(page);
}

// The smoke test's look at every page: all links lead somewhere.
QStringList MainWindow::brokenHelpLinks() const {
    QStringList broken;
    static const QRegularExpression link(QStringLiteral("\\]\\((command|help):([^)]+)\\)"));
    for (const char* page : {"basics.md", "PYTHON.md"}) {
        const QString text = helpText(QString::fromLatin1(page));
        if (text.isEmpty()) {
            broken << QString::fromLatin1(page);
        }
        for (auto it = link.globalMatch(text); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            const bool known = m.captured(1) == QLatin1String("help")
                                   ? QStringList{QStringLiteral("basics"), QStringLiteral("keys"), QStringLiteral("python")}.contains(m.captured(2))
                                   : m_registry->action(m.captured(2)) != nullptr;
            if (!known) {
                broken << m.captured(1) + QLatin1Char(':') + m.captured(2);
            }
        }
    }
    return broken;
}

// help, help-keys, help-python
void MainWindow::runHelpDemo(const QString& demo) {
    for (const QString& link : brokenHelpLinks()) {
        spdlog::warn("demo: help links to {}, which is not there", link.toStdString());
    }
    showHelp(demo.section(QLatin1Char('-'), 1, 1).isEmpty() ? QStringLiteral("basics") : demo.section(QLatin1Char('-'), 1, 1));
    m_help->grab().save(QString(m_smokeOut).replace(QLatin1String(".png"), QLatin1String("-window.png")));
}

} // namespace bl::ui
