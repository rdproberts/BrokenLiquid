// What is at the pointer (PLAN.md 3.2, 7.6): the Quick Bar, the view orientations, the context toolbar
// and the right-click menu of the graphics area; and the keys that turn and zoom the view.

#include "ui/MainWindow.h"

#include "assembly/AssemblyDocument.h"
#include "core/Settings.h"
#include "doc/Document.h"
#include "doc/EdgeProjection.h"
#include "doc/Rebuild.h"
#include "drawing/Output.h"
#include "kernel/Naming.h"
#include "render/OcctViewer.h"
#include "ui/AssemblyTreePanel.h"
#include "ui/CommandPopup.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/Icons.h"
#include "ui/InteractiveCommand.h"
#include "ui/OptionsDialog.h"
#include "ui/SheetView.h"
#include "ui/SketchEditor.h"

#include <TopoDS.hxx>

#include <spdlog/spdlog.h>

#include <QApplication>
#include <QCursor>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QSaveFile>
#include <QStatusBar>
#include <QTimer>

#include <algorithm>

namespace bl::ui {

void MainWindow::registerContextCommands() {
    const auto command = [this](const char* id, const QString& label, const char* iconName, const QKeySequence& key, KeyScope scope,
                                const QString& tip, std::function<void()> fn) {
        CommandSpec s;
        s.id = QString::fromLatin1(id);
        s.label = label;
        s.icon = QString::fromLatin1(iconName);
        s.shortcut = key;
        s.scope = scope;
        s.tooltip = tip;
        m_registry->add(s, std::move(fn));
    };
    const auto onViewer = [this](std::function<void(render::OcctViewer&)> fn) {
        return [this, fn = std::move(fn)] {
            if (m_activeView && m_activeView->viewer()) {
                fn(*m_activeView->viewer());
            }
        };
    };
    const struct {
        const char* id;
        QString label;
        const char* icon;
        int key;
        double right, up;
    } turns[] = {
        {"view.turnLeft", tr("Turn Left"), "turn-left", Qt::Key_Left, -1.0, 0.0},
        {"view.turnRight", tr("Turn Right"), "turn-right", Qt::Key_Right, 1.0, 0.0},
        {"view.turnUp", tr("Turn Up"), "turn-up", Qt::Key_Up, 0.0, 1.0},
        {"view.turnDown", tr("Turn Down"), "turn-down", Qt::Key_Down, 0.0, -1.0},
    };
    for (const auto& t : turns) {
        for (const double degrees : {15.0, 90.0}) {
            const bool quarter = degrees > 45.0;
            const QByteArray id = QByteArray(t.id) + (quarter ? "Quarter" : "");
            command(id.constData(), quarter ? tr("%1 90°").arg(t.label) : t.label, t.icon,
                    quarter ? QKeySequence(Qt::SHIFT | Qt::Key(t.key)) : QKeySequence(t.key), KeyScope::Graphics,
                    tr("Turn the view by %1°").arg(degrees),
                    onViewer([right = t.right * degrees, up = t.up * degrees](render::OcctViewer& v) { v.turn(right, up); }));
        }
    }
    command("view.zoomIn", tr("Zoom In"), "zoom-in", QKeySequence(Qt::SHIFT | Qt::Key_Z), KeyScope::Window, tr("Bring the view closer"), [this] {
        if (m_activeView && m_activeView->viewer()) {
            m_activeView->viewer()->zoomBy(1.25);
        } else if (m_activeView && m_activeView->canvas()) {
            m_activeView->canvas()->zoomBy(1.25);
        }
    });
    command("view.zoomOut", tr("Zoom Out"), "zoom-out", QKeySequence(Qt::Key_Z), KeyScope::Window, tr("Take the view further away"), [this] {
        if (m_activeView && m_activeView->viewer()) {
            m_activeView->viewer()->zoomBy(0.8);
        } else if (m_activeView && m_activeView->canvas()) {
            m_activeView->canvas()->zoomBy(0.8);
        }
    });
    command("view.orientation", tr("View Orientation"), "view-orientation", QKeySequence(Qt::Key_Space), KeyScope::Graphics,
            tr("Pick a view direction at the pointer"), [this] { showOrientations(QCursor::pos()); });
    command("view.quickBar", tr("Quick Bar"), "quick-bar", QKeySequence(Qt::Key_S), KeyScope::Window,
            tr("The commands you need most, at the pointer"), [this] { showQuickBar(QCursor::pos()); });
    command("edit.repeat", tr("Repeat Last Command"), "repeat", QKeySequence(Qt::Key_Return), KeyScope::Graphics,
            tr("Start the last command again"), [this] {
                const QString id = repeatable();
                if (id.isEmpty() || m_command) {
                    refuse(tr("There is no command to repeat."));
                } else {
                    m_registry->trigger(id);
                }
            });
    command("edit.feature", tr("Edit Feature"), "edit-feature", QKeySequence(), KeyScope::Window, tr("Change the feature that made the selected face"),
            [this] {
                if (const doc::Feature* f = pickedFeature()) {
                    editFeature(f->id);
                } else {
                    refuse(tr("Select a face first."));
                }
            });
    command("edit.featureSketch", tr("Edit Sketch"), "edit-sketch", QKeySequence(), KeyScope::Window,
            tr("Change the sketch of the feature that made the selected face"), [this] {
                const doc::Feature* f = pickedFeature();
                if (f && !f->sketchesUsed().empty()) {
                    editSketch(f->sketchesUsed().front());
                } else {
                    refuse(tr("Select a face first."));
                }
            });
    command("file.exportFace", tr("Export Face Outline…"), "export-dxf", QKeySequence(), KeyScope::Window,
            tr("Save the outline of the selected flat face, its holes included, as a DXF or SVG file for cutting"), [this] {
                const auto picks = m_activeView && m_activeView->viewer() ? m_activeView->viewer()->selection()
                                                                         : std::vector<render::OcctViewer::Pick>();
                const auto pick = std::ranges::find_if(picks, [](const render::OcctViewer::Pick& p) {
                    return !p.shape.IsNull() && p.shape.ShapeType() == TopAbs_FACE;
                });
                const ::bl::sketch::Sketch outline = pick == picks.end() ? ::bl::sketch::Sketch() : doc::outlineOf(TopoDS::Face(pick->shape));
                if (outline.curves().empty()) {
                    refuse(tr("Select a flat face first."));
                    return;
                }
                const QDir dir(QString::fromStdString(Settings::global().get<std::string>("files.lastDir", "")));
                const QString path = QFileDialog::getSaveFileName(this, tr("Export Face Outline"), dir.filePath(tr("outline") + ".dxf"),
                                                                  tr("DXF (*.dxf);;SVG (*.svg)"));
                if (path.isEmpty()) {
                    return;
                }
                rememberFolder(path);
                const bool svg = QFileInfo(path).suffix().compare(QLatin1String("svg"), Qt::CaseInsensitive) == 0;
                const QByteArray data = svg ? drawing::svgOf(outline) : drawing::dxfOf(outline);
                QSaveFile file(path);
                if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
                    QMessageBox::warning(this, tr("Export Face Outline"), tr("Cannot write %1: %2").arg(path, file.errorString()));
                    return;
                }
                showStatus(tr("Saved the outline, %n curve(s).", nullptr, static_cast<int>(outline.curves().size())));
            });
    command("edit.hide", tr("Hide"), "hide", QKeySequence(), KeyScope::Window, tr("Hide the selected bodies or components"), [this] {
        const QList<QUuid> ids = m_activeView && m_activeView->viewer() ? m_activeView->selectedBodies() : QList<QUuid>();
        if (ids.isEmpty()) {
            refuse(tr("Select what to hide first."));
        } else if (activeAssembly()) {
            std::map<QUuid, bool> hidden;
            for (const QUuid& id : ids) {
                hidden[id] = true;
            }
            showComponents(tr("Hide Components"), hidden);
        } else {
            setBodiesVisible(ids, false);
        }
    });
    command("edit.showAll", tr("Show All"), "show", QKeySequence(), KeyScope::Window, tr("Show all hidden bodies or components"), [this] {
        QList<QUuid> ids;
        if (const assembly::AssemblyDocument* a = activeAssembly()) {
            std::map<QUuid, bool> hidden;
            for (const assembly::Component& c : a->model().components) {
                hidden[c.id] = false;
            }
            if (std::ranges::any_of(a->model().components, &assembly::Component::hidden)) {
                showComponents(tr("Show All"), hidden);
            }
        } else if (const doc::Document* d = activeDocument()) {
            for (const doc::Body& b : d->model().bodies) {
                if (!b.visible) {
                    ids << b.id;
                }
            }
            if (!ids.isEmpty()) {
                setBodiesVisible(ids, true);
            }
        }
        if (ids.isEmpty()) {
            showStatus(tr("Nothing is hidden."));
        }
    });
    command("edit.appearance", tr("Appearance…"), "pane-appearance", QKeySequence(), KeyScope::Window, tr("The colour of the selected bodies"),
            [this] {
                if (activeDocument() && m_activeView->viewer() && !m_activeView->selectedBodies().isEmpty()) {
                    recolorBodies(m_activeView->selectedBodies());
                } else {
                    refuse(tr("Select a body first."));
                }
            });
}

