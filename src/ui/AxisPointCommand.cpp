#include "ui/AxisPointCommand.h"

#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "kernel/Naming.h"
#include "ui/DocumentView.h"
#include "ui/PlaneCommand.h"
#include "ui/PropertyPanel.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepBndLib.hxx>
#include <BRep_Tool.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <NCollection_List.hxx>
#include <TopExp.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>

#include <QComboBox>
#include <QLabel>
#include <QSignalBlocker>

namespace bl::ui {
namespace {

const Quantity_Color kPreview(0.96, 0.78, 0.24, Quantity_TOC_sRGB);

QString pointRefText(const doc::PointRef& r, const doc::PartModel& model) {
    if (r.edge) {
        switch (r.at) {
        case doc::PointAt::Start:
        case doc::PointAt::End: return AxisPointCommand::tr("Corner<1>");
        case doc::PointAt::Middle: return AxisPointCommand::tr("Edge<1>, middle");
        case doc::PointAt::Centre: return AxisPointCommand::tr("Edge<1>, centre");
        }
    }
    if (r.face) {
        return AxisPointCommand::tr("Face<1>, centre");
    }
    if (const doc::Feature* f = r.feature.isNull() ? nullptr : model.feature(r.feature)) {
        return f->name;
    }
    return {};
}

} // namespace

AxisPointCommand::AxisPointCommand(CommandHost& host, doc::FeatureType type, const QUuid& editing)
    : InteractiveCommand(host), m_type(type), m_editing(editing) {
    const doc::Document* d = host.activeDocument();
    if (!d) {
        return;
    }
    const doc::PartModel& m = d->model();
    int index = m.rollback >= 0 ? m.rollback : static_cast<int>(m.features.size());
    if (const doc::Feature* f = editing.isNull() ? nullptr : m.feature(editing)) {
        m_axis = f->axis;
        m_point = f->point;
        index = m.featureIndex(editing);
    }
    static const auto empty = std::make_shared<const doc::BuildState>();
    m_before = index > 0 && m.features[static_cast<size_t>(index - 1)].after
                   ? m.features[static_cast<size_t>(index - 1)].after
                   : empty;
}

QString AxisPointCommand::id() const { return isAxis() ? QStringLiteral("features.axis") : QStringLiteral("features.point"); }
QString AxisPointCommand::title() const { return isAxis() ? tr("Axis") : tr("Point"); }
QString AxisPointCommand::iconName() const { return isAxis() ? QStringLiteral("axis") : QStringLiteral("point"); }

void AxisPointCommand::start() {
    buildPanel();
    DocumentView* view = m_host.activeView();
    if (!view) {
        return;
    }
    m_selecting = true;
    view->viewer()->clearSelection();
    view->viewer()->setSelectionFilter(true, true, true);
    if (!m_editing.isNull()) {
        // Show the model as the feature found it, so its edges and faces can be picked.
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

void AxisPointCommand::unitsChanged() {
    if (!m_building && !m_done) {
        buildPanel();
        preview();
    }
}

void AxisPointCommand::buildPanel() {
    m_building = true;
    PropertyPanel& panel = m_host.panel();
    panel.clearContent();
    m_box[0] = m_box[1] = nullptr;
    m_where = nullptr;
    if (isAxis()) {
        buildAxisPanel();
    } else {
        buildPointPanel();
    }
    m_building = false;
    updateBoxes();
}

void AxisPointCommand::buildAxisPanel() {
    PropertyPanel& panel = m_host.panel();
    const doc::PartModel& model = m_host.activeDocument()->model();
    PanelGroup* group = panel.addGroup(tr("Axis"));
    QComboBox* kind = group->addChoice(
        tr("Type"), {tr("Edge, face or default axis"), tr("Where two planes cross"), tr("Through two points")},
        static_cast<int>(m_axis.kind));
    connect(kind, &QComboBox::currentIndexChanged, this, [this](int i) {
        m_axis.kind = static_cast<doc::AxisKind>(std::clamp(i, 0, 2));
        m_activeBox = 0;
        buildPanel();
        preview();
    });

    switch (m_axis.kind) {
    case doc::AxisKind::Reference: {
        panel.setMessage(tr("Click a straight or round edge, or a cylindrical, conical or flat face, in the "
                            "graphics area, or choose a default axis."));
        QStringList names{tr("X axis"), tr("Y axis"), tr("Z axis")};
        m_axisChoices.clear();
        for (int i = 0; i < 3; ++i) {
            doc::AxisRef r;
            r.standard = i;
            m_axisChoices.push_back(r);
        }
        for (const doc::BuiltAxis& a : m_before->axes) {
            const doc::Feature* f = model.feature(a.id);
            if (f && a.id != m_editing) {
                doc::AxisRef r;
                r.feature = a.id;
                m_axisChoices.push_back(r);
                names << f->name;
            }
        }
        names << tr("Picked edge or face");
        int current = static_cast<int>(m_axisChoices.size());
        if (!m_axis.ref.edge && !m_axis.ref.face) {
            current = std::clamp(m_axis.ref.standard, 0, 2);
            for (size_t i = 3; i < m_axisChoices.size(); ++i) {
                if (!m_axis.ref.feature.isNull() && m_axisChoices[i].feature == m_axis.ref.feature) {
                    current = static_cast<int>(i);
                }
            }
        }
        QComboBox* along = group->addChoice(tr("Along"), names, current);
        connect(along, &QComboBox::currentIndexChanged, this, [this](int i) {
            if (i >= 0 && i < static_cast<int>(m_axisChoices.size())) {
                m_axis.ref = m_axisChoices[static_cast<size_t>(i)];
                updateBoxes();
                preview();
            }
        });
        m_box[0] = group->addSelectionBox(tr("Edge or face"), 1);
        auto drop = [this] {
            m_axis.ref = {};
            buildPanel();
            preview();
        };
        connect(m_box[0], &SelectionBox::clearRequested, this, drop);
        connect(m_box[0], &SelectionBox::removeRequested, this, drop);
        break;
    }
    case doc::AxisKind::TwoPlanes: {
        panel.setMessage(tr("Choose two planes that are not parallel: the axis is where they cross."));
        const doc::PlaneRef* refs[2] = {&m_axis.plane1, &m_axis.plane2};
        for (int k = 0; k < 2; ++k) {
            const PlaneChoices choices = planeChoices(model, *m_before, *refs[k]);
            m_planeChoices[k] = choices.refs;
            QComboBox* combo = group->addChoice(k == 0 ? tr("First plane") : tr("Second plane"), choices.names,
                                                choices.current);
            connect(combo, &QComboBox::currentIndexChanged, this, [this, k](int i) {
                if (i >= 0 && i < static_cast<int>(m_planeChoices[k].size())) {
                    (k == 0 ? m_axis.plane1 : m_axis.plane2) = m_planeChoices[k][static_cast<size_t>(i)];
                    preview();
                }
            });
        }
        break;
    }
    case doc::AxisKind::TwoPoints: {
        panel.setMessage(tr("Click two corners, or round edges for their centres, in the graphics area."));
        for (int k = 0; k < 2; ++k) {
            m_box[k] = group->addSelectionBox(k == 0 ? tr("First point") : tr("Second point"), 1);
            connect(m_box[k], &SelectionBox::activated, this, [this, k] {
                m_activeBox = k;
                updateBoxes();
            });
            auto drop = [this, k] {
                (k == 0 ? m_axis.point1 : m_axis.point2) = {};
                m_activeBox = k;
                updateBoxes();
                preview();
            };
            connect(m_box[k], &SelectionBox::clearRequested, this, drop);
            connect(m_box[k], &SelectionBox::removeRequested, this, drop);
        }
        break;
    }
    }
}

void AxisPointCommand::buildPointPanel() {
    PropertyPanel& panel = m_host.panel();
    PanelGroup* group = panel.addGroup(tr("Point"));
    QComboBox* kind = group->addChoice(tr("Type"), {tr("Picked on the model"), tr("Coordinates")},
                                       static_cast<int>(m_point.kind));
    connect(kind, &QComboBox::currentIndexChanged, this, [this](int i) {
        m_point.kind = i == 1 ? doc::PointKind::Coordinates : doc::PointKind::Reference;
        buildPanel();
        preview();
    });
    if (m_point.kind == doc::PointKind::Coordinates) {
        panel.setMessage(tr("Type where the point goes."));
        double* values[3] = {&m_point.x, &m_point.y, &m_point.z};
        const QString labels[3] = {tr("X"), tr("Y"), tr("Z")};
        for (int k = 0; k < 3; ++k) {
            LengthField* field = group->addLength(labels[k], *values[k], m_host.units());
            field->setRange(-1e5, 1e5);
            connect(field, &LengthField::valueChanged, this, [this, k](double mm) {
                (k == 0 ? m_point.x : k == 1 ? m_point.y : m_point.z) = mm;
                preview();
            });
        }
        return;
    }
    panel.setMessage(tr("Click a corner, an edge or a face in the graphics area."));
    m_box[0] = group->addSelectionBox(tr("Corner, edge or face"), 1);
    auto drop = [this] {
        m_point.ref = {};
        buildPanel();
        preview();
    };
    connect(m_box[0], &SelectionBox::clearRequested, this, drop);
    connect(m_box[0], &SelectionBox::removeRequested, this, drop);
    if (m_point.ref.edge && (m_point.ref.at == doc::PointAt::Middle || m_point.ref.at == doc::PointAt::Centre)) {
        QComboBox* at = group->addChoice(tr("On the edge"), {tr("Middle"), tr("Centre")},
                                         m_point.ref.at == doc::PointAt::Centre ? 1 : 0);
        at->setToolTip(tr("The centre is for round edges"));
        connect(at, &QComboBox::currentIndexChanged, this, [this](int i) {
            m_point.ref.at = i == 1 ? doc::PointAt::Centre : doc::PointAt::Middle;
            updateBoxes();
            preview();
        });
    }
}

void AxisPointCommand::updateBoxes() {
    const doc::PartModel& model = m_host.activeDocument()->model();
    if (isAxis()) {
        if (m_axis.kind == doc::AxisKind::Reference && m_box[0]) {
            m_box[0]->setEntries(m_axis.ref.edge   ? QStringList{tr("Edge<1>")}
                                 : m_axis.ref.face ? QStringList{tr("Face<1>")}
                                                   : QStringList{});
            m_box[0]->setActive(true);
        } else if (m_axis.kind == doc::AxisKind::TwoPoints) {
            const doc::PointRef* refs[2] = {&m_axis.point1, &m_axis.point2};
            for (int k = 0; k < 2; ++k) {
                if (m_box[k]) {
                    const QString text = pointRefText(*refs[k], model);
                    m_box[k]->setEntries(text.isEmpty() ? QStringList{} : QStringList{text});
                    m_box[k]->setActive(k == m_activeBox);
                }
            }
        }
    } else if (m_box[0]) {
        const QString text = pointRefText(m_point.ref, model);
        m_box[0]->setEntries(text.isEmpty() ? QStringList{} : QStringList{text});
        m_box[0]->setActive(true);
    }
}

void AxisPointCommand::setAxis(const doc::AxisParams& params) {
    m_axis = params;
    buildPanel();
    preview();
}

void AxisPointCommand::setPoint(const doc::PointParams& params) {
    m_point = params;
    buildPanel();
    preview();
}

std::optional<doc::PointRef> AxisPointCommand::pointRefFor(const doc::BuiltBody& body, const TopoDS_Shape& shape) const {
    doc::PointRef r;
    switch (shape.ShapeType()) {
    case TopAbs_VERTEX: {
        // A corner: the end of one of its edges, found again by that edge and the end nearest
        // where it was.
        NCollection_IndexedDataMap<TopoDS_Shape, NCollection_List<TopoDS_Shape>, TopTools_ShapeMapHasher> map;
        TopExp::MapShapesAndAncestors(body.shape.shape, TopAbs_VERTEX, TopAbs_EDGE, map);
        const int index = map.FindIndex(shape);
        if (index == 0) {
            return std::nullopt;
        }
        const gp_Pnt p = BRep_Tool::Pnt(TopoDS::Vertex(shape));
        for (const TopoDS_Shape& e : map.FindFromIndex(index)) {
            const TopoDS_Edge edge = TopoDS::Edge(e);
            if (BRep_Tool::Degenerated(edge)) {
                continue;
            }
            const kernel::EdgeRef ref = kernel::edgeReferenceTo(body.shape, edge);
            if (ref.name().empty()) {
                continue;
            }
            BRepAdaptor_Curve curve(edge);
            r.edge = ref;
            r.at = curve.Value(curve.FirstParameter()).Distance(p) <= curve.Value(curve.LastParameter()).Distance(p)
                       ? doc::PointAt::Start
                       : doc::PointAt::End;
            r.hint = {p.X(), p.Y(), p.Z()};
            return r;
        }
        return std::nullopt;
    }
    case TopAbs_EDGE: {
        const TopoDS_Edge edge = TopoDS::Edge(shape);
        BRepAdaptor_Curve curve(edge);
        r.edge = kernel::edgeReferenceTo(body.shape, edge);
        r.at = curve.GetType() == GeomAbs_Circle || curve.GetType() == GeomAbs_Ellipse ? doc::PointAt::Centre
                                                                                       : doc::PointAt::Middle;
        return r;
    }
    case TopAbs_FACE: r.face = kernel::referenceTo(body.shape, TopoDS::Face(shape)); return r;
    default: return std::nullopt;
    }
}

bool AxisPointCommand::pickShape(const QUuid& bodyId, const TopoDS_Shape& shape) {
    const doc::BuiltBody* body = nullptr;
    for (const doc::BuiltBody& b : m_before->bodies) {
        if (b.id == bodyId) {
            body = &b;
        }
    }
    if (!body || shape.IsNull()) {
        return false;
    }
    QString why;
    if (isAxis() && m_axis.kind == doc::AxisKind::Reference) {
        doc::AxisRef r;
        if (shape.ShapeType() == TopAbs_EDGE) {
            r.edge = kernel::edgeReferenceTo(body->shape, TopoDS::Edge(shape));
        } else if (shape.ShapeType() == TopAbs_FACE) {
            r.face = kernel::referenceTo(body->shape, TopoDS::Face(shape));
        } else {
            m_host.showStatus(tr("Pick an edge or a face, or choose Through two points for corners."), 6000);
            return false;
        }
        if (!doc::resolveAxis(r, *m_before, &why)) {
            m_host.showStatus(why, 6000);
            return false;
        }
        m_axis.ref = r;
        buildPanel();
        preview();
        return true;
    }
    if (isAxis() && m_axis.kind == doc::AxisKind::TwoPlanes) {
        m_host.showStatus(tr("Choose the two planes in the panel."), 6000);
        return false;
    }
    const std::optional<doc::PointRef> r = pointRefFor(*body, shape);
    if (!r || !doc::resolvePoint(*r, *m_before, &why)) {
        m_host.showStatus(why.isEmpty() ? tr("That gives no point: pick a corner, an edge or a face.") : why, 6000);
        return false;
    }
    if (isAxis()) {
        (m_activeBox == 0 ? m_axis.point1 : m_axis.point2) = *r;
        m_activeBox = m_activeBox == 0 && !m_axis.point2.isSet() ? 1 : m_activeBox;
        updateBoxes();
    } else {
        m_point.ref = *r;
        buildPanel();
    }
    preview();
    return true;
}

void AxisPointCommand::selectionChanged() {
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

doc::PartModel AxisPointCommand::applied(QUuid* featureId) const {
    const doc::Document* d = m_host.activeDocument();
    doc::PartModel next = d->model();
    *featureId = {};
    if (!m_editing.isNull()) {
        if (doc::Feature* f = next.feature(m_editing)) {
            f->axis = m_axis;
            f->point = m_point;
            *featureId = f->id;
        }
    } else {
        doc::Feature f;
        f.type = m_type;
        f.name = isAxis() ? tr("Axis%1").arg(++next.axisCount) : tr("Point%1").arg(++next.pointCount);
        f.axis = m_axis;
        f.point = m_point;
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

void AxisPointCommand::preview() {
    DocumentView* view = m_host.activeView();
    if (!view || m_building || m_done) {
        return;
    }
    view->viewer()->clearTemporary();
    QString why;
    Bnd_Box box;
    for (const doc::BuiltBody& b : m_before->bodies) {
        BRepBndLib::Add(b.shape.shape, box);
    }
    if (isAxis()) {
        const std::optional<gp_Ax1> axis = doc::axisOf(m_axis, *m_before, &why);
        showPreviewMessage(why);
        if (axis) {
            view->viewer()->showTemporary(axisLine(*axis, box, kPreview));
        }
    } else {
        const std::optional<gp_Pnt> point = doc::pointOf(m_point, *m_before, &why);
        showPreviewMessage(m_point.kind == doc::PointKind::Reference && !m_point.ref.isSet() ? QString() : why);
        if (point) {
            view->viewer()->showTemporary(pointMarker(*point, kPreview));
        }
    }
}

void AxisPointCommand::finish() {
    m_done = true;
    if (DocumentView* view = m_host.activeView()) {
        view->viewer()->clearTemporary();
        m_selecting = true;
        view->viewer()->clearSelection();
        view->setBodiesOverride(std::nullopt);
    }
}

bool AxisPointCommand::accept() {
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

void AxisPointCommand::cancel() { finish(); }

} // namespace bl::ui
