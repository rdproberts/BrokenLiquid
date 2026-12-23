// The main window's assembly documents (PLAN.md 6.8): new, open, save, inserting components and the
// edits the Assembly Tree asks for. Mate and move commands live in their own files.

#include "ui/MainWindow.h"

#include "assembly/AssemblyDocument.h"
#include "assembly/AssemblyExchange.h"
#include "assembly/AssemblyFile.h"
#include "assembly/Bom.h"
#include "assembly/Mass.h"
#include "assembly/MateGeometry.h"
#include "assembly/StandardParts.h"
#include "assembly/SubAssembly.h"
#include "bench/BenchAssemblies.h"
#include "core/Settings.h"
#include "doc/Autosave.h"
#include "doc/Document.h"
#include "doc/PartFile.h"
#include "drawing/DrawingDocument.h"
#include "kernel/StepAssembly.h"
#include "kernel/Import.h"
#include "ui/AssemblyTreePanel.h"
#include "ui/BomDialog.h"
#include "ui/DocumentView.h"
#include "ui/ExplodeCommand.h"
#include "ui/InterferenceCommand.h"
#include "ui/MotionCommand.h"
#include "ui/ComponentPatternCommand.h"
#include "ui/MateCommand.h"
#include "ui/MeasureCommand.h"
#include "ui/MoveComponentCommand.h"
#include "ui/StandardPartCommand.h"

#include <BRepAdaptor_Surface.hxx>
#include <Bnd_Box.hxx>

#include <spdlog/spdlog.h>

#include <QApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPushButton>
#include <QStatusBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>

#include <algorithm>
#include <map>
#include <numbers>