// The last command worth starting again: one that makes or measures something.
QString MainWindow::repeatable() const {
    static const char* const kNot[] = {"file.", "edit.", "view.", "window.", "help.", "tools.", "sheet.export"};
    for (const QString& id : m_registry->recent()) {
        const QAction* action = m_registry->action(id);
        if (action && action->isEnabled() &&
            std::none_of(std::begin(kNot), std::end(kNot), [&id](const char* prefix) { return id.startsWith(QLatin1String(prefix)); })) {
            return id;
        }
    }
    return {};
}

// The feature that made the first selected face: its name begins with the feature's key (ADR 0003).
const doc::Feature* MainWindow::pickedFeature() {
    const doc::Document* d = activeDocument();
    if (!d || !m_activeView->viewer()) {
        return nullptr;
    }
    for (const render::OcctViewer::Pick& pick : m_activeView->viewer()->selection()) {
        const doc::Body* body = d->model().body(m_activeView->bodyOf(pick.object));
        if (!body || pick.shape.IsNull() || pick.shape.ShapeType() != TopAbs_FACE) {
            continue;
        }
        for (const std::string& name : body->named.namesOf(pick.shape)) {
            for (const doc::Feature& f : d->model().features) {
                if (name.starts_with(doc::namingKey(f.id) + "/")) {
                    return &f;
                }
            }
        }
    }
    return nullptr;
}

