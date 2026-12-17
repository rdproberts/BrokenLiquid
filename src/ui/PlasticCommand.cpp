#include "ui/PlasticCommand.h"

#include "bench/BenchModels.h"
#include "doc/Document.h"
#include "doc/HoleTables.h"
#include "doc/Rebuild.h"
#include "kernel/Features.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/PropertyPanel.h"

#include <AIS_Shape.hxx>
#include <BRepTools.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Builder.hxx>
#include <Prs3d_Drawer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <QCheckBox>
#include <QComboBox>
#include <QCursor>
#include <QDoubleSpinBox>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QSpinBox>
#include <spdlog/spdlog.h>

namespace bl::ui {
namespace {
using Kind = doc::PlasticKind;
using Mode = kernel::LipMode;
} // namespace

QString PlasticCommand::label(Kind kind) {
    switch (kind) {
    case Kind::Lip: return tr("Lip and Groove");
    case Kind::Hook: return tr("Snap Hook");
    case Kind::Groove: return tr("Snap Hook Groove");
    case Kind::Boss: return tr("Mounting Boss");
    }
    return {};
}

QString PlasticCommand::icon(Kind kind) {
    return QString::fromLatin1(doc::plasticKeys.at(static_cast<size_t>(kind)));
}

PlasticCommand::PlasticCommand(CommandHost& host, Kind kind, const QUuid& editing)
    : InteractiveCommand(host), m_editing(!editing.isNull()) {
    const auto& m = host.activeDocument()->model();
    m_index = m.rollback < 0 ? static_cast<int>(m.features.size()) : m.rollback;
    if (m_editing) {
        m_feature = *m.feature(editing);
        m_index = m.featureIndex(editing);
    } else {
        m_feature.type = doc::FeatureType::Plastic;
        auto& p = m_feature.plastic;
        p.kind = kind;
        if (kind == Kind::Hook) {
            p.width = 5;
        } else if (kind == Kind::Boss) {
            p.height = 8;
        } else if (kind == Kind::Lip && m.bodies.size() == 2) {
            p.mode = Mode::Pair;
        }
    }
    if (m_index > 0) {
        m_before = m.features[m_index - 1].after;
    }
    if (!m_before) {
        m_before = std::make_shared<doc::BuildState>();
    }
    if (kind == Kind::Groove && !m_editing && !m_before->hooks.empty()) {
        const auto& hook = m_before->hooks.back();
        m_feature.plastic.hook = hook.id;
        for (const auto& b : m_before->bodies) {
            if (b.id != hook.body) {
                m_feature.plastic.target = b.id;
                break;
            }
        }
    }
}

void PlasticCommand::start() {
    auto* view = m_host.activeView();
    auto* viewer = view->viewer();
    {
        QScopedValueRollback guard(m_busy, true);
        if (m_editing) {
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
            viewer->clearSelection();
            view->setBodiesOverride(std::move(bodies));
        }
        buildPanel();
    }
    const auto kind = m_feature.plastic.kind;
    viewer->setSelectionFilter(kind != Kind::Groove, kind == Kind::Lip, false);
    selectionChanged();
    preview();
}

void PlasticCommand::setParams(const doc::PlasticParams& p) {
    m_feature.plastic = p;
    buildPanel();
    preview();
}

void PlasticCommand::unitsChanged() {
    for (auto* field : m_host.panel().findChildren<LengthField*>()) {
        field->setUnits(m_host.units());
    }
}

void PlasticCommand::length(PanelGroup* group, const QString& label, double& value) {
    auto* field = group->addLength(label, value, m_host.units());
    connect(field, &LengthField::valueChanged, this, [this, &value](double mm) {
        value = mm;
        preview();
    });
}

void PlasticCommand::angle(PanelGroup* group, const QString& label, double& value) {
    auto* spin = new QDoubleSpinBox;
    spin->setRange(-360, 360);
    spin->setSuffix(tr("°"));
    spin->setValue(value);
    spin->setKeyboardTracking(false);
    group->addRow(label, spin);
    connect(spin, &QDoubleSpinBox::valueChanged, this, [this, &value](double degrees) {
        value = degrees;
        preview();
    });
}

void PlasticCommand::locations(PanelGroup* group) {
    auto& p = m_feature.plastic;
    if (p.kind == Kind::Boss) {
        const auto& model = m_host.activeDocument()->model();
        auto* sketches = group->addChoice(tr("Centres"), {tr("Picked positions")});
        for (int i = 0; i < m_index; ++i) {
            const auto& f = model.features[i];
            if (f.type == doc::FeatureType::Sketch && !f.suppressed) {
                sketches->addItem(model.featureName(f), f.id);
            }
        }
        if (!p.sketch.isNull()) {
            sketches->setCurrentIndex(sketches->findData(p.sketch));
        }
        connect(sketches, &QComboBox::currentIndexChanged, this, [this, &p, sketches] {
            p.sketch = sketches->currentData().toUuid();
            buildPanel();
            preview();
        });
        if (!p.sketch.isNull()) {
            return;
        }
    }
    auto* box = group->addSelectionBox(tr("Click the face to place a centre"), 3);
    QStringList entries;
    const auto format = [&](double v) {
        return QString::fromStdString(units::formatLength(v, m_host.units()));
    };
    for (const auto& at : p.positions) {
        entries << tr("%1, %2").arg(format(at[0]), format(at[1]));
    }
    box->setEntries(entries);
    connect(box, &SelectionBox::removeRequested, this, [this, &p](int i) {
        if (i >= 0 && i < int(p.positions.size())) {
            p.positions.erase(p.positions.begin() + i);
            buildPanel();
            preview();
        }
    });
    connect(box, &SelectionBox::clearRequested, this, [this, &p] {
        p.positions.clear();
        buildPanel();
        preview();
    });
    auto* x = group->addLength(tr("X"), p.positions.empty() ? 0 : p.positions.back()[0], m_host.units());
    auto* y = group->addLength(tr("Y"), p.positions.empty() ? 0 : p.positions.back()[1], m_host.units());
    auto* update = new QPushButton(tr("Set last position"));
    group->addRow({}, update);
    connect(update, &QPushButton::clicked, this, [this, &p, x, y] {
        if (p.positions.empty()) {
            p.positions.emplace_back();
        }
        p.positions.back() = {x->value(), y->value()};
        buildPanel();
        preview();
    });
    if (p.kind == Kind::Boss) {
        auto* add = new QPushButton(tr("Add position"));
        group->addRow({}, add);
        connect(add, &QPushButton::clicked, this, [this, &p, x, y] {
            p.positions.push_back({x->value(), y->value()});
            buildPanel();
            preview();
        });
    }
}

void PlasticCommand::sizes() {
    auto& p = m_feature.plastic;
    auto* group = m_host.panel().addGroup(tr("Dimensions"));
    if (p.kind == Kind::Lip || p.kind == Kind::Hook) {
        length(group, tr("Width"), p.width);
    }
    if (p.kind == Kind::Lip || p.kind == Kind::Boss) {
        length(group, tr("Height"), p.height);
    }
    if (p.kind == Kind::Lip || p.kind == Kind::Groove) {
        length(group, tr("Clearance"), p.clearance);
        return;
    }
    angle(group, tr("Direction"), p.direction);
    if (p.kind == Kind::Hook) {
        length(group, tr("Length"), p.length);
        length(group, tr("Root thickness"), p.root);
        length(group, tr("Tip thickness"), p.tip);
        length(group, tr("Catch depth"), p.catchDepth);
        angle(group, tr("Catch angle"), p.catchAngle);
        return;
    }
    auto* core = group->addChoice(tr("Centre"), {tr("Hole"), tr("Pin")}, p.pin ? 1 : 0);
    connect(core, &QComboBox::currentIndexChanged, this, [this, &p](int i) {
        p.pin = i == 1;
        buildPanel();
        preview();
    });
    QStringList sizes;
    for (const auto system : {doc::HoleStandard::Metric, doc::HoleStandard::Inch}) {
        for (const auto& s : doc::clearanceSizes(system)) {
            sizes << QString::fromLatin1(s.name);
        }
    }
    auto* size = group->addChoice(tr("Size"), sizes, int(sizes.indexOf(p.size)));
    connect(size, &QComboBox::currentTextChanged, this, [this, &p](const QString& value) {
        p.size = value;
        preview();
    });
    if (p.pin) {
        length(group, tr("Pin height"), p.pinHeight);
    }
    length(group, tr("Base diameter"), p.diameter);
    angle(group, tr("Draft"), p.draft);
    length(group, tr("Root fillet"), p.fillet);
    auto* ribs = m_host.panel().addGroup(tr("Ribs"));
    auto* count = new QSpinBox;
    count->setRange(0, 32);
    count->setValue(p.ribs);
    ribs->addRow(tr("Count"), count);
    connect(count, &QSpinBox::valueChanged, this, [this, &p](int n) {
        p.ribs = n;
        preview();
    });
    length(ribs, tr("Thickness"), p.ribThickness);
    length(ribs, tr("Height"), p.ribHeight);
    auto* walls = ribs->addCheck(tr("Extend to walls"), p.toWalls);
    connect(walls, &QCheckBox::toggled, this, [this, &p](bool on) {
        p.toWalls = on;
        buildPanel();
        preview();
    });
    if (!p.toWalls) {
        length(ribs, tr("Length"), p.ribLength);
    }
}

void PlasticCommand::buildPanel() {
    QScopedValueRollback guard(m_busy, true);
    auto& panel = m_host.panel();
    panel.clearContent();
    auto* group = panel.addGroup(tr("Placement"));
    const auto& model = m_host.activeDocument()->model();
    auto& p = m_feature.plastic;
    if (p.kind == Kind::Groove) {
        m_hint = tr("Choose the hook and the other body. The pocket follows changes to the hook.");
        auto* hooks = group->addChoice(tr("Hook"), {tr("Choose a hook")});
        for (const auto& h : m_before->hooks) {
            if (const auto* f = model.feature(h.id)) {
                hooks->addItem(model.featureName(*f), h.id);
            }
        }
        hooks->setCurrentIndex(std::max(0, hooks->findData(p.hook)));
        connect(hooks, &QComboBox::currentIndexChanged, this, [this, hooks, &p] {
            p.hook = hooks->currentData().toUuid();
            preview();
        });
    } else {
        m_hint = p.kind == Kind::Hook ? tr("Click a flat face at the root. Direction turns the catch from face X.")
                                      : tr("Click a flat face at each centre, or choose a sketch of points.");
        auto* face = group->addSelectionBox(tr("Pick a flat face"), 1);
        face->setActive(p.face.isNull());
        if (!p.face.isNull()) {
            face->setEntries({tr("Support face")});
        }
        connect(face, &SelectionBox::clearRequested, this, [this, &p] {
            p.face = {};
            p.edges.clear();
            p.positions.clear();
            buildPanel();
            preview();
        });
    }
    if (p.kind == Kind::Boss || p.kind == Kind::Hook) {
        locations(group);
    }
    if (p.kind == Kind::Lip) {
        m_hint = tr("Pick a flat face and joined edges. The inside lip sits one width back from the edge.");
        auto* edges = group->addSelectionBox(tr("Pick the parting edges"), 3);
        edges->setActive(!p.face.isNull());
        QStringList entries;
        for (size_t i = 0; i < p.edges.size(); ++i) {
            entries << tr("Edge %1").arg(i + 1);
        }
        edges->setEntries(entries);
        connect(edges, &SelectionBox::clearRequested, this, [this, &p] {
            p.edges.clear();
            buildPanel();
            preview();
        });
        connect(edges, &SelectionBox::removeRequested, this, [this, &p](int n) {
            if (n >= 0 && n < int(p.edges.size())) {
                p.edges.erase(p.edges.begin() + n);
                buildPanel();
                preview();
            }
        });
        auto* loop = new QPushButton(tr("Use outer boundary"));
        loop->setEnabled(!p.face.isNull());
        group->addRow({}, loop);
        connect(loop, &QPushButton::clicked, this, [this, &p] {
            for (const auto& b : m_before->bodies) {
                const auto r = kernel::resolve({&b.shape}, p.face);
                if (r.status == kernel::RefStatus::Exact || r.status == kernel::RefStatus::Ambiguous) {
                    p.edges.clear();
                    for (BRepTools_WireExplorer it(BRepTools::OuterWire(r.face)); it.More(); it.Next()) {
                        p.edges.push_back(kernel::edgeReferenceTo(b.shape, it.Current()));
                    }
                    break;
                }
            }
            buildPanel();
            preview();
        });
        auto* mode = group->addChoice(tr("Make"), {tr("Lip and groove"), tr("Lip only"), tr("Groove only")},
                                      int(p.mode));
        connect(mode, &QComboBox::currentIndexChanged, this, [this, &p](int n) {
            p.mode = static_cast<Mode>(n);
            buildPanel();
            preview();
        });
        auto* outside = group->addCheck(tr("Outside lip"), p.outside);
        connect(outside, &QCheckBox::toggled, this, [this, &p](bool value) {
            p.outside = value;
            preview();
        });
    }
    if (p.kind == Kind::Groove || (p.kind == Kind::Lip && p.mode == Mode::Pair)) {
        auto* target = group->addChoice(tr("Cut body"), {tr("Choose a body")});
        for (const auto& b : m_before->bodies) {
            const auto* body = model.body(b.id);
            target->addItem(body ? body->name : tr("Body %1").arg(target->count()), b.id);
        }
        target->setCurrentIndex(std::max(0, target->findData(p.target)));
        connect(target, &QComboBox::currentIndexChanged, this, [this, &p, target] {
            p.target = target->currentData().toUuid();
            preview();
        });
    }
    sizes();
}

void PlasticCommand::selectionChanged() {
    auto* view = m_host.activeView();
    if (!view || m_busy || m_done) {
        return;
    }
    auto* viewer = view->viewer();
    const auto picks = viewer->selection();
    if (picks.empty()) {
        return;
    }
    auto& p = m_feature.plastic;
    for (const auto& pick : picks) {
        for (const auto& b : m_before->bodies) {
            if (view->bodyOf(pick.object) != b.id || pick.shape.IsNull()) {
                continue;
            }
            if (p.kind == Kind::Groove) {
                p.target = b.id;
            } else if (pick.shape.ShapeType() == TopAbs_FACE) {
                const auto plane = kernel::planeOfFace(pick.shape);
                if (!plane) {
                    m_host.showStatus(tr("Pick a flat face."));
                    continue;
                }
                const auto ref = kernel::referenceTo(b.shape, TopoDS::Face(pick.shape));
                if (ref != p.face) {
                    p.positions.clear();
                    p.edges.clear();
                    p.face = ref;
                }
                if (p.kind == Kind::Lip) {
                    if (m_before->bodies.size() == 2) {
                        p.target = m_before->bodies.front().id == b.id ? m_before->bodies.back().id
                                                                        : m_before->bodies.front().id;
                    }
                } else if (p.sketch.isNull()) {
                    const auto axes = kernel::sketchAxesOnFace(*plane);
                    const auto pos = viewer->mapFromGlobal(QCursor::pos());
                    // A preselected face may have been picked before opening the panel.
                    const auto at = viewer->rect().contains(pos) ? viewer->pointOnPlane(pos, *plane)
                                                                 : std::nullopt;
                    const gp_Vec delta(axes.Location(), at.value_or(ref.signature.centroid));
                    if (p.kind == Kind::Hook) {
                        p.positions.clear();
                    }
                    p.positions.push_back({delta.Dot(gp_Vec(axes.XDirection())), delta.Dot(gp_Vec(axes.YDirection()))});
                }
            } else if (p.kind == Kind::Lip && pick.shape.ShapeType() == TopAbs_EDGE) {
                const auto ref = kernel::edgeReferenceTo(b.shape, TopoDS::Edge(pick.shape));
                if (!std::erase(p.edges, ref)) {
                    p.edges.push_back(ref);
                }
            }
        }
    }
    viewer->clearSelection();
    buildPanel();
    preview();
}

void PlasticCommand::apply(doc::PartModel& m) const {
    if (m_editing) {
        m.feature(m_feature.id)->plastic = m_feature.plastic;
    } else {
        auto f = m_feature;
        const auto index = static_cast<size_t>(f.plastic.kind);
        f.name = tr(doc::plasticNames[index]) + QString::number(++m.plasticCounts[index]);
        m.features.insert(m.features.begin() + m_index, f);
        if (m.rollback >= 0) {
            ++m.rollback;
        }
    }
    if (auto* sk = m.sketch(m_feature.plastic.sketch)) {
        sk->visible = false;
    }
}

void PlasticCommand::preview() {
    auto* view = m_host.activeView();
    if (m_busy || m_done || !view) {
        return;
    }
    QScopedValueRollback guard(m_busy, true);
    view->viewer()->clearTemporary();
    const auto& p = m_feature.plastic;
    if ((p.kind != Kind::Groove && p.face.isNull()) || (p.kind == Kind::Lip && p.edges.empty()) ||
        (p.kind == Kind::Groove && (p.hook.isNull() || p.target.isNull()))) {
        m_host.panel().setMessage(m_hint);
        return;
    }
    const auto& m = m_host.activeDocument()->model();
    auto next = m;
    apply(next);
    next.rollback = m_index + 1;
    next.feature(m_feature.id)->suppressed = false;
    doc::rebuild(next, &m);
    const auto& f = *next.feature(m_feature.id);
    m_host.panel().setMessage(f.message.isEmpty() ? m_hint : f.message);
    if (f.state == doc::FeatureState::Error || !f.after) {
        return;
    }
    BRep_Builder builder;
    TopoDS_Compound faces;
    builder.MakeCompound(faces);
    for (const auto& b : f.after->bodies) {
        builder.Add(faces, kernel::facesNamed(b.shape, doc::namingKey(f.id) + "/"));
    }
    Handle(AIS_Shape) shown = new AIS_Shape(faces);
    shown->SetColor(Quantity_Color(0.96, 0.78, 0.24, Quantity_TOC_sRGB));
    shown->SetDisplayMode(AIS_Shaded);
    shown->Attributes()->SetFaceBoundaryDraw(true);
    view->viewer()->showTemporary(shown);
}

bool PlasticCommand::accept() {
    for (auto* field : m_host.panel().findChildren<LengthField*>()) {
        if (field->isVisible() && field->property("invalid").toBool()) {
            m_host.panel().setMessage(tr("Enter a valid length."));
            field->setFocus();
            return false;
        }
    }
    QScopedValueRollback guard(m_busy, true);
    auto* d = m_host.activeDocument();
    QString why;
    d->transact(
        m_editing ? tr("Edit %1").arg(title()) : tr("New %1").arg(title()),
        [this](doc::PartModel& m) {
            apply(m);
            return true;
        },
        [&](const doc::PartModel& m) {
            const auto& f = *m.feature(m_feature.id);
            if (f.state == doc::FeatureState::Error) {
                why = f.message;
                return false;
            }
            return true;
        });
    if (!why.isEmpty()) {
        m_host.panel().setMessage(why);
        return false;
    }
    cancel();
    return true;
}

void PlasticCommand::cancel() {
    m_done = true;
    if (auto* view = m_host.activeView()) {
        view->viewer()->clearTemporary();
        view->viewer()->clearSelection();
        view->setBodiesOverride(std::nullopt);
    }
}

void MainWindow::runPlasticDemo() {
    auto* d = activeDocument();
    if (!d) {
        return;
    }
    const auto model = bench::plasticHousing();
    if (model.features.size() != 6) {
        return;
    }
    d->transact(tr("Housing base"), [&](doc::PartModel& m) {
        m.sketches = model.sketches;
        m.features.assign(model.features.begin(), model.features.begin() + 2);
        m.sketchCount = m.extrudeCount = 1;
        return true;
    });
    for (size_t i = 2; i < model.features.size(); ++i) {
        const auto& p = model.features[i].plastic;
        startCommand(std::make_unique<PlasticCommand>(*this, p.kind));
        auto* cmd = dynamic_cast<PlasticCommand*>(m_command.get());
        if (!cmd) {
            return;
        }
        cmd->setParams(p);
        finishCommand(true);
        if (m_command) {
            return;
        }
    }
    activeView()->viewer()->fitAll();
    if (bench::allBuilt(d->model()) && d->model().features.back().after->hooks.size() == 2) {
        spdlog::info("part-plastic: built the housing lip, four bosses and two hooks through the panels");
    }
}

} // namespace bl::ui
