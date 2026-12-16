#include "ui/PrimitiveCommand.h"

#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/PropertyPanel.h"

#include <AIS_Shape.hxx>
#include <Prs3d_Drawer.hxx>
#include <TopoDS.hxx>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QScopedValueRollback>

#include <algorithm>

namespace bl::ui {

using Kind = doc::PrimitiveKind;

QString PrimitiveCommand::icon(Kind kind) {
    return QString::fromLatin1(doc::primitiveNames.at(static_cast<size_t>(kind))).toLower();
}

QString PrimitiveCommand::label(Kind kind) {
    return kind == Kind::Spring ? tr("Coil Spring") : tr(doc::primitiveNames.at(static_cast<size_t>(kind)));
}

PrimitiveCommand::PrimitiveCommand(CommandHost& host, Kind kind, const QUuid& selected, const QUuid& editing)
    : InteractiveCommand(host), m_editing(editing), m_id(editing.isNull() ? QUuid::createUuid() : editing) {
    const auto& m = host.activeDocument()->model();
    m_index = m.rollback >= 0 ? m.rollback : static_cast<int>(m.features.size());
    m_params.kind = kind;
    if (const auto* f = m.feature(editing)) {
        m_params = f->primitive;
        m_index = m.featureIndex(editing);
    } else if (kind == Kind::Pipe) {
        for (int i = 0; i < m_index; ++i) {
            const auto& entry = m.features[static_cast<size_t>(i)];
            const bool curve = entry.type == doc::FeatureType::Curve && entry.state != doc::FeatureState::Error;
            if ((entry.type == doc::FeatureType::Sketch || curve) && !entry.suppressed) {
                m_params.path = entry.id;
                if (entry.id == selected) {
                    break;
                }
            }
        }
    } else if (const auto* pick = m.feature(selected); pick && pick->type == doc::FeatureType::Plane) {
        m_params.plane.feature = selected;
    }
    if (m_index > 0) {
        m_before = m.features[static_cast<size_t>(m_index - 1)].after;
    }
    if (!m_before) {
        m_before = std::make_shared<doc::BuildState>();
    }
}

void PrimitiveCommand::start() {
    auto* view = m_host.activeView();
    auto* viewer = view->viewer();
    if (!m_editing.isNull()) {
        // Pick references on the bodies as they were before the feature being edited.
        std::vector<doc::Body> bodies;
        for (const auto& b : m_before->bodies) {
            auto& body = bodies.emplace_back();
            body.id = b.id;
            body.shape = b.shape.shape;
            body.named = b.shape;
            if (const auto* shown = m_host.activeDocument()->model().body(b.id)) {
                body.visible = shown->visible;
                body.color = shown->color;
            }
        }
        view->setBodiesOverride(std::move(bodies));
    }
    if (m_editing.isNull() && !viewer->selection().empty()) {
        selectionChanged();
    } else {
        viewer->clearSelection();
        buildPanel();
        preview();
    }
    viewer->setSelectionFilter(true, m_params.kind == Kind::Pipe, false);
}

void PrimitiveCommand::unitsChanged() {
    if (!m_busy && !m_done) {
        buildPanel();
        preview();
    }
}

void PrimitiveCommand::setParams(const doc::PrimitiveParams& params) {
    m_params = params;
    buildPanel();
    preview();
}

void PrimitiveCommand::length(PanelGroup* group, const QString& label, double& value) {
    auto* field = group->addLength(label, value, m_host.units());
    connect(field, &LengthField::valueChanged, this, [this, &value](double mm) {
        value = mm;
        preview();
    });
}

void PrimitiveCommand::buildPanel() {
    QScopedValueRollback guard(m_busy, true);
    auto& panel = m_host.panel();
    panel.clearContent();
    m_hint = tr("Choose a plane or click a flat face. X and Y locate the centre of the base.");
    if (m_params.kind == Kind::Pipe) {
        m_hint = tr("Choose a path sketch or click joined edges. Leave the wall at zero for a solid rod.");
        pathPanel();
    } else if (m_params.kind == Kind::Sphere || m_params.kind == Kind::Torus) {
        m_hint = tr("Choose a plane or click a flat face. X and Y locate the centre.");
    } else if (m_params.kind == Kind::Cone) {
        m_hint = tr("Choose a plane or click a flat face. Set the top diameter to zero for a point.");
    } else if (m_params.kind == Kind::Spring) {
        m_hint = tr("Measure the coil diameter to the centre of the wire. Pitch is the rise per turn.");
    }
    auto* sizes = panel.addGroup(tr("Size"));
    for (const auto& dim : kernel::primitiveDimensions(m_params.kind)) {
        if (dim.value == &doc::PrimitiveParams::turns) {
            auto* turns = new QDoubleSpinBox;
            turns->setRange(0, 1000);
            turns->setDecimals(3);
            turns->setSingleStep(0.25);
            turns->setKeyboardTracking(false); // build the coil once the number is complete
            turns->setValue(m_params.turns);
            sizes->addRow(tr("Turns"), turns);
            connect(turns, &QDoubleSpinBox::valueChanged, this, [this](double n) {
                m_params.turns = n;
                preview();
            });
        } else {
            length(sizes, tr(dim.label), m_params.*dim.value);
        }
    }
    if (m_params.kind == Kind::Spring) {
        auto* hand = sizes->addChoice(tr("Hand"), {tr("Right"), tr("Left")}, m_params.leftHand ? 1 : 0);
        connect(hand, &QComboBox::currentIndexChanged, this, [this](int i) {
            m_params.leftHand = i == 1;
            preview();
        });
    }
    placementPanel();
    auto* result = panel.addGroup(tr("Result"));
    auto* op = result->addChoice(tr("Operation"), {tr("New body"), tr("Add"), tr("Cut")},
                                 m_params.cut ? 2 : m_params.merge ? 1 : 0);
    connect(op, &QComboBox::currentIndexChanged, this, [this](int i) {
        m_params.merge = i == 1;
        m_params.cut = i == 2;
        preview();
    });
}

void PrimitiveCommand::placementPanel() {
    auto* group = m_host.panel().addGroup(tr("Placement"));
    if (m_params.kind == Kind::Pipe) {
        auto* follow = group->addCheck(tr("Follow path in place"), m_params.followPath);
        connect(follow, &QCheckBox::toggled, this, [this](bool on) {
            m_params.followPath = on;
            buildPanel();
            preview();
        });
        if (m_params.followPath) {
            return;
        }
    }
    QStringList names{tr("Front"), tr("Top"), tr("Right")};
    std::vector<doc::PlaneRef> refs(3);
    refs[1].standard = 1;
    refs[2].standard = 2;
    for (const auto& plane : m_before->planes) {
        if (const auto* f = m_host.activeDocument()->model().feature(plane.id)) {
            refs.emplace_back().feature = f->id;
            names << f->name;
        }
    }
    auto it = std::find(refs.begin(), refs.end(), m_params.plane);
    int current = static_cast<int>(it - refs.begin());
    if (it == refs.end()) {
        refs.push_back(m_params.plane);
        names << (m_params.plane.face ? tr("Picked face") : tr("Missing plane"));
    }
    auto* on = group->addChoice(tr("On"), names, current);
    on->setToolTip(tr("Choose a plane or click a flat face in the graphics area."));
    connect(on, &QComboBox::currentIndexChanged, this, [this, refs](int i) {
        m_params.plane = refs.at(static_cast<size_t>(i));
        preview();
    });
    length(group, tr("X"), m_params.x);
    length(group, tr("Y"), m_params.y);
    auto* angle = new QDoubleSpinBox;
    angle->setRange(-360, 360);
    angle->setSuffix(QStringLiteral("°"));
    angle->setValue(m_params.angle);
    group->addRow(tr("Angle"), angle);
    connect(angle, &QDoubleSpinBox::valueChanged, this, [this](double value) {
        m_params.angle = value;
        preview();
    });
    if (m_params.kind != Kind::Pipe && m_params.kind != Kind::Sphere && m_params.kind != Kind::Torus) {
        auto* reverse = group->addCheck(tr("Reverse direction"), m_params.reverse);
        connect(reverse, &QCheckBox::toggled, this, [this](bool on) {
            m_params.reverse = on;
            preview();
        });
    }
}

void PrimitiveCommand::pathPanel() {
    const auto& model = m_host.activeDocument()->model();
    auto* group = m_host.panel().addGroup(tr("Path"));
    QStringList names{tr("Model edges")};
    std::vector<QUuid> paths(1);
    for (int i = 0; i < m_index; ++i) {
        const auto& f = model.features[static_cast<size_t>(i)];
        const bool usable = f.type == doc::FeatureType::Sketch || f.type == doc::FeatureType::Curve;
        if (usable && (!f.suppressed || f.id == m_params.path)) {
            paths.push_back(f.id);
            names << model.featureName(f);
        }
    }
    if (std::find(paths.begin(), paths.end(), m_params.path) == paths.end()) {
        paths.push_back(m_params.path);
        names << tr("Missing path");
    }
    const auto current = std::find(paths.begin(), paths.end(), m_params.path) - paths.begin();
    auto* sketch = group->addChoice(tr("Use"), names, static_cast<int>(current));
    connect(sketch, &QComboBox::currentIndexChanged, this, [this, paths](int i) {
        m_params.path = paths.at(static_cast<size_t>(i));
        m_params.edges.clear();
        buildPanel();
        preview();
    });
    if (!m_params.path.isNull()) {
        return;
    }
    auto* box = group->addSelectionBox(tr("Click edges"), 3);
    QStringList edges;
    for (size_t i = 0; i < m_params.edges.size(); ++i) {
        edges << tr("Edge %1").arg(i + 1);
    }
    box->setEntries(edges);
    box->setActive(true);
    connect(box, &SelectionBox::clearRequested, this, [this] {
        m_params.edges.clear();
        buildPanel();
        preview();
    });
    connect(box, &SelectionBox::removeRequested, this, [this](int i) {
        m_params.edges.erase(m_params.edges.begin() + i);
        buildPanel();
        preview();
    });
}

void PrimitiveCommand::selectionChanged() {
    auto* view = m_host.activeView();
    if (m_busy || m_done || !view) {
        return;
    }
    const auto picks = view->viewer()->selection();
    if (picks.empty()) {
        return;
    }
    {
        QScopedValueRollback guard(m_busy, true);
        for (const auto& pick : picks) {
            const auto id = view->bodyOf(pick.object);
            for (const auto& b : m_before->bodies) {
                if (b.id != id || pick.shape.IsNull()) {
                    continue;
                }
                if (pick.shape.ShapeType() == TopAbs_EDGE && m_params.kind == Kind::Pipe) {
                    m_params.path = {};
                    const auto ref = kernel::edgeReferenceTo(b.shape, TopoDS::Edge(pick.shape));
                    if (!std::erase(m_params.edges, ref)) {
                        m_params.edges.push_back(ref);
                    }
                } else if (pick.shape.ShapeType() == TopAbs_FACE) {
                    if (!kernel::planeOfFace(pick.shape)) {
                        m_host.showStatus(tr("Pick a flat face."));
                        continue;
                    }
                    m_params.plane = {};
                    m_params.plane.face = kernel::referenceTo(b.shape, TopoDS::Face(pick.shape));
                    if (m_params.kind == Kind::Pipe) {
                        m_params.followPath = false;
                    }
                }
            }
        }
        view->viewer()->clearSelection();
    }
    buildPanel();
    preview();
}

void PrimitiveCommand::apply(doc::PartModel& model) const {
    if (m_editing.isNull()) {
        doc::Feature f;
        f.id = m_id;
        f.type = doc::FeatureType::Primitive;
        const size_t i = static_cast<size_t>(m_params.kind);
        f.name = tr(doc::primitiveNames[i]) + QString::number(++model.primitiveCounts[i]);
        f.primitive = m_params;
        model.features.insert(model.features.begin() + m_index, f);
        if (model.rollback >= 0) {
            ++model.rollback;
        }
    } else {
        model.feature(m_editing)->primitive = m_params;
    }
    if (auto* path = model.sketch(m_params.path)) {
        path->visible = false;
    }
}

void PrimitiveCommand::preview() {
    auto* view = m_host.activeView();
    if (m_busy || m_done || !view) {
        return;
    }
    view->viewer()->clearTemporary();
    doc::Feature f;
    f.id = m_id;
    f.type = doc::FeatureType::Primitive;
    f.primitive = m_params;
    QString why;
    bool cut, merge;
    const auto tool = doc::featureTool(m_host.activeDocument()->model(), f, *m_before, &cut, &merge, &why);
    m_host.panel().setMessage(why.isEmpty() ? m_hint : why);
    if (tool.isNull()) {
        return;
    }
    Handle(AIS_Shape) shown = new AIS_Shape(tool.shape);
    shown->SetColor(cut ? Quantity_Color(0.92, 0.43, 0.27, Quantity_TOC_sRGB)
                        : Quantity_Color(0.96, 0.78, 0.24, Quantity_TOC_sRGB));
    shown->SetDisplayMode(AIS_Shaded);
    shown->SetTransparency(0.35);
    shown->Attributes()->SetFaceBoundaryDraw(true);
    view->viewer()->showTemporary(shown);
}

void PrimitiveCommand::finish() {
    m_done = true;
    if (auto* view = m_host.activeView()) {
        view->viewer()->clearTemporary();
        view->viewer()->clearSelection();
        view->setBodiesOverride(std::nullopt);
    }
}

bool PrimitiveCommand::accept() {
    auto* d = m_host.activeDocument();
    if (!d) {
        return true;
    }
    QScopedValueRollback guard(m_busy, true);
    auto& panel = m_host.panel();
    for (auto* group : panel.findChildren<PanelGroup*>()) {
        if (group->isHidden()) {
            continue; // previous groups awaiting deletion after a change of path or units
        }
        for (auto* field : group->findChildren<LengthField*>()) {
            if (field->property("invalid").toBool()) {
                panel.setMessage(tr("Enter a valid length in the highlighted field."));
                group->setExpanded(true);
                field->setFocus();
                field->selectAll();
                return false;
            }
        }
    }
    if (const auto error = kernel::primitiveSizeError(m_params); !error.empty()) {
        panel.setMessage(tr("Check the sizes. %1").arg(QString::fromStdString(error)));
        return false;
    }
    QString why;
    const QString action = m_editing.isNull() ? tr("New %1").arg(title()) : tr("Edit %1").arg(title());
    d->transact(action, [this](doc::PartModel& m) {
        apply(m);
        return true;
    }, [&](const doc::PartModel& m) {
        const auto* f = m.feature(m_id);
        if (f->state == doc::FeatureState::Error) {
            why = f->message;
            return false;
        }
        return true;
    });
    if (!why.isEmpty()) {
        m_host.panel().setMessage(why);
        return false;
    }
    finish();
    return true;
}

void PrimitiveCommand::cancel() { finish(); }

// The seven tools on two rows, with the last one still open for sizing.
void MainWindow::runPrimitiveDemo() {
    auto* d = activeDocument();
    if (!d) {
        return;
    }
    const auto place = [this](Kind kind, double x, double y, QUuid path = {}) {
        doc::PrimitiveParams p;
        p.kind = kind;
        p.plane.standard = 1;
        p.x = x;
        p.y = y;
        p.merge = false;
        p.path = path;
        if (kind == Kind::Box) {
            p.width = 30;
            p.depth = 24;
        } else if (kind == Kind::Cylinder || kind == Kind::Sphere) {
            p.diameter = 26;
        } else if (kind == Kind::Pipe) {
            p.wall = 1.5;
        } else if (kind == Kind::Spring) {
            p.turns = 6;
        }
        startCommand(std::make_unique<PrimitiveCommand>(*this, kind));
        if (auto* cmd = dynamic_cast<PrimitiveCommand*>(m_command.get())) {
            cmd->setParams(p);
            if (kind != Kind::Spring) {
                finishCommand(true);
            }
        }
    };
    place(Kind::Box, -63, -13);
    place(Kind::Cylinder, -31, 19);
    place(Kind::Cone, 1, 51);
    place(Kind::Sphere, -17, -67);
    place(Kind::Torus, 15, -35);
    doc::SketchFeature s;
    s.plane = doc::standardPlane(1);
    s.name = tr("Bend");
    s.sketch.addLine(23, 67, 23, 81);
    s.sketch.addArc(35, 81, 35, 93, 23, 81);
    s.sketch.addLine(35, 93, 49, 93);
    d->transact(tr("Pipe path"), [&](doc::PartModel& m) {
        m.sketches.push_back(s);
        return true;
    });
    place(Kind::Pipe, 0, 0, s.id);
    place(Kind::Spring, 47, -3);
    m_activeView->viewer()->setStandardView(render::StandardView::Isometric);
}

} // namespace bl::ui
