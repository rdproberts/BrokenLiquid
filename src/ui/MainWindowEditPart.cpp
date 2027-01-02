#include "ui/MainWindow.h"

#include "assembly/AssemblyDocument.h"
#include "assembly/Context.h"
#include "assembly/SubAssembly.h"
#include "board/AssemblyForm.h"
#include "ui/board/BoardPage.h"
#include "ui/board/SolidPage.h"
#include "doc/Document.h"
#include "render/OcctViewer.h"
#include "ui/DocumentView.h"
#include "ui/electrical/DatumPicks.h"
#include "ui/FeatureTreePanel.h"
#include "ui/InteractiveCommand.h"

#include <AIS_InteractiveContext.hxx>
#include <AIS_Shape.hxx>
#include <BRepBndLib.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QHeaderView>
#include <QFileInfo>
#include <QInputDialog>
#include <QMessageBox>
#include <QPushButton>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QToolBar>
#include <QVBoxLayout>

namespace bl::ui {
namespace {

using Link = doc::ExternalReference;

void showReferences(QWidget* parent, doc::Document& d, assembly::AssemblyDocument* a) {
    QDialog dialog(parent);
    dialog.setWindowTitle(QObject::tr("External References"));
    dialog.resize(800, 320);
    auto* layout = new QVBoxLayout(&dialog);
    auto* grid = new QTableWidget(0, 4);
    grid->setHorizontalHeaderLabels({QObject::tr("Feature"), QObject::tr("Component"),
                                     QObject::tr("Geometry"), QObject::tr("State")});
    grid->setEditTriggers(QAbstractItemView::NoEditTriggers);
    grid->setSelectionMode(QAbstractItemView::SingleSelection);
    grid->setSelectionBehavior(QAbstractItemView::SelectRows);
    grid->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    layout->addWidget(grid);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    auto* toggle = buttons->addButton(QObject::tr("Freeze"), QDialogButtonBox::ActionRole);
    auto* remove = buttons->addButton(QObject::tr("Break"), QDialogButtonBox::ActionRole);
    auto* freeze = buttons->addButton(QObject::tr("Freeze All"), QDialogButtonBox::ActionRole);
    auto* resume = buttons->addButton(QObject::tr("Unfreeze All"), QDialogButtonBox::ActionRole);
    layout->addWidget(buttons);
    const auto selected = [&]() -> const Link* {
        const int i = grid->currentRow();
        const auto& refs = d.model().external;
        return i >= 0 && static_cast<size_t>(i) < refs.size() ? &refs[i] : nullptr;
    };
    const auto update = [&] {
        const auto* r = selected();
        toggle->setEnabled(r);
        remove->setEnabled(r);
        toggle->setText(r && r->frozen ? QObject::tr("Unfreeze") : QObject::tr("Freeze"));
    };
    const auto fill = [&] {
        const auto index = std::max(0, grid->currentRow());
        grid->setRowCount(0);
        const auto& part = d.model();
        for (const auto& r : part.external) {
            const auto* f = part.feature(r.feature);
            const int i = grid->rowCount();
            grid->insertRow(i);
            int j = 0;
            for (const auto& value : {f ? part.featureName(*f) : QString(), r.component,
                                      qobject_cast<board::FormDocument*>(&d) ? board::follows(r, part) : assembly::geometryName(r),
                                      a && r.assembly != a->fileId() ? QObject::tr("In another assembly") : assembly::referenceState(r)}) {
                auto* item = new QTableWidgetItem(value);
                item->setToolTip(value);
                grid->setItem(i, j++, item);
            }
        }
        grid->setCurrentCell(std::min(index, grid->rowCount() - 1), 0);
        update();
    };
    const auto change = [&](QUuid id, bool hold, bool drop) {
        QString why;
        d.transact(dialog.windowTitle(), [&](doc::PartModel& m) {
            why = assembly::changeReference(m, id, hold, drop, a ? &a->model() : nullptr);
            return why.isEmpty();
        });
        if (!why.isEmpty()) {
            QMessageBox::warning(&dialog, dialog.windowTitle(), why);
        }
        fill();
    };
    QObject::connect(grid, &QTableWidget::currentCellChanged, &dialog, update);
    QObject::connect(toggle, &QPushButton::clicked, &dialog, [&] {
        if (const auto* r = selected()) {
            change(r->id, !r->frozen, false);
        }
    });
    QObject::connect(remove, &QPushButton::clicked, &dialog, [&] {
        if (const auto* r = selected()) {
            change(r->id, false, true);
        }
    });
    QObject::connect(freeze, &QPushButton::clicked, &dialog, [&] { change({}, true, false); });
    QObject::connect(resume, &QPushButton::clicked, &dialog, [&] { change({}, false, false); });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    fill();
    dialog.exec();
}

Link pickSupport(const assembly::Component& c, const TopoDS_Shape& shape, QWidget* parent) {
    Link link;
    if (!shape.IsNull() && shape.ShapeType() == TopAbs_FACE) {
        for (const auto& b : c.part->bodies) {
            for (TopExp_Explorer it(b.shape, TopAbs_FACE); it.More(); it.Next()) {
                if (it.Current().IsSame(shape)) {
                    link.source = c.id;
                    link.face = kernel::referenceTo(b.named, TopoDS::Face(shape));
                    return link;
                }
            }
        }
    }
    QStringList names{QObject::tr("Front"), QObject::tr("Top"), QObject::tr("Right")};
    for (const auto& p : c.part->planes) {
        names << c.part->feature(p.id)->name;
    }
    // The points and coordinate systems of the component, and of what is inside a sub-assembly.
    std::vector<std::pair<std::vector<Link::Step>, doc::DatumRef>> datums;
    const auto list = [&](const assembly::Component& at, const std::vector<Link::Step>& path, const QString& prefix,
                          const auto& again) -> void {
        const auto add = [&](const QUuid& id, const char* element) {
            const auto* feature = at.part->feature(id);
            names << prefix + (feature ? at.part->featureName(*feature) : QString());
            datums.push_back({path, {id, element}});
        };
        for (const auto& point : at.part->points) {
            add(point.id, "point");
        }
        for (const auto& frame : at.part->csystems) {
            add(frame.id, "frame");
        }
        for (const auto& connection : at.part->connections) {
            add(connection.id, "frame");
        }
        if (!at.assembly) {
            return;
        }
        for (const auto& inner : at.assembly->components) {
            if (inner.part && !inner.suppressed) {
                auto next = path;
                next.push_back({inner.id, inner.fileId});
                again(inner, next, prefix + inner.name + QLatin1Char('/'), again);
            }
        }
    };
    list(c, {}, {}, list);
    bool ok = false; // Cancel still returns the first item
    const int i = static_cast<int>(names.indexOf(QInputDialog::getItem(parent, QObject::tr("Sketch Plane"),
                                                      QObject::tr("Plane of %1").arg(c.name), names, 0, false, &ok)));
    if (ok && i >= 0) {
        link.source = c.id;
        if (i < 3) {
            link.standard = i;
        } else if (i - 3 >= static_cast<int>(c.part->planes.size())) {
            std::tie(link.inside, link.datum) = datums.at(i - 3 - c.part->planes.size());
            if (!chooseElement(link.datum, parent)) {
                return {};
            }
        } else {
            link.plane = c.part->planes[i - 3].id;
        }
    }
    return link;
}

// Ghosts are separate presentations, never bodies of the edited part.
class Surroundings : public QObject {
public:
    Surroundings(DocumentView* view, assembly::AssemblyDocument* assembly, QUuid component, QToolBar* bar, bool pick = true)
        : QObject(bar), viewer(view->viewer()), context(assembly), owner(component), pickable(pick) {
        connect(viewer, &render::OcctViewer::glReady, this, [this] { display(); });
        connect(assembly, &doc::DocumentBase::modelChanged, this, [this] { display(); });
        display();
    }
    ~Surroundings() override { clear(); }

