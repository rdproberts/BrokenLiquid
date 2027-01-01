// Help: the pages that come with the app, and what it is made of.

#include "ui/MainWindow.h"

#include "bl/Version.h"
#include "core/CrashHandler.h"
#include "core/Paths.h"
#include "core/ProblemReport.h"
#include "core/ProcessInfo.h"
#include "core/Release.h"
#include "core/Settings.h"
#include "render/OcctViewer.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/HelpWindow.h"

#include <spdlog/spdlog.h>

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDateTime>
#include <QLineEdit>
#include <QSysInfo>
#include <QVBoxLayout>
#include <QCryptographicHash>
#include <QDate>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProgressDialog>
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

#include <algorithm>
#include <climits>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <utility>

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
    // As Options > View has them.
    const render::NavigationScheme scheme = render::schemeFromKey(Settings::global().get<std::string>("view.mouse.navigation", "middle"));
    for (const render::NavigationBinding& b : render::bindingsOf(scheme)) {
        text += keyRow(render::bindingText(b), b.gesture == render::ViewGesture::Turn   ? QObject::tr("Turn the view")
                                               : b.gesture == render::ViewGesture::Move ? QObject::tr("Move the view sideways")
                                                                                        : QObject::tr("Zoom"));
        if (b.gesture == render::ViewGesture::Turn && b.button != Qt::RightButton) {
            text += keyRow(QString(render::bindingText(b)).replace(QObject::tr("drag"), QObject::tr("click")),
                           QObject::tr("Turn the view about the point clicked from now on"));
        }
    }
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
    command("help.assistant", tr("Connect an AI Assistant…"), "console", QKeySequence(),
            tr("Let an assistant that speaks MCP model, measure and look at parts here"), [this] { showAssistantSetup(); });
    command("help.updates", tr("Check for Updates…"), "open", QKeySequence(), tr("Ask GitHub for the number of the latest version"),
            [this] { checkForUpdates(true); });
    command("help.report", tr("Report a Problem…"), "report", QKeySequence(),
            tr("A draft bug report to read, change and send from your browser"), [this] { reportProblem(); });
    command("help.about", tr("About BrokenLiquid"), "about", QKeySequence(), tr("Version and licences"), [this] { showAbout(); });
}

void MainWindow::followCommandLink(const QString& id) {
    if (!m_registry->trigger(id)) {
        const CommandSpec* spec = m_registry->spec(id);
        showStatus(spec ? tr("%1 cannot be used here.").arg(spec->label) : tr("There is no command %1.").arg(id));
    }
}

