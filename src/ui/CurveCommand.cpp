#include "ui/CurveCommand.h"

#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "kernel/Naming.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/PlaneCommand.h"
#include "ui/PropertyPanel.h"

#include <AIS_InteractiveContext.hxx>
#include <AIS_Shape.hxx>
#include <Prs3d_Drawer.hxx>
#include <Prs3d_LineAspect.hxx>
#include <TopoDS.hxx>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QScopedValueRollback>

#include <algorithm>
#include <functional>

#include <spdlog/spdlog.h>

namespace bl::ui {

namespace {

QDoubleSpinBox* angleBox(double min, double max, double value) {
    auto* box = new QDoubleSpinBox;
    box->setRange(min, max);
    box->setDecimals(2);
    box->setSuffix(QStringLiteral("°"));
    box->setKeyboardTracking(false);
    box->setValue(value);
    return box;
}

} // namespace

QString CurveCommand::icon(Kind kind) {
    switch (kind) {
    case Kind::Helix: return QStringLiteral("helix");
    case Kind::Spiral: return QStringLiteral("spiral");
    case Kind::Projected: return QStringLiteral("projected-curve");
    case Kind::Intersection: return QStringLiteral("intersection-curve");
    }
    return QStringLiteral("helix");
}

QString CurveCommand::label(Kind kind) {
    switch (kind) {
    case Kind::Helix: return tr("Helix");
    case Kind::Spiral: return tr("Spiral");
    case Kind::Projected: return tr("Projected Curve");
    case Kind::Intersection: return tr("Intersection Curve");
    }
    return tr("Curve");
}

CurveCommand::CurveCommand(CommandHost& host, Kind kind, const QUuid& selected, const QUuid& editing)
    : InteractiveCommand(host), m_editing(!editing.isNull()) {
    const auto& m = host.activeDocument()->model();
    m_index = m.rollback < 0 ? static_cast<int>(m.features.size()) : m.rollback;
    if (m_editing) {
        m_feature = *m.feature(editing);
        m_index = m.featureIndex(editing);
    } else {
        m_feature.type = doc::FeatureType::Curve;
        m_feature.curve.kind = kind;
        if (kind != Kind::Intersection) {
            // The selected sketch, else the newest before it (for a helix or spiral, the newest
            // with a circle to start on).
            const auto hasCircle = [&m](const QUuid& id) {
                const doc::SketchFeature* s = m.sketch(id);
                return s && std::ranges::any_of(s->sketch.curves(), [](const sketch::Curve& c) {
                    return c.type == sketch::CurveType::Circle;
                });
            };
            const bool coil = kind == Kind::Helix || kind == Kind::Spiral;
            QUuid any;
            for (int i = 0; i < m_index; ++i) {
                const auto& f = m.features[static_cast<size_t>(i)];
                if (f.type != doc::FeatureType::Sketch || f.suppressed) {
                    continue;
                }
                if (f.id == selected) {
                    m_feature.curve.sketch = any = f.id;
                    break;
                }
                any = f.id;
                if (!coil || hasCircle(f.id)) {
                    m_feature.curve.sketch = f.id;
                }
            }
            if (m_feature.curve.sketch.isNull()) {
                m_feature.curve.sketch = any;
            }
        }
        if (kind == Kind::Spiral) {
            m_feature.curve.turns = 3;
        }
    }
    if (m_index > 0) {
        m_before = m.features[static_cast<size_t>(m_index - 1)].after;
    }
    if (!m_before) {
        m_before = std::make_shared<doc::BuildState>();
    }
}

void CurveCommand::start() {
    auto* view = m_host.activeView();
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
            view->viewer()->clearSelection();
            view->setBodiesOverride(std::move(bodies));
        }
        buildPanel();
    }
    const Kind kind = m_feature.curve.kind;
    const bool faces = kind == Kind::Projected || kind == Kind::Intersection;
    view->viewer()->setSelectionFilter(faces, false, false);
    preview();
}

void CurveCommand::unitsChanged() {
    {
        QScopedValueRollback guard(m_busy, true);
        buildPanel();
    }
    preview();
}

