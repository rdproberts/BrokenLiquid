// Scripts in the window (PLAN.md 6.11): the Python Console, Run Script and plugins.

#include "ui/MainWindow.h"

#include "core/Paths.h"
#include "core/ProcessInfo.h"
#include "core/Settings.h"
#include "doc/Autosave.h"
#include "doc/Document.h"
#include "drawing/DrawingDocument.h"
#include "mcp/Picture.h"
#include "mcp/Window.h"
#include "python/Host.h"
#include "python/Interpreter.h"
#include "ui/AssistantLink.h"
#include "ui/CommandRegistry.h"
#include "ui/Icons.h"
#include "ui/PythonConsole.h"

#include <spdlog/spdlog.h>

#include <QApplication>
#include <QDesktopServices>
#include <QDir>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTimer>
#include <QScopedValueRollback>
#include <QStandardPaths>
#include <QStringList>
#include <QTabWidget>
#include <QUrl>

#include <algorithm>

namespace bl::ui {
namespace {

QString pluginFolder() { return QString::fromStdWString((paths::configDir() / "plugins").wstring()); }

// What the user allowed: the hash of each plugin's files by its folder's name.
QString allowedHash(const QString& id) {
    const nlohmann::json allowed = Settings::global().get<nlohmann::json>("plugins.allowed", nlohmann::json::object());
    const auto it = allowed.find(id.toStdString());
    return it != allowed.end() && it->is_string() ? QString::fromStdString(it->get<std::string>()) : QString();
}
void allow(const QString& id, const QString& hash) {
    nlohmann::json allowed = Settings::global().get<nlohmann::json>("plugins.allowed", nlohmann::json::object());
    allowed[id.toStdString()] = hash.toStdString();
    Settings::global().set("plugins.allowed", allowed);
    Settings::global().save();
}

} // namespace

// Scripts work in the window's documents, which show what they do.
class MainWindow::ScriptHost : public python::Host {
public:
    explicit ScriptHost(MainWindow& window) : m_window(window) {}

    doc::DocumentBase* active() override { return m_window.m_activeView ? m_window.m_activeView->base() : nullptr; }
    std::vector<doc::DocumentBase*> documents() override {
        std::vector<doc::DocumentBase*> all;
        for (const DocumentView* view : m_window.views()) {
            all.push_back(view->base());
        }
        return all;
    }
    void activate(doc::DocumentBase& document) override {
        if (DocumentView* view = viewOf(document)) {
            m_window.m_documents->setCurrentWidget(view);
        }
    }
    doc::DocumentBase* create(doc::DocumentType type, const std::optional<Units>& units, QString* error) override {
        if (!python::documentTypes().find(type) || !m_window.m_documentUi.contains(type.key)) {
            *error = tr("This document type is not registered.");
            return nullptr;
        }
        return show(python::newDocument(type, m_window.nextTitle(type), units.value_or(newDocumentUnits()),
                                        *m_window.m_partCache));
    }
    doc::DocumentBase* open(const QString& path, QString* error) override {
        for (DocumentView* view : m_window.views()) {
            if (!view->base()->filePath().isEmpty() && QFileInfo(view->base()->filePath()) == QFileInfo(path)) {
                m_window.m_documents->setCurrentWidget(view);
                return m_window.reopenView(view, error) ? view->base() : nullptr;
            }
        }
        std::unique_ptr<doc::DocumentBase> document = python::loadDocument(path, newDocumentUnits(), *m_window.m_partCache, error);
        if (!document) {
            return nullptr;
        }
        if (!m_window.m_documentUi.contains(document->type().key)) {
            *error = doc::DocumentTypes::unknownFile(path);
            return nullptr;
        }
        m_window.addRecentFile(path);
        return show(std::move(document));
    }
    bool save(doc::DocumentBase& document, const QString& path, QString* error) override {
        DocumentView* view = viewOf(document);
        for (DocumentView* other : m_window.views()) {
            if (other != view && !other->base()->filePath().isEmpty() && QFileInfo(other->base()->filePath()) == QFileInfo(path)) {
                *error = tr("%1 is open in another tab.").arg(QFileInfo(path).fileName());
                return false;
            }
        }
        if (!python::writeDocument(document, path, error)) {
            return false;
        }
        if (m_window.m_autosave) {
            m_window.m_autosave->remove(document.id());
        }
        m_window.addRecentFile(path);
        if (view) {
            m_window.updateTabText(view);
        }
        m_window.reloadAssembliesUsing(path);
        m_window.watchFiles();
        return true;
    }
    void close(doc::DocumentBase& document) override {
        if (DocumentView* view = viewOf(document)) {
            m_window.removeDocument(view);
            QCoreApplication::sendPostedEvents(view, QEvent::DeferredDelete); // gone at once, for the script too
        }
    }
    assembly::PartCache& cache() override { return *m_window.m_partCache; }

