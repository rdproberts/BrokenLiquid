#include "ui/ShellCommand.h"

#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "kernel/Features.h"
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
#include <QSignalBlocker>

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

} // namespace

ShellCommand::ShellCommand(CommandHost& host, const QUuid& editing) : InteractiveCommand(host), m_editing(editing) {
    const doc::Document* d = host.activeDocument();
    if (!d) {
        return;
    }
    const doc::PartModel& m = d->model();
    m_index = m.rollback >= 0 ? m.rollback : static_cast<int>(m.features.size());
    if (const doc::Feature* f = editing.isNull() ? nullptr : m.feature(editing)) {
        m_params = f->shell;
        m_index = m.featureIndex(editing);
    }
    static const auto empty = std::make_shared<const doc::BuildState>();
    m_before = m_index > 0 && m.features[static_cast<size_t>(m_index - 1)].after
                   ? m.features[static_cast<size_t>(m_index - 1)].after
                   : empty;
}

void ShellCommand::start() {
    buildPanel();
    DocumentView* view = m_host.activeView();
    if (!view) {
        return;
    }
    render::OcctViewer* viewer = view->viewer();
    // Faces picked before the command started are used; anything else is dropped.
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
        for (const kernel::FaceRef& ref : m_params.faces) {
            const kernel::Resolved r = kernel::resolve(shapes, ref);
            bool picked = false;
            if (r.status != kernel::RefStatus::Missing) {
                for (const doc::BuiltBody& b : m_before->bodies) {
                    if (std::any_of(b.shape.faces.begin(), b.shape.faces.end(),
                                    [&](const auto& named) { return named.first.IsSame(r.face); })) {
                        picked = viewer->select(view->objectOf(b.id), r.face);
                        break;
                    }
                }
            }
            lost += picked ? 0 : 1;
        }
    } else {
        for (const auto& pick : keep) {
            viewer->select(pick.object, pick.shape);
        }
    }
    m_selecting = false;
    setSeeThrough(true);
    selectionChanged();
    if (lost > 0) {
        m_host.showStatus(tr("%n face(s) of this feature are gone; pick them again.", nullptr, lost), 8000);
    }
}

void ShellCommand::unitsChanged() {
    if (!m_building) {
        buildPanel();
        selectionChanged();
    }
}

void ShellCommand::buildPanel() {
    m_building = true;
    PropertyPanel& panel = m_host.panel();
    panel.clearContent();
    panel.setMessage(tr("Click the faces to remove: they become the openings. Click a face again to keep it."));
    PanelGroup* items = panel.addGroup(tr("Faces to Remove"));
    m_box = items->addSelectionBox(tr("Faces"), 4);
    m_box->setActive(true);
    connect(m_box, &SelectionBox::clearRequested, this, [this] {
        if (DocumentView* view = m_host.activeView()) {
            view->viewer()->clearSelection();
        }
    });
    connect(m_box, &SelectionBox::removeRequested, this, [this](int row) {
        if (DocumentView* view = m_host.activeView()) {
            view->viewer()->deselect(row);
        }
    });

    PanelGroup* params = panel.addGroup(tr("Parameters"));
    m_thickness = params->addLength(tr("Thickness"), m_params.thickness, m_host.units());
    m_thickness->setRange(1e-4, 1e5);
    connect(m_thickness, &LengthField::valueChanged, this, [this](double mm) { setThickness(mm); });
    m_outward = params->addCheck(tr("Shell outward"), m_params.outward);
    m_outward->setToolTip(tr("Keep the inside as it is and grow the walls outwards"));
    connect(m_outward, &QCheckBox::toggled, this, [this](bool on) { setOutward(on); });
    m_building = false;
}

void ShellCommand::setThickness(double mm) {
    if (mm <= 0.0) {
        return;
    }
    m_params.thickness = mm;
    if (m_thickness && m_thickness->value() != mm) {
        const QSignalBlocker block(m_thickness);
        m_thickness->setValue(mm);
    }
    preview();
}