std::vector<kernel::FaceRef>& CurveCommand::activeFaces() {
    return m_activeBox == 1 ? m_feature.curve.others : m_feature.curve.faces;
}

void CurveCommand::buildPanel() {
    auto& panel = m_host.panel();
    panel.clearContent();
    m_box[0] = m_box[1] = nullptr;
    doc::CurveParams& p = m_feature.curve;
    const auto& m = m_host.activeDocument()->model();
    const Units& units = m_host.units();

    if (p.kind != Kind::Intersection) {
        m_hint = p.kind == Kind::Helix    ? tr("Draw one circle in the sketch: the helix starts on it and rises along the sketch's normal.")
                 : p.kind == Kind::Spiral ? tr("Draw one circle in the sketch: the spiral starts on it, in the sketch's plane.")
                                          : tr("Pick the faces to project the sketch onto, along the sketch's normal.");
        auto* group = panel.addGroup(tr("Sketch"));
        QStringList names{tr("Choose a sketch")};
        std::vector<QUuid> ids(1);
        int current = 0;
        for (int i = 0; i < m_index; ++i) {
            const auto& f = m.features[static_cast<size_t>(i)];
            if (f.type == doc::FeatureType::Sketch && (!f.suppressed || f.id == p.sketch)) {
                if (f.id == p.sketch) {
                    current = static_cast<int>(ids.size());
                }
                names << m.featureName(f);
                ids.push_back(f.id);
            }
        }
        auto* sketch = group->addChoice(tr("Sketch"), names, current);
        connect(sketch, &QComboBox::currentIndexChanged, this, [this, ids](int i) {
            m_feature.curve.sketch = ids.at(static_cast<size_t>(i));
            preview();
        });
    }

    if (p.kind == Kind::Helix || p.kind == Kind::Spiral) {
        auto* group = panel.addGroup(p.kind == Kind::Helix ? tr("Helix") : tr("Spiral"));
        if (p.kind == Kind::Helix) {
            auto* by = group->addChoice(tr("Defined by"),
                                        {tr("Pitch and turns"), tr("Height and turns"), tr("Height and pitch")},
                                        static_cast<int>(p.by));
            connect(by, &QComboBox::currentIndexChanged, this, [this](int i) {
                // Keep the helix as it is: the value that now follows is worked out from the others.
                doc::CurveParams& c = m_feature.curve;
                const kernel::HelixSizes s = c.sizes();
                c.pitch = s.pitch;
                c.turns = s.turns;
                c.height = s.pitch * s.turns;
                c.by = static_cast<doc::HelixBy>(i);
                {
                    QScopedValueRollback guard(m_busy, true);
                    buildPanel();
                }
                preview();
            });
        }
        if (p.kind == Kind::Spiral || p.by != doc::HelixBy::HeightAndTurns) {
            auto* pitch = group->addLength(tr("Pitch"), p.pitch, units);
            pitch->setStep(0.5);
            pitch->setToolTip(p.kind == Kind::Spiral ? tr("How much further out each turn is; negative winds inwards.")
                                                     : tr("The rise of one turn."));
            connect(pitch, &LengthField::valueChanged, this, [this](double mm) {
                m_feature.curve.pitch = mm;
                preview();
            });
        }
        if (p.kind == Kind::Helix && p.by != doc::HelixBy::PitchAndTurns) {
            auto* height = group->addLength(tr("Height"), p.height, units);
            connect(height, &LengthField::valueChanged, this, [this](double mm) {
                m_feature.curve.height = mm;
                preview();
            });
        }
        if (p.kind == Kind::Spiral || p.by != doc::HelixBy::HeightAndPitch) {
            auto* turns = new QDoubleSpinBox;
            turns->setRange(0.01, 1000);
            turns->setDecimals(3);
            turns->setKeyboardTracking(false);
            turns->setValue(p.turns);
            group->addRow(tr("Turns"), turns);
            connect(turns, &QDoubleSpinBox::valueChanged, this, [this](double value) {
                m_feature.curve.turns = value;
                preview();
            });
        }
        if (p.kind == Kind::Helix) {
            auto* taper = angleBox(-80, 80, p.taper);
            taper->setToolTip(tr("Widens the helix as it rises; negative narrows it."));
            group->addRow(tr("Taper"), taper);
            connect(taper, &QDoubleSpinBox::valueChanged, this, [this](double value) {
                m_feature.curve.taper = value;
                preview();
            });
        }
        auto* startAngle = angleBox(-360, 360, p.startAngle);
        startAngle->setToolTip(tr("Turns the start round from the sketch's x axis."));
        group->addRow(tr("Start angle"), startAngle);
        connect(startAngle, &QDoubleSpinBox::valueChanged, this, [this](double value) {
            m_feature.curve.startAngle = value;
            preview();
        });
        auto* clockwise = group->addCheck(tr("Clockwise"), p.clockwise);
        clockwise->setToolTip(p.kind == Kind::Helix ? tr("A left-handed helix.") : tr("Winds clockwise, seen from above the sketch."));
        connect(clockwise, &QCheckBox::toggled, this, [this](bool on) {
            m_feature.curve.clockwise = on;
            preview();
        });
        if (p.kind == Kind::Helix) {
            auto* reverse = group->addCheck(tr("Reverse direction"), p.reverse);
            connect(reverse, &QCheckBox::toggled, this, [this](bool on) {
                m_feature.curve.reverse = on;
                preview();
            });
        }
        return;
    }

    auto* group = panel.addGroup(tr("Faces"));
    m_box[0] = group->addSelectionBox(tr("Click faces"), 3);
    if (p.kind == Kind::Intersection) {
        m_hint = tr("Pick the faces, then the plane or other faces they meet.");
        const PlaneChoices choices = planeChoices(m, *m_before, p.plane.value_or(doc::PlaneRef{}));
        m_planeChoices = choices.refs;
        QStringList names = choices.names;
        names << tr("Other faces");
        const int current = p.plane ? choices.current : static_cast<int>(m_planeChoices.size());
        auto* with = group->addChoice(tr("Meeting"), names, current);
        connect(with, &QComboBox::currentIndexChanged, this, [this](int i) {
            doc::CurveParams& c = m_feature.curve;
            if (i >= 0 && i < static_cast<int>(m_planeChoices.size())) {
                c.plane = m_planeChoices[static_cast<size_t>(i)];
                c.others.clear();
                m_activeBox = 0;
            } else {
                c.plane.reset();
                m_activeBox = 1;
            }
            {
                QScopedValueRollback guard(m_busy, true);
                buildPanel();
            }
            preview();
        });
        if (!p.plane) {
            m_box[1] = group->addSelectionBox(tr("Click the other faces"), 3);
        }
    }
    for (int k = 0; k < 2; ++k) {
        if (!m_box[k]) {
            continue;
        }
        m_box[k]->setActive(m_activeBox == k);
        connect(m_box[k], &SelectionBox::activated, this, [this, k] {
            m_activeBox = k;
            for (int j = 0; j < 2; ++j) {
                if (m_box[j]) {
                    m_box[j]->setActive(j == k);
                }
            }
        });
        connect(m_box[k], &SelectionBox::clearRequested, this, [this, k] {
            (k == 1 ? m_feature.curve.others : m_feature.curve.faces).clear();
            preview();
        });
        connect(m_box[k], &SelectionBox::removeRequested, this, [this, k](int row) {
            auto& faces = k == 1 ? m_feature.curve.others : m_feature.curve.faces;
            faces.erase(faces.begin() + row);
            preview();
        });
    }
}

