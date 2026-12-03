// Help: the pages that come with the app, and what it is made of.

#include "ui/MainWindow.h"

#include "bl/Version.h"
#include "core/CrashHandler.h"
#include "core/Paths.h"
#include "core/Release.h"
#include "core/Settings.h"
#include "ui/CommandRegistry.h"
#include "ui/HelpWindow.h"

#include <spdlog/spdlog.h>

#include <QDate>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPushButton>
#include <QRegularExpression>
#include <QTextBrowser>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <stdexcept>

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
    text += keyRow(QObject::tr("Middle click"), QObject::tr("Turn the view about the point clicked from now on"));
    text += keyRow(QObject::tr("Ctrl + middle drag"), QObject::tr("Move the view sideways"));
    text += keyRow(QObject::tr("Shift + middle drag"), QObject::tr("Zoom"));
    text += keyRow(QObject::tr("Wheel"), QObject::tr("Zoom at the pointer (Options can turn it round)"));
    text += keyRow(QObject::tr("Click"), QObject::tr("Select; with Ctrl, add to or take from the selection"));
    text += keyRow(QObject::tr("Drag"), QObject::tr("Select with a rectangle: to the right what is inside it, to the left also what it crosses"));
    text += keyRow(QObject::tr("Right click"), QObject::tr("What can be done with the thing under the pointer"));
    text += keyRow(QObject::tr("Double click"), QObject::tr("Change a feature, sketch, dimension or note"));

    text += QStringLiteral("\n## %1\n\n").arg(QObject::tr("While a command is open")) + head;
    text += keyRow(QObject::tr("Enter"), QObject::tr("OK"));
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
    command("help.updates", tr("Check for Updates…"), "open", QKeySequence(), tr("Ask GitHub for the number of the latest version"),
            [this] { checkForUpdates(true); });
    command("help.about", tr("About BrokenLiquid"), "about", QKeySequence(), tr("Version and licences"), [this] { showAbout(); });
}

void MainWindow::followCommandLink(const QString& id) {
    if (!m_registry->trigger(id)) {
        const CommandSpec* spec = m_registry->spec(id);
        showStatus(spec ? tr("%1 cannot be used here.").arg(spec->label) : tr("There is no command %1.").arg(id));
    }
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
            followCommandLink(id);
        });
    }
    m_help->showPage(page);
}

// --- A new version ----------------------------------------------------------------------------------

void MainWindow::checkForUpdatesDaily() {
    Settings& s = Settings::global();
    if (!s.get<bool>("updates.check", false)) {
        return;
    }
    const std::string today = QDate::currentDate().toString(Qt::ISODate).toStdString();
    if (s.get<std::string>("updates.checked", "") == today) {
        return;
    }
    s.set("updates.checked", today);
    checkForUpdates(false);
}

// `asked`: the user wants an answer, whatever it is.
void MainWindow::checkForUpdates(bool asked) {
    if (!m_network) {
        m_network = new QNetworkAccessManager(this);
    }
    QNetworkRequest request(QUrl(qEnvironmentVariable("BL_RELEASE_FEED", QString::fromLatin1(kReleaseFeed))));
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("BrokenLiquid")); // GitHub wants one; no version, no system
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setRawHeader("Accept-Language", "en");
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setMaximumRedirectsAllowed(3);
    request.setTransferTimeout(15000);
    if (asked) {
        showStatus(tr("Looking for a new version…"));
    }
    QNetworkReply* reply = m_network->get(request);
    connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 received, qint64) {
        if (received > 4 * 1024 * 1024) { // a release is a few kilobytes
            reply->abort();
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, asked] {
        reply->deleteLater();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray data = reply->readAll();
        const std::optional<Release> release =
            reply->error() == QNetworkReply::NoError ? parseRelease(std::string_view(data.constData(), static_cast<size_t>(data.size()))) : std::nullopt;
        spdlog::info("update check: {} {}", status, release ? release->version : reply->errorString().toStdString());
        if (release && isNewer(release->version, kVersion)) {
            if (asked || Settings::global().get<std::string>("updates.skip", "") != release->version) {
                showRelease(*release, asked);
            }
        } else if (asked && (release || status == 404)) { // 404: nothing has been released yet
            QMessageBox::information(this, tr("Check for Updates"), tr("BrokenLiquid %1 is the latest version.").arg(QString::fromLatin1(kVersion)));
        } else if (asked) {
            QMessageBox::warning(this, tr("Check for Updates"),
                                 tr("The latest version could not be looked up. Is the PC online?\n\n%1")
                                     .arg(reply->error() == QNetworkReply::NoError ? tr("GitHub's answer was not understood.") : reply->errorString()));
        }
        if (asked) {
            showStatus(tr("Ready."));
        }
    });
}

