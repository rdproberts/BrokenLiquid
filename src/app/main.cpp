// BrokenLiquid entry point: splash -> settings/logging -> kernel -> main window (PLAN.md 8.3).

#include "app/SingleInstance.h"
#include "app/SplashScreen.h"
#include "bl/Version.h"
#include "core/CrashHandler.h"
#include "core/Log.h"
#include "core/Paths.h"
#include "core/ProcessInfo.h"
#include "core/Settings.h"
#include "python/Headless.h"
#include "ui/MainWindow.h"
#include "ui/Theme.h"

#include <Message.hxx>
#include <Message_Messenger.hxx>
#include <Message_Printer.hxx>
#include <Standard_Failure.hxx>
#include <Standard_Version.hxx>

#include <spdlog/spdlog.h>

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QFileOpenEvent>
#include <QIcon>
#include <QStandardPaths>
#include <QSurfaceFormat>
#include <QTimer>

#include <algorithm>
#include <cstring>
#include <exception>
#include <filesystem>
#include <memory>
#include <new>
#include <utility>
#include <vector>

namespace {

// Routes OCCT kernel messages into our log.
class SpdlogPrinter : public Message_Printer {
    DEFINE_STANDARD_RTTI_INLINE(SpdlogPrinter, Message_Printer)
protected:
    void send(const TCollection_AsciiString& text, const Message_Gravity gravity) const override {
        switch (gravity) {
        case Message_Trace: spdlog::trace("[occt] {}", text.ToCString()); break;
        case Message_Info: spdlog::debug("[occt] {}", text.ToCString()); break;
        case Message_Warning: spdlog::warn("[occt] {}", text.ToCString()); break;
        default: spdlog::error("[occt] {}", text.ToCString()); break;
        }
    }
};

} // namespace

// An exception must not end the app with the user's work in it. Qt itself lets none through.
class Application : public QApplication {
public:
    using QApplication::QApplication;

    // Finder gives the files to open in events, also those the app is started with.
    bool event(QEvent* event) override {
        if (event->type() != QEvent::FileOpen) {
            return QApplication::event(event);
        }
        const QString file = static_cast<QFileOpenEvent*>(event)->file();
        if (file.isEmpty()) {
            return false;
        }
        if (window && ready) {
            window->openFiles({file});
        } else {
            waiting << file;
        }
        return true;
    }

    bool notify(QObject* receiver, QEvent* event) override {
        QString what;
        try {
            return QApplication::notify(receiver, event);
        } catch (const Standard_Failure& e) {
            what = QStringLiteral("%1: %2").arg(QString::fromLatin1(e.ExceptionType()), QString::fromUtf8(e.what()));
        } catch (const std::bad_alloc&) {
            what = QStringLiteral("There is not enough memory.");
        } catch (const std::exception& e) {
            what = QString::fromUtf8(e.what());
        }
        if (window) {
            window->reportException(what);
        }
        return false;
    }

    QPointer<bl::ui::MainWindow> window;
    bool ready = false;  // the window can open files
    QStringList waiting; // until it is
};