    bool hasWindow() const override { return true; }
    bool runCommand(const QString& id) override {
        m_window.showScriptChanges();
        return !id.startsWith(QLatin1String("tools.run")) && m_window.m_registry->trigger(id);
    }
    QStringList commands() const override {
        auto ids = m_window.m_registry->ids();
        ids.removeIf([this](const QString& id) { return !m_window.m_registry->action(id)->isVisible(); });
        return ids;
    }
    void showStatus(const QString& text) override {
        m_window.showStatus(text);
        m_window.keepAlive();
    }
    QString renderImage(doc::DocumentBase& document, const QString& path,
                        const doc::ImageSettings& settings) override {
        m_window.showScriptChanges();
        if (auto* view = viewOf(document); view && view->viewer()) {
            return view->viewer()->renderImage(path, settings);
        }
        return tr("Rendering requires an open 3D window.");
    }
    void showSection(doc::DocumentBase& document, const std::optional<doc::SectionSpec>& spec) override {
        if (auto* view = viewOf(document)) {
            view->setSection(spec);
        }
    }
    std::vector<Picked> selection() override {
        std::vector<Picked> picked;
        m_window.showScriptChanges();
        if (DocumentView* view = m_window.m_activeView; view && view->viewer()) {
            for (const render::OcctViewer::Pick& p : view->viewer()->selection()) {
                if (const QUuid owner = view->bodyOf(p.object); !owner.isNull()) {
                    picked.push_back({owner, view->assembly() ? p.local : p.shape});
                }
            }
        }
        return picked;
    }

private:
    doc::DocumentBase* show(std::unique_ptr<doc::DocumentBase> document) {
        DocumentView* view = m_window.addDocument(std::move(document));
        m_window.holdForScript(view);
        return view->base();
    }
    DocumentView* viewOf(const doc::DocumentBase& document) const {
        for (DocumentView* view : m_window.views()) {
            if (view->base() == &document) {
                return view;
            }
        }
        return nullptr;
    }

    MainWindow& m_window;
};

void MainWindow::ScriptHostDeleter::operator()(ScriptHost* host) const { delete host; }

void MainWindow::registerScriptCommands() {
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
    command("tools.console", tr("Python Console"), "console", QKeySequence(Qt::CTRL | Qt::Key_QuoteLeft),
            tr("Type Python statements that work on the open documents"), [this] { showConsole(!m_consoleDock->isVisible()); });
    command("tools.runScript", tr("Run Script…"), "run-script", QKeySequence(), tr("Run a Python script file"), [this] { runScript(); });
    command("tools.runAgain", tr("Run Script Again"), "run-script", QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_R),
            tr("Run the script that ran last"), [this] {
                const QString last = QString::fromStdString(Settings::global().get<std::string>("scripts.last", ""));
                runScript(QFileInfo::exists(last) ? last : QString());
            });
    command("tools.pluginFolder", tr("Open Plugins Folder"), "open", QKeySequence(),
            tr("The folder plugins are put into; the Python guide says what they are made of"), [] {
                QDir().mkpath(pluginFolder());
                QDesktopServices::openUrl(QUrl::fromLocalFile(pluginFolder()));
            });
    command("tools.pluginsAgain", tr("Look for Plugins Again"), "rebuild", QKeySequence(), tr("After a plugin was added or changed"),
            [this] {
                loadPlugins();
                showStatus(m_plugins.empty() ? tr("There are no plugins.") : tr("%n plugin(s) found.", nullptr, static_cast<int>(m_plugins.size())));
            });

    m_assistants = new AssistantLink(*this);
    m_assistants->listen();
}

