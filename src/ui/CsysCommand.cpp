#include "ui/CsysCommand.h"

#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "kernel/Naming.h"
#include "ui/AxisPointCommand.h"
#include "ui/DocumentView.h"
#include "ui/PropertyPanel.h"

#include <BRepBndLib.hxx>
#include <TopoDS.hxx>

#include <QCheckBox>
#include <QComboBox>

namespace bl::ui {
namespace {

const Quantity_Color kPreview(0.96, 0.78, 0.24, Quantity_TOC_sRGB);

bool picked(const doc::AxisRef& r) { return r.edge.has_value() || r.face.has_value(); }
bool picked(const doc::PointRef& r) { return r.edge.has_value() || r.face.has_value(); }

} // namespace

CsysCommand::CsysCommand(CommandHost& host, const QUuid& editing) : InteractiveCommand(host), m_editing(editing) {
    const doc::Document* d = host.activeDocument();
    if (!d) {
        return;
    }
    const doc::PartModel& m = d->model();
    int index = m.rollback >= 0 ? m.rollback : static_cast<int>(m.features.size());
    if (const doc::Feature* f = editing.isNull() ? nullptr : m.feature(editing)) {
        m_params = f->csys;
        index = m.featureIndex(editing);
    }
    static const auto empty = std::make_shared<const doc::BuildState>();
    m_before = index > 0 && m.features[static_cast<size_t>(index - 1)].after
                   ? m.features[static_cast<size_t>(index - 1)].after
                   : empty;
}

void CsysCommand::start() {
    buildPanel();
    DocumentView* view = m_host.activeView();
    if (!view) {
        return;
    }
    m_selecting = true;
    view->viewer()->clearSelection();
    view->viewer()->setSelectionFilter(true, true, true);
    if (!m_editing.isNull()) {
        // Show the model as the feature found it, so its corners, edges and faces can be picked.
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

void CsysCommand::unitsChanged() {
    if (!m_building && !m_done) {
        buildPanel();
        preview();
    }
}

void CsysCommand::buildPanel() {
    m_building = true;
    PropertyPanel& panel = m_host.panel();
    panel.clearContent();
    m_box[0] = m_box[1] = m_box[2] = nullptr;
    panel.setMessage(tr("Click a corner, an edge or a face for the origin, then an edge or a face for each "
                        "direction, or choose them in the lists. Z is used as it is; X is squared up to it."));
    const doc::PartModel& model = m_host.activeDocument()->model();

    PanelGroup* origin = panel.addGroup(tr("Origin"));
    QStringList names{tr("Model origin")};
    m_originChoices = {doc::PointRef{}};
    int current = 0;
    for (const doc::BuiltPoint& p : m_before->points) {
        if (const doc::Feature* f = model.feature(p.id)) {
            doc::PointRef r;
            r.feature = p.id;
            if (r == m_params.origin) {
                current = static_cast<int>(m_originChoices.size());
            }
            m_originChoices.push_back(r);
            names << f->name;
        }
    }
    names << tr("Picked on the model");
    if (picked(m_params.origin)) {
        current = static_cast<int>(m_originChoices.size());
    }
    QComboBox* at = origin->addChoice(tr("At"), names, current);
    connect(at, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (i >= 0 && i < static_cast<int>(m_originChoices.size())) {
            m_params.origin = m_originChoices[static_cast<size_t>(i)];
        }
        m_activeBox = 0;
        updateBoxes();
        preview();
    });
    m_box[0] = origin->addSelectionBox(tr("Corner, edge or face"), 1);

    addDirection(1, tr("Z Direction"), m_params.zAxis, m_params.flipZ);
    addDirection(2, tr("X Direction"), m_params.xAxis, m_params.flipX);

    for (int k = 0; k < 3; ++k) {
        connect(m_box[k], &SelectionBox::activated, this, [this, k] { setActiveBox(k); });
        auto drop = [this, k] {
            if (k == 0) {
                m_params.origin = {};
            } else {
                (k == 1 ? m_params.zAxis : m_params.xAxis) = doc::AxisRef{.standard = k == 1 ? 2 : 0};
            }
            m_activeBox = k;
            buildPanel();
            preview();
        };
        connect(m_box[k], &SelectionBox::clearRequested, this, drop);
        connect(m_box[k], &SelectionBox::removeRequested, this, drop);
    }
    m_building = false;
    updateBoxes();
}

void CsysCommand::addDirection(int box, const QString& title, doc::AxisRef& ref, bool& flip) {
    const doc::PartModel& model = m_host.activeDocument()->model();
    PanelGroup* group = m_host.panel().addGroup(title);
    std::vector<doc::AxisRef>& choices = m_axisChoices[box - 1];
    choices.clear();
    QStringList names{tr("X axis"), tr("Y axis"), tr("Z axis")};
    for (int i = 0; i < 3; ++i) {
        choices.push_back(doc::AxisRef{.standard = i});
    }
    for (const doc::BuiltAxis& a : m_before->axes) {
        if (const doc::Feature* f = model.feature(a.id)) {
            doc::AxisRef r;
            r.feature = a.id;
            choices.push_back(r);
            names << f->name;
        }
    }
    names << tr("Picked edge or face");
    int current = static_cast<int>(choices.size());
    if (!picked(ref)) {
        current = std::clamp(ref.standard, 0, 2);
        for (size_t i = 3; i < choices.size(); ++i) {
            if (!ref.feature.isNull() && choices[i].feature == ref.feature) {
                current = static_cast<int>(i);
            }
        }
    }
    QComboBox* along = group->addChoice(tr("Along"), names, current);
    connect(along, &QComboBox::currentIndexChanged, this, [this, box, &ref](int i) {
        const std::vector<doc::AxisRef>& list = m_axisChoices[box - 1];
        if (i >= 0 && i < static_cast<int>(list.size())) {
            ref = list[static_cast<size_t>(i)];
        }
        m_activeBox = box;
        updateBoxes();
        preview();
    });
    m_box[box] = group->addSelectionBox(tr("Edge or face"), 1);
    QCheckBox* reverse = group->addCheck(tr("Flip"), flip);
    connect(reverse, &QCheckBox::toggled, this, [this, &flip](bool on) {
        flip = on;
        preview();
    });
}

void CsysCommand::updateBoxes() {
    if (!m_box[0]) {
        return;
    }
    const doc::PartModel& model = m_host.activeDocument()->model();
    const QString origin = picked(m_params.origin) ? pointRefText(m_params.origin, model) : QString();
    m_box[0]->setEntries(origin.isEmpty() ? QStringList{} : QStringList{origin});
    const doc::AxisRef* refs[2] = {&m_params.zAxis, &m_params.xAxis};
    for (int k = 0; k < 2; ++k) {
        const doc::AxisRef& r = *refs[k];
        m_box[k + 1]->setEntries(r.edge ? QStringList{tr("Edge<1>")} : r.face ? QStringList{tr("Face<1>")} : QStringList{});
    }
    for (int k = 0; k < 3; ++k) {
        m_box[k]->setActive(k == m_activeBox);
    }
}

void CsysCommand::setActiveBox(int box) {
    m_activeBox = std::clamp(box, 0, 2);
    updateBoxes();
}

void CsysCommand::setParams(const doc::CsysParams& params) {
    m_params = params;
    buildPanel();
    preview();
}

bool CsysCommand::pickShape(const QUuid& bodyId, const TopoDS_Shape& shape) {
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
    if (m_activeBox == 0) {
        const std::optional<doc::PointRef> r = pointRefFor(*body, shape);
        if (!r || !doc::resolvePoint(*r, *m_before, &why)) {
            m_host.showStatus(why.isEmpty() ? tr("That gives no point: pick a corner, an edge or a face.") : why, 6000);
            return false;
        }
        m_params.origin = *r;
    } else {
        doc::AxisRef r;
        if (shape.ShapeType() == TopAbs_EDGE) {
            r.edge = kernel::edgeReferenceTo(body->shape, TopoDS::Edge(shape));
        } else if (shape.ShapeType() == TopAbs_FACE) {
            r.face = kernel::referenceTo(body->shape, TopoDS::Face(shape));
        } else {
            m_host.showStatus(tr("Pick an edge or a face for a direction."), 6000);
            return false;
        }
        if (!doc::resolveAxis(r, *m_before, &why)) {
            m_host.showStatus(why, 6000);
            return false;
        }
        (m_activeBox == 1 ? m_params.zAxis : m_params.xAxis) = r;
    }
    // On to the next box that is still at its default.
    const int next = m_activeBox + 1;
    if (next == 1 && !picked(m_params.zAxis)) {
        m_activeBox = 1;
    } else if (next <= 2 && !picked(m_params.xAxis)) {
        m_activeBox = 2;
    }
    buildPanel();
    preview();
    return true;
}

void CsysCommand::selectionChanged() {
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
    m_selecting = true;
    view->viewer()->clearSelection();
    m_selecting = false;
    pickShape(view->bodyOf(pick.object), pick.shape);
}

doc::PartModel CsysCommand::applied(QUuid* featureId) const {
    const doc::Document* d = m_host.activeDocument();
    doc::PartModel next = d->model();
    *featureId = {};
    if (!m_editing.isNull()) {
        if (doc::Feature* f = next.feature(m_editing)) {
            f->csys = m_params;
            *featureId = f->id;
        }
    } else {
        doc::Feature f;
        f.type = doc::FeatureType::Csys;
        f.name = tr("Coordinate System%1").arg(++next.csysCount);
        f.csys = m_params;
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

void CsysCommand::preview() {
    DocumentView* view = m_host.activeView();
    if (!view || m_building || m_done) {
        return;
    }
    view->viewer()->clearTemporary();
    QString why;
    const std::optional<gp_Ax3> axes = doc::csysOf(m_params, *m_before, &why);
    showPreviewMessage(why);
    if (axes) {
        Bnd_Box box;
        for (const doc::BuiltBody& b : m_before->bodies) {
            BRepBndLib::Add(b.shape.shape, box);
        }
        view->viewer()->showTemporary(csysMarker(*axes, box, kPreview));
    }
}

void CsysCommand::finish() {
    m_done = true;
    if (DocumentView* view = m_host.activeView()) {
        view->viewer()->clearTemporary();
        m_selecting = true;
        view->viewer()->clearSelection();
        view->setBodiesOverride(std::nullopt);
    }
}

bool CsysCommand::accept() {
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

void CsysCommand::cancel() { finish(); }

} // namespace bl::ui