// What can be done with the selection, the likeliest first.
QStringList MainWindow::contextCommands() {
    if (!m_activeView || !m_activeView->viewer() || m_command) {
        return {};
    }
    const std::vector<render::OcctViewer::Pick> picks = m_activeView->viewer()->selection();
    if (picks.empty()) {
        return {};
    }
    const TopoDS_Shape& shape = picks.front().shape;
    const TopAbs_ShapeEnum kind = shape.IsNull() ? TopAbs_SHAPE : shape.ShapeType();
    const bool flat = kind == TopAbs_FACE && kernel::planeOfFace(TopoDS::Face(shape)).has_value();
    QStringList ids;
    if (activeAssembly()) {
        ids << QStringLiteral("assembly.mate") << QStringLiteral("assembly.move") << QStringLiteral("assembly.rotate");
        if (flat) {
            ids << QStringLiteral("view.normalTo");
        }
        ids << QStringLiteral("evaluate.measure") << QStringLiteral("edit.hide");
        return ids;
    }
    if (activeBoard()) {
        if (flat) {
            ids << QStringLiteral("view.normalTo");
        }
        return ids << QStringLiteral("evaluate.measure") << QStringLiteral("board.solid.reveal");
    }
    if (!activeDocument()) {
        return ids;
    }
    if (kind == TopAbs_FACE) {
        if (const doc::Feature* f = pickedFeature()) {
            if (f->type != doc::FeatureType::Import) {
                ids << QStringLiteral("edit.feature");
            }
            if (!f->sketchesUsed().empty()) {
                ids << QStringLiteral("edit.featureSketch");
            }
        }
        if (flat) {
            ids << QStringLiteral("sketch.sketch") << QStringLiteral("view.normalTo");
        }
        ids << QStringLiteral("features.fillet") << QStringLiteral("features.shell");
    } else if (kind == TopAbs_EDGE) {
        ids << QStringLiteral("features.fillet") << QStringLiteral("features.chamfer") << QStringLiteral("features.axis");
    } else if (kind == TopAbs_VERTEX) {
        ids << QStringLiteral("features.plane") << QStringLiteral("features.point");
    }
    ids << QStringLiteral("evaluate.measure") << QStringLiteral("edit.appearance") << QStringLiteral("edit.hide");
    if (flat) {
        ids << QStringLiteral("file.exportFace");
    }
    return ids;
}

