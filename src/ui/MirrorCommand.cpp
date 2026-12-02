#include "ui/MirrorCommand.h"

#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "kernel/Features.h"
#include "kernel/Naming.h"
#include "ui/DocumentView.h"
#include "ui/PlaneCommand.h"
#include "ui/PropertyPanel.h"

#include <AIS_Shape.hxx>
#include <BRepBndLib.hxx>
#include <BRep_Builder.hxx>
#include <Prs3d_Drawer.hxx>
#include <Prs3d_LineAspect.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>

#include <QCheckBox>
#include <QComboBox>
#include <QSignalBlocker>

#include <algorithm>

namespace bl::ui {
namespace {

Quantity_Color rgb(int r, int g, int b) { return Quantity_Color(r / 255.0, g / 255.0, b / 255.0, Quantity_TOC_sRGB); }

} // namespace

MirrorCommand::MirrorCommand(CommandHost& host, const QUuid& editing) : InteractiveCommand(host), m_editing(editing) {
    const doc::Document* d = host.activeDocument();
    if (!d) {
        return;
    }
    const doc::PartModel& m = d->model();
    int index = m.rollback >= 0 ? m.rollback : static_cast<int>(m.features.size());
    if (const doc::Feature* f = editing.isNull() ? nullptr : m.feature(editing)) {
        m_params = f->mirror;
        index = m.featureIndex(editing);
    }
    static const auto empty = std::make_shared<const doc::BuildState>();
    m_before = index > 0 && m.features[static_cast<size_t>(index - 1)].after
                   ? m.features[static_cast<size_t>(index - 1)].after
                   : empty;
}

void MirrorCommand::start() {
    buildPanel();
    DocumentView* view = m_host.activeView();
    if (!view) {
        return;
    }
    m_selecting = true;
    view->viewer()->clearSelection();
    view->viewer()->setSelectionFilter(true, false, false);
    if (!m_editing.isNull()) {
        // Show the model as the mirror found it, so its faces can be picked.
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

void MirrorCommand::unitsChanged() {
    if (!m_building && !m_done) {
        buildPanel();
        preview();
    }
}

void MirrorCommand::buildPanel() {
    m_building = true;
    PropertyPanel& panel = m_host.panel();
    panel.clearContent();
    panel.setMessage(tr("Choose the mirror plane, or click a flat face in the graphics area. Untick the bodies "
                        "that should stay as they are."));
    const doc::PartModel& m = m_host.activeDocument()->model();

    const PlaneChoices choices = planeChoices(m, *m_before, m_params.plane);
    m_choices = choices.refs;
    PanelGroup* plane = panel.addGroup(tr("Mirror Plane"));
    m_plane = plane->addChoice(tr("Plane"), choices.names, choices.current);
    connect(m_plane, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (i >= 0 && i < static_cast<int>(m_choices.size())) {
            m_params.plane = m_choices[static_cast<size_t>(i)];
            preview();
        }
    });

    PanelGroup* bodies = panel.addGroup(tr("Bodies to Mirror"));
    m_bodyChecks.clear();
    for (const doc::BuiltBody& b : m_before->bodies) {
        const doc::Body* shown = m.body(b.id);
        const doc::Feature* creator = m.feature(b.creator);
        const QString name = shown ? shown->name : creator ? creator->name : tr("Body");
        const bool on = !m_noBodies && (m_params.bodies.empty() ||
                                        std::find(m_params.bodies.begin(), m_params.bodies.end(), b.id) != m_params.bodies.end());
        QCheckBox* check = bodies->addCheck(name, on);
        connect(check, &QCheckBox::toggled, this, [this] { bodiesChanged(); });
        m_bodyChecks.emplace_back(b.id, check);
    }

    PanelGroup* options = panel.addGroup(tr("Options"));
    m_merge = options->addCheck(tr("Merge with the original"), m_params.merge);
    m_merge->setToolTip(tr("Join each mirror image to its body where they touch; untick to always make new bodies"));
    connect(m_merge, &QCheckBox::toggled, this, [this](bool on) { setMerge(on); });
    m_building = false;
}

void MirrorCommand::bodiesChanged() {
    std::vector<QUuid> on;
    for (const auto& [id, check] : m_bodyChecks) {
        if (check->isChecked()) {
            on.push_back(id);
        }
    }
    m_noBodies = on.empty();
    m_params.bodies = on.size() == m_bodyChecks.size() ? std::vector<QUuid>{} : on;
    preview();
}

void MirrorCommand::setPlane(const doc::PlaneRef& plane) {
    m_params.plane = plane;
    buildPanel();
    preview();
}

void MirrorCommand::setMerge(bool merge) {
    m_params.merge = merge;
    if (m_merge && m_merge->isChecked() != merge) {
        const QSignalBlocker block(m_merge);
        m_merge->setChecked(merge);
    }
    preview();
}

void MirrorCommand::selectionChanged() {
    if (m_selecting) {
        return;
    }
    DocumentView* view = m_host.activeView();
    if (!view) {
        return;
    }
    for (const auto& pick : view->viewer()->selection()) {
        if (!kernel::planeOfFace(pick.shape)) {
            continue;
        }
        const QUuid id = view->bodyOf(pick.object);
        for (const doc::BuiltBody& b : m_before->bodies) {
            if (b.id == id) {
                doc::PlaneRef r;
                r.face = kernel::referenceTo(b.shape, TopoDS::Face(pick.shape));
                setPlane(r);
                return;
            }
        }
    }
    if (!view->viewer()->selection().empty()) {
        m_host.showStatus(tr("Pick a flat face."));
    }
}

doc::PartModel MirrorCommand::applied(QUuid* featureId) const {
    const doc::Document* d = m_host.activeDocument();
    doc::PartModel next = d->model();
    *featureId = {};
    if (!m_editing.isNull()) {
        if (doc::Feature* f = next.feature(m_editing)) {
            f->mirror = m_params;
            *featureId = f->id;
        }
    } else {
        doc::Feature f;
        f.type = doc::FeatureType::Mirror;
        f.name = tr("Mirror%1").arg(++next.mirrorCount);
        f.mirror = m_params;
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

void MirrorCommand::preview() {
    DocumentView* view = m_host.activeView();
    if (!view || m_building || m_done) {
        return;
    }
    view->viewer()->clearTemporary();
    QString why;
    const std::optional<gp_Ax3> axes = doc::resolvePlane(m_params.plane, *m_before, &why);
    if (!axes) {
        m_host.showStatus(why, 6000);
        return;
    }
    Bnd_Box box;
    for (const doc::BuiltBody& b : m_before->bodies) {
        BRepBndLib::Add(b.shape.shape, box);
    }
    Handle(AIS_Shape) square = planeSquare(*axes, box, rgb(120, 160, 220), rgb(60, 100, 170));
    square->SetTransparency(0.75);
    view->viewer()->showTemporary(square);
    if (m_noBodies) {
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
    // The mirror images on their own, in yellow (merged, their faces blend into the bodies').
    const gp_Ax2 plane(axes->Location(), axes->Direction());
    BRep_Builder builder;
    TopoDS_Compound shapes;
    builder.MakeCompound(shapes);
    for (const doc::BuiltBody& b : m_before->bodies) {
        if (m_params.bodies.empty() || std::find(m_params.bodies.begin(), m_params.bodies.end(), b.id) != m_params.bodies.end()) {
            const kernel::NamedShape image = kernel::mirrored(b.shape, plane, "preview");
            if (!image.isNull()) {
                builder.Add(shapes, image.shape);
            }
        }
    }
    Handle(AIS_Shape) images = new AIS_Shape(shapes);
    images->SetColor(rgb(245, 200, 60));
    images->SetDisplayMode(AIS_Shaded);
    images->Attributes()->SetFaceBoundaryDraw(true);
    images->Attributes()->SetFaceBoundaryAspect(new Prs3d_LineAspect(rgb(150, 110, 20), Aspect_TOL_SOLID, 1.0));
    view->viewer()->showTemporary(images);
}

void MirrorCommand::finish() {
    m_done = true;
    if (DocumentView* view = m_host.activeView()) {
        view->viewer()->clearTemporary();
        m_selecting = true;
        view->viewer()->clearSelection();
        view->setBodiesOverride(std::nullopt);
    }
}

bool MirrorCommand::accept() {
    doc::Document* d = m_host.activeDocument();
    if (!d) {
        return true;
    }
    if (m_noBodies) {
        m_host.showStatus(tr("Tick at least one body to mirror."), 6000);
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

void MirrorCommand::cancel() { finish(); }

} // namespace bl::ui