int main(int argc, char* argv[]) {
    if (argc > 1 && std::strcmp(argv[1], "--headless") == 0) { // the rest of the line is the script's
        bl::python::allowNoDisplay();
        QGuiApplication app(argc, argv);
        QCoreApplication::setApplicationName(QString::fromLatin1(bl::kAppName));
        QCoreApplication::setOrganizationName(QString::fromLatin1(bl::kOrgName));
        bl::python::prepareHeadless();
        const QStringList arguments = QCoreApplication::arguments();
        if (arguments.size() < 3) {
            bl::python::print(QStringLiteral("BrokenLiquid --headless <script.py> [arguments]\n"), true);
            return 2;
        }
        return bl::python::runHeadless(arguments[2], arguments.mid(3));
    }

    const double loaded = bl::process::secondsSinceStart(); // the programs and libraries
    QCoreApplication::setAttribute(Qt::AA_UseDesktopOpenGL);
#ifdef Q_OS_MACOS
    // As in OcctViewer, and before the application is there: the window puts the 3D view's picture on the screen in a
    // context of this format, and macOS shares textures only between contexts of the same profile.
    QSurfaceFormat format;
    format.setDepthBufferSize(24);
    format.setStencilBufferSize(8);
    format.setVersion(4, 1);
    format.setProfile(QSurfaceFormat::CoreProfile);
    QSurfaceFormat::setDefaultFormat(format);
#endif
    bl::Settings& settings = bl::Settings::global();
    settings.load(bl::paths::settingsFile()); // first: it decides how large everything is and whether the splash shows
    if (const int percent = std::clamp(settings.get<int>("ui.scale", 100), 100, 200); percent != 100 && !qEnvironmentVariableIsSet("QT_SCALE_FACTOR")) {
        qputenv("QT_SCALE_FACTOR", QByteArray::number(percent / 100.0));
    }
    Application app(argc, argv);
    QApplication::setApplicationName(QString::fromLatin1(bl::kAppName));
    QApplication::setOrganizationName(QString::fromLatin1(bl::kOrgName));
    QGuiApplication::setDesktopFileName(QStringLiteral("brokenliquid")); // Linux: its menu entry (scripts/linux/install.sh)
    QApplication::setApplicationVersion(QString::fromLatin1(bl::kVersion));

    QCommandLineParser cli;
    cli.setApplicationDescription(QStringLiteral("BrokenLiquid - free, local, parametric 3D CAD"));
    cli.addHelpOption();
    cli.addVersionOption();
    const QCommandLineOption noSplash(QStringLiteral("nosplash"), QStringLiteral("Start without the splash screen."));
    const QCommandLineOption smoke(QStringLiteral("smoke-test"),
                                   QStringLiteral("Open, render, save a window screenshot to <png> and exit."),
                                   QStringLiteral("png"));
    const QCommandLineOption newInstance(QStringLiteral("new-instance"),
                                         QStringLiteral("Do not hand files to an already running window."));
    const QCommandLineOption splashShot(QStringLiteral("splash-shot"),
                                        QStringLiteral("Show only the splash screen, save it to <png> and exit."),
                                        QStringLiteral("png"));
    const QCommandLineOption smokeDemo(QStringLiteral("smoke-demo"),
                                       QStringLiteral("With --smoke-test: run a demo (measure, section, options) "
                                                      "before the screenshot."),
                                       QStringLiteral("name"));
    const QCommandLineOption bench(QStringLiteral("bench"),
                                   QStringLiteral("Measure startup, memory, frame rate and preview times, write them "
                                                  "to <json> and exit (scripts/bench.ps1)."),
                                   QStringLiteral("json"));
    const QCommandLineOption monkey(QStringLiteral("monkey"),
                                    QStringLiteral("Run random commands, clicks and keys on the files given, then "
                                                   "exit (scripts/monkey.ps1). <seed> picks the run, <seed>:<steps> "
                                                   "also its length (600 steps)."),
                                    QStringLiteral("seed"));
    cli.addOptions({noSplash, smoke, smokeDemo, newInstance, splashShot, bench, monkey});
    cli.addPositionalArgument(QStringLiteral("files"), QStringLiteral("Parts, assemblies, drawings or STEP files to open."), QStringLiteral("[files...]"));
    cli.process(app);

    QStringList files;
    for (const QString& f : cli.positionalArguments()) {
        files << QFileInfo(f).absoluteFilePath();
    }
#ifdef Q_OS_MACOS
    // Finder starts programs in "/", where nobody can save. File dialogs open in the current folder until
    // the settings know a better one.
    if (QDir::current().isRoot()) {
        QDir::setCurrent(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation));
    }