mcp::Reply MainWindow::runForAssistant(const QString& code, bool showConsole) {
    if (m_scriptDepth > 0) {
        return {tr("A script is running in BrokenLiquid. Try again when it is done."), true, {}};
    }
    if (!preparePython()) {
        return {tr("Python could not be started in BrokenLiquid."), true, {}};
    }
    mcp::Reply reply;
    mcp::Printed printed; // what goes to the assistant: the start and the end of a long output
    bool ran = false;
    python::Interpreter& python = python::Interpreter::instance();
    showStatus(tr("An assistant is working. Hold Esc to stop it."), 0);
    const QScopedValueRollback stays(m_consoleStaysHidden, !showConsole);
    runPython(tr("Assistant"), m_scriptFolder, [&] {
        ran = true;
        QString shown; // what the assistant runs is in the console, as if typed there
        const QStringList lines = code.trimmed().split(QLatin1Char('\n'));
        for (qsizetype i = 0; i < lines.size(); ++i) {
            shown += (i == 0 ? QStringLiteral(">>> ") : QStringLiteral("... ")) + lines[i] + QLatin1Char('\n');
        }
        writeConsole(shown, false);
        python.setOutput([this, &printed](const QString& text, bool error) {
            printed.add(text);
            writeConsole(text, error);
        });
        reply.error = python.runKept(code) != 0;
        reply.text = printed.text();
        python.setOutput([this](const QString& text, bool error) { writeConsole(text, error); });
    }); // in m_scriptFolder, which follows os.chdir()
    if (!ran) {
        return {tr("BrokenLiquid is in the middle of a command: the user has to finish it first."), true, {}};
    }
    showStatus(reply.error ? tr("The assistant's step failed: the Python Console says why.") : tr("The assistant's step is done."));
    return reply;
}

mcp::Reply MainWindow::pictureForAssistant(const mcp::Shot& shot) {
    std::vector<doc::DocumentBase*> open;
    for (const DocumentView* view : views()) {
        open.push_back(view->base());
    }
    return m_pictures.take(open, m_activeView ? m_activeView->base() : nullptr, shot);
}

void MainWindow::writeConsole(const QString& text, bool error) {
    if (!m_consoleDock->isVisible() && !m_consoleStaysHidden) {
        showConsole(true); // a script has something to say
    }
    console().write(text, error);
    keepAlive();
}

// The dock is there from the start (the window's layout names it), what is in it from its first use.
void MainWindow::buildConsoleDock() {
    m_consoleDock = new QDockWidget(tr("Python Console"), this);
    m_consoleDock->setObjectName(QStringLiteral("ConsoleDock"));
    addDockWidget(Qt::BottomDockWidgetArea, m_consoleDock);
    m_consoleDock->hide();
    connect(m_consoleDock, &QDockWidget::visibilityChanged, this, [this](bool visible) {
        if (visible) {
            console();
        }
    });
}

PythonConsole& MainWindow::console() {
    if (!m_console) {
        m_console = new PythonConsole(m_consoleDock);
        m_consoleDock->setWidget(m_console);
        connect(m_console, &PythonConsole::lineEntered, this, [this](const QString& line) {
            python::Interpreter::Push result = python::Interpreter::Push::Done;
            runPython(tr("Python Console"), m_scriptFolder, [&] { result = python::Interpreter::instance().push(line); });
            m_console->setMore(result == python::Interpreter::Push::More);
            if (result == python::Interpreter::Push::Exit) {
                showConsole(false);
            }
            m_console->focusInput();
        });
        connect(m_console, &PythonConsole::statementAbandoned, this, [] { python::Interpreter::instance().clearPushed(); });
        connect(m_console, &PythonConsole::completionRequested, this, [this](const QString& text) {
            preparePython();
            m_console->showCompletions(python::Interpreter::instance().complete(text));
        });
        connect(m_console, &PythonConsole::runScriptRequested, this, [this] { runScript(); });
        connect(m_console, &PythonConsole::guideRequested, this, [this] { showHelp(QStringLiteral("python")); });
    }
    return *m_console;
}

void MainWindow::showConsole(bool visible) {
    if (visible) {
        console();
        m_consoleDock->show();
        m_consoleDock->raise();
        if (m_consoleDock->height() < 120) {
            resizeDocks({m_consoleDock}, {200}, Qt::Vertical);
        }
        m_console->focusInput();
    } else {
        m_consoleDock->hide();
    }
}