void MainWindow::updateContextToolbar() {
    if (!m_activeView || !m_activeView->viewer()) {
        return;
    }
    QWidget* viewer = m_activeView->viewer();
    if (viewer->underMouse() && QApplication::mouseButtons() == Qt::NoButton) { // not for a pick in the tree
        showContextToolbar(viewer->mapFromGlobal(QCursor::pos()));
    }
}

void MainWindow::showContextToolbar(const QPoint& pos) {
    QWidget* viewer = m_activeView->viewer();
    auto* bar = viewer->findChild<ContextToolbar*>(QString(), Qt::FindDirectChildrenOnly);
    const QStringList ids = Settings::global().get<bool>("ui.contextToolbar", true) ? contextCommands() : QStringList();
    if (!bar && ids.isEmpty()) {
        return;
    }
    if (!bar) {
        bar = new ContextToolbar(*m_registry, viewer);
    }
    bar->showAt(pos, ids);
}

void MainWindow::showQuickBar(const QPoint& global) {
    if (!m_activeView) {
        return;
    }
    const QAction* self = m_registry->action(QStringLiteral("view.quickBar"));
    auto* popup = new CommandPopup(*m_registry, self->shortcut(), this);
    QStringList shown;
    const auto add = [&](const QStringList& ids) {
        popup->addRow(ids);
        shown << ids;
    };
    if (sketchEditor()) {
        add({QStringLiteral("sketch.line"), QStringLiteral("sketch.rectangle"), QStringLiteral("sketch.circle"), QStringLiteral("sketch.arc"),
             QStringLiteral("sketch.slot"), QStringLiteral("sketch.point")});
        add({QStringLiteral("sketch.dimension"), QStringLiteral("sketch.trim"), QStringLiteral("sketch.offset"), QStringLiteral("sketch.convert"),
             QStringLiteral("sketch.construction"), QStringLiteral("sketch.sketch")});
    } else if (m_command) {
        add({QStringLiteral("view.fit"), QStringLiteral("view.zoomArea"), QStringLiteral("view.previous"), QStringLiteral("view.isometric"),
             QStringLiteral("view.normalTo"), QStringLiteral("view.section")});
    } else if (activeDrawing()) {
        add({QStringLiteral("drawing.modelView"), QStringLiteral("drawing.projected"), QStringLiteral("drawing.section"),
             QStringLiteral("drawing.detail"), QStringLiteral("annotate.dimension"), QStringLiteral("annotate.note")});
        add({QStringLiteral("annotate.holeCallout"), QStringLiteral("annotate.centreMark"), QStringLiteral("annotate.centreline"),
             QStringLiteral("annotate.balloon"), QStringLiteral("annotate.bom"), QStringLiteral("annotate.holeTable"),
             QStringLiteral("annotate.arrange")});
    } else if (activeAssembly()) {
        add({QStringLiteral("assembly.insert"), QStringLiteral("assembly.mate"), QStringLiteral("assembly.move"), QStringLiteral("assembly.rotate"),
             QStringLiteral("assembly.interference"), QStringLiteral("evaluate.measure")});
    } else {
        add({QStringLiteral("sketch.sketch"), QStringLiteral("features.extrude"), QStringLiteral("features.extrudeCut"),
             QStringLiteral("features.revolve"), QStringLiteral("features.hole"), QStringLiteral("features.fillet")});
        add({QStringLiteral("features.chamfer"), QStringLiteral("features.shell"), QStringLiteral("features.linearPattern"),
             QStringLiteral("features.mirror"), QStringLiteral("features.plane"), QStringLiteral("evaluate.measure")});
    }
    QStringList recent;
    for (const QString& id : m_registry->recent()) {
        const QAction* action = m_registry->action(id);
        if (action && action->isEnabled() && !shown.contains(id) && id != QLatin1String("view.quickBar") && recent.size() < 6) {
            recent << id;
        }
    }
    popup->addRow(recent);
    popup->popupAt(global);
}