    void clear() {
        if (viewer && viewer->isGlReady()) {
            for (const auto& ghost : objects) {
                viewer->remove(ghost.object);
            }
            for (const auto& marker : datums) {
                viewer->remove(marker.object);
            }
        }
        datums.clear();
        objects.clear();
    }

    void display() {
        if (!viewer || !viewer->isGlReady() || !context) {
            return;
        }
        clear();
        const auto& m = context->model();
        const auto* edited = m.component(owner);
        if (!edited) {
            return;
        }
        for (const auto& c : m.components) {
            if (c.id == owner || c.hidden || !c.part || c.suppressed) {
                continue;
            }
            Bnd_Box bounds;
            for (const auto& b : c.part->bodies) {
                if (!b.shape.IsNull()) {
                    BRepBndLib::Add(b.shape, bounds);
                }
            }
            if (pickable) appendDatums(datums, c, assembly::relativePlacement(*edited, c), bounds);
            for (const auto& b : c.part->bodies) {
                if (b.visible && !b.shape.IsNull()) {
                    Handle(AIS_Shape) shape = new AIS_Shape(b.shape);
                    shape->SetLocalTransformation(assembly::relativePlacement(*edited, c));
                    viewer->display(shape, false);
                    viewer->context()->SetTransparency(shape, 0.75, false);
                    if (!pickable) viewer->context()->Deactivate(shape);
                    objects.push_back({shape, c.id, b.id});
                }
            }
        }
        for (const auto& marker : datums) {
            viewer->showOverlay(marker.object, true, false);
            viewer->context()->Activate(marker.object, 0);
        }
        viewer->redraw();
    }