bool MainWindow::preparePython() {
    python::Interpreter& python = python::Interpreter::instance();
    if (m_scriptHost) {
        return python.isStarted();
    }
    m_scriptHost.reset(new ScriptHost(*this));
    python.setHost(m_scriptHost.get());
    python.setOutput([this](const QString& text, bool error) { writeConsole(text, error); });
    const QString last = QString::fromStdString(Settings::global().get<std::string>("files.lastDir", ""));
    m_scriptFolder = !last.isEmpty() && QDir(last).exists() ? last
                                                            : QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    QString error;
    if (!python.start(&error)) {
        QMessageBox::warning(this, tr("Python"), error);
        return false;
    }
    python.setInterrupt(&process::escapeHeld);
    return true;
}

// The window goes on drawing itself while a script runs, but takes no clicks and keys.
void MainWindow::keepAlive() {
    if (m_scriptDepth > 0 && m_alive.hasExpired(100)) {
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
        m_alive.start();
    }
}

void MainWindow::holdForScript(DocumentView* view) {
    if (m_scriptDepth == 0) {
        return;
    }
    m_scriptDocuments.push_back({view, view->base()->undoMark()});
    view->base()->blockSignals(true); // nobody has to follow every step of it
}

void MainWindow::showScriptChanges() {
    for (const ScriptDocument& d : m_scriptDocuments) {
        if (!d.view) {
            continue;
        }
        doc::DocumentBase* base = d.view->base();
        const bool held = base->blockSignals(false);
        emit base->modelChanged();
        emit base->historyChanged();
        emit base->titleChanged(base->title());
        if (auto* s = qobject_cast<drawing::DrawingDocument*>(base)) {
            emit s->sheetChanged();
        }
        base->blockSignals(held);
    }
}

void MainWindow::runPython(const QString& label, const QString& folder, const std::function<void()>& run) {
    if (m_scriptDepth > 0) {
        showStatus(tr("A script is running already."));
        return;
    }
    if (!preparePython()) {
        return;
    }
    if (m_command) { // an open sketch is kept
        finishCommand(m_command->keepOnInterrupt());
        if (m_command) {
            refuse(tr("Finish the command in the Property Panel first."));
            return;
        }
    }
    const QString before = QDir::currentPath();
    QDir::setCurrent(folder);
    ++m_scriptDepth;
    m_alive.start();
    for (DocumentView* view : views()) {
        holdForScript(view);
    }
    QApplication::setOverrideCursor(Qt::BusyCursor);
    run();
    --m_scriptDepth;
    for (const ScriptDocument& d : m_scriptDocuments) {
        if (d.view) {
            d.view->base()->joinUndo(d.mark, label); // all it did to a document is one undo step
            d.view->base()->blockSignals(false);
        }
    }
    showScriptChanges();
    m_scriptDocuments.clear();
    QApplication::restoreOverrideCursor();
    if (folder == m_scriptFolder) {
        m_scriptFolder = QDir::currentPath(); // os.chdir() in the console
    }
    QDir::setCurrent(before);
    updateDocumentState();
    updateSelectionStatus();
}

bool MainWindow::runScript(const QString& chosen) {
    QString path = chosen;
    Settings& s = Settings::global();
    if (path.isEmpty()) {
        const QString last = QString::fromStdString(s.get<std::string>("scripts.last", ""));
        path = QFileDialog::getOpenFileName(this, tr("Run Script"), last, tr("Python scripts (*.py)"));
        if (path.isEmpty()) {
            return false;
        }
    }
    path = QFileInfo(path).absoluteFilePath();
    const QString name = QFileInfo(path).fileName();
    s.set("scripts.last", path.toStdString());
    showStatus(tr("Running %1. Esc stops it.").arg(name), 0);
    QElapsedTimer timer;
    timer.start();
    int code = 1;
    runPython(tr("Script %1").arg(name), QFileInfo(path).absolutePath(),
              [&] { code = python::Interpreter::instance().runFile(path); });
    showStatus(code == 0 ? tr("%1 is done (%2 s).").arg(name, QString::number(static_cast<double>(timer.elapsed()) / 1000.0, 'f', 1))
                         : tr("%1 stopped: the Python Console says why.").arg(name),
               8000);
    spdlog::info("script {}: exit code {}, {} ms", path.toStdString(), code, timer.elapsed());
    return code == 0;
}

