// What the main window does for the outline of a board, its holes and its keep-outs.

#include "board/DesignFile.h"
#include "board/FormEdit.h"
#include "doc/Autosave.h"
#include "doc/Equations.h"
#include "doc/Rebuild.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/EquationsDialog.h"
#include "ui/Icons.h"
#include "ui/MainWindow.h"
#include "ui/board/BoardPage.h"
#include "ui/board/BoardTreePanel.h"
#include "ui/board/FormSketch.h"
#include "ui/board/LayoutView.h"
#include "ui/board/OutlineDialog.h"

#include <TopoDS.hxx>

#include <QMenu>
#include <QMessageBox>

namespace bl::ui {

namespace {

// The sketch this belongs to: a keep-out, the outline, or for a hole that of the outline. Null: to none.
QUuid sketchOf(const board::Design& design, const QUuid& id) {
    const auto& form = design.form;
    if (form.shape && form.shape->hole(id)) {
        return form.outline;
    }
    return form.sketch(id) ? id : QUuid();
}

} // namespace

void MainWindow::registerOutline() {
    const auto command = [this](const char* id, const QString& label, const char* iconName, const QString& tip, std::function<void()> fn) {
        CommandSpec s;
        s.id = QString::fromLatin1(id);
        s.label = label;
        s.icon = QString::fromLatin1(iconName);
        s.scope = KeyScope::Graphics;
        s.tooltip = tip;
        m_boardCommands << s.id;
        m_registry->add(s, std::move(fn));
    };
    command("board.outline.edit", tr("Edit Outline"), "board-outline", tr("Draw the edge of the board, its cut-outs and its holes in a sketch, with dimensions and relations"), [this] {
        if (const board::BoardDocument* d = activeBoard()) {
            editForm(d->design().form.outline);
        }
    });
    command("board.outline.new", tr("New Outline…"), "board-outline-new", tr("Begin with a rectangle, a DXF file, a board file or the face of a part"), [this] { newOutline(); });
    command("board.keepOut", tr("New Keep-out"), "board-keep-out", tr("Draw where tracks, vias, copper areas or parts may not be"), [this] { newKeepOut(false); });
    command("board.heightLimit", tr("New Height Limit"), "board-height-limit", tr("Draw where parts may only stand up to a height"), [this] { newKeepOut(true); });
    command("board.equations", tr("Outline Equations…"), "equations", tr("Variables and equations that drive the dimensions of the outline and the keep-outs"), [this] {
        board::BoardDocument* d = activeBoard();
        if (!d) {
            return;
        }
        if (m_command) {
            finishCommand(m_command->keepOnInterrupt());
            if (m_command) {
                return; // it wants more input first
            }
        }
        EquationsDialog dialog(d->form().model(), this);
        if (dialog.exec() == QDialog::Accepted) {
            const std::vector<doc::Equation> equations = dialog.equations();
            d->form().transact(tr("Equations"), [&](doc::PartModel& m) {
                m.equations = equations;
                return true;
            });
        }
    });
}

void MainWindow::updateOutlineCommands() {
    const board::BoardDocument* d = activeBoard();
    const bool on = d && !m_activeView->board()->sketching();
    for (const char* id : {"board.outline.edit", "board.outline.new", "board.keepOut", "board.heightLimit"}) {
        m_registry->action(QString::fromLatin1(id))->setEnabled(on);
    }
    m_registry->action(QStringLiteral("board.equations"))->setEnabled(d && d->design().form.sketches);
    if (d && !on) { // for the sketch what there is for that of a part; the rest is off with a board
        for (const char* id : {"sketch.sketch", "view.normalTo", "view.isometric", "view.front"}) {
            m_registry->action(QString::fromLatin1(id))->setEnabled(true);
        }
    }
}

void MainWindow::connectOutlineTree() {
    connect(m_boardTree, &BoardTreePanel::formPicked, this, [this](const QUuid& id) {
        BoardPage* page = m_activeView ? m_activeView->board() : nullptr;
        if (!page || m_command) {
            return;
        }
        if (page->layout()->document()->design().layout.placements.contains(id) || page->layout()->layout().layout().kindOf(id)) {
            page->showLayout(true);
            page->layout()->setSelection({id});
        } else if (!sketchOf(page->layout()->document()->design(), id).isNull()) {
            page->showLayout(true); // one with nothing in it, so there is nothing to select
        }
    });
    connect(m_boardTree, &BoardTreePanel::formEditRequested, this, &MainWindow::editForm);
    connect(m_boardTree, &BoardTreePanel::formDeleteRequested, this, [this](const QUuid& id) {
        QString why;
        if (board::BoardDocument* d = activeBoard(); d && !m_command && !board::removeFromForm(*d, {id}, &why) && !why.isEmpty()) {
            showStatus(why, 6000);
        }
    });
}

void MainWindow::addOutlineMenu(QMenu& menu) {
    const LayoutView* view = activeLayout();
    const board::Design& design = view->document()->design();
    QSet<QUuid> sketches;
    for (const QUuid& id : view->selected()) {
        if (const QUuid sketch = sketchOf(design, id); !sketch.isNull()) {
            sketches.insert(sketch);
        }
    }
    if (sketches.isEmpty()) {
        menu.addAction(m_registry->action(QStringLiteral("board.outline.edit")));
        menu.addAction(m_registry->action(QStringLiteral("board.keepOut")));
        menu.addAction(m_registry->action(QStringLiteral("board.heightLimit")));
        menu.addSeparator();
        return;
    }
    if (sketches.size() == 1) {
        const QUuid id = *sketches.begin();
        connect(menu.addAction(icon(QStringLiteral("edit-sketch")), id == design.form.outline ? tr("Edit Outline") : tr("Edit Sketch")), &QAction::triggered, this,
                [this, id] { editForm(id); });
    }
    connect(menu.addAction(icon(QStringLiteral("delete")), tr("Delete")), &QAction::triggered, this, &MainWindow::eraseForm);
    menu.addSeparator();
}

void MainWindow::eraseForm() {
    LayoutView* view = activeLayout();
    if (!view || m_command) {
        return;
    }
    QSet<QUuid> ids;
    for (const QUuid& id : view->selected()) {
        if (!sketchOf(view->document()->design(), id).isNull()) {
            ids.insert(id);
        }
    }
    if (ids.isEmpty()) {
        return;
    }
    QString why;
    if (board::removeFromForm(*view->document(), ids, &why)) {
        view->clearSelection();
    } else if (!why.isEmpty()) {
        showStatus(why, 6000);
    }
}

void MainWindow::newOutline() {
    board::BoardDocument* d = activeBoard();
    if (!d) {
        return;
    }
    if (m_command) {
        finishCommand(m_command->keepOnInterrupt());
        if (m_command) {
            return;
        }
    }
    std::vector<OutlineDialog::Part> parts;
    for (DocumentView* view : views()) {
        const doc::Document* part = view->document();
        if (!part) {
            continue;
        }
        std::vector<TopoDS_Face> selected;
        for (const render::OcctViewer::Pick& pick : view->viewer()->selection()) {
            if (!pick.local.IsNull() && pick.local.ShapeType() == TopAbs_FACE) {
                selected.push_back(TopoDS::Face(pick.local));
            }
        }
        if (auto sides = OutlineDialog::flatSides(part->model(), selected); !sides.empty()) {
            parts.push_back({part->title(), std::move(sides)});
        }
    }
    OutlineDialog dialog(d->design(), std::move(parts), this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    QString why;
    if (!board::startForm(*d, tr("New Outline"), dialog.start(), &why)) {
        showStatus(why, 8000);
        return;
    }
    BoardPage* page = m_activeView->board();
    page->showLayout(true);
    page->layout()->fit();
    const QStringList notes = dialog.start().notes;
    showStatus(notes.isEmpty() ? tr("New outline. Edit Outline opens its sketch.") : notes.join(QLatin1Char(' ')), 10000);
}

void MainWindow::editForm(const QUuid& id) {
    const board::BoardDocument* d = activeBoard();
    if (!d) {
        return;
    }
    const QUuid sketch = sketchOf(d->design(), id);
    if (const doc::SketchFeature* there = d->design().form.sketch(sketch)) {
        sketchForm(*there, false, {});
        return;
    }
    if (d->design().form.outline == id) { // there is none yet
        doc::SketchFeature fresh;
        fresh.name = QStringLiteral("Outline");
        sketchForm(std::move(fresh), true, {});
    }
}

void MainWindow::newKeepOut(bool height) {
    const board::BoardDocument* d = activeBoard();
    if (!d) {
        return;
    }
    board::KeepOut k;
    if (height) {
        k.tracks = k.vias = k.areas = false;
        k.height = 3 * planar::kPerMm;
    }
    doc::SketchFeature fresh;
    const doc::PartModel& model = activeBoard()->form().model();
    for (int i = 1; fresh.name.isEmpty() || doc::featureNameTaken(model, fresh.name); ++i) {
        fresh.name = (height ? tr("Height limit%1") : tr("Keep-out%1")).arg(i);
    }
    sketchForm(std::move(fresh), true, k);
}

void MainWindow::sketchForm(doc::SketchFeature sketch, bool isNew, std::optional<board::KeepOut> keepOut) {
    if (m_command) {
        finishCommand(m_command->keepOnInterrupt());
        if (m_command) {
            return;
        }
    }
    if (isNew) {
        sketch.planeName = QStringLiteral("Front Plane");
        sketch.plane = doc::standardPlane(0);
    }
    BoardPage* page = m_activeView->board();
    const bool first = !page->sketchView();
    DocumentView* view = page->makeSketchView(*m_registry);
    render::OcctViewer* viewer = view->viewer();
    if (first) {
        connect(viewer, &render::OcctViewer::contextMenuRequested, this, &MainWindow::showViewMenu);
        connect(viewer, &render::OcctViewer::selectionChanged, this, &MainWindow::onViewerSelection);
        m_registry->attachGraphics(viewer);
    }
    page->showLayout(true); // which brings it up to date, for the parts behind the sketch
    page->showSketches(true);
    applyViewerSettings(m_activeView);
    view->refreshSketches(); // the others, in the colours there are now
    const auto begin = [this, page = QPointer(page), sketch = std::move(sketch), isNew, keepOut = std::move(keepOut)] {
        if (!page || !page->sketching() || !m_activeView || m_activeView->board() != page || m_command) {
            return; // something else was begun meanwhile
        }
        startCommand(std::make_unique<FormSketch>(*this, page, sketch, isNew, keepOut));
        updateBoardCommands();
    };
    if (viewer->isGlReady()) {
        begin();
        return;
    }
    connect(viewer, &render::OcctViewer::glReady, this, begin, static_cast<Qt::ConnectionType>(Qt::QueuedConnection | Qt::SingleShotConnection));
    connect(viewer, &render::OcctViewer::glFailed, this, [this, page = QPointer(page)](const QString& error) {
        if (page) {
            page->showSketches(false);
        }
        QMessageBox::critical(this, tr("Graphics problem"), tr("The sketch could not be opened: the 3D view did not start.\n\n%1").arg(error));
    }, Qt::SingleShotConnection);
}

bool MainWindow::autosaveForm(const DocumentView* view, const SketchEditor& editor, QString* error) {
    const board::BoardDocument* d = view->board()->layout()->document();
    const auto* sketch = dynamic_cast<const FormSketch*>(&editor);
    const auto save = [d, sketch](const QString& path, QString* why) {
        board::Design with = d->design();
        if (sketch) {
            sketch->putInto(with);
        }
        return board::saveDesign(with, path, why, {}, d->plainText());
    };
    return m_autosave->write(d->id(), QLatin1String(board::kDesignExtension), save, d->title(), d->filePath(), (d->revision() << 32) + editor.edits() + 1, error);
}

} // namespace bl::ui