void MainWindow::showOrientations(const QPoint& global) {
    if (!m_activeView || !m_activeView->viewer()) {
        return;
    }
    auto* popup = new CommandPopup(*m_registry, m_registry->action(QStringLiteral("view.orientation"))->shortcut(), this);
    popup->addRow({QStringLiteral("view.front"), QStringLiteral("view.top"), QStringLiteral("view.right"), QStringLiteral("view.isometric")}, true);
    popup->addRow({QStringLiteral("view.back"), QStringLiteral("view.bottom"), QStringLiteral("view.left"), QStringLiteral("view.dimetric")}, true);
    popup->addRow({QStringLiteral("view.normalTo"), QStringLiteral("view.previous"), QStringLiteral("view.fit"), QStringLiteral("view.trimetric")}, true);
    popup->popupAt(global);
}

void MainWindow::showViewMenu(const QPoint& global, const QPointF& pos) {
    if (!m_activeView || !m_activeView->viewer()) {
        return;
    }
    render::OcctViewer* viewer = m_activeView->viewer();
    const auto addAll = [this](QMenu& menu, const QStringList& ids) {
        for (const QString& id : ids) {
            if (QAction* action = m_registry->action(id); action && action->isEnabled()) {
                menu.addAction(action);
            }
        }
    };
    QMenu menu(this);
    if (m_command) {
        if (m_command->confirms()) {
            connect(menu.addAction(icon(QStringLiteral("check")), tr("OK")), &QAction::triggered, this, [this] { finishCommand(true); });
        }
        connect(menu.addAction(m_command->confirms() ? tr("Cancel") : tr("Close")), &QAction::triggered, this, [this] { finishCommand(false); });
        menu.addSeparator();
        addAll(menu, {QStringLiteral("view.fit"), QStringLiteral("view.zoomArea"), QStringLiteral("view.previous")});
        menu.exec(global);
        return;
    }
    // What is under the pointer, unless it is part of the selection already.
    const std::optional<render::OcctViewer::Pick> under = viewer->detectAt(pos);
    const std::vector<render::OcctViewer::Pick> picks = viewer->selection();
    const bool selected = under && std::any_of(picks.begin(), picks.end(), [&under](const auto& p) {
        return p.object == under->object && p.local.IsSame(under->local);
    });
    if (under && !selected) {
        viewer->clearSelection();
        viewer->select(under->object, under->local);
    } else if (!under) {
        viewer->clearSelection();
    }
    m_contextTimer->stop(); // this menu instead of the toolbar
    QStringList ids = contextCommands();
    const QList<QUuid> bodies = m_activeView->selectedBodies();
    addGoTo(menu);
    if (activeAssembly() && !bodies.isEmpty()) {
        ids.removeAll(QStringLiteral("edit.hide")); // the component's own menu has it
        addAll(menu, ids);
        menu.addSeparator();
        const QUuid clicked = under ? m_activeView->bodyOf(under->object) : QUuid();
        m_assemblyTree->addComponentActions(menu, bodies, bodies.contains(clicked) ? clicked : bodies.front());
    } else {
        addAll(menu, ids);
    }
    if (menu.isEmpty()) {
        addAll(menu, activeAssembly() ? QStringList{QStringLiteral("assembly.insert"), QStringLiteral("assembly.mate")}
                                      : QStringList{QStringLiteral("sketch.sketch"), QStringLiteral("features.extrude")});
    }
    menu.addSeparator();
    if (!activeAssembly() || bodies.isEmpty()) {
        addAll(menu, {QStringLiteral("edit.showAll")});
    }
    if (const QString id = repeatable(); !id.isEmpty()) {
        QAction* again = menu.addAction(icon(QStringLiteral("repeat")), tr("Repeat %1").arg(m_registry->spec(id)->label));
        connect(again, &QAction::triggered, this, [this, id] { m_registry->trigger(id); });
    }
    menu.addSeparator();
    addAll(menu, {QStringLiteral("view.fit"), QStringLiteral("view.zoomArea"), QStringLiteral("view.previous"), QStringLiteral("view.orientation"),
                  QStringLiteral("view.section")});
    menu.exec(global);
}

void MainWindow::loadShortcuts() {
    QHash<QString, QKeySequence> custom;
    for (const auto& [id, keys] : Settings::global().get<std::map<std::string, std::string>>("keys", {})) {
        custom.insert(QString::fromStdString(id), QKeySequence(QString::fromStdString(keys), QKeySequence::PortableText));
    }
    m_registry->setCustomShortcuts(custom);
}