#endif
    const bool benchmark = cli.isSet(bench);
    const bool smokeTest = cli.isSet(smoke) || benchmark || cli.isSet(monkey); // neither hands off, autosaves nor recovers

    // Splash preview (design checks and docs): render it mid-startup, save, exit.
    if (cli.isSet(splashShot)) {
        auto* shot = new bl::app::SplashScreen();
        shot->showAnimated();
        shot->setStatus(QStringLiteral("Loading geometry kernel…"), 0.45);
        const QString png = cli.value(splashShot);
        QTimer::singleShot(1200, shot, [shot, png] {
            const bool ok = shot->grab().save(png);
            QCoreApplication::exit(ok ? 0 : 2);
        });
        return app.exec();
    }

    // 1. Single instance: hand files to a running window and exit.
    bl::app::SingleInstance instance;
    if (!smokeTest) {
        const bool first = bl::process::markRunning();
        // Several files opened at once in Explorer start several of us: the others wait for the first.
        if (!cli.isSet(newInstance) && instance.forwardToRunningInstance(files, first ? 0 : 8000)) {
            return 0;
        }
    }

    // 2. Splash as early as possible.
    QElapsedTimer startup;
    startup.start();
    const double begun = bl::process::secondsSinceStart();
    QPointer<bl::app::SplashScreen> splash;
    auto splashSeconds = std::make_shared<double>(0.0);
    if (benchmark || (!cli.isSet(noSplash) && !smokeTest && settings.get<bool>("app.showSplash", true))) {
        splash = new bl::app::SplashScreen();
        QObject::connect(splash, &bl::app::SplashScreen::firstPainted, splash,
                         [splashSeconds] { *splashSeconds = bl::process::secondsSinceStart(); });
        splash->showAnimated();
        splash->setStatus(QStringLiteral("Starting…"), 0.05);
    }
    auto status = [&](const QString& text, double progress) {
        if (splash) {
            splash->setStatus(text, progress);
        }
    };

    // 3. Settings, logging, crash handler.
    status(QStringLiteral("Loading settings…"), 0.15);
    const std::vector<std::filesystem::path> crashes =
        smokeTest ? std::vector<std::filesystem::path>() : bl::crash::newReports(bl::paths::crashDumpDir(), bl::paths::logDir() / "bl.log");
    bl::log::init(bl::paths::logDir());
    bl::crash::install(bl::paths::crashDumpDir());

    // 4. Geometry kernel.
    status(QStringLiteral("Loading geometry kernel…"), 0.35);
    Message::DefaultMessenger()->RemovePrinters(STANDARD_TYPE(Message_Printer));
    Message::DefaultMessenger()->AddPrinter(new SpdlogPrinter());
    spdlog::info("Open CASCADE {} · Qt {}", OCC_VERSION_COMPLETE, qVersion());

    // 5. User interface.
    status(QStringLiteral("Building workspace…"), 0.6);
    app.setWindowIcon(QIcon(QStringLiteral(":/icons/app.svg")));
    auto* window = new bl::ui::MainWindow();
    window->setAttribute(Qt::WA_DeleteOnClose);
    app.window = window;

    QObject::connect(&instance, &bl::app::SingleInstance::filesReceived, window, [window](const QStringList& received) {
        window->showNormal();
        window->raise();
        window->activateWindow();
        window->openFiles(received);
    });

    status(QStringLiteral("Starting 3D view…"), 0.85);
    if (benchmark) {
        window->runBenchmark(cli.value(bench), *splashSeconds);
    } else if (cli.isSet(monkey)) {
        const QStringList run = cli.value(monkey).split(QLatin1Char(':'));
        window->runMonkey(run.value(0).toUInt(), run.size() > 1 ? std::max(1, run[1].toInt()) : 600);
    } else if (smokeTest) {
        window->runSmokeTest(cli.value(smoke), cli.value(smokeDemo));
    }

    // 6. Show the window; keep the splash up at least ~700 ms so it never just flashes.
    const qint64 minimumMs = 700;
    const qint64 wait = splash ? std::max<qint64>(0, minimumMs - startup.elapsed()) : 0;
    QTimer::singleShot(wait, window, [window, splash, files, status, smokeTest, crashes, loaded, begun, splashSeconds, &instance, &app] {
        status(QStringLiteral("Ready"), 1.0);
        window->show();
        if (splash) {
            splash->finish();
        }
        if (!smokeTest) {
            instance.listen();
            window->startAutosave(); // may first offer to recover documents from a crash
            window->loadPlugins();
            window->offerCrashReports(crashes);
            window->checkForUpdatesDaily();
        }
        window->openFiles(files + std::exchange(app.waiting, {}));
        app.ready = true;
        spdlog::info("main window shown {:.2f} s after the start (libraries {:.2f} s, Qt {:.2f} s, splash screen {:.2f} s)",
                     bl::process::secondsSinceStart(), loaded, begun, *splashSeconds);
    });

    const int rc = app.exec();
    settings.save();
    bl::log::shutdown();
    return rc;
}