void MainWindow::showHelp(const QString& page) {
    const bool boards = m_registry->action("help.controller")->isVisible();
    const bool components = m_registry->action("help.component")->isVisible();
    if (m_help && (m_help->property("boards").toBool() != boards || m_help->property("components").toBool() != components)) {
        m_help->hide();
        m_help->deleteLater();
        m_help = nullptr;
    }
    if (!m_help) {
        std::vector<HelpWindow::Page> pages;
        pages.push_back({QStringLiteral("basics"), tr("Getting started"), [] { return helpText(QStringLiteral("basics.md")); }});
        pages.push_back({QStringLiteral("keys"), tr("Keyboard and mouse"), [this] { return keyboardPage(*m_registry); }});
        pages.push_back({QStringLiteral("python"), tr("Python"), [] { return helpText(QStringLiteral("PYTHON.md")); }});
        if (boards)
            pages.push_back({"controller", tr("A circuit board in its housing"), [] { return helpText("controller.md"); }});
        if (components)
            pages.push_back({"component", tr("Make a component"), [] { return helpText("component.md"); }});
        m_help = new HelpWindow(std::move(pages), this);
        m_help->setProperty("boards", boards);
        m_help->setProperty("components", components);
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
        // A test feed (BL_RELEASE_FEED) has its installers beside it.
        const QString feed = qEnvironmentVariable("BL_RELEASE_FEED");
        const std::string downloads = feed.isEmpty() ? std::string(kReleaseDownloads) : feed.left(feed.lastIndexOf(QLatin1Char('/')) + 1).toStdString();
        const std::optional<Release> release =
            reply->error() == QNetworkReply::NoError ? parseRelease(std::string_view(data.constData(), static_cast<size_t>(data.size())), downloads)
                                                     : std::nullopt;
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

namespace {

// Linux: the AppImage this runs from, when the new one can take its place (its folder can be written
// to). Empty otherwise: a folder unpacked from the .tar.gz is updated by hand.
QString replaceableAppImage() {
#ifdef _WIN32
    return {};
#else
    const QString image = qEnvironmentVariable("APPIMAGE");
    const QFileInfo file(image);
    const bool writable = !image.isEmpty() && file.isFile() && QFileInfo(file.absolutePath()).isWritable();
    return linuxUpdate(paths::executableDir(), writable) == LinuxUpdate::AppImage ? image : QString();
#endif
}

} // namespace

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
#ifdef _WIN32
    // The installer installs over this copy; a portable one is replaced by hand.
    const bool installs = !release.installer.empty() && !paths::isPortable();
#else
    const bool installs = !release.installer.empty() && !replaceableAppImage().isEmpty();
#endif
    if (installs) {
        QPushButton* install = buttons->addButton(tr("Install and Restart"), QDialogButtonBox::AcceptRole);
        install->setDefault(true);
        connect(install, &QPushButton::clicked, dialog, [this, dialog, release] {
            dialog->accept();
            installUpdate(release);
        });
    }
    QPushButton* get = buttons->addButton(tr("Open Download Page"), installs ? QDialogButtonBox::ActionRole : QDialogButtonBox::AcceptRole);
    QPushButton* skip = asked ? nullptr : buttons->addButton(tr("Skip This Version"), QDialogButtonBox::DestructiveRole);
    buttons->addButton(tr("Later"), QDialogButtonBox::RejectRole);
    get->setDefault(!installs);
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
#ifndef _WIN32
    const bool managed = linuxUpdate(paths::executableDir(), false) == LinuxUpdate::PackageManager;
    spdlog::info("update {}: {}, install button {}", release.version, managed ? "package manager" : "standalone",
                 installs ? "shown" : "hidden");
    if (managed) {
        layout->addWidget(new QLabel(tr("Use your system’s package manager to update BrokenLiquid."), dialog));
    }
#endif
    layout->addWidget(buttons);
    dialog->resize(560, 420);
    dialog->open();
}

void MainWindow::installUpdate(const Release& release) {
    if (!m_network) {
        m_network = new QNetworkAccessManager(this);
    }
#ifdef _WIN32
    const QString folder = QString::fromStdWString(paths::ensure(paths::localDataDir() / "updates").wstring());
    auto file = std::make_shared<QFile>(folder + QLatin1Char('/') + QLatin1String(kInstallerName));
#else
    const QString image = replaceableAppImage();
    if (image.isEmpty()) {
        return; // The AppImage may have moved while the update prompt was open.
    }
    const QString folder = QFileInfo(image).absolutePath();
    auto file = std::make_shared<QFile>(image + QStringLiteral(".download")); // beside it: moved into its place in one step
#endif
    if (!file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, tr("Update"), tr("The update cannot be saved in %1:\n%2").arg(folder, file->errorString()));
        return;
    }
    QNetworkRequest request{QUrl(QString::fromStdString(release.installer))};
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("BrokenLiquid"));
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setMaximumRedirectsAllowed(5); // GitHub sends downloads on to its storage
    request.setTransferTimeout(60000);
    QNetworkReply* reply = m_network->get(request);

    auto* progress = new QProgressDialog(tr("Downloading BrokenLiquid %1…").arg(QString::fromStdString(release.version)), tr("Cancel"), 0,
                                         static_cast<int>(std::min<std::uint64_t>(release.installerSize / 1024, INT_MAX)), this);
    progress->setWindowTitle(tr("Update"));
    progress->setAttribute(Qt::WA_DeleteOnClose);
    progress->setMinimumDuration(0);
    progress->setAutoClose(false);
    progress->setAutoReset(false);
    connect(progress, &QProgressDialog::canceled, reply, &QNetworkReply::abort);
    auto hash = std::make_shared<QCryptographicHash>(QCryptographicHash::Sha256);
    const std::uint64_t size = release.installerSize;
    connect(reply, &QNetworkReply::readyRead, this, [reply, file, hash, size] {
        const QByteArray data = reply->readAll();
        hash->addData(data);
        if (file->write(data) != data.size() || static_cast<std::uint64_t>(file->size()) > size) {
            reply->abort(); // more than the release says: not the installer
        }
    });
    connect(reply, &QNetworkReply::downloadProgress, progress, [progress](qint64 received, qint64) {
        progress->setValue(static_cast<int>(std::min<qint64>(received / 1024, INT_MAX)));
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, file, hash, size, progress, release] {
        reply->deleteLater();
        const QByteArray rest = reply->readAll();
        hash->addData(rest);
        file->write(rest);
        file->close();
        const bool canceled = progress->wasCanceled();
        progress->close();
        const QString sha = QString::fromLatin1(hash->result().toHex());
        QString problem;
        if (reply->error() != QNetworkReply::NoError) {
            problem = reply->errorString();
        } else if (static_cast<std::uint64_t>(file->size()) != size || sha != QString::fromStdString(release.installerSha256)) {
            problem = tr("What arrived is not the installer that was published.");
        }
        spdlog::info("update download: {} bytes, {}", file->size(), problem.isEmpty() ? "checked" : problem.toStdString());
        if (!problem.isEmpty()) {
            file->remove();
            if (!canceled) {
                QMessageBox::warning(this, tr("Update"), tr("The update could not be downloaded.\n\n%1").arg(problem));
            }
            return;
        }
#ifndef _WIN32
        file->setPermissions(file->permissions() | QFileDevice::ExeOwner | QFileDevice::ExeUser | QFileDevice::ExeGroup | QFileDevice::ExeOther);
#endif
        m_updateInstaller = file->fileName();
        if (!close()) { // asks to save what is not
            m_updateInstaller.clear();
            showStatus(tr("The update waits: Install and Restart again when you are ready."), 8000);
        }
    });
}