void MainWindow::loadPlugins() {
    const auto remove = [this] {
        for (QAction* a : m_pluginMenu->actions()) {
            if (a->property("plugin").isValid()) {
                m_pluginMenu->removeAction(a);
            }
        }
        for (const QString& id : std::as_const(m_pluginCommands)) {
            m_registry->remove(id);
        }
        m_pluginCommands.clear();
        m_plugins.clear();
    };
    remove();
    // Most people have none: Python does not even start for them.
    if (QDir(pluginFolder()).entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty() || !preparePython()) {
        refreshCommandSearch();
        return;
    }
    m_plugins = python::Interpreter::instance().findPlugins(pluginFolder());
    QAction* const first = m_pluginMenu->actions().isEmpty() ? nullptr : m_pluginMenu->actions().front();
    const auto put = [&](QAction* a) {
        a->setProperty("plugin", true);
        m_pluginMenu->insertAction(first, a);
    };
    for (size_t i = 0; i < m_plugins.size(); ++i) {
        const python::Interpreter::Plugin& p = m_plugins[i];
        if (!p.error.isEmpty()) {
            auto* a = new QAction(tr("%1: cannot be used").arg(p.name), this);
            connect(a, &QAction::triggered, this, [this, i] {
                const python::Interpreter::Plugin& bad = m_plugins[i];
                QMessageBox::information(this, tr("Plugins"), tr("%1\n\n%2").arg(QDir::toNativeSeparators(bad.folder), bad.error));
            });
            put(a);
            spdlog::warn("plugin {}: {}", p.id.toStdString(), p.error.toStdString());
            continue;
        }
        if (allowedHash(p.id) != p.hash) {
            // Code nobody has looked at yet, or that changed since: it waits to be allowed.
            auto* a = new QAction(icon(QStringLiteral("addon")), tr("%1: Allow to Run…").arg(p.name), this);
            connect(a, &QAction::triggered, this, [this, i] { askToAllowPlugin(i)->open(); });
            put(a);
            spdlog::info("plugin {} {}: waits to be allowed", p.name.toStdString(), p.version.toStdString());
            continue;
        }
        for (size_t c = 0; c < p.commands.size(); ++c) {
            const python::Interpreter::PluginCommand& command = p.commands[c];
            CommandSpec s;
            s.id = QStringLiteral("plugin.") + command.id;
            if (m_registry->action(s.id)) {
                continue; // named twice
            }
            s.label = command.text;
            s.tooltip = command.tip.isEmpty() ? tr("%1 (plugin %2)").arg(command.text, p.name) : command.tip;
            const QKeySequence key(command.shortcut);
            const QList<QAction*> all = m_registry->actions();
            if (!key.isEmpty() && std::none_of(all.begin(), all.end(), [&key](const QAction* a) { return a->shortcuts().contains(key); })) {
                s.shortcut = key;
            }
            put(m_registry->add(s, [this, i, c] {
                const python::Interpreter::Plugin plugin = m_plugins[i];
                const python::Interpreter::PluginCommand chosen = plugin.commands[c];
                if (python::Interpreter::pluginHash(plugin.folder) != allowedHash(plugin.id)) {
                    showStatus(tr("%1 changed since it was allowed: it runs again once you allow it.").arg(plugin.name), 8000);
                    QTimer::singleShot(0, this, [this, id = plugin.id] { // not while this command's action is in use
                        loadPlugins(); // with what is there now
                        for (size_t again = 0; again < m_plugins.size(); ++again) {
                            if (m_plugins[again].id == id && m_plugins[again].error.isEmpty()) {
                                askToAllowPlugin(again)->open();
                            }
                        }
                    });
                    return;
                }
                bool ok = false;
                runPython(chosen.text, m_scriptFolder, [&] { ok = python::Interpreter::instance().runPlugin(plugin, chosen); });
                if (!ok) {
                    showStatus(tr("%1 stopped: the Python Console says why.").arg(chosen.text), 8000);
                }
            }));
            m_pluginCommands << s.id;
        }
        spdlog::info("plugin {} {}: {} command(s)", p.name.toStdString(), p.version.toStdString(), p.commands.size());
    }
    auto* line = new QAction(this);
    line->setSeparator(true);
    put(line);
    refreshCommandSearch();
}