namespace bl::ui {
namespace {

QString startFolder(const assembly::AssemblyDocument* a) {
    if (a && !a->filePath().isEmpty()) {
        return QFileInfo(a->filePath()).absolutePath();
    }
    return QString::fromStdString(Settings::global().get<std::string>("files.lastDir", ""));
}

} // namespace

assembly::AssemblyDocument* MainWindow::newAssembly() {
    assembly::AssemblyModel model;
    model.units = newDocumentUnits();
    auto document = std::make_unique<assembly::AssemblyDocument>(tr("Assembly%1").arg(++m_assemblyCounter),
                                                                 std::move(model), *m_partCache);
    DocumentView* view = addDocument(std::move(document));
    showStatus(tr("New assembly. Insert Component adds parts to it; the first one is fixed in place."), 8000);
    return view->assembly();
}

void MainWindow::openAssembly(const QString& path) {
    const QString absolute = QFileInfo(path).absoluteFilePath();
    if (DocumentView* view = viewOfFile(absolute)) {
        m_documents->setCurrentWidget(view); // already open
        checkFilesOnDisk(view);
        return;
    }
    QApplication::setOverrideCursor(Qt::BusyCursor);
    assembly::LoadedAssembly loaded = assembly::loadAssembly(absolute);
    if (!loaded.ok) {
        QApplication::restoreOverrideCursor();
        QMessageBox::warning(this, tr("Open"), loaded.error);
        return;
    }
    closePristine();
    auto document = std::make_unique<assembly::AssemblyDocument>(QFileInfo(path).completeBaseName(),
                                                                 std::move(loaded.model), *m_partCache, absolute);
    assembly::AssemblyDocument* a = document.get();
    addDocument(std::move(document));
    QApplication::restoreOverrideCursor();
    addRecentFile(absolute);
    rememberFolder(path);

    // Part files that are not there: offer to point at them (each file once, for all its components).
    std::map<QString, QString> missing; // file -> component name, for the dialog title
    for (const assembly::Component& c : a->model().components) {
        if (c.state == assembly::ComponentState::Missing) {
            missing.try_emplace(c.file, c.name);
        }
    }
    if (!missing.empty() &&
        QMessageBox::question(this, tr("Open"),
                              tr("%n part file(s) of %1 could not be found. Locate them now?", nullptr,
                                 static_cast<int>(missing.size()))
                                  .arg(QFileInfo(path).fileName())) == QMessageBox::Yes) {
        std::map<QString, QString> found;
        for (const auto& [file, name] : missing) {
            const QString chosen = QFileDialog::getOpenFileName(
                this, tr("Locate %1").arg(QFileInfo(file).fileName()), QFileInfo(absolute).absolutePath(),
                assembly::isAssemblyFile(file) ? tr("BrokenLiquid assemblies (*.blasm)") : tr("BrokenLiquid parts (*.blpart)"));
            if (!chosen.isEmpty()) {
                found.emplace(file, QFileInfo(chosen).absoluteFilePath());
            }
        }
        if (!found.empty()) {
            a->transact(tr("Locate Part Files"), [&found](assembly::AssemblyModel& m) {
                for (assembly::Component& c : m.components) {
                    if (const auto it = found.find(c.file); it != found.end()) {
                        c.file = it->second;
                        c.fileId = {}; // taken from the file found
                        c.instead.clear();
                    }
                }
                return true;
            });
        }
    }
    int broken = 0;
    for (const assembly::Mate& m : a->model().mates) {
        broken += m.state == assembly::MateState::Broken || m.state == assembly::MateState::Conflicting ? 1 : 0;
    }
    showStatus(broken ? tr("Opened %1: %n mate(s) cannot hold (red in the tree).", nullptr, broken)
                            .arg(QFileInfo(path).fileName())
                      : tr("Opened %1.").arg(QFileInfo(path).fileName()),
               6000);
}

bool MainWindow::saveAssembly(DocumentView* view, bool saveAs) {
    assembly::AssemblyDocument* a = view->assembly();
    QString path = a->filePath();
    if (saveAs || !assembly::isAssemblyFile(path)) {
        const QString dir = startFolder(a);
        const QString suggestion = QDir(dir).filePath(a->title() + QStringLiteral(".blasm"));
        path = QFileDialog::getSaveFileName(this, tr("Save As"), suggestion, tr("BrokenLiquid assemblies (*.blasm)"));
        if (path.isEmpty()) {
            return false;
        }
        if (!assembly::isAssemblyFile(path)) {
            path += QStringLiteral(".blasm");
        }
    }
    if (a->usesFile(path)) {
        QMessageBox::warning(this, tr("Save"), tr("%1 is used in this assembly: save it under another name.").arg(QFileInfo(path).fileName()));
        return false;
    }
    if (!mayWrite(view, path)) {
        return false;
    }
    QString error;
    doc::SavingAs as(*a, path);
    if (!assembly::saveAssembly(a->committed(), path, &error, assembly::thumbnailOf(a->committed()))) {
        QMessageBox::warning(this, tr("Save"), error);
        return false;
    }
    as.saved();
    a->setFilePath(QFileInfo(path).absoluteFilePath());
    a->setTitle(QFileInfo(path).completeBaseName());
    a->markSaved();
    if (m_autosave) {
        m_autosave->remove(a->id());
    }
    addRecentFile(path);
    rememberFolder(path);
    QStringList open; // parts of it with changes that no file holds yet
    for (const DocumentView* other : views()) {
        if (other != view && hasUnsavedWork(other) && !other->base()->filePath().isEmpty() && a->usesFile(other->base()->filePath())) {
            open << QFileInfo(other->base()->filePath()).fileName();
        }
    }
    if (open.isEmpty()) {
        showStatus(tr("Saved %1. Its parts are in their own files.").arg(QDir::toNativeSeparators(path)));
    } else {
        showStatus(tr("Saved %1, but not the changes to %2: save that too.")
                       .arg(QDir::toNativeSeparators(path), open.join(QStringLiteral(", "))), 15000);
    }
    updateTabText(view);
    reloadAssembliesUsing(path); // where it is a sub-assembly
    return true;
}

void MainWindow::insertComponent(const QString& chosen) {
    assembly::AssemblyDocument* a = activeAssembly();
    if (!a) {
        return;
    }
    finishCommand(false);
    QString path = chosen;
    if (path.isEmpty()) {
        path = QFileDialog::getOpenFileName(this, tr("Insert Component"), startFolder(a),
                                            tr("Parts and assemblies (*.blpart *.blasm);;BrokenLiquid parts (*.blpart);;"
                                               "BrokenLiquid assemblies (*.blasm)"));
        if (path.isEmpty()) {
            return;
        }
    }
    path = QFileInfo(path).absoluteFilePath();
    QApplication::setOverrideCursor(Qt::BusyCursor);
    const assembly::PartCache::Opening own(*m_partCache, a->filePath()); // an assembly does not go into itself
    const assembly::PartCache::Entry& entry = m_partCache->get(path);
    QApplication::restoreOverrideCursor();
    if (!entry.part) {
        QMessageBox::warning(this, tr("Insert Component"), entry.error);
        return;
    }
    if (entry.assembly && assembly::usesFile(*entry.assembly, a->filePath())) {
        QMessageBox::warning(this, tr("Insert Component"), tr("%1 uses this assembly: it cannot go into it.").arg(QFileInfo(path).fileName()));
        m_partCache->forget(path); // read while this one was closed to it
        return;
    }
    // A part or assembly open in a tab with unsaved changes: the component shows the file as saved.
    if (const DocumentView* view = viewOfFile(path); view && view->base()->isModified()) {
        showStatus(tr("%1 has unsaved changes: the assembly shows it as last saved.").arg(QFileInfo(path).fileName()), 8000);
    }

    const bool first = a->model().components.empty();
    assembly::Placement placement;
    if (!first) {
        // Beside what is there already, so it can be seen and picked; mates then put it in place.
        Bnd_Box box;
        if (m_activeView->bounds(box)) {
            double x0 = 0, y0 = 0, z0 = 0, x1 = 0, y1 = 0, z1 = 0;
            box.Get(x0, y0, z0, x1, y1, z1);
            const assembly::Extent e = assembly::extentOf(*entry.part);
            const double gap = 0.25 * std::max(e.size, 10.0);
            placement.position = gp_XYZ(x1 + gap + e.size - e.middle.x(), 0.5 * (y0 + y1) - e.middle.y(),
                                        0.5 * (z0 + z1) - e.middle.z());
        }
    }
    QUuid id;
    const QUuid fileId = entry.part->fileId;
    a->transact(tr("Insert Component"), [&](assembly::AssemblyModel& m) {
        assembly::Component c;
        c.file = path;
        c.fileId = fileId;
        c.name = assembly::componentName(m, path);
        c.fixed = first;
        c.placement = placement;
        id = c.id;
        m.components.push_back(std::move(c));
        return true;
    });
    m_activeView->selectBodies({id});
    m_assemblyTree->setSelectedComponents({id});
    const assembly::Component* c = a->model().component(id);
    if (c && c->part) {
        // Out of sight, it would look as if nothing had happened.
        const assembly::Extent e = assembly::extentOf(*c->part);
        const gp_Pnt middle = gp_Pnt(e.middle.x(), e.middle.y(), e.middle.z()).Transformed(c->shown());
        render::OcctViewer* viewer = m_activeView->viewer();
        if (viewer->isGlReady() && !viewer->rect().contains(viewer->toWidget(middle).toPoint())) {
            viewer->fitAll();
        }
    }
    showStatus(first ? tr("%1 is fixed where it is: the other components are mated to it.").arg(c ? c->name : QString())
                     : tr("Inserted %1. Mate it to put it in place.").arg(c ? c->name : QString()),
               8000);
}

void MainWindow::startMate(const QUuid& editing) {
    if (activeAssembly()) {
        startCommand(std::make_unique<MateCommand>(*this, editing));
    }
}

void MainWindow::startComponentPattern(int kind, const QUuid& editing) {
    if (activeAssembly()) {
        startCommand(std::make_unique<ComponentPatternCommand>(*this, static_cast<assembly::ComponentPattern::Kind>(kind), editing));
    }
}

void MainWindow::startExplode(const QUuid& editing) {
    if (activeAssembly()) {
        startCommand(std::make_unique<ExplodeCommand>(*this, editing));
    }
}

void MainWindow::setExploded(const QUuid& view) {
    assembly::AssemblyDocument* a = activeAssembly();
    if (!a || a->model().exploded == view) {
        return;
    }
    finishCommand(false);
    a->transact(view.isNull() ? tr("Collapse") : tr("Explode"), [&view](assembly::AssemblyModel& m) {
        m.exploded = m.explodedView(view) ? view : QUuid();
        return true;
    });
    if (m_activeView && m_activeView->viewer()) {
        m_activeView->viewer()->fitAll(); // it takes another size now; Previous View goes back
    }
}

void MainWindow::toggleExploded() {
    const assembly::AssemblyDocument* a = activeAssembly();
    if (!a) {
        return;
    }
    const assembly::AssemblyModel& m = a->model();
    if (!m.exploded.isNull()) {
        setExploded({});
    } else if (!m.explodedViews.empty()) {
        setExploded(m.explodedViews.back().id);
    } else {
        startExplode();
    }
}

void MainWindow::startStandardPart() {
    if (activeAssembly()) {
        startCommand(std::make_unique<StandardPartCommand>(*this));
    }
}

void MainWindow::startMoveComponent(bool rotate) {
    if (activeAssembly()) {
        startCommand(std::make_unique<MoveComponentCommand>(*this, rotate));
    }
}

void MainWindow::startMotion() {
    if (activeAssembly()) {
        startCommand(std::make_unique<MotionCommand>(*this));
    }
}

void MainWindow::startInterference() {
    if (activeAssembly()) {
        startCommand(std::make_unique<InterferenceCommand>(*this));
    }
}

void MainWindow::showBom() {
    const assembly::AssemblyDocument* a = activeAssembly();
    if (!a) {
        return;
    }
    BomDialog dialog(a->title(), a->model(), startFolder(a), this);
    dialog.exec();
}

void MainWindow::showAssemblyMass() {
    const assembly::AssemblyDocument* a = activeAssembly();
    if (!a) {
        return;
    }
    const assembly::MassSummary m = assembly::massOf(a->model());
    if (m.components == 0) {
        QMessageBox::information(this, tr("Mass Properties"), tr("There are no components to evaluate."));
        return;
    }
    const Units u = a->model().units;
    const auto text = [](const std::string& s) { return QString::fromStdString(s); };
    const auto row = [](const QString& label, const QString& value) {
        return QStringLiteral("<tr><td>%1</td><td align='right'><b>%2</b></td></tr>").arg(label, value);
    };
    QString html = QStringLiteral("<table cellspacing='6'>");
    html += row(tr("Components"), m.hidden > 0 ? tr("%1, %2 of them hidden").arg(m.components).arg(m.hidden) : QString::number(m.components));
    if (m.mass > 0.0) {
        html += row(tr("Mass"), text(units::formatMass(m.mass, u)));
    }
    html += row(tr("Volume"), text(units::formatVolume(m.volume, u)));
    html += row(tr("Surface area"), text(units::formatArea(m.area, u)));
    if (m.volume > 0.0) {
        // Without every material the centre of mass is not known: the volume's stands in for it.
        const gp_Pnt at = m.weighed() ? m.centreOfMass : m.centreOfVolume;
        html += row(m.weighed() ? tr("Centre of mass") : tr("Centre of volume"),
                    QStringLiteral("%1, %2, %3").arg(text(units::formatLength(at.X(), u, false)),
                                                     text(units::formatLength(at.Y(), u, false)),
                                                     text(units::formatLength(at.Z(), u))));
    }
    html += QStringLiteral("</table>");
    if (!m.weightless.isEmpty()) {
        const int more = static_cast<int>(m.weightless.size()) - 5;
        const QString names =
            m.weightless.mid(0, 5).join(QStringLiteral(", ")) + (more > 0 ? tr(" and %n more", nullptr, more) : QString());
        html += tr("<p>%n component(s) have no material and weigh nothing here: %1.</p>", nullptr,
                   static_cast<int>(m.weightless.size()))
                    .arg(names.toHtmlEscaped());
    }
    QMessageBox box(this);
    box.setWindowTitle(tr("Mass Properties — %1").arg(a->title()));
    box.setTextFormat(Qt::RichText);
    box.setText(html);
    box.setTextInteractionFlags(Qt::TextSelectableByMouse);
    box.exec();
}

bool MainWindow::offerStepAssembly(const kernel::ImportResult& result, const QString& path) {
    const kernel::StepAssembly step = kernel::assemblyOf(result);
    if (!step.structured || step.instances.size() < 2 || !m_smokeOut.isEmpty()) {
        return false;
    }
    // A new folder beside the STEP file, so nothing there is mixed up or overwritten.
    const QFileInfo file(path);
    const QString folder = assembly::importFolderFor(path);
    QMessageBox ask(QMessageBox::Question, tr("Open"),
                    tr("%1 is an assembly of %2 components (%3 different parts).")
                        .arg(file.fileName())
                        .arg(step.instances.size())
                        .arg(step.parts.size()),
                    QMessageBox::Cancel, this);
    ask.setInformativeText(tr("As an assembly, its parts are saved as part files in the new folder %1.")
                               .arg(QDir::toNativeSeparators(folder)));
    QPushButton* asAssembly = ask.addButton(tr("Open as Assembly"), QMessageBox::AcceptRole);
    QPushButton* asPart = ask.addButton(tr("Open as One Part"), QMessageBox::AcceptRole);
    ask.setDefaultButton(asAssembly);
    ask.exec();
    if (ask.clickedButton() == asPart) {
        return false;
    }
    if (ask.clickedButton() == asAssembly) {
        QString error;
        if (openStepAssembly(step, path, folder, &error)) {
            emit importFinished(true);
            return true;
        }
        QMessageBox::warning(this, tr("Open"), error);
    }
    statusBar()->clearMessage();
    emit importFinished(false);
    return true;
}

bool MainWindow::openStepAssembly(const kernel::StepAssembly& step, const QString& path, const QString& folder,
                                  QString* error) {
    QApplication::setOverrideCursor(Qt::BusyCursor);
    const assembly::ImportedAssembly made = assembly::importStepAssembly(step, path, folder, newDocumentUnits());
    *error = made.error;
    const QString target = QDir(folder).filePath(QFileInfo(path).completeBaseName() + QStringLiteral(".blasm"));
    const bool saved = made.ok && assembly::saveAssembly(made.model, target, error);
    QApplication::restoreOverrideCursor();
    if (saved) {
        openAssembly(target);
    }
    return saved;
}

void MainWindow::openComponentPart(const QUuid& component) {
    const assembly::AssemblyDocument* a = activeAssembly();
    const assembly::Component* c = a ? a->model().component(component) : nullptr;
    if (!c) {
        return;
    }
    if (c->state != assembly::ComponentState::Ok) {
        showStatus(c->message, 8000);
        return;
    }
    if (assembly::isAssemblyFile(c->file)) {
        openAssembly(c->file);
    } else {
        openPart(c->file);
    }
}

void MainWindow::editComponents(const QString& label, const QList<QUuid>& ids,
                                const std::function<void(assembly::Component&)>& change) {
    assembly::AssemblyDocument* a = activeAssembly();
    if (!a || ids.isEmpty()) {
        return;
    }
    finishCommand(false);
    a->transact(label, [&](assembly::AssemblyModel& m) {
        for (assembly::Component& c : m.components) {
            if (ids.contains(c.id) && !c.isCopy()) { // copies are made again from what they copy
                change(c);
            }
        }
        return true;
    });
}

void MainWindow::showComponents(const QString& label, const std::map<QUuid, bool>& hidden) {
    assembly::AssemblyDocument* a = activeAssembly();
    if (!a || hidden.empty()) {
        return;
    }
    finishCommand(false);
    a->transact(label, [&hidden](assembly::AssemblyModel& m) {
        assembly::setHidden(m, hidden);
        return true;
    });
}

void MainWindow::deleteComponents(const QList<QUuid>& ids) {
    assembly::AssemblyDocument* a = activeAssembly();
    if (!a || ids.isEmpty()) {
        return;
    }
    finishCommand(false);
    int mates = 0;
    a->transact(tr("Delete Components"), [&](assembly::AssemblyModel& m) {
        mates = assembly::deleteComponents(m, {ids.begin(), ids.end()});
        return true;
    });
    showStatus(mates ? tr("Deleted %n component(s) and the %1 mate(s) that held them.", nullptr, static_cast<int>(ids.size()))
                           .arg(mates)
                     : tr("Deleted %n component(s).", nullptr, static_cast<int>(ids.size())));
}

void MainWindow::editMates(const QString& label, const QList<QUuid>& ids, const std::function<void(assembly::Mate&)>& change) {
    assembly::AssemblyDocument* a = activeAssembly();
    if (!a || ids.isEmpty()) {
        return;
    }
    finishCommand(false);
    a->transact(label, [&](assembly::AssemblyModel& m) {
        for (assembly::Mate& mate : m.mates) {
            if (ids.contains(mate.id)) {
                change(mate);
            }
        }
        return true;
    });
}

void MainWindow::editPattern(const QString& label, const QUuid& id, const std::function<void(assembly::ComponentPattern&)>& change) {
    assembly::AssemblyDocument* a = activeAssembly();
    if (!a) {
        return;
    }
    finishCommand(false);
    a->transact(label, [&](assembly::AssemblyModel& m) {
        if (assembly::ComponentPattern* p = m.pattern(id)) {
            change(*p);
        }
        return true;
    });
}

void MainWindow::deleteMates(const QList<QUuid>& ids) {
    assembly::AssemblyDocument* a = activeAssembly();
    if (!a || ids.isEmpty()) {
        return;
    }
    finishCommand(false);
    a->transact(tr("Delete Mates"), [&ids](assembly::AssemblyModel& m) {
        assembly::deleteMates(m, {ids.begin(), ids.end()});
        return true;
    });
}

void MainWindow::reloadAssembliesUsing(const QString& partPath) {
    for (DocumentView* view : views()) {
        if (assembly::AssemblyDocument* a = view->assembly(); a && a->usesFile(partPath)) {
            a->reloadParts();
        }
        if (drawing::DrawingDocument* s = view->drawing(); s && s->usesFile(partPath)) {
            s->reloadModels();
        }
    }
}

void MainWindow::showAssemblyIssues() {
    const assembly::AssemblyDocument* a = activeAssembly();
    if (!a) {
        return;
    }
    QStringList lines;
    for (const assembly::Component& c : a->model().components) {
        if (c.state != assembly::ComponentState::Ok) {
            lines << QStringLiteral("<p><b>%1</b>: %2</p>").arg(c.name.toHtmlEscaped(), c.message.toHtmlEscaped());
        }
    }
    for (const assembly::Mate& m : a->model().mates) {
        if (m.state == assembly::MateState::Ok && !m.warning) {
            continue;
        }
        if (m.state == assembly::MateState::Suppressed) {
            continue;
        }
        lines << QStringLiteral("<p><b>%1</b> (%2): %3</p>")
                     .arg(m.name.toHtmlEscaped(), QString::fromLatin1(assembly::mateStateName(m.state)),
                          m.message.toHtmlEscaped());
    }
    QMessageBox box(QMessageBox::Information, tr("Assembly Issues"),
                    lines.isEmpty() ? tr("Every component is found and every mate holds.") : lines.join(QString()),
                    QMessageBox::Ok, this);
    box.setTextFormat(Qt::RichText);
    box.exec();
}

void MainWindow::openDemoAssembly(bool motion) {
    static const QTemporaryDir folder; // removed when the app closes
    const auto vice = motion ? bench::drivenCam(folder.path()) : bench::viceAssembly(folder.path());
    const QString path = folder.filePath(motion ? QStringLiteral("cam.blasm") : QStringLiteral("bench vice.blasm"));
    if (!vice.problems.empty() || !assembly::saveAssembly(vice.model, path)) {
        spdlog::error("demo assembly: {}", vice.problems.empty() ? "cannot be saved" : vice.problems.front());
        return;
    }
    openAssembly(path);
}

void MainWindow::runAssemblyDemo(const QString& demo) {
    assembly::AssemblyDocument* a = activeAssembly();
    if (!a || a->model().components.size() < 4 || a->model().mates.empty()) {
        return;
    }
    if (demo == QLatin1String("assembly-context")) {
        const auto id = a->model().components.front().id;
        editComponent(id, false);
        if (activeDocument()) {
            spdlog::info("assembly-context: editing {} with {} surrounding components",
                         activeDocument()->title().toStdString(), a->model().components.size() - 1);
        }
    } else if (demo == QLatin1String("assembly-motion")) {
        startMotion();
        if (auto* motion = dynamic_cast<MotionCommand*>(m_command.get())) {
            motion->record();
            motion->showFrame(180);
            const auto& r = a->model().studies.front().result;
            if (r && r->frames.size() == 360 && r->stopped.isEmpty()) {
                spdlog::info("assembly-motion: recorded 360 frames and scrubbed the geared cam to frame 180");
            }
            QTimer::singleShot(100, this, [view = QPointer<DocumentView>(m_activeView)] {
                if (view) { // the player is one row under the model
                    spdlog::info("assembly-motion: model {} px high of {}", view->viewer()->height(), view->height());
                }
            });
        }
    } else if (demo == QLatin1String("assembly-mate")) {
        // The last mate taken out and the component it held moved away: mating the same two faces
        // again, stopped in the panel.
        const assembly::Mate last = a->model().mates.back();
        a->transact(tr("Delete Mates"), [&last](assembly::AssemblyModel& m) {
            m.mates.pop_back();
            for (assembly::Component& c : m.components) {
                if (c.id == last.refs[0].component) {
                    c.placement.position += gp_XYZ(5.0, 30.0, 0.0);
                }
            }
            return true;
        });
        startMate();
        auto* mate = dynamic_cast<MateCommand*>(m_command.get());
        mate->pick(last.refs[0]);
        mate->pick(last.refs[1]);
        const assembly::Mate& shown = a->model().mates.back();
        spdlog::info("demo assembly: {} {} previewed", shown.name.toStdString(), assembly::mateStateName(shown.state));
    } else if (demo == QLatin1String("assembly-interference")) {
        // The sliding jaw's plate pushed into the fixed one.
        a->transact(tr("Move Component"), [](assembly::AssemblyModel& m) {
            m.mates.clear();
            for (assembly::Component& c : m.components) {
                if (c.name.startsWith(QLatin1String("vice-jaw<")) || c.name == QLatin1String("vice-jaw-plate<2>")) {
                    c.placement.position += gp_XYZ(-30.0, 0.0, 0.0);
                }
            }
            return true;
        });
        startInterference();
        const auto* check = dynamic_cast<InterferenceCommand*>(m_command.get());
        spdlog::info("demo assembly: {} interference(s)", check ? check->result().found.size() : 0);
    } else if (demo == QLatin1String("assembly-step")) {
        // Exported to STEP, imported again, and opened as an assembly of its own parts.
        static const QTemporaryDir folder;
        const QString file = folder.filePath(QStringLiteral("vice from step.step"));
        const assembly::AssemblyExport whole = assembly::exportOf(a->model(), false);
        const kernel::ExportResult written =
            kernel::exportAssembly("vice", whole.parts, whole.instances, file.toStdWString(), kernel::ExportFormat::Step);
        const kernel::ImportResult read = kernel::importStep(file.toStdWString());
        const kernel::StepAssembly step = kernel::assemblyOf(read);
        QString error;
        const bool opened =
            openStepAssembly(step, file, folder.filePath(QStringLiteral("vice from step")), &error);
        spdlog::info("demo assembly: STEP written {}, {} instances of {} parts read, opened {} {}", written.ok,
                     step.instances.size(), step.parts.size(), opened, error.toStdString());
    } else if (demo == QLatin1String("assembly-nested")) {
        // A new assembly of two of this one, each a rigid sub-assembly.
        const QString file = a->filePath();
        assembly::AssemblyDocument* outer = newAssembly();
        insertComponent(file);
        insertComponent(file);
        const auto& made = outer->model().components;
        spdlog::info("demo assembly: {} sub-assemblies, {} bodies each, {} parts in all", made.size(),
                     made.empty() || !made[0].part ? 0 : made[0].part->bodies.size(),
                     assembly::exportOf(outer->model(), false).instances.size());
        QTimer::singleShot(0, this, [this] { showBom(); });
    } else if (demo == QLatin1String("assembly-measure")) {
        // From the fixed jaw plate's front to the sliding one's, across two components.
        startCommand(std::make_unique<MeasureCommand>(*this));
        render::OcctViewer* viewer = m_activeView->viewer();
        viewer->timeFrames(2, 0.0);
        const gp_Pnt jaw = gp_Pnt(15, 40, 20).Transformed(a->model().components[1].placement.trsf());
        for (const gp_Pnt& at : {gp_Pnt(12, 55, 20), jaw}) {
            const QPointF p = viewer->toWidget(at);
            for (const QEvent::Type type : {QEvent::MouseMove, QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                const bool move = type == QEvent::MouseMove;
                QMouseEvent event(type, p, viewer->mapToGlobal(p), move ? Qt::NoButton : Qt::LeftButton,
                                  type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
                QApplication::sendEvent(viewer, &event);
                viewer->timeFrames(1, 0.0);
            }
        }
        spdlog::info("demo assembly: {} shape(s) picked to measure", viewer->selection().size());
    } else if (demo == QLatin1String("assembly-bom")) {
        QTimer::singleShot(0, this, [this] { showBom(); });
    } else if (demo == QLatin1String("assembly-pattern") || demo == QLatin1String("assembly-mirror")) {
        // A row of the third component along the assembly's X, previewed in the panel; or the second
        // mirrored about the Right plane and added, in the tree.
        const bool mirror = demo == QLatin1String("assembly-mirror");
        startComponentPattern(static_cast<int>(mirror ? assembly::ComponentPattern::Kind::Mirror : assembly::ComponentPattern::Kind::Linear));
        auto* pattern = dynamic_cast<ComponentPatternCommand*>(m_command.get());
        pattern->pickComponent(a->model().components[mirror ? 1 : 2].id);
        assembly::MateRef right;
        right.kind = assembly::MateRef::Kind::Plane;
        right.plane = 2;
        pattern->pickDirection(right);
        if (!mirror) {
            pattern->setCount(4);
            pattern->setSpacing(120.0);
        } else {
            finishCommand(true);
        }
        const auto& all = a->model().components;
        const auto copies = std::count_if(all.begin(), all.end(), [](const assembly::Component& c) { return c.isCopy(); });
        const QString message = a->model().patterns.empty() ? QString() : a->model().patterns.back().message;
        spdlog::info("demo assembly: {} cop{} {}; {}", copies, copies == 1 ? "y" : "ies", mirror ? "added" : "previewed",
                     message.isEmpty() ? std::string("no message") : message.toStdString());
    } else if (demo == QLatin1String("assembly-explode")) {
        // The handle and screw out to the side, the cap screws out of the fixed jaw, the moving jaw up.
        startExplode();
        auto* explode = dynamic_cast<ExplodeCommand*>(m_command.get());
        const auto& all = a->model().components;
        const auto plane = [](int which) {
            assembly::MateRef ref;
            ref.kind = assembly::MateRef::Kind::Plane;
            ref.plane = which;
            return ref;
        };
        const std::vector<std::tuple<std::vector<int>, int, double>> steps{
            {{2, 3, 4, 5}, 2, -90.0}, {{3, 4, 5}, 1, 40.0}, {{8, 9}, 2, 40.0}, {{1, 7}, 1, 60.0}};
        for (size_t i = 0; i < steps.size(); ++i) {
            if (i > 0) {
                explode->newStep();
            }
            for (const int c : std::get<0>(steps[i])) {
                explode->pickComponent(all[static_cast<size_t>(c)].id);
            }
            explode->pickDirection(plane(std::get<1>(steps[i])));
            explode->setDistance(std::get<2>(steps[i]));
        }
        const int made = explode->steps();
        finishCommand(true);
        const auto& model = a->model();
        spdlog::info("demo assembly: {} steps, {} explode lines, {} of {} mates ok, {}", made, model.explodeLines.size(),
                     std::count_if(model.mates.begin(), model.mates.end(),
                                   [](const assembly::Mate& m) { return m.state == assembly::MateState::Ok; }),
                     model.mates.size(), model.exploded.isNull() ? "collapsed" : "exploded");
    } else if (demo == QLatin1String("assembly-screw")) {
        // The screw mated to the sliding jaw's bore as a screw, M12: turning the handle closes the jaw.
        const auto bore = [](const assembly::Component& c) {
            for (const auto& [face, name] : c.part->bodies.front().named.faces) {
                if (BRepAdaptor_Surface s(face); s.GetType() == GeomAbs_Cylinder && std::abs(s.Cylinder().Radius() - 6.0) < 1e-6) {
                    return assembly::MateRef{.kind = assembly::MateRef::Kind::Face, .component = c.id,
                                             .face = kernel::referenceTo(c.part->bodies.front().named, face)};
                }
            }
            return assembly::MateRef{};
        };
        startMate();
        auto* mate = dynamic_cast<MateCommand*>(m_command.get());
        mate->pick(bore(a->model().components[2]));
        mate->pick(bore(a->model().components[1]));
        mate->setType(assembly::MateType::Screw);
        finishCommand(true);
        const assembly::Mate& made = a->model().mates.back();
        const double before = a->model().components[1].placement.position.X();
        gp_Trsf turn;
        turn.SetRotation(gp_Ax1(gp_Pnt(0, 35, 0), gp::DX()), std::numbers::pi / 6.0);
        for (int i = 0; i < 12; ++i) {
            a->turn(a->model().components[3].id, turn); // the handle, a turn in twelve steps
        }
        a->endDrag(tr("Rotate Component"));
        spdlog::info("demo assembly: {} {} pitch {} mm, the jaw moved {:.3f} mm for a turn of the handle",
                     a->model().mates.back().name.toStdString(), assembly::mateStateName(made.state), made.value,
                     a->model().components[1].placement.position.X() - before);
    } else if (demo == QLatin1String("assembly-standard")) {
        // A socket head screw sized for a free hole of the moving jaw's plate and mated into it.
        startStandardPart();
        auto* standard = dynamic_cast<StandardPartCommand*>(m_command.get());
        const assembly::Component& plate = a->model().components[7];
        for (const auto& [face, name] : plate.part->bodies.front().named.faces) {
            if (BRepAdaptor_Surface s(face); s.GetType() == GeomAbs_Cylinder && std::abs(s.Cylinder().Radius() - 3.0) < 1e-6) {
                standard->pickHole({.kind = assembly::MateRef::Kind::Face, .component = plate.id,
                                    .face = kernel::referenceTo(plate.part->bodies.front().named, face)});
                break;
            }
        }
        const QString name = assembly::standardPartName(standard->part());
        finishCommand(true);
        const assembly::Component& added = a->model().components.back();
        std::string states;
        for (const assembly::Mate& m : a->model().mates) {
            if (m.refs[0].component == added.id) {
                states += m.state == assembly::MateState::Ok ? " ok" : " " + m.message.toStdString();
            }
        }
        spdlog::info("demo assembly: {} inserted as {}, mates:{}", name.toStdString(), added.name.toStdString(), states);
    } else if (demo == QLatin1String("assembly-urdf")) {
        static const QTemporaryDir out; // removed when the app closes
        exportUrdf(*a, out.filePath(QStringLiteral("vice.urdf")));
    } else if (demo == QLatin1String("assembly-mass")) {
        QTimer::singleShot(0, this, [this] { showAssemblyMass(); });
    } else if (demo == QLatin1String("assembly-isolate")) {
        // Only the second component left to see, as the Assembly Tree's menu asks for it.
        emit m_assemblyTree->isolateRequested({a->model().components[1].id});
        const auto& all = a->model().components;
        spdlog::info("demo assembly: {} of {} components hidden, undo: {}",
                     std::count_if(all.begin(), all.end(), [](const assembly::Component& c) { return c.hidden; }),
                     all.size(), a->undoLabel().toStdString());
    } else if (demo == QLatin1String("assembly-move")) {
        // The sliding jaw pulled open with the mouse, then clicked, with the command's panel showing.
        startMoveComponent(false);
        render::OcctViewer* viewer = m_activeView->viewer();
        const assembly::Component jaw = a->model().components[1];
        const gp_Pnt grip = gp_Pnt(20, 40, 0).Transformed(jaw.placement.trsf());
        const QPointF from = viewer->toWidget(grip);
        const QPointF to = viewer->toWidget(grip.Translated(gp_Vec(25, 0, 0)));
        const auto mouse = [viewer](QEvent::Type type, const QPointF& at, Qt::MouseButton button, Qt::MouseButtons buttons) {
            QMouseEvent event(type, at, viewer->mapToGlobal(at), button, buttons, Qt::NoModifier);
            QApplication::sendEvent(viewer, &event);
        };
        mouse(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        for (int i = 1; i <= 10; ++i) {
            mouse(QEvent::MouseMove, from + (to - from) * (i / 10.0), Qt::NoButton, Qt::LeftButton);
        }
        mouse(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
        mouse(QEvent::MouseButtonPress, to, Qt::LeftButton, Qt::LeftButton); // and a click selects it
        mouse(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
        spdlog::info("demo assembly: the jaw moved {:.2f} mm, undo: {}",
                     a->model().components[1].placement.position.X() - jaw.placement.position.X(),
                     a->undoLabel().toStdString());
    }
}

void MainWindow::connectAssemblyTree() {
    AssemblyTreePanel* t = m_assemblyTree;
    connect(t, &AssemblyTreePanel::componentSelectionChanged, this, [this](const QList<QUuid>& ids) {
        if (m_activeView && m_activeView->assembly() && !m_command) {
            m_activeView->selectBodies(ids);
            updateSelectionStatus();
        } else if (auto* pattern = dynamic_cast<ComponentPatternCommand*>(m_command.get()); pattern && ids.size() == 1) {
            pattern->pickComponent(ids.front());
        } else if (auto* explode = dynamic_cast<ExplodeCommand*>(m_command.get()); explode && ids.size() == 1) {
            explode->pickComponent(ids.front());
        }
    });
    connect(t, &AssemblyTreePanel::explodeRequested, this, [this](const QUuid& id, bool on) { setExploded(on ? id : QUuid()); });
    connect(t, &AssemblyTreePanel::explodedEditRequested, this, [this](const QUuid& id) { startExplode(id); });
    connect(t, &AssemblyTreePanel::explodedRenameRequested, this, [this](const QUuid& id, const QString& name) {
        if (assembly::AssemblyDocument* a = activeAssembly()) {
            a->transact(tr("Rename Exploded View"), [&](assembly::AssemblyModel& m) {
                assembly::ExplodedView* v = m.explodedView(id);
                if (v) {
                    v->name = name;
                }
                return v != nullptr;
            });
        }
    });
    connect(t, &AssemblyTreePanel::explodedDeleteRequested, this, [this](const QUuid& id) {
        assembly::AssemblyDocument* a = activeAssembly();
        if (!a) {
            return;
        }
        finishCommand(false);
        a->transact(tr("Delete Exploded View"), [&id](assembly::AssemblyModel& m) {
            std::erase_if(m.explodedViews, [&id](const assembly::ExplodedView& v) { return v.id == id; });
            if (m.exploded == id) {
                m.exploded = {};
            }
            return true;
        });
    });
    connect(t, &AssemblyTreePanel::patternEditRequested, this, [this](const QUuid& id) {
        if (const assembly::AssemblyDocument* a = activeAssembly()) {
            if (const assembly::ComponentPattern* p = a->model().pattern(id)) {
                startComponentPattern(static_cast<int>(p->kind), id);
            }
        }
    });
    connect(t, &AssemblyTreePanel::patternSuppressRequested, this, [this](const QUuid& id, bool suppressed) {
        editPattern(suppressed ? tr("Suppress Pattern") : tr("Unsuppress Pattern"), id,
                    [suppressed](assembly::ComponentPattern& p) { p.suppressed = suppressed; });
    });
    connect(t, &AssemblyTreePanel::patternFillRequested, this, [this](const QUuid& id) {
        editPattern(tr("Bring Back Copies"), id, [](assembly::ComponentPattern& p) { p.skip.clear(); });
    });
    connect(t, &AssemblyTreePanel::patternRenameRequested, this, [this](const QUuid& id, const QString& name) {
        editPattern(tr("Rename Pattern"), id, [&name](assembly::ComponentPattern& p) { p.name = name; });
    });
    connect(t, &AssemblyTreePanel::patternDeleteRequested, this, [this](const QUuid& id) {
        assembly::AssemblyDocument* a = activeAssembly();
        if (!a) {
            return;
        }
        finishCommand(false);
        a->transact(tr("Delete Pattern"), [&id](assembly::AssemblyModel& m) {
            assembly::deletePattern(m, id);
            return true;
        });
    });
    connect(t, &AssemblyTreePanel::openPartRequested, this, &MainWindow::openComponentPart);
    connect(t, &AssemblyTreePanel::editComponentRequested, this, &MainWindow::editComponent);
    connect(t, &AssemblyTreePanel::fixRequested, this, [this](const QList<QUuid>& ids, bool fixed) {
        editComponents(fixed ? tr("Fix") : tr("Float"), ids, [fixed](assembly::Component& c) { c.fixed = fixed; });
    });
    connect(t, &AssemblyTreePanel::visibilityRequested, this, [this](const QList<QUuid>& ids, bool visible) {
        std::map<QUuid, bool> hidden;
        for (const QUuid& id : ids) {
            hidden[id] = !visible;
        }
        showComponents(visible ? tr("Show Components") : tr("Hide Components"), hidden);
    });
    connect(t, &AssemblyTreePanel::isolateRequested, this, [this](const QList<QUuid>& ids) {
        std::map<QUuid, bool> hidden;
        if (const assembly::AssemblyDocument* a = activeAssembly()) {
            for (const assembly::Component& c : a->model().components) {
                hidden[c.id] = !ids.isEmpty() && !ids.contains(c.id);
            }
        }
        showComponents(ids.isEmpty() ? tr("Show All") : tr("Isolate"), hidden);
    });
    connect(t, &AssemblyTreePanel::suppressRequested, this, [this](const QList<QUuid>& ids, bool suppressed) {
        editComponents(suppressed ? tr("Suppress Components") : tr("Unsuppress Components"), ids,
                       [suppressed](assembly::Component& c) { c.suppressed = suppressed; });
    });
    connect(t, &AssemblyTreePanel::flexibleRequested, this, [this](const QList<QUuid>& ids, bool flexible) {
        editComponents(flexible ? tr("Make Flexible") : tr("Make Rigid"), ids,
                       [flexible](assembly::Component& c) { c.flexible = flexible && c.assembly; });
    });
    connect(t, &AssemblyTreePanel::transparencyRequested, this, [this](const QList<QUuid>& ids, bool transparent) {
        editComponents(tr("Transparency"), ids, [transparent](assembly::Component& c) { c.transparent = transparent; });
    });
    connect(t, &AssemblyTreePanel::configurationRequested, this, [this](const QUuid& id, const QString& name) {
        editComponents(tr("Configuration"), {id}, [&name](assembly::Component& c) { c.configuration = name; });
    });
    connect(t, &AssemblyTreePanel::componentRenameRequested, this, [this](const QUuid& id, const QString& name) {
        editComponents(tr("Rename Component"), {id}, [&name](assembly::Component& c) { c.name = name; });
    });
    connect(t, &AssemblyTreePanel::componentDeleteRequested, this, &MainWindow::deleteComponents);
    connect(t, &AssemblyTreePanel::mateSuppressRequested, this, [this](const QList<QUuid>& ids, bool suppressed) {
        editMates(suppressed ? tr("Suppress Mates") : tr("Unsuppress Mates"), ids,
                  [suppressed](assembly::Mate& m) { m.suppressed = suppressed; });
    });
    connect(t, &AssemblyTreePanel::mateFlipRequested, this, [this](const QUuid& id) {
        editMates(tr("Flip Mate Alignment"), {id}, [](assembly::Mate& m) {
            m.alignment = m.alignment == assembly::Alignment::Aligned ? assembly::Alignment::AntiAligned
                                                                      : assembly::Alignment::Aligned;
        });
    });
    connect(t, &AssemblyTreePanel::mateRenameRequested, this, [this](const QUuid& id, const QString& name) {
        editMates(tr("Rename Mate"), {id}, [&name](assembly::Mate& m) { m.name = name; });
    });
    connect(t, &AssemblyTreePanel::mateDeleteRequested, this, &MainWindow::deleteMates);
    connect(t, &AssemblyTreePanel::mateEditRequested, this, [this](const QUuid& id) { startMate(id); });
    connect(t, &AssemblyTreePanel::referenceSelected, this, [this](const assembly::MateRef& ref) {
        if (auto* mate = dynamic_cast<MateCommand*>(m_command.get())) {
            mate->pick(ref);
        } else if (auto* pattern = dynamic_cast<ComponentPatternCommand*>(m_command.get())) {
            pattern->pickDirection(ref);
        }
    });
}

} // namespace bl::ui