    QString selected(Link& link) const {
        if (!context || !viewer) {
            return tr("The assembly has closed.");
        }
        for (const auto& pick : viewer->selection()) {
            if (link.kind == Link::Kind::Support) {
                for (const auto& marker : datums) {
                    if (marker.object == pick.object) {
                        link.source = marker.component;
                        link.datum = marker.datum;
                        link.inside = marker.inside;
                        return chooseElement(link.datum, viewer) ? QString() : tr("Choose a sketch reference.");
                    }
                }
            }
            for (const auto& g : objects) {
                if (g.object != pick.object || pick.local.IsNull()) {
                    continue;
                }
                const auto* c = context->model().component(g.component);
                const auto* body = c && c->part ? c->part->body(g.body) : nullptr;
                if (!body) {
                    continue;
                }
                if (!link.source.isNull() && link.source != c->id) {
                    return tr("Pick edges from one component.");
                }
                if (link.kind != Link::Kind::Projection && pick.local.ShapeType() == TopAbs_FACE) {
                    link.source = c->id;
                    link.face = kernel::referenceTo(body->named, TopoDS::Face(pick.local));
                    return {};
                }
                if (link.kind == Link::Kind::Projection && pick.local.ShapeType() == TopAbs_FACE && link.edges.empty() &&
                    viewer->selection().size() == 1) { // a face alone: its edges as they are from now on
                    link.source = c->id;
                    link.face = kernel::referenceTo(body->named, TopoDS::Face(pick.local));
                    return {};
                }
                if (link.kind == Link::Kind::Projection) {
                    for (TopExp_Explorer it(pick.local, TopAbs_EDGE); it.More(); it.Next()) {
                        link.source = c->id;
                        link.edges.push_back(kernel::edgeReferenceTo(body->named, TopoDS::Edge(it.Current())));
                    }
                }
            }
        }
        return link.source.isNull() ? tr("Pick a face or edges on a faded component first.") : QString();
    }

