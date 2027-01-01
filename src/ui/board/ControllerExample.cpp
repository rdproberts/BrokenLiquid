#include "core/Settings.h"
#include "doc/Document.h"
#include "python/Interpreter.h"
#include "ui/MainWindow.h"
#include "ui/TutorialPanel.h"

#include <QApplication>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressDialog>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <algorithm>
#include <spdlog/spdlog.h>

namespace bl::ui {
namespace {
// Only the smoke demo drives these dialogs. The tutorial leaves all the choices
// to the reader. Each run has its own folder, including the external files.
class ControllerDialogs {
public:
    void start(const QDir& dir, const QString& format) {
        auto& settings = Settings::global();
        for (const auto* key : {"ui.previewBoards", "boards.heights", "boards.models"})
            saved[key] = settings.get<nlohmann::json>(key, nullptr);
        settings.set("ui.previewBoards", true);
        const QDir files(dir.filePath(format));
        paths = {files.filePath("Controller." + format), files.filePath("Card.blpart"),
                 files.filePath("Revised.dxf")};
        native = !QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        QObject::connect(&tick, &QTimer::timeout, [&] { answer(); });
        tick.start(50);
    }
    ~ControllerDialogs() {
        if (!tick.isActive())
            return;
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, !native);
        auto& settings = Settings::global();
        for (const auto& [key, value] : saved) {
            if (value.is_null())
                settings.remove(key);
            else
                settings.set(key, value);
        }
    }
    int count = 0;

private:
    void answer() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dialog || qobject_cast<QProgressDialog*>(dialog))
            return;
        if (auto* message = qobject_cast<QMessageBox*>(dialog)) {
            spdlog::error("Controller example: {}", message->text().toStdString());
            failed = true;
        }
        if (failed || ++count > 7) {
            dialog->reject();
            return;
        }
        if (auto* file = qobject_cast<QFileDialog*>(dialog)) {
            if (paths.isEmpty()) {
                file->reject();
                return;
            }
            const QFileInfo path(paths.takeFirst());
            file->setDirectory(path.absolutePath());
            file->selectFile(path.fileName());
            if (auto* name = file->findChild<QLineEdit*>("fileNameEdit"))
                name->setText(path.fileName());
        }
        if (auto* table = dialog->findChild<QTableWidget*>()) {
            for (int i = 0; i < table->rowCount(); ++i) {
                const auto id = table->item(i, 0)->text();
                auto* height = qobject_cast<QDoubleSpinBox*>(table->cellWidget(i, 1));
                if (height)
                    height->setValue(id == "TrialJ1" ? 11 : id == "TrialJ2" ? 10 : id == "TrialR1" ? 1 : 2);
            }
        }
        dialog->accept();
    }
    QTimer tick;
    QStringList paths;
    std::map<std::string, nlohmann::json> saved;
    bool native = false, failed = false;
};
} // namespace

void MainWindow::controllerExample(const QString& format) {
    const bool lesson = format.isEmpty();
    const auto title = tr("A circuit board in its housing");
    QFile script(":/acceptance/controller.py");
    const auto root = lesson ? tutorialFolder() : QDir::tempPath();
    QDir().mkpath(root);
    auto folder = std::make_shared<QTemporaryDir>(QDir(root).filePath("Controller-XXXXXX"));
    if (!script.open(QIODevice::ReadOnly) || !folder->isValid()) {
        showStatus(tr("Cannot start the example. Check that you can write to %1.").arg(root));
        return;
    }
    const auto code =
        QStringLiteral("FOLDER = '.'\n") +
        (lesson ? QStringLiteral("LESSON = True\n") : QStringLiteral("WINDOW = '%1'\n").arg(format)) +
        QString::fromUtf8(script.readAll());
    QString output;
    int status = -1;
    {
        ControllerDialogs dialogs;
        if (!lesson) {
            dialogs.start(QDir(folder->path()), format);
            updateBoardImport();
        }
        runPython(title, folder->path(), [&] {
            auto& interpreter = python::Interpreter::instance();
            interpreter.setOutput([&](const QString& line, bool) { output += line; });
            status = interpreter.runText(code, script.fileName());
            interpreter.setOutput([this](const QString& line, bool error) { writeConsole(line, error); });
        });
        if (!lesson) {
            spdlog::info("demo controller-{}: exit {}, {} dialogs, {}", format.toStdString(), status,
                         dialogs.count, output.simplified().toStdString());
            connect(this, &QObject::destroyed, [folder] {});
            return;
        }
    }
    folder->setAutoRemove(false);
    if (status != 0) {
        QMessageBox::warning(this, title, tr("Cannot prepare the housing. %1").arg(output));
        return;
    }
    const auto made = [this](doc::FeatureType type) {
        const auto* d = activeDocument();
        return d && std::ranges::any_of(d->model().features, [type](const auto& f) {
                   return f.type == type && f.boardFit && f.state == doc::FeatureState::Ok;
               });
    };
    Tutorial t;
    t.id = "learn.controller";
    t.title = title;
    t.steps = {
        {tr("A controller and its case"),
         tr("This **Preview** example uses trial dimensions. Check a physical sample before printing. "
            "The **Controller** assembly already holds a board and an open-front housing. "
            "The parts, assembly and both board revisions are in\n\n`%1`\n\n"
            "For your own design, start with [Insert Board](command:board.insert) in an assembly. "
            "Choose a new part file. Check the thickness, orientation and estimated heights. "
            "The board is one component. Its part remembers the source file.")
             .arg(QDir::toNativeSeparators(folder->filePath("board_pcb"))),
         {}},
        {tr("Give the connectors room"),
         tr("In **Housing**, select the outside upper face. Choose [Connector "
            "Openings](command:board.openings). "
            "Tick **J1** and **J2**, enter **0.5 mm** clearance and accept. The trial connectors should pass "
            "through both openings."),
         [made] { return made(doc::FeatureType::Openings); }},
        {tr("Support the board"),
         tr("Click empty space to clear the selection. Use [Bosses on Board Holes](command:board.bosses) "
            "with **H1** and **H2**. Inspect the two posts through the open side. Save the housing."),
         [made] { return made(doc::FeatureType::Plastic); }},
        {tr("Check the fit"),
         tr("Switch to **Controller**. Open [Interference Detection](command:assembly.interference). "
            "Use **0.2 mm** clearance. The board rests on its supports. Check for overlap, then close the "
            "panel."),
         [this] { return !m_command && m_tutorialCommands.contains("assembly.interference"); }},
        {tr("Review a revision"),
         tr("In the example folder copy **RevisionB.board_pcb** over **Controller.board_pcb**. "
            "Select the board in the assembly and [Reload Board](command:board.reload). "
            "The outline grows by 2 mm, J1 moves 4 mm, H3 appears and R1 goes. Apply. "
            "Save the board part, then check the moved opening in the housing. Undo a reload in the board "
            "part."),
         {}},
        {tr("Measure the result"),
         tr("In **Card**, use [Export Board Outline](command:board.outline) with the board as source. "
            "Read the DXF into a fresh sketch. Check **62 × 40 mm** and three **3 mm** holes. "
            "Save the updated housing and assembly."),
         [this] { return m_tutorialCommands.contains("board.outline"); }},
    };
    startTutorial(std::move(t));
    if (m_testing)
        spdlog::info("demo controller-lesson: housing and both revisions ready");
}
} // namespace bl::ui