// "python": a part made in the console; "python-error": a script that stops half-way.
// What `blcli mcp` does while the window is open, from a thread of this process: a part made in two
// calls (the second uses what the first defined), and a picture of it.
void MainWindow::runAssistantDemo() {
    m_assistants->allowForTest();
    m_assistantDemo = std::thread([this] {
        mcp::WindowBackend client;
        if (!client.reach(5000)) {
            spdlog::error("demo assistant: the window could not be reached");
            return;
        }
        const mcp::Reply made = client.python(QStringLiteral("part = bl.new_part()\nsk = part.sketch()\n"
                                                             "sk.rectangle((0, 0), (40, 20))\nbase = part.extrude(sk, 10)"));
        const mcp::Reply kept = client.python(QStringLiteral("part.fillet(base.edges(parallel_to='Z'), 2)\nround(part.volume, 1)"));
        const mcp::Reply picture = client.picture({QStringLiteral("iso"), 300});
        QMetaObject::invokeMethod(this, [this, made, kept, picture] {
            const doc::Document* d = activeDocument();
            spdlog::info("demo assistant: made '{}' {}, kept '{}' {}, picture {} bytes {}, undo '{}', features {}",
                         made.text.trimmed().toStdString(), made.error ? "error" : "ok", kept.text.trimmed().toStdString(),
                         kept.error ? "error" : "ok", picture.png.size(), picture.error ? picture.text.toStdString() : "ok",
                         d ? d->undoLabel().toStdString() : "", d ? d->model().features.size() : 0);
            if (m_activeView) {
                m_activeView->viewer()->fitAll();
            }
        });
    });
}

QMessageBox* MainWindow::askToAllowPlugin(size_t index) {
    const python::Interpreter::Plugin& p = m_plugins[index];
    QStringList adds;
    for (const python::Interpreter::PluginCommand& c : p.commands) {
        adds << QStringLiteral("• %1  (%2)").arg(c.text, c.call);
    }
    QStringList files;
    qint64 bytes = 0;
    for (const QString& f : p.files) {
        const qint64 size = QFileInfo(QDir(p.folder).filePath(f)).size();
        bytes += size;
        files << QStringLiteral("%1  (%2 bytes)").arg(f).arg(size);
    }
    auto* box = new QMessageBox(QMessageBox::Question, tr("Allow a Plugin"),
                                tr("Allow the plugin “%1”%2 to run?").arg(p.name, p.version.isEmpty() ? QString() : QLatin1Char(' ') + p.version),
                                QMessageBox::NoButton, this);
    box->setAttribute(Qt::WA_DeleteOnClose);
    QString info = p.description.isEmpty() ? QString() : p.description + QStringLiteral("\n\n");
    info += tr("A plugin is Python code. It can do anything BrokenLiquid can, with your files too, so allow only plugins "
               "from people you trust.");
    info += QStringLiteral("\n\n") + (adds.isEmpty() ? tr("It adds no commands.") : tr("It adds:\n%1").arg(adds.join(QLatin1Char('\n'))));
    info += QStringLiteral("\n\n") + tr("If any of its files change, BrokenLiquid asks again.");
    box->setInformativeText(info);
    box->setDetailedText(tr("Folder: %1\n\n%n file(s), %2 bytes:\n%3\n\nSHA-256 of the files: %4", nullptr, static_cast<int>(p.files.size()))
                             .arg(QDir::toNativeSeparators(p.folder))
                             .arg(bytes)
                             .arg(files.join(QLatin1Char('\n')), p.hash));
    QPushButton* const yes = box->addButton(tr("Allow"), QMessageBox::AcceptRole);
    box->setDefaultButton(box->addButton(tr("Not Now"), QMessageBox::RejectRole));
    const QString id = p.id, hash = p.hash, name = p.name;
    connect(box, &QMessageBox::buttonClicked, this, [this, yes, id, hash, name](QAbstractButton* clicked) {
        if (clicked != yes) {
            return;
        }
        allow(id, hash);
        spdlog::info("plugin {} allowed ({})", name.toStdString(), hash.left(12).toStdString());
        QTimer::singleShot(0, this, [this, name] {
            loadPlugins();
            showStatus(tr("%1 is allowed: its commands are in Tools > Plugins.").arg(name), 6000);
        });
    });
    return box;
}