    QPointer<render::OcctViewer> viewer;
    QPointer<assembly::AssemblyDocument> context;
    QUuid owner;
    bool pickable; // no: only to look at, behind a sketch
    struct Ghost {
        Handle(AIS_InteractiveObject) object;
        QUuid component, body;
    };
    std::vector<Ghost> objects;
    std::vector<DatumPick> datums;
};

} // namespace

void MainWindow::externalReferences() {
    if (auto* part = activeBoard() ? &board::assemblyForm(*activeBoard()) : activeDocument()) {
        for (auto* view : views()) {
            if (auto* a = view->assembly(); a && a->usesFile(part->filePath())) {
                a->watchPart(*part);
                showReferences(this, *part, a);
                return;
            }
        }
        showReferences(this, *part, nullptr);
    }
}

void MainWindow::editComponent(QUuid id, bool create) {
    auto* a = activeAssembly();
    if (!a) {
        return;
    }
    finishCommand(false);
    const auto* c = a->model().component(id);
    if (!c || !c->part) {
        return;
    }
    QPointer<DocumentView> original = m_activeView;
    if (create) {
        TopoDS_Shape face;
        for (const auto& pick : original->viewer()->selection()) {
            if (original->bodyOf(pick.object) == id && !pick.local.IsNull() && pick.local.ShapeType() == TopAbs_FACE) {
                face = pick.local;
                break;
            }
        }
        auto link = pickSupport(*c, face, this);
        if (link.source.isNull()) {
            return;
        }
        const auto path = QFileDialog::getSaveFileName(this, tr("New Part in Assembly"), {},
                                                       tr("BrokenLiquid parts (*.blpart)"));
        if (path.isEmpty()) {
            return;
        }
        const auto why = assembly::newContextPart(*a, path, link, id);
        if (!why.isEmpty()) {
            QMessageBox::warning(this, tr("New Part in Assembly"), why);
            return;
        }
        c = a->model().component(id);
    }
    if (!c || c->assembly || c->isCopy()) {
        return;
    }
    const QString file = c->file;
    openFile(file);
    auto* card = activeBoard();
    auto* part = card ? &board::assemblyForm(*card) : activeDocument();
    if (!part || QFileInfo(part->filePath()) != QFileInfo(file)) {
        return;
    }
    for (auto* view : views()) {
        board::watchEditor(*a, view->base());
    }

    auto* editing = m_activeView.data();
    if (card) {
        showSolid(editing);
        if (!editing->board()->solidPage()) return;
        editing = editing->board()->solidPage()->view();
    }
    addToolBarBreak(); // a row of its own: beside the Command Bar there is no room for its buttons
    auto* bar = addToolBar(card ? tr("Edit Board in Assembly") : tr("Edit Part in Assembly"));
    bar->setObjectName(QStringLiteral("PartInAssembly"));
    bar->setMovable(false);
    auto* scene = new Surroundings(editing, a, id, bar);
    m_activeView->setProperty("harnessOwner", id);
    QPointer<DocumentView> current = m_activeView;
    connect(m_documents, &QTabWidget::currentChanged, bar, [this, current, scene, bar] {
        if (m_documents->currentWidget() != current) {
            if (current) current->setProperty("harnessOwner", QVariant{});
            scene->clear();
            bar->hide();
            bar->deleteLater();
        }
    });
    connect(a, &QObject::destroyed, bar, &QObject::deleteLater);
    const auto apply = [this, part, scene, card](Link::Kind kind, bool offset) {
        if (m_command) {
            showStatus(tr("Finish the current command, then pick geometry on a faded part."));
            return;
        }
        Link link;
        link.kind = kind;
        QString why = scene->selected(link);
        if (!why.isEmpty()) {
            showStatus(why);
            return;
        }
        if (!card && kind != Link::Kind::Support) {
            const auto& sketches = part->model().sketches;
            if (sketches.empty()) {
                refuse(tr("Make a sketch first."));
                return;
            }
            link.feature = m_tree->selectedSketch();
            if (link.feature.isNull()) {
                link.feature = sketches.back().id;
                if (sketches.size() > 1) {
                    QStringList names;
                    for (const auto& s : sketches) {
                        names << s.name;
                    }
                    bool ok = false; // Cancel still returns the last item
                    const auto name = QInputDialog::getItem(this, tr("Edit Part"), tr("Sketch"), names,
                                                            names.size() - 1, false, &ok);
                    if (!ok || name.isEmpty()) {
                        return;
                    }
                    link.feature = sketches[names.indexOf(name)].id;
                }
            }
        }
        if (offset) {
            bool ok = false;
            // A board mostly stays clear of a wall round it.
            link.offset = QInputDialog::getDouble(this, tr("Offset Edges"),
                                                  card ? tr("Offset (mm), inwards with a minus sign") : tr("Offset (mm)"),
                                                  card ? -0.5 : 1, -1e6, 1e6, 4, &ok);
            if (!ok) {
                return;
            }
        }
        const auto* owner = scene->context->model().component(scene->owner);
        if (!owner) {
            return;
        }
        if (card) {
            bool replace = false;
            if (!card->design().form.outline.isNull()) {
                const QStringList choices{tr("Add to the outline"), tr("Replace the outline and its holes")};
                bool ok = false;
                const auto choice = QInputDialog::getItem(this, tr("Link Outline"), tr("Projected edges"),
                                                          choices, 0, false, &ok);
                if (!ok) return;
                replace = choice == choices.back();
            }
            why = board::projectOutline(*card, scene->context->model(), scene->owner, link, replace);
            if (!why.isEmpty()) {
                refuse(why);
                return;
            }
            QStringList lines{tr("Outline linked. See Outline Links for each edge.")};
            for (const auto& f : board::outsideFindings(card->design(), card->outside())) {
                lines << f.text;
            }
            showStatus(lines.join(QLatin1Char(' ')), 12000);
            return;
        }
        part->transact(tr("External Reference"), [&](doc::PartModel& m) {
            if (kind == Link::Kind::Limit) {
                auto& f = m.features.emplace_back();
                f.type = doc::FeatureType::Extrude;
                f.extrude.sketch = link.feature;
                f.name = QStringLiteral("Extrude%1").arg(++m.extrudeCount);
                link.feature = f.id;
            }
            why = assembly::addReference(scene->context->model(), *owner, m, link);
            return why.isEmpty();
        }, [&](const doc::PartModel& m) {
            const auto* f = m.feature(link.feature);
            if (f && f->state == doc::FeatureState::Error) {
                why = f->message;
                return false;
            }
            return true;
        });
        showStatus(why.isEmpty() ? tr("External reference added.") : why, 8000);
    };
    if (card) {
        auto* page = current->board();
        bar->addAction(tr("Edit Outline"), bar, [this, card] { editForm(card->design().form.outline); });
        connect(page, &BoardPage::switched, bar, [this, page, current, a, id, bar, behind = QPointer<Surroundings>()]() mutable {
            if (page->sketching() && !behind) {
                behind = new Surroundings(page->sketchView(), a, id, bar, false);
            } else if (!page->sketching() && behind) {
                delete behind.data();
                QTimer::singleShot(0, bar, [this, current] {
                    if (current && m_activeView == current) showSolid(current);
                });
            }
        });
        bar->addAction(tr("Outline Links"), bar, [this, part, a] { showReferences(this, *part, a); });
    } else {
        bar->addAction(tr("Sketch on Reference"), bar, [apply] { apply(Link::Kind::Support, false); });
    }
    bar->addAction(tr("Project Edges"), bar, [apply] { apply(Link::Kind::Projection, false); });
    bar->addAction(tr("Offset Edges"), bar, [apply] { apply(Link::Kind::Projection, true); });
    if (!card) {
        bar->addAction(tr("Extrude to Face"), bar, [apply] { apply(Link::Kind::Limit, false); });
        bar->addAction(tr("External References"), this, &MainWindow::externalReferences);
    }
    bar->addSeparator();
    bar->addAction(tr("Finish Edit"), bar, [this, original] {
        if (original) {
            if (m_command) {
                finishCommand(m_command->keepOnInterrupt());
            }
            original->assembly()->reloadParts();
            m_documents->setCurrentWidget(original);
        }
    });
    showStatus(tr("Editing in the assembly. Pick faces and edges on the faded components."), 10000);
}

} // namespace bl::ui