void MainWindow::startInstaller() {
    if (m_updateInstaller.isEmpty()) {
        return;
    }
    const QString installer = std::exchange(m_updateInstaller, QString());
#ifndef _WIN32
    // The new AppImage takes the place of this one (which goes on running from the one it opened), and
    // starts once this process has ended.
    const QString image = replaceableAppImage();
    std::error_code ec;
    std::filesystem::rename(QFile::encodeName(installer).toStdString(), QFile::encodeName(image).toStdString(), ec);
    if (image.isEmpty() || ec) {
        spdlog::error("update: the new AppImage could not be put in place: {}", ec.message());
        QMessageBox::warning(nullptr, tr("Update"), tr("The update could not be put in place of %1. It is here:\n%2").arg(image, installer));
        return;
    }
    const QString waitThenStart = QStringLiteral("while kill -0 \"$1\" 2>/dev/null; do sleep 0.2; done; exec \"$2\"");
    if (QProcess::startDetached(QStringLiteral("/bin/sh"), {QStringLiteral("-c"), waitThenStart, QStringLiteral("sh"),
                                                            QString::number(QCoreApplication::applicationPid()), image})) {
        spdlog::info("update: in place, starts again when this ends");
    } else {
        spdlog::error("update: in place, but it could not be started again");
    }
    return;
#endif
    // It waits for this process to end, installs over it, and starts it again (installer/BrokenLiquid.iss).
    process::unmarkRunning();
    const QStringList arguments{QStringLiteral("/SILENT"), QStringLiteral("/SUPPRESSMSGBOXES"), QStringLiteral("/NORESTART"),
                                QStringLiteral("/RELAUNCH=1"), QStringLiteral("/WAITPID=%1").arg(QCoreApplication::applicationPid())};
    if (QProcess::startDetached(installer, arguments)) {
        spdlog::info("update: installer started");
    } else {
        spdlog::error("update: the installer could not be started");
        process::markRunning();
        QMessageBox::warning(nullptr, tr("Update"), tr("The installer could not be started. It is here:\n%1")
                                                        .arg(QDir::toNativeSeparators(installer)));
    }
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
    box->setInformativeText(tr("A report is on this PC; nothing has been sent. You can attach it to a bug report: the %1 file says where "
                               "it happened, the .txt file holds the last lines of the log, which may name your files.")
                                .arg(QString::fromStdString(reports.back().extension().string())));
    QPushButton* open = box->addButton(tr("Open Report Folder"), QMessageBox::ActionRole);
    box->addButton(QMessageBox::Close);
    connect(open, &QPushButton::clicked, this, [folder = reports.back().parent_path()] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdWString(folder.wstring())));
    });
    box->open();
}