void MainWindow::runScriptDemo(const QString& demo) {
    // These examples need exact topology picks, file round trips or recorded values. Use the
    // window's Run Script command path so edits go to live documents without a file picker.
    const QString prefix = QStringLiteral("python-accept-");
    if (demo.startsWith(prefix)) {
        QFile file(QStringLiteral(":/acceptance/%1.py").arg(demo.sliced(prefix.size())));
        auto folder = std::make_shared<QTemporaryDir>();
        if (!file.open(QIODevice::ReadOnly) || !folder->isValid()) {
            spdlog::error("{}: cannot open the example or its folder", demo.toStdString());
            return;
        }
        connect(this, &QObject::destroyed, [folder] {}); // keep referenced files until the window closes
        const QString code = QStringLiteral("FOLDER = './'\n") + QString::fromUtf8(file.readAll());
        QString output;
        int status = -1;
        runPython(tr("Run Script"), folder->path(), [&] {
            auto& interpreter = python::Interpreter::instance();
            interpreter.setOutput([&output](const QString& line, bool) { output += line; });
            status = interpreter.runText(code, file.fileName());
            interpreter.setOutput([this](const QString& line, bool error) { writeConsole(line, error); });
        });
        spdlog::info("{} {} {}", demo.toStdString(), status == 0 ? "OK" : "FAILED",
                     output.simplified().toStdString());
        return;
    }
    if (const QString named = QStringLiteral("python-file:"); demo.startsWith(named)) { // a script of one's own
        const QString path = demo.sliced(named.size());
        int status = -1;
        runPython(tr("Run Script"), QFileInfo(path).absolutePath(), [&] { status = python::Interpreter::instance().runFile(path, {}); });
        spdlog::info("demo python-file: {} ended with {}", path.toStdString(), status);
        return;
    }
    if (demo == QLatin1String("python-plugin")) { // the question before a new plugin runs (not answered)
        const QDir plugins(QString::fromStdWString((paths::localDataDir() / "demo-plugins").wstring()));
        plugins.mkpath(QStringLiteral("gears"));
        const auto put = [&plugins](const char* name, const char* text) {
            QFile file(plugins.filePath(QLatin1String(name)));
            return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(text) > 0;
        };
        put("gears/plugin.toml", "name = 'Gears'\nversion = '1.2'\ndescription = 'Spur and helical gears from module and teeth.'\n"
                                 "[[commands]]\nid = 'spur'\ntext = 'Spur Gear'\ncall = 'main:spur'\n");
        put("gears/main.py", "def spur():\n    pass\n");
        m_plugins = python::Interpreter::instance().findPlugins(plugins.path());
        if (m_plugins.empty()) {
            spdlog::error("demo python-plugin: no plugin found");
            return;
        }
        QMessageBox* box = askToAllowPlugin(0);
        box->open();
        spdlog::info("demo python-plugin: asks about {} ({} file(s), {})", m_plugins[0].name.toStdString(), m_plugins[0].files.size(),
                     m_plugins[0].hash.left(12).toStdString());
        return;
    }
    showConsole(true);
    const auto type = [this](const char* line) { emit console().lineEntered(QString::fromLatin1(line)); };
    const size_t before = views().size();
    for (const char* line : {"part = bl.new_part()", "sk = part.sketch()", "rect = sk.rectangle_center((0, 0), 100, 60)",
                             "base = part.extrude(sk, 20)", "part.fillet(base.edges(parallel_to='Z'), 5)",
                             "part.hole(base.end_cap, [(-35, 0), (0, 0), (35, 0)], kind='counterbore', size='M6')", "part.volume"}) {
        console().write(QStringLiteral(">>> ") + QLatin1String(line) + QLatin1Char('\n'), false);
        type(line);
    }
    if (demo == QLatin1String("python-error")) {
        type("for i in range(3):");
        type("    part.fillet(part.edges(type='line'), 400)");
        type("");
    }
    m_activeView->viewer()->fitAll();
    const doc::Document* d = activeDocument();
    spdlog::info("demo python: {} new document(s), {} features, {} body, undo '{}'", views().size() - before,
                 d ? d->model().features.size() : 0, d ? d->model().bodies.size() : 0, d ? d->undoLabel().toStdString() : "");
}

} // namespace bl::ui