void CurveCommand::pick(const kernel::FaceRef& face) {
    auto& faces = activeFaces();
    if (!std::erase(faces, face)) {
        faces.push_back(face);
    }
    preview();
}

void CurveCommand::setParams(const doc::CurveParams& params) {
    m_feature.curve = params;
    {
        QScopedValueRollback guard(m_busy, true);
        buildPanel();
    }
    preview();
}

void CurveCommand::selectionChanged() {
    auto* view = m_host.activeView();
    const Kind kind = m_feature.curve.kind;
    if (!view || m_busy || m_done || (kind != Kind::Projected && kind != Kind::Intersection)) {
        return;
    }
    {
        QScopedValueRollback guard(m_busy, true);
        for (const auto& picked : view->viewer()->selection()) {
            if (picked.shape.IsNull() || picked.shape.ShapeType() != TopAbs_FACE) {
                continue;
            }
            for (const auto& b : m_before->bodies) {
                if (view->bodyOf(picked.object) == b.id) {
                    pick(kernel::referenceTo(b.shape, TopoDS::Face(picked.shape)));
                }
            }
        }
        view->viewer()->clearSelection();
    }
    preview();
}

void CurveCommand::apply(doc::PartModel& m) const {
    if (m_editing) {
        *m.feature(m_feature.id) = m_feature;
    } else {
        auto f = m_feature;
        int& count = m_feature.curve.kind == Kind::Helix    ? m.helixCount
                     : m_feature.curve.kind == Kind::Spiral ? m.spiralCount
                     : m_feature.curve.kind == Kind::Projected ? m.projectedCount
                                                               : m.intersectionCount;
        f.name = title() + QString::number(++count);
        m.features.insert(m.features.begin() + m_index, f);
        if (m.rollback >= 0) {
            ++m.rollback;
        }
    }
    if (auto* sketch = m.sketch(m_feature.curve.sketch)) {
        sketch->visible = false;
    }
}