void MainWindow::saveShortcuts() {
    std::map<std::string, std::string> saved;
    const QHash<QString, QKeySequence>& custom = m_registry->customShortcuts();
    for (auto it = custom.cbegin(); it != custom.cend(); ++it) {
        saved[it.key().toStdString()] = it.value().toString(QKeySequence::PortableText).toStdString();
    }
    Settings::global().set("keys", saved);
}

// What is at the pointer, for the smoke test: on the bracket of the part demo, or the demo assembly.
void MainWindow::runContextDemo(const QString& demo) {
    render::OcctViewer* viewer = m_activeView->viewer();
    viewer->fitAll();
    QPoint middle(viewer->width() / 2, viewer->height() / 2);
    std::optional<render::OcctViewer::Pick> under = viewer->detectAt(middle);
    while (!under && middle.x() > 40) { // the first thing down and to the left
        middle += QPoint(-20, 10);
        under = viewer->detectAt(middle);
    }
    const QPoint global = viewer->mapToGlobal(middle);
    if (under) {
        viewer->select(under->object, under->local);
    }
    spdlog::info("demo {}: picked {}, commands: {}", demo.toStdString(), under.has_value(),
                 contextCommands().join(QLatin1Char(' ')).toStdString());
    if (demo.endsWith(QLatin1String("toolbar"))) {
        QTimer::singleShot(100, this, [this, middle] { showContextToolbar(middle); });
    } else if (demo.endsWith(QLatin1String("menu"))) {
        QTimer::singleShot(100, this, [this, global, middle] { showViewMenu(global, middle); });
    } else if (demo.endsWith(QLatin1String("quickbar"))) {
        showQuickBar(global);
    } else if (demo.endsWith(QLatin1String("orientation"))) {
        showOrientations(global);
    } else if (demo.endsWith(QLatin1String("turn"))) {
        m_registry->trigger(QStringLiteral("view.turnRight"));
        m_registry->trigger(QStringLiteral("view.turnUp"));
        m_registry->trigger(QStringLiteral("view.zoomOut"));
    } else if (demo.endsWith(QLatin1String("mouse"))) {
        // A rectangle over half of the model both ways, a middle and a right click.
        const auto send = [viewer](QEvent::Type type, const QPointF& at, Qt::MouseButton button, Qt::MouseButtons buttons) {
            QMouseEvent event(type, at, viewer->mapToGlobal(at), button, buttons, Qt::NoModifier);
            QCoreApplication::sendEvent(viewer, &event);
            viewer->timeFrames(1, 0.0); // selecting happens as a frame is drawn
        };
        const auto drag = [&send](const QPointF& from, const QPointF& to) {
            send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
            send(QEvent::MouseMove, (from + to) / 2, Qt::NoButton, Qt::LeftButton);
            send(QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
            send(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
        };
        viewer->clearSelection();
        const QPointF a(5, 60), b(viewer->width() * 0.45, viewer->height() - 5), c(5, viewer->height() - 5), d(viewer->width() * 0.45, 60);
        for (const auto& [from, to] : {std::pair(a, b), std::pair(c, d), std::pair(b, a), std::pair(d, c)}) {
            drag(from, to);
            spdlog::info("demo {}: a rectangle to the {} selects {}", demo.toStdString(), to.x() > from.x() ? "right" : "left",
                         viewer->selection().size());
        }
        send(QEvent::MouseButtonPress, middle, Qt::MiddleButton, Qt::MiddleButton);
        send(QEvent::MouseButtonRelease, middle, Qt::MiddleButton, Qt::NoButton);
        spdlog::info("demo {}: {}", demo.toStdString(), statusBar()->currentMessage().toStdString());
        send(QEvent::MouseButtonPress, middle, Qt::RightButton, Qt::RightButton);
        send(QEvent::MouseButtonRelease, middle, Qt::RightButton, Qt::NoButton);
    } else if (demo.endsWith(QLatin1String("keys"))) {
        QTimer::singleShot(0, this, [this] {
            OptionsDialog dialog(*m_registry, nullptr, {}, this);
            dialog.showKeyboard();
            dialog.exec();
        });
    }
}

} // namespace bl::ui