void MainWindow::showRelease(const Release& release, bool asked) {
    auto* dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(tr("New Version"));
    auto* heading = new QLabel(tr("<b>BrokenLiquid %1 is out.</b> You have %2.")
                                   .arg(QString::fromStdString(release.version).toHtmlEscaped(), QString::fromLatin1(kVersion)), dialog);
    auto* notes = new QTextBrowser(dialog);
    notes->setOpenLinks(false); // what they say is shown, where they lead is not followed
    notes->document()->setMarkdown(QString::fromStdString(release.notes).left(20000), QTextDocument::MarkdownNoHTML);
    auto* buttons = new QDialogButtonBox(dialog);
    QPushButton* get = buttons->addButton(tr("Open Download Page"), QDialogButtonBox::AcceptRole);
    QPushButton* skip = asked ? nullptr : buttons->addButton(tr("Skip This Version"), QDialogButtonBox::DestructiveRole);
    buttons->addButton(tr("Later"), QDialogButtonBox::RejectRole);
    get->setDefault(true);
    connect(get, &QPushButton::clicked, dialog, [dialog, page = QString::fromStdString(release.page)] {
        QDesktopServices::openUrl(QUrl(page));
        dialog->accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    if (skip) {
        connect(skip, &QPushButton::clicked, dialog, [dialog, version = release.version] {
            Settings::global().set("updates.skip", version);
            dialog->reject();
        });
    }
    auto* layout = new QVBoxLayout(dialog);
    layout->addWidget(heading);
    layout->addWidget(notes, 1);
    layout->addWidget(buttons);
    dialog->resize(560, 420);
    dialog->open();
}

// --- When something went wrong ----------------------------------------------------------------------

void MainWindow::offerCrashReports(const std::vector<std::filesystem::path>& reports) {
    if (reports.empty()) {
        return;
    }
    crash::markSeen(paths::crashDumpDir());
    auto* box = new QMessageBox(QMessageBox::Information, tr("BrokenLiquid crashed"),
                                tr("BrokenLiquid crashed the last time it ran. Sorry about that."), QMessageBox::NoButton, this);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setInformativeText(tr("A report is on this PC; nothing has been sent. You can attach it to a bug report: the .dmp file says where "
                               "it happened, the .txt file holds the last lines of the log, which may name your files."));
    QPushButton* open = box->addButton(tr("Open Report Folder"), QMessageBox::ActionRole);
    box->addButton(QMessageBox::Close);
    connect(open, &QPushButton::clicked, this, [folder = reports.back().parent_path()] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdWString(folder.wstring())));
    });
    box->open();
}

void MainWindow::reportException(const QString& what) {
    spdlog::error("an exception reached the event loop: {}", what.toStdString());
    if (m_reportingException) {
        return; // one that comes again with every repaint is told once
    }
    m_reportingException = true;
    // Not from here: this may be the middle of a repaint.
    QTimer::singleShot(0, this, [this, what] {
        QMessageBox box(QMessageBox::Warning, tr("Something went wrong"),
                        tr("The last action could not be finished because of a mistake in BrokenLiquid."), QMessageBox::Ok, this);
        box.setInformativeText(tr("Your documents are still open. Check the last change, undo it if it looks wrong, and save under a new name "
                                  "to be safe.\n\n%1").arg(what));
        box.exec();
        m_reportingException = false;
    });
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

// help, help-keys, help-python; help-update, help-crashed and help-exception show what comes up then
void MainWindow::runHelpDemo(const QString& demo) {
    if (demo == QLatin1String("help-update")) {
        showRelease({"9.0.0", std::string(kReleasePages) + "releases", "## New\n\n- A **first** thing\n- [A link](https://example.com)\n"}, false);
        return;
    }
    if (demo == QLatin1String("help-feed")) { // with BL_RELEASE_FEED set to a test server
        checkForUpdates(false);
        return;
    }
    if (demo == QLatin1String("help-crashed")) {
        offerCrashReports({paths::crashDumpDir() / "BrokenLiquid-20260101-120000.dmp"});
        return;
    }
    if (demo == QLatin1String("help-exception")) {
        QTimer::singleShot(0, this, [] { throw std::runtime_error("an exception on purpose"); });
        return;
    }
    for (const QString& link : brokenHelpLinks()) {
        spdlog::warn("demo: help links to {}, which is not there", link.toStdString());
    }
    showHelp(demo.section(QLatin1Char('-'), 1, 1).isEmpty() ? QStringLiteral("basics") : demo.section(QLatin1Char('-'), 1, 1));
    m_help->grab().save(QString(m_smokeOut).replace(QLatin1String(".png"), QLatin1String("-window.png")));
}

} // namespace bl::ui