void CurveCommand::preview() {
    auto* view = m_host.activeView();
    if (m_busy || m_done || !view) {
        return;
    }
    QScopedValueRollback guard(m_busy, true);
    view->viewer()->clearTemporary();
    const doc::CurveParams& p = m_feature.curve;
    for (int k = 0; k < 2; ++k) {
        if (m_box[k]) {
            QStringList names;
            for (size_t i = 0; i < (k == 1 ? p.others : p.faces).size(); ++i) {
                names << tr("Face %1").arg(i + 1);
            }
            m_box[k]->setEntries(names);
        }
    }
    const bool needFaces = p.kind == Kind::Projected || p.kind == Kind::Intersection;
    if ((needFaces && p.faces.empty()) || (p.kind == Kind::Intersection && !p.plane && p.others.empty())) {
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
    for (const doc::BuiltCurve& c : f.after->curves) {
        if (c.id == m_feature.id) {
            const Quantity_Color yellow(0.96, 0.78, 0.24, Quantity_TOC_sRGB);
            Handle(AIS_Shape) shown = new AIS_Shape(c.shape);
            shown->SetColor(yellow);
            shown->Attributes()->SetWireAspect(new Prs3d_LineAspect(yellow, Aspect_TOL_SOLID, 3.0));
            view->viewer()->showTemporary(shown);
        }
    }
}

bool CurveCommand::accept() {
    QScopedValueRollback guard(m_busy, true);
    auto* d = m_host.activeDocument();
    QString why;
    d->transact(m_editing ? tr("Edit %1").arg(title()) : tr("New %1").arg(title()),
                [this](doc::PartModel& m) {
                    apply(m);
                    return true;
                }, [&](const doc::PartModel& m) {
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

void CurveCommand::cancel() {
    m_done = true;
    if (auto* view = m_host.activeView()) {
        view->viewer()->clearTemporary();
        view->viewer()->clearSelection();
        view->setBodiesOverride(std::nullopt);
    }
}

// A helix on a circle, a spring swept along it, then a line projected onto a cylinder and where a
// plane cuts a box: every kind of curve made through its panel.
void MainWindow::runCurveDemo() {
    using Kind = doc::CurveKind;
    auto* d = activeDocument();
    if (!d) {
        return;
    }
    QUuid circle, profile, line;
    QUuid rod;
    d->transact(tr("Curves"), [&](doc::PartModel& m) {
        const auto addSketch = [&](int plane, const auto& draw) {
            auto& sk = m.sketches.emplace_back();
            sk.name = tr("Sketch%1").arg(++m.sketchCount);
            sk.plane = doc::standardPlane(plane);
            draw(sk.sketch);
            auto& entry = m.features.emplace_back();
            entry.type = doc::FeatureType::Sketch;
            entry.id = sk.id;
            return sk.id;
        };
        circle = addSketch(1, [](sketch::Sketch& s) { s.addCircle(0, 0, 10); });
        auto& cylinder = m.features.emplace_back();
        cylinder.type = doc::FeatureType::Primitive;
        cylinder.name = tr("Cylinder%1").arg(++m.primitiveCounts[1]);
        cylinder.primitive.kind = doc::PrimitiveKind::Cylinder;
        cylinder.primitive.x = 60;
        cylinder.primitive.diameter = 20;
        cylinder.primitive.height = 30;
        rod = cylinder.id;
        line = addSketch(1, [](sketch::Sketch& s) { s.addLine(55, -5, 65, -25); }); // across the cylinder, seen from above
        return true;
    });
    const auto make = [&](Kind kind, const doc::CurveParams& params, const std::function<void(CurveCommand&)>& picks) {
        auto command = std::make_unique<CurveCommand>(*this, kind);
        auto* cmd = command.get();
        startCommand(std::move(command));
        if (m_command.get() != cmd) {
            return false;
        }
        cmd->setParams(params);
        if (picks) {
            picks(*cmd);
        }
        finishCommand(true);
        return !m_command && d->model().features.back().type == doc::FeatureType::Curve &&
               d->model().features.back().state != doc::FeatureState::Error;
    };
    doc::CurveParams helix;
    helix.kind = Kind::Helix;
    helix.sketch = circle;
    helix.pitch = 4;
    helix.turns = 5;
    if (!make(Kind::Helix, helix, {})) {
        spdlog::error("demo part-curves: helix refused");
        return;
    }
    const QUuid helixId = d->model().features.back().id;
    d->transact(tr("Spring"), [&](doc::PartModel& m) {
        auto& pipe = m.features.emplace_back();
        pipe.type = doc::FeatureType::Primitive;
        pipe.name = tr("Pipe%1").arg(++m.primitiveCounts[static_cast<size_t>(doc::PrimitiveKind::Pipe)]);
        pipe.primitive.kind = doc::PrimitiveKind::Pipe;
        pipe.primitive.path = helixId;
        pipe.primitive.outerDiameter = 2;
        pipe.primitive.wall = 0;
        pipe.primitive.followPath = true;
        pipe.primitive.merge = false;
        return true;
    });
    if (d->model().features.back().state == doc::FeatureState::Error) {
        spdlog::error("demo part-curves: spring refused: {}", d->model().features.back().message.toStdString());
        return;
    }
    const auto faceOf = [&](const QString& name) -> std::optional<kernel::FaceRef> {
        for (const auto& b : d->model().bodies) {
            const auto faces = b.named.find(doc::namingKey(rod) + "/" + name.toStdString());
            if (!faces.empty()) {
                return kernel::referenceTo(b.named, faces.front());
            }
        }
        return std::nullopt;
    };
    const auto side = faceOf(QStringLiteral("Side"));
    if (!side) {
        spdlog::error("demo part-curves: no cylinder side");
        return;
    }
    doc::CurveParams projected;
    projected.kind = Kind::Projected;
    projected.sketch = line;
    if (!make(Kind::Projected, projected, [&](CurveCommand& c) { c.pick(*side); })) {
        spdlog::error("demo part-curves: projected curve refused");
        return;
    }
    doc::CurveParams cut;
    cut.kind = Kind::Intersection;
    cut.plane = doc::PlaneRef{};
    cut.plane->standard = 1;
    if (!make(Kind::Intersection, cut, [&](CurveCommand& c) { c.pick(*side); })) {
        spdlog::error("demo part-curves: intersection curve refused");
        return;
    }
    spdlog::info("demo part-curves: {} curves, {} bodies", d->model().curves.size(), d->model().bodies.size());
}

} // namespace bl::ui