// Report a Problem: a draft issue with what BrokenLiquid knows filled in. Nothing is sent from here;
// the browser shows the draft and the user sends it there, or copies it.
QDialog* MainWindow::reportProblem(bool openIssuePage) {
    const QPixmap shot = grab(); // the window as it is, before the dialog covers it
    report::Facts facts;
    facts.version =
        std::string(kVersion) + (*kBuildId ? std::string(" (build ") + kBuildId + ")" : std::string());
    facts.system =
        (QSysInfo::prettyProductName() + QLatin1Char(' ') + QSysInfo::currentCpuArchitecture()).toStdString();
    if (render::OcctViewer* viewer = m_activeView ? m_activeView->viewer() : nullptr;
        viewer && viewer->isGlReady()) {
        facts.graphics = viewer->glInfo().simplified().toStdString();
    }
    if (m_activeView) {
        facts.document = m_activeView->assembly() ? "assembly" : m_activeView->drawing() ? "drawing" : "part";
    }
    if (const QString last = m_registry->lastCommand(); !last.isEmpty()) {
        const CommandSpec* spec = m_registry->spec(last);
        facts.lastCommand = (spec ? QString(spec->label).remove(QChar(0x2026)) : last).toStdString();
    }
    spdlog::default_logger()->flush();
    facts.log = report::lastLines(paths::logDir() / "bl.log", 60);

    auto* dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(tr("Report a Problem"));
    dialog->resize(640, 560);
    auto* layout = new QVBoxLayout(dialog);
    auto* intro =
        new QLabel(tr("Nothing is sent from here. Read the draft and take out anything you would rather not "
                      "share (the log can name your files). Open Issue Page shows it in your browser, on "
                      "GitHub, where you send it yourself."));
    intro->setWordWrap(true);
    layout->addWidget(intro);
    auto* title = new QLineEdit;
    title->setPlaceholderText(tr("What went wrong, in a few words"));
    layout->addWidget(title);
    auto* body = new QPlainTextEdit(QString::fromStdString(report::draftBody(facts)));
    body->setLineWrapMode(QPlainTextEdit::NoWrap);
    layout->addWidget(body, 1);
    auto* picture = new QCheckBox(tr("Save a picture of the window, to attach to the issue"));
    layout->addWidget(picture);
    auto* buttons = new QDialogButtonBox;
    QPushButton* copy = buttons->addButton(tr("Copy"), QDialogButtonBox::ActionRole);
    QPushButton* open = buttons->addButton(tr("Open Issue Page"), QDialogButtonBox::AcceptRole);
    buttons->addButton(QDialogButtonBox::Close);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    connect(copy, &QPushButton::clicked, dialog, [title, body] {
        QApplication::clipboard()->setText(QStringLiteral("# ") + title->text() + QStringLiteral("\n\n") +
                                           body->toPlainText());
    });
    connect(open, &QPushButton::clicked, dialog, [this, dialog, title, body, picture, shot, openIssuePage] {
        if (title->text().trimmed().isEmpty()) {
            title->setFocus();
            title->setPlaceholderText(tr("Give the problem a title first"));
            return;
        }
        if (picture->isChecked()) {
            const auto dir = paths::ensure(paths::localDataDir() / "reports");
            const QString file = QString::fromStdWString(dir.wstring()) + QStringLiteral("/window-") +
                                 QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")) +
                                 QStringLiteral(".png");
            if (shot.save(file) && openIssuePage) {
                QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdWString(dir.wstring())));
            }
            showStatus(
                tr("The picture is in %1: drag it into the issue.").arg(QDir::toNativeSeparators(file)),
                10000);
        }
        const std::string url =
            report::issueUrl(kReleasePages, title->text().toStdString(), body->toPlainText().toStdString());
        if (openIssuePage) {
            QDesktopServices::openUrl(QUrl::fromEncoded(QByteArray::fromStdString(url)));
        }
        dialog->accept();
    });
    dialog->show();
    return dialog;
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
    for (const char* page : {"basics.md", "PYTHON.md", "controller.md", "component.md"}) {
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
    if (demo.startsWith(QLatin1String("help-report"))) {
        QDialog* dialog = reportProblem(false);
        const auto* body = dialog->findChild<QPlainTextEdit*>();
        spdlog::info("demo help-report: a draft of {} lines", body ? body->blockCount() : 0);
        if (demo == QLatin1String("help-report-send")) { // titled, with a picture; nothing opened outside
            dialog->findChild<QLineEdit*>()->setText(QStringLiteral("Demo"));
            dialog->findChild<QCheckBox*>()->setChecked(true);
            for (QPushButton* button : dialog->findChildren<QPushButton*>()) {
                if (button->text() == tr("Open Issue Page")) {
                    button->click();
                }
            }
            const QDir saved(QString::fromStdWString((paths::localDataDir() / "reports").wstring()));
            spdlog::info("demo help-report: {} picture(s) saved", saved.entryList({QStringLiteral("*.png")}).size());
        }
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

namespace {

// The command that runs blcli with `arguments`: the program beside this one, or, in an AppImage, the
// AppImage itself (its AppRun passes what follows --cli on to blcli; scripts/linux/AppRun).
std::pair<QString, QStringList> cliCommand(const QStringList& arguments) {
    if (const QString image = qEnvironmentVariable("APPIMAGE"); !image.isEmpty()) {
        return {image, QStringList{QStringLiteral("--cli")} + arguments};
    }
#ifdef _WIN32
    const QString name = QStringLiteral("/blcli.exe");
#else
    const QString name = QStringLiteral("/blcli");
#endif
    return {QDir::toNativeSeparators(QCoreApplication::applicationDirPath() + name), arguments};
}

} // namespace

// The MCP server for assistants (PLAN.md 6.13): what to put into an assistant's settings.
void MainWindow::showAssistantSetup() {
    const auto [program, arguments] = cliCommand({QStringLiteral("mcp")});
    const QJsonObject server{{"command", program}, {"args", QJsonArray::fromStringList(arguments)}};
    const QString config = QString::fromUtf8(QJsonDocument(QJsonObject{{"mcpServers", QJsonObject{{"brokenliquid", server}}}}).toJson());
    const QString line = QStringLiteral("\"%1\" %2").arg(program, arguments.join(QLatin1Char(' ')));

    auto* dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(tr("Connect an AI Assistant"));
    auto* layout = new QVBoxLayout(dialog);
    auto* intro = new QLabel(tr("<p>AI assistants that speak the Model Context Protocol (MCP) can make, change, measure and look "
                                "at parts, assemblies and drawings in BrokenLiquid.</p>"
                                "<p>Add this server to the MCP servers of your assistant's app:</p>"),
                             dialog);
    intro->setWordWrap(true);
    layout->addWidget(intro);
    auto* text = new QPlainTextEdit(config, dialog);
    text->setReadOnly(true);
    text->setMinimumWidth(520);
    text->setFixedHeight(text->fontMetrics().lineSpacing() * 11);
    layout->addWidget(text);
    auto* other = new QLabel(tr("<p>Or, where an assistant takes a command line:<br><code>%1</code></p>"
                                "<p>Then say there what you want, for example: <i>In BrokenLiquid, make a 60 × 40 mm bracket, 5 mm "
                                "thick, with two 6 mm holes.</i></p>"
                                "<p>While BrokenLiquid is open, the assistant works in this window and you see each step; "
                                "BrokenLiquid asks you first. Each step is one undo step, and Esc stops it. Otherwise it "
                                "works on its own, without a window.</p>")
                                 .arg(line.toHtmlEscaped()),
                             dialog);
    other->setWordWrap(true);
    other->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(other);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
    QPushButton* copy = buttons->addButton(tr("Copy Settings"), QDialogButtonBox::ActionRole);
    QPushButton* copyLine = buttons->addButton(tr("Copy Command Line"), QDialogButtonBox::ActionRole);
    connect(copy, &QPushButton::clicked, dialog, [this, config] {
        QApplication::clipboard()->setText(config);
        showStatus(tr("The settings are on the clipboard."));
    });
    connect(copyLine, &QPushButton::clicked, dialog, [this, line] {
        QApplication::clipboard()->setText(line);
        showStatus(tr("The command line is on the clipboard."));
    });
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog->show();
}

} // namespace bl::ui
