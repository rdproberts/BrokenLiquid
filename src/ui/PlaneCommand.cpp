#include "ui/PlaneCommand.h"

#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "kernel/Naming.h"
#include "ui/AxisPointCommand.h"
#include "ui/DocumentView.h"
#include "ui/LengthHandle.h"
#include "ui/PropertyPanel.h"
#include "ui/SketchEditor.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepBndLib.hxx>
#include <TopoDS.hxx>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QSignalBlocker>

#include <algorithm>

namespace bl::ui {

PlaneChoices planeChoices(const doc::PartModel& model, const doc::BuildState& before, const doc::PlaneRef& current,
                          const QUuid& skip) {
    PlaneChoices c;
    for (int i = 0; i < 3; ++i) {
        doc::PlaneRef r;
        r.standard = i;
        c.refs.push_back(r);
        c.names << referencePlaneName(i);
    }
    for (const doc::BuiltPlane& p : before.planes) {
        const doc::Feature* f = model.feature(p.id);
        if (!f || p.id == skip) {
            continue;
        }
        doc::PlaneRef r;
        r.feature = p.id;
        c.refs.push_back(r);
        c.names << f->name;
    }
    if (current.face) {
        c.refs.push_back(current);
        c.names << QObject::tr("Picked face");
    }
    for (size_t i = 0; i < c.refs.size(); ++i) {
        if (c.refs[i] == current) {
            c.current = static_cast<int>(i);
        }
    }
    return c;
}

PlaneCommand::PlaneCommand(CommandHost& host, const QUuid& editing) : InteractiveCommand(host), m_editing(editing) {
    const doc::Document* d = host.activeDocument();
    if (!d) {
        return;
    }
    const doc::PartModel& m = d->model();
    int index = m.rollback >= 0 ? m.rollback : static_cast<int>(m.features.size());
    if (const doc::Feature* f = editing.isNull() ? nullptr : m.feature(editing)) {
        m_params = f->plane;
        index = m.featureIndex(editing);
    }
    static const auto empty = std::make_shared<const doc::BuildState>();
    m_before = index > 0 && m.features[static_cast<size_t>(index - 1)].after
                   ? m.features[static_cast<size_t>(index - 1)].after
                   : empty;
}

void PlaneCommand::start() {
    buildPanel();
    DocumentView* view = m_host.activeView();
    if (!view) {
        return;
    }
    m_selecting = true;
    view->viewer()->clearSelection();
    view->viewer()->setSelectionFilter(true, true, true);
    if (!m_editing.isNull()) {
        // Show the model as the plane found it, so its faces can be picked.
        std::vector<doc::Body> bodies;
        const doc::PartModel& m = m_host.activeDocument()->model();
        for (const doc::BuiltBody& b : m_before->bodies) {
            doc::Body body;
            body.id = b.id;
            body.shape = b.shape.shape;
            body.named = b.shape;
            if (const doc::Body* shown = m.body(b.id)) {
                body.color = shown->color;
                body.visible = shown->visible;
            }
            bodies.push_back(std::move(body));
        }
        view->setBodiesOverride(std::move(bodies));
    }
    m_selecting = false;
    preview();
}

void PlaneCommand::unitsChanged() {
    if (!m_building && !m_done) {
        buildPanel();
        preview();
    }
}

std::vector<doc::PointRef*> PlaneCommand::points() {
    switch (m_params.kind) {
    case doc::PlaneKind::ThreePoints: return {&m_params.point1, &m_params.point2, &m_params.point3};
    case doc::PlaneKind::ParallelAtPoint:
    case doc::PlaneKind::NormalToCurve: return {&m_params.point1};
    default: return {};
    }
}

QComboBox* PlaneCommand::addPlaneChoice(PanelGroup* group, const QString& label, doc::PlaneRef* target, int slot) {
    const PlaneChoices choices = planeChoices(m_host.activeDocument()->model(), *m_before, *target, m_editing);
    m_choices[slot] = choices.refs;
    QComboBox* combo = group->addChoice(label, choices.names, choices.current);
    connect(combo, &QComboBox::currentIndexChanged, this, [this, target, slot](int i) {
        if (i >= 0 && i < static_cast<int>(m_choices[slot].size())) {
            *target = m_choices[slot][static_cast<size_t>(i)];
            m_activePlane = slot == 0 ? 1 : 0;
            preview();
        }
    });
    return combo;
}

void PlaneCommand::addPointBox(PanelGroup* group, const QString& label, doc::PointRef* target, int box) {
    m_box[box] = group->addSelectionBox(label, 1);
    connect(m_box[box], &SelectionBox::activated, this, [this, box] {
        m_activeBox = box;
        updateBoxes();
    });
    auto drop = [this, target, box] {
        *target = {};
        m_activeBox = box;
        buildPanel();
        preview();
    };
    connect(m_box[box], &SelectionBox::clearRequested, this, drop);
    connect(m_box[box], &SelectionBox::removeRequested, this, drop);
}

void PlaneCommand::buildPanel() {
    m_building = true;
    PropertyPanel& panel = m_host.panel();
    panel.clearContent();
    m_distance = nullptr;
    m_angle = nullptr;
    m_box[0] = m_box[1] = m_box[2] = nullptr;

    PanelGroup* group = panel.addGroup(tr("Plane"));
    QComboBox* kind = group->addChoice(tr("Type"),
                                       {tr("At a distance from a plane"), tr("At an angle to a plane"),
                                        tr("Through three points"), tr("Parallel to a plane, through a point"),
                                        tr("Square to an edge"), tr("Midway between two planes")},
                                       static_cast<int>(m_params.kind));
    connect(kind, &QComboBox::currentIndexChanged, this, [this](int i) {
        m_params.kind = static_cast<doc::PlaneKind>(std::clamp(i, 0, 5));
        m_activeBox = 0;
        m_activePlane = 0;
        buildPanel();
        preview();
    });

    switch (m_params.kind) {
    case doc::PlaneKind::Offset:
        panel.setMessage(tr("Choose the plane to start from, or click a flat face in the graphics area. "
                            "Then set how far away the new plane is."));
        addPlaneChoice(group, tr("From"), &m_params.base, 0);
        m_distance = group->addLength(tr("Distance"), m_params.distance, m_host.units());
        m_distance->setRange(0.0, 1e5);
        connect(m_distance, &LengthField::valueChanged, this, [this](double mm) { setDistance(mm); });
        break;
    case doc::PlaneKind::Angle: {
        panel.setMessage(tr("Choose the plane to start from (or click a flat face) and the line to turn it about "
                            "(or click a straight edge along the plane). Then set the angle."));
        addPlaneChoice(group, tr("From"), &m_params.base, 0);
        const doc::PartModel& model = m_host.activeDocument()->model();
        QStringList names{tr("X axis"), tr("Y axis"), tr("Z axis")};
        m_axisChoices.clear();
        for (int i = 0; i < 3; ++i) {
            doc::AxisRef r;
            r.standard = i;
            m_axisChoices.push_back(r);
        }
        for (const doc::BuiltAxis& a : m_before->axes) {
            if (const doc::Feature* f = model.feature(a.id)) {
                doc::AxisRef r;
                r.feature = a.id;
                m_axisChoices.push_back(r);
                names << f->name;
            }
        }
        int current = std::clamp(m_params.axis.standard, 0, 2);
        if (m_params.axis.edge || m_params.axis.face) {
            m_axisChoices.push_back(m_params.axis);
            names << tr("Picked edge");
        }
        for (size_t i = 0; i < m_axisChoices.size(); ++i) {
            if (m_axisChoices[i] == m_params.axis) {
                current = static_cast<int>(i);
            }
        }
        QComboBox* about = group->addChoice(tr("About"), names, current);
        connect(about, &QComboBox::currentIndexChanged, this, [this](int i) {
            if (i >= 0 && i < static_cast<int>(m_axisChoices.size())) {
                m_params.axis = m_axisChoices[static_cast<size_t>(i)];
                preview();
            }
        });
        m_angle = new QDoubleSpinBox;
        m_angle->setRange(-360.0, 360.0);
        m_angle->setDecimals(std::clamp(m_host.units().angleDecimals, 0, 4));
        m_angle->setSuffix(QStringLiteral("°"));
        m_angle->setValue(m_params.angle);
        group->addRow(tr("Angle"), m_angle);
        connect(m_angle, &QDoubleSpinBox::valueChanged, this, [this](double degrees) {
            m_params.angle = degrees;
            preview();
        });
        break;
    }
    case doc::PlaneKind::ThreePoints:
        panel.setMessage(tr("Click three corners, edges (their middle or centre) or faces (their centre) in the "
                            "graphics area. The plane goes through all three."));
        addPointBox(group, tr("First point"), &m_params.point1, 0);
        addPointBox(group, tr("Second point"), &m_params.point2, 1);
        addPointBox(group, tr("Third point"), &m_params.point3, 2);
        break;
    case doc::PlaneKind::ParallelAtPoint:
        panel.setMessage(tr("Choose the plane to be parallel to (or click a flat face), then click a corner or "
                            "an edge for the point it goes through."));
        addPlaneChoice(group, tr("Parallel to"), &m_params.base, 0);
        addPointBox(group, tr("Through the point"), &m_params.point1, 0);
        break;
    case doc::PlaneKind::NormalToCurve: {
        panel.setMessage(tr("Click an edge in the graphics area, then choose where on it the plane goes. The "
                            "plane is square to the edge there."));
        addPointBox(group, tr("Edge"), &m_params.point1, 0);
        const doc::PointAt at = m_params.point1.at;
        QComboBox* where = group->addChoice(tr("At its"), {tr("Start"), tr("Middle"), tr("End")},
                                            at == doc::PointAt::Start ? 0 : at == doc::PointAt::End ? 2 : 1);
        connect(where, &QComboBox::currentIndexChanged, this, [this](int i) {
            doc::PointRef& r = m_params.point1;
            r.at = i == 0 ? doc::PointAt::Start : i == 2 ? doc::PointAt::End : doc::PointAt::Middle;
            if (r.edge && r.at != doc::PointAt::Middle) {
                // The end is kept by where it is now (an edge may run the other way after a rebuild).
                std::vector<const kernel::NamedShape*> shapes;
                for (const doc::BuiltBody& b : m_before->bodies) {
                    shapes.push_back(&b.shape);
                }
                const kernel::ResolvedEdge e = kernel::resolveEdge(shapes, *r.edge);
                if (e.status != kernel::RefStatus::Missing) {
                    BRepAdaptor_Curve curve(e.edge);
                    const gp_Pnt end = curve.Value(i == 0 ? curve.FirstParameter() : curve.LastParameter());
                    r.hint = {end.X(), end.Y(), end.Z()};
                }
            }
            updateBoxes();
            preview();
        });
        break;
    }
    case doc::PlaneKind::MidPlane:
        panel.setMessage(tr("Choose two parallel planes, or click flat faces in the graphics area. The new plane "
                            "is midway between them."));
        addPlaneChoice(group, tr("First plane"), &m_params.base, 0);
        addPlaneChoice(group, tr("Second plane"), &m_params.plane2, 1);
        break;
    }

    const bool offset = m_params.kind == doc::PlaneKind::Offset;
    m_flip = group->addCheck(offset ? tr("Flip side") : tr("Flip normal"), m_params.flip);
    m_flip->setToolTip(offset ? tr("Put the plane on the other side of the one it starts from")
                              : tr("Turn the plane round, so sketches on it face the other way"));
    connect(m_flip, &QCheckBox::toggled, this, [this](bool on) { setFlip(on); });
    m_building = false;
    updateBoxes();
}

void PlaneCommand::updateBoxes() {
    const doc::PartModel& model = m_host.activeDocument()->model();
    const std::vector<doc::PointRef*> refs = points();
    for (size_t k = 0; k < refs.size() && k < 3; ++k) {
        if (!m_box[k]) {
            continue;
        }
        QString text = pointRefText(*refs[k], model);
        if (m_params.kind == doc::PlaneKind::NormalToCurve && refs[k]->edge) {
            text = tr("Edge<1>");
        }
        m_box[k]->setEntries(text.isEmpty() ? QStringList{} : QStringList{text});
        m_box[k]->setActive(static_cast<int>(k) == m_activeBox);
    }
}

void PlaneCommand::setParams(const doc::PlaneParams& params) {
    m_params = params;
    m_activeBox = 0;
    m_activePlane = 0;
    buildPanel();
    preview();
}

void PlaneCommand::setBase(const doc::PlaneRef& base) {
    m_params.base = base;
    buildPanel();
    preview();
}

void PlaneCommand::setDistance(double mm) {
    if (mm < 0.0) {
        return;
    }
    m_params.distance = mm;
    if (m_distance && m_distance->value() != mm) {
        const QSignalBlocker block(m_distance);
        m_distance->setValue(mm);
    }
    preview();
}

void PlaneCommand::setFlip(bool flip) {
    m_params.flip = flip;
    if (m_flip && m_flip->isChecked() != flip) {
        const QSignalBlocker block(m_flip);
        m_flip->setChecked(flip);
    }
    preview();
}

bool PlaneCommand::pickShape(const QUuid& bodyId, const TopoDS_Shape& shape) {
    const doc::BuiltBody* body = nullptr;
    for (const doc::BuiltBody& b : m_before->bodies) {
        if (b.id == bodyId) {
            body = &b;
        }
    }
    if (!body || shape.IsNull()) {
        return false;
    }
    const doc::PlaneKind kind = m_params.kind;
    const bool face = shape.ShapeType() == TopAbs_FACE;
    // A flat face is the plane to start from, except when the plane goes through points.
    if (face && kind != doc::PlaneKind::ThreePoints && kind != doc::PlaneKind::NormalToCurve) {
        if (!kernel::planeOfFace(TopoDS::Face(shape))) {
            m_host.showStatus(tr("Pick a flat face."), 6000);
            return false;
        }
        doc::PlaneRef r;
        r.face = kernel::referenceTo(body->shape, TopoDS::Face(shape));
        if (kind == doc::PlaneKind::MidPlane) {
            (m_activePlane == 0 ? m_params.base : m_params.plane2) = r;
            m_activePlane = m_activePlane == 0 ? 1 : 0;
        } else {
            m_params.base = r;
        }
        buildPanel();
        preview();
        return true;
    }
    QString why;
    switch (kind) {
    case doc::PlaneKind::Offset:
    case doc::PlaneKind::MidPlane: m_host.showStatus(tr("Pick a flat face."), 6000); return false;
    case doc::PlaneKind::Angle: {
        if (shape.ShapeType() != TopAbs_EDGE) {
            m_host.showStatus(tr("Pick a straight edge to turn the plane about, or a flat face to start from."), 6000);
            return false;
        }
        doc::AxisRef r;
        r.edge = kernel::edgeReferenceTo(body->shape, TopoDS::Edge(shape));
        if (BRepAdaptor_Curve(TopoDS::Edge(shape)).GetType() != GeomAbs_Line) {
            m_host.showStatus(tr("Pick a straight edge."), 6000);
            return false;
        }
        m_params.axis = r;
        buildPanel();
        preview();
        return true;
    }
    case doc::PlaneKind::NormalToCurve: {
        std::optional<doc::PointRef> r;
        if (shape.ShapeType() == TopAbs_EDGE) {
            r = doc::PointRef{};
            r->edge = kernel::edgeReferenceTo(body->shape, TopoDS::Edge(shape));
            r->at = doc::PointAt::Middle;
        } else if (shape.ShapeType() == TopAbs_VERTEX) {
            r = pointRefFor(*body, shape); // the end of an edge there
        }
        if (!r || !doc::curveAt(*r, *m_before, &why)) {
            m_host.showStatus(why.isEmpty() ? tr("Pick an edge.") : why, 6000);
            return false;
        }
        m_params.point1 = *r;
        buildPanel();
        preview();
        return true;
    }
    case doc::PlaneKind::ThreePoints:
    case doc::PlaneKind::ParallelAtPoint: {
        const std::optional<doc::PointRef> r = pointRefFor(*body, shape);
        if (!r || !doc::resolvePoint(*r, *m_before, &why)) {
            m_host.showStatus(why.isEmpty() ? tr("That gives no point: pick a corner, an edge or a face.") : why,
                              6000);
            return false;
        }
        const std::vector<doc::PointRef*> refs = points();
        const int box = std::clamp(m_activeBox, 0, static_cast<int>(refs.size()) - 1);
        *refs[static_cast<size_t>(box)] = *r;
        // On to the next empty box.
        for (size_t k = 0; k < refs.size(); ++k) {
            const size_t next = (static_cast<size_t>(box) + 1 + k) % refs.size();
            if (!refs[next]->isSet()) {
                m_activeBox = static_cast<int>(next);
                break;
            }
        }
        updateBoxes();
        preview();
        return true;
    }
    }
    return false;
}

void PlaneCommand::selectionChanged() {
    if (m_selecting) {
        return;
    }
    DocumentView* view = m_host.activeView();
    if (!view) {
        return;
    }
    const std::vector<render::OcctViewer::Pick> picks = view->viewer()->selection();
    if (picks.empty()) {
        return;
    }
    const render::OcctViewer::Pick pick = picks.back();
    // Each pick only says where; the selection is cleared for the next one.
    m_selecting = true;
    view->viewer()->clearSelection();
    m_selecting = false;
    pickShape(view->bodyOf(pick.object), pick.shape);
}

doc::PartModel PlaneCommand::applied(QUuid* featureId) const {
    const doc::Document* d = m_host.activeDocument();
    doc::PartModel next = d->model();
    *featureId = {};
    if (!m_editing.isNull()) {
        if (doc::Feature* f = next.feature(m_editing)) {
            f->plane = m_params;
            *featureId = f->id;
        }
    } else {
        doc::Feature f;
        f.type = doc::FeatureType::Plane;
        f.name = tr("Plane%1").arg(++next.planeCount);
        f.plane = m_params;
        *featureId = f.id;
        if (next.rollback >= 0 && next.rollback <= static_cast<int>(next.features.size())) {
            next.features.insert(next.features.begin() + next.rollback, f);
            ++next.rollback;
        } else {
            next.features.push_back(f);
        }
    }
    doc::rebuild(next, &d->model());
    return next;
}

void PlaneCommand::preview() {
    DocumentView* view = m_host.activeView();
    if (!view || m_building || m_done) {
        return;
    }
    view->viewer()->clearTemporary();
    QString why;
    const std::optional<gp_Ax3> axes = doc::planeOf(m_params, *m_before, &why);
    // Nothing to say while points are still to be picked.
    const std::vector<doc::PointRef*> refs = points();
    const bool waiting = std::any_of(refs.begin(), refs.end(), [](const doc::PointRef* r) { return !r->isSet(); });
    showPreviewMessage(waiting ? QString() : why);
    if (!axes) {
        return;
    }
    Bnd_Box box;
    for (const doc::BuiltBody& b : m_before->bodies) {
        BRepBndLib::Add(b.shape.shape, box);
    }
    Handle(AIS_Shape) square = planeSquare(*axes, box, Quantity_Color(0.96, 0.78, 0.24, Quantity_TOC_sRGB),
                                           Quantity_Color(0.59, 0.43, 0.08, Quantity_TOC_sRGB));
    square->SetTransparency(0.6);
    view->viewer()->showTemporary(square);
    showHandle(*axes, box);
}

void PlaneCommand::showHandle(const gp_Ax3& axes, const Bnd_Box& around) {
    DocumentView* view = m_host.activeView();
    if (m_params.kind != doc::PlaneKind::Offset || !view || !view->viewer()) {
        delete m_handle.data();
        return;
    }
    if (!m_handle || m_handle->viewer() != view->viewer()) {
        connect(lengthHandle(m_handle, *view->viewer(), this), &LengthHandle::dragged, this, [this](int, double mm) {
            setDistance(std::max(0.0, mm));
        });
    }
    // Along the way the distance moves it (Flip: the other way), from where it starts, at the middle of
    // the square that shows it.
    const gp_Vec n = gp_Vec(axes.Direction()) * (m_params.flip ? -1.0 : 1.0);
    gp_Pnt middle = axes.Location();
    double size = 10.0;
    if (!around.IsVoid()) {
        double x0, y0, z0, x1, y1, z1;
        around.Get(x0, y0, z0, x1, y1, z1);
        const gp_Pnt centre((x0 + x1) / 2.0, (y0 + y1) / 2.0, (z0 + z1) / 2.0);
        middle = centre.Translated(-n * gp_Vec(axes.Location(), centre).Dot(n));
        size = std::max(2.0, 0.12 * std::sqrt(around.SquareExtent()));
    }
    m_handle->show(0, gp_Ax1(middle.Translated(-n * m_params.distance), gp_Dir(n)), m_params.distance, size);
}

void PlaneCommand::finish() {
    delete m_handle.data();
    m_done = true;
    if (DocumentView* view = m_host.activeView()) {
        view->viewer()->clearTemporary();
        m_selecting = true;
        view->viewer()->clearSelection();
        view->setBodiesOverride(std::nullopt);
    }
}

bool PlaneCommand::accept() {
    doc::Document* d = m_host.activeDocument();
    if (!d) {
        return true;
    }
    QUuid id;
    doc::PartModel next = applied(&id);
    const doc::Feature* f = next.feature(id);
    if (!f) {
        finish();
        return true;
    }
    if (f->state == doc::FeatureState::Error) {
        m_host.showStatus(f->message, 8000);
        return false;
    }
    finish();
    const QString name = f->name;
    d->transact(m_editing.isNull() ? tr("New %1").arg(name) : tr("Edit %1").arg(name), [&next](doc::PartModel& m) {
        m = next;
        return true;
    });
    m_host.showStatus(m_editing.isNull() ? tr("%1 added.").arg(name) : tr("%1 changed.").arg(name));
    return true;
}

void PlaneCommand::cancel() { finish(); }

} // namespace bl::ui
