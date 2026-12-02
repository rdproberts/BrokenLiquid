#include "ui/DraftCommand.h"

#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "kernel/Naming.h"
#include "ui/DocumentView.h"
#include "ui/PropertyPanel.h"

#include <AIS_InteractiveContext.hxx>
#include <AIS_Shape.hxx>
#include <BRep_Builder.hxx>
#include <Prs3d_Drawer.hxx>
#include <Prs3d_LineAspect.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>

#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QSignalBlocker>

#include <algorithm>

namespace bl::ui {
namespace {

Quantity_Color rgb(int r, int g, int b) { return Quantity_Color(r / 255.0, g / 255.0, b / 255.0, Quantity_TOC_sRGB); }

const doc::BuiltBody* bodyIn(const doc::BuildState& state, const QUuid& id) {
    for (const doc::BuiltBody& b : state.bodies) {
        if (b.id == id) {
            return &b;
        }
    }
    return nullptr;
}

Handle(AIS_Shape) overlay(const TopoDS_Shape& shape, const Quantity_Color& fill, const Quantity_Color& edges) {
    Handle(AIS_Shape) s = new AIS_Shape(shape);
    s->SetColor(fill);
    s->SetDisplayMode(AIS_Shaded);
    s->Attributes()->SetFaceBoundaryDraw(true);
    s->Attributes()->SetFaceBoundaryAspect(new Prs3d_LineAspect(edges, Aspect_TOL_SOLID, 1.0));
    return s;
}

} // namespace

DraftCommand::DraftCommand(CommandHost& host, const QUuid& editing) : InteractiveCommand(host), m_editing(editing) {
    const doc::Document* d = host.activeDocument();
    if (!d) {
        return;
    }
    const doc::PartModel& m = d->model();
    int index = m.rollback >= 0 ? m.rollback : static_cast<int>(m.features.size());
    if (const doc::Feature* f = editing.isNull() ? nullptr : m.feature(editing)) {
        m_params = f->draft;
        index = m.featureIndex(editing);
    }
    static const auto empty = std::make_shared<const doc::BuildState>();
    m_before = index > 0 && m.features[static_cast<size_t>(index - 1)].after
                   ? m.features[static_cast<size_t>(index - 1)].after
                   : empty;
}

void DraftCommand::start() {
    buildPanel();
    DocumentView* view = m_host.activeView();
    if (!view) {
        return;
    }
    render::OcctViewer* viewer = view->viewer();
    // Faces picked before the command started are the faces to tilt; anything else is dropped.
    std::vector<render::OcctViewer::Pick> keep;
    for (const auto& pick : viewer->selection()) {
        if (!pick.shape.IsNull() && pick.shape.ShapeType() == TopAbs_FACE) {
            keep.push_back(pick);
        }
    }
    m_selecting = true;
    viewer->clearSelection();
    viewer->setSelectionFilter(true, false, false);
    viewer->setAdditivePicking(true);
    int lost = 0;
    if (!m_editing.isNull()) {
        // Show the model as the feature found it and pick its faces again.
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
        std::vector<const kernel::NamedShape*> shapes;
        for (const doc::BuiltBody& b : m_before->bodies) {
            shapes.push_back(&b.shape);
        }
        const auto pickAgain = [&](const kernel::FaceRef& ref) -> std::optional<Pick> {
            const kernel::Resolved r = kernel::resolve(shapes, ref);
            if (r.status == kernel::RefStatus::Missing) {
                return std::nullopt;
            }
            for (const doc::BuiltBody& b : m_before->bodies) {
                if (std::any_of(b.shape.faces.begin(), b.shape.faces.end(),
                                [&](const auto& named) { return named.first.IsSame(r.face); })) {
                    if (viewer->select(view->objectOf(b.id), r.face)) {
                        return Pick{b.id, r.face};
                    }
                    break;
                }
            }
            return std::nullopt;
        };
        if (!m_params.neutral.isNull()) {
            m_neutral = pickAgain(m_params.neutral);
            lost += m_neutral ? 0 : 1;
        }
        for (const kernel::FaceRef& ref : m_params.faces) {
            if (const std::optional<Pick> pick = pickAgain(ref)) {
                m_faces.push_back(*pick);
            } else {
                ++lost;
            }
        }
        m_pickingNeutral = !m_neutral;
    } else {
        for (const auto& pick : keep) {
            const QUuid body = view->bodyOf(pick.object);
            if (bodyIn(*m_before, body) && viewer->select(pick.object, pick.shape)) {
                m_faces.push_back({body, TopoDS::Face(pick.shape)});
            }
        }
    }
    m_selecting = false;
    setSeeThrough(true);
    updateBoxes();
    preview();
    if (lost > 0) {
        m_host.showStatus(tr("%n face(s) of this feature are gone; pick them again.", nullptr, lost), 8000);
    }
}

void DraftCommand::unitsChanged() {
    if (!m_building) {
        buildPanel();
        updateBoxes();
    }
}

void DraftCommand::buildPanel() {
    m_building = true;
    PropertyPanel& panel = m_host.panel();
    panel.clearContent();
    panel.setMessage(tr("Click the neutral plane, a flat face that stays where it is, then the faces to tilt. "
                        "Click a face again to drop it."));

    PanelGroup* plane = panel.addGroup(tr("Neutral Plane"));
    m_neutralBox = plane->addSelectionBox(tr("Flat face"), 1);
    connect(m_neutralBox, &SelectionBox::activated, this, [this] { setPickingNeutral(true); });
    const auto dropNeutral = [this] {
        if (m_neutral) {
            const Pick pick = *m_neutral;
            m_pickingNeutral = true;
            drop(pick);
            m_neutral.reset();
            updateBoxes();
            preview();
        }
    };
    connect(m_neutralBox, &SelectionBox::clearRequested, this, dropNeutral);
    connect(m_neutralBox, &SelectionBox::removeRequested, this, dropNeutral);

    PanelGroup* items = panel.addGroup(tr("Faces to Draft"));
    m_facesBox = items->addSelectionBox(tr("Faces"), 4);
    connect(m_facesBox, &SelectionBox::activated, this, [this] { setPickingNeutral(false); });
    connect(m_facesBox, &SelectionBox::clearRequested, this, [this] {
        for (const Pick& pick : std::vector<Pick>(m_faces)) {
            drop(pick);
        }
        m_faces.clear();
        updateBoxes();
        preview();
    });
    connect(m_facesBox, &SelectionBox::removeRequested, this, [this](int row) {
        if (row >= 0 && row < static_cast<int>(m_faces.size())) {
            drop(m_faces[static_cast<size_t>(row)]);
            m_faces.erase(m_faces.begin() + row);
            updateBoxes();
            preview();
        }
    });

    PanelGroup* params = panel.addGroup(tr("Parameters"));
    m_angle = new QDoubleSpinBox;
    m_angle->setRange(0.01, 89.0);
    m_angle->setDecimals(std::clamp(m_host.units().angleDecimals, 0, 4));
    m_angle->setSuffix(QStringLiteral("°"));
    m_angle->setValue(m_params.angle);
    params->addRow(tr("Angle"), m_angle);
    connect(m_angle, &QDoubleSpinBox::valueChanged, this, [this](double degrees) { setAngle(degrees); });
    m_reverse = params->addCheck(tr("Reverse direction"), m_params.reverse);
    m_reverse->setToolTip(tr("Tilt the faces the other way, so the body gets wider away from the neutral plane"));
    connect(m_reverse, &QCheckBox::toggled, this, [this](bool on) { setReverse(on); });
    m_building = false;
}

void DraftCommand::updateBoxes() {
    if (!m_neutralBox || !m_facesBox) {
        return;
    }
    m_neutralBox->setEntries(m_neutral ? QStringList{tr("Face<1>")} : QStringList{});
    QStringList entries;
    for (size_t i = 0; i < m_faces.size(); ++i) {
        entries << tr("Face<%1>").arg(i + 1);
    }
    m_facesBox->setEntries(entries);
    m_neutralBox->setActive(m_pickingNeutral);
    m_facesBox->setActive(!m_pickingNeutral);
}

void DraftCommand::setPickingNeutral(bool neutral) {
    m_pickingNeutral = neutral;
    updateBoxes();
}

void DraftCommand::setAngle(double degrees) {
    if (degrees <= 0.0) {
        return;
    }
    m_params.angle = degrees;
    if (m_angle && m_angle->value() != degrees) {
        const QSignalBlocker block(m_angle);
        m_angle->setValue(degrees);
    }
    preview();
}

void DraftCommand::setReverse(bool reverse) {
    m_params.reverse = reverse;
    if (m_reverse && m_reverse->isChecked() != reverse) {
        const QSignalBlocker block(m_reverse);
        m_reverse->setChecked(reverse);
    }
    preview();
}

bool DraftCommand::pickFace(const QUuid& body, const TopoDS_Face& face) {
    DocumentView* view = m_host.activeView();
    return view && view->viewer()->select(view->objectOf(body), face);
}

void DraftCommand::drop(const Pick& pick) {
    DocumentView* view = m_host.activeView();
    if (!view) {
        return;
    }
    const std::vector<render::OcctViewer::Pick> picks = view->viewer()->selection();
    for (size_t i = 0; i < picks.size(); ++i) {
        if (view->bodyOf(picks[i].object) == pick.body && picks[i].shape.IsSame(pick.face)) {
            const bool was = m_selecting;
            m_selecting = true; // the caller updates the lists itself
            view->viewer()->deselect(static_cast<int>(i));
            m_selecting = was;
            return;
        }
    }
}

void DraftCommand::selectionChanged() {
    if (m_selecting) {
        return;
    }
    DocumentView* view = m_host.activeView();
    if (!view || !m_facesBox) {
        return;
    }
    std::vector<Pick> now;
    for (const auto& pick : view->viewer()->selection()) {
        if (pick.shape.IsNull() || pick.shape.ShapeType() != TopAbs_FACE) {
            continue;
        }
        const QUuid body = view->bodyOf(pick.object);
        if (bodyIn(*m_before, body)) {
            now.push_back({body, TopoDS::Face(pick.shape)});
        }
    }
    const auto picked = [&](const Pick& p) { return std::find(now.begin(), now.end(), p) != now.end(); };
    // Picks taken away (a face clicked again).
    if (m_neutral && !picked(*m_neutral)) {
        m_neutral.reset();
        m_pickingNeutral = true;
    }
    std::erase_if(m_faces, [&](const Pick& p) { return !picked(p); });
    // New picks go to the active box; the neutral plane takes one flat face, then the faces box takes over.
    std::vector<Pick> dropped;
    for (const Pick& p : now) {
        if ((m_neutral && *m_neutral == p) || std::find(m_faces.begin(), m_faces.end(), p) != m_faces.end()) {
            continue;
        }
        if (m_pickingNeutral) {
            if (!kernel::planeOfFace(p.face)) {
                m_host.showStatus(tr("The neutral plane must be a flat face."), 6000);
                dropped.push_back(p);
                continue;
            }
            if (m_neutral) {
                dropped.push_back(*m_neutral);
            }
            m_neutral = p;
            m_pickingNeutral = false;
        } else {
            m_faces.push_back(p);
        }
    }
    for (const Pick& p : dropped) {
        drop(p);
    }
    updateBoxes();
    preview();
}

doc::DraftParams DraftCommand::params() const {
    doc::DraftParams p = m_params;
    p.neutral = {};
    p.faces.clear();
    if (m_neutral) {
        if (const doc::BuiltBody* b = bodyIn(*m_before, m_neutral->body)) {
            p.neutral = kernel::referenceTo(b->shape, m_neutral->face);
        }
    }
    for (const Pick& pick : m_faces) {
        if (const doc::BuiltBody* b = bodyIn(*m_before, pick.body)) {
            p.faces.push_back(kernel::referenceTo(b->shape, pick.face));
        }
    }
    return p;
}

doc::PartModel DraftCommand::applied(QUuid* featureId) const {
    const doc::Document* d = m_host.activeDocument();
    doc::PartModel next = d->model();
    *featureId = {};
    if (!m_editing.isNull()) {
        if (doc::Feature* f = next.feature(m_editing)) {
            f->draft = params();
            *featureId = f->id;
        }
    } else {
        doc::Feature f;
        f.type = doc::FeatureType::Draft;
        f.name = tr("Draft%1").arg(++next.draftCount);
        f.draft = params();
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

void DraftCommand::setSeeThrough(bool on) {
    DocumentView* view = m_host.activeView();
    if (!view) {
        return;
    }
    const Handle(AIS_InteractiveContext)& ctx = view->viewer()->context();
    for (const doc::BuiltBody& b : m_before->bodies) {
        const Handle(AIS_InteractiveObject) object = view->objectOf(b.id);
        if (object.IsNull()) {
            continue;
        }
        if (on) {
            ctx->SetTransparency(object, 0.7, false);
        } else {
            ctx->UnsetTransparency(object, false);
        }
    }
    view->viewer()->redraw();
}

void DraftCommand::preview() {
    DocumentView* view = m_host.activeView();
    const doc::Document* d = m_host.activeDocument();
    if (!view || !d || m_building) {
        return;
    }
    view->viewer()->clearTemporary();
    if (m_neutral) {
        view->viewer()->showTemporary(overlay(m_neutral->face, rgb(70, 130, 220), rgb(30, 70, 150)));
    }
    if (!m_neutral || m_faces.empty()) {
        return;
    }
    QUuid id;
    const doc::PartModel next = applied(&id);
    const doc::Feature* f = next.feature(id);
    if (!f) {
        return;
    }
    if (f->state == doc::FeatureState::Error) {
        m_host.showStatus(f->message, 6000);
        return;
    }
    if (!f->message.isEmpty()) {
        m_host.showStatus(f->message, 6000);
    }
    // The tilted faces (they keep their names) in yellow, inside or around the see-through bodies.
    std::vector<const kernel::NamedShape*> shapes;
    for (const doc::BuiltBody& b : f->after->bodies) {
        shapes.push_back(&b.shape);
    }
    BRep_Builder builder;
    TopoDS_Compound faces;
    builder.MakeCompound(faces);
    for (const kernel::FaceRef& ref : f->draft.faces) {
        const kernel::Resolved r = kernel::resolve(shapes, ref);
        if (r.status != kernel::RefStatus::Missing) {
            builder.Add(faces, r.face);
        }
    }
    view->viewer()->showTemporary(overlay(faces, rgb(245, 200, 60), rgb(150, 110, 20)));
}

void DraftCommand::finish() {
    if (DocumentView* view = m_host.activeView()) {
        setSeeThrough(false);
        view->viewer()->clearTemporary();
        view->viewer()->setAdditivePicking(false);
        m_selecting = true; // the selection belongs to the shown bodies, which may go away
        view->viewer()->clearSelection();
        view->setBodiesOverride(std::nullopt);
    }
}

bool DraftCommand::accept() {
    doc::Document* d = m_host.activeDocument();
    if (!d) {
        return true;
    }
    if (!m_neutral) {
        setPickingNeutral(true);
        m_host.showStatus(tr("Pick the neutral plane: a flat face that stays where it is."), 6000);
        return false;
    }
    if (m_faces.empty()) {
        setPickingNeutral(false);
        m_host.showStatus(tr("Pick the faces to draft."), 6000);
        return false;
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

void DraftCommand::cancel() { finish(); }

} // namespace bl::ui