void ShellCommand::setOutward(bool outward) {
    m_params.outward = outward;
    if (m_outward && m_outward->isChecked() != outward) {
        const QSignalBlocker block(m_outward);
        m_outward->setChecked(outward);
    }
    preview();
}

bool ShellCommand::pickFace(const QUuid& body, const TopoDS_Face& face) {
    DocumentView* view = m_host.activeView();
    return view && view->viewer()->select(view->objectOf(body), face);
}

void ShellCommand::selectionChanged() {
    if (m_selecting) {
        return;
    }
    DocumentView* view = m_host.activeView();
    if (!view || !m_box) {
        return;
    }
    m_params.faces.clear();
    QStringList entries;
    for (const auto& pick : view->viewer()->selection()) {
        if (pick.shape.IsNull() || pick.shape.ShapeType() != TopAbs_FACE) {
            continue;
        }
        const doc::BuiltBody* body = bodyIn(*m_before, view->bodyOf(pick.object));
        if (!body) {
            continue;
        }
        m_params.faces.push_back(kernel::referenceTo(body->shape, TopoDS::Face(pick.shape)));
        entries << tr("Face<%1>").arg(entries.size() + 1);
    }
    m_box->setEntries(entries);
    preview();
}

doc::PartModel ShellCommand::applied(QUuid* featureId) const {
    const doc::Document* d = m_host.activeDocument();
    doc::PartModel next = d->model();
    *featureId = {};
    if (!m_editing.isNull()) {
        if (doc::Feature* f = next.feature(m_editing)) {
            f->shell = m_params;
            *featureId = f->id;
        }
    } else {
        doc::Feature f;
        f.type = doc::FeatureType::Shell;
        f.name = tr("Shell%1").arg(++next.shellCount);
        f.shell = m_params;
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

void ShellCommand::setSeeThrough(bool on) {
    DocumentView* view = m_host.activeView();
    const doc::Document* d = m_host.activeDocument();
    if (!view || !d) {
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

void ShellCommand::preview() {
    DocumentView* view = m_host.activeView();
    const doc::Document* d = m_host.activeDocument();
    if (!view || !d || m_building) {
        return;
    }
    view->viewer()->clearTemporary();
    if (m_params.faces.empty()) {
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
    // The new walls, in yellow inside (or around) the see-through bodies.
    const std::string prefix = doc::namingKey(id) + "/";
    BRep_Builder builder;
    TopoDS_Compound faces;
    builder.MakeCompound(faces);
    for (const doc::BuiltBody& b : f->after->bodies) {
        builder.Add(faces, kernel::facesNamed(b.shape, prefix));
    }
    Handle(AIS_Shape) shape = new AIS_Shape(faces);
    shape->SetColor(rgb(245, 200, 60));
    shape->SetDisplayMode(AIS_Shaded);
    shape->Attributes()->SetFaceBoundaryDraw(true);
    shape->Attributes()->SetFaceBoundaryAspect(new Prs3d_LineAspect(rgb(150, 110, 20), Aspect_TOL_SOLID, 1.0));
    view->viewer()->showTemporary(shape);
}

void ShellCommand::finish() {
    if (DocumentView* view = m_host.activeView()) {
        setSeeThrough(false);
        view->viewer()->clearTemporary();
        view->viewer()->setAdditivePicking(false);
        m_selecting = true; // the selection belongs to the shown bodies, which may go away
        view->viewer()->clearSelection();
        view->setBodiesOverride(std::nullopt);
    }
}

bool ShellCommand::accept() {
    doc::Document* d = m_host.activeDocument();
    if (!d) {
        return true;
    }
    if (m_params.faces.empty()) {
        m_host.showStatus(tr("Pick the faces to remove."), 6000);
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

void ShellCommand::cancel() { finish(); }

} // namespace bl::ui
