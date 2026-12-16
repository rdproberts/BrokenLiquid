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

MirrorCommand::MirrorCommand(CommandHost& host, const QUuid& editing, const QUuid& selected)
    : InteractiveCommand(host), m_editing(editing) {
    const doc::Document* d = host.activeDocument();
    if (!d) {
        return;
    }
    const doc::PartModel& m = d->model();
    m_index = m.rollback >= 0 ? m.rollback : static_cast<int>(m.features.size());
    if (const doc::Feature* f = editing.isNull() ? nullptr : m.feature(editing)) {
        m_params = f->mirror;
        m_index = m.featureIndex(editing);
    }
    static const auto empty = std::make_shared<const doc::BuildState>();
    m_before = m_index > 0 && m.features[static_cast<size_t>(m_index - 1)].after
                   ? m.features[static_cast<size_t>(m_index - 1)].after
                   : empty;
    m_mode = !m_params.faces.empty()      ? Mode::Faces
             : !m_params.features.empty() ? Mode::Features
                                          : Mode::Bodies;
    if (editing.isNull() && !selected.isNull()) {
        const std::vector<QUuid> eligible = eligibleFeatures();
        if (std::find(eligible.begin(), eligible.end(), selected) != eligible.end()) {
            m_mode = Mode::Features;
            m_params.features = {selected};
        }
    }
}

std::vector<QUuid> MirrorCommand::eligibleFeatures() const {
    std::vector<QUuid> out;
    const doc::Document* d = m_host.activeDocument();
    if (!d) {
        return out;
    }
    const doc::PartModel& m = d->model();
    for (int i = 0; i < m_index && i < static_cast<int>(m.features.size()); ++i) {
        const doc::Feature& f = m.features[static_cast<size_t>(i)];
        const bool built = f.state == doc::FeatureState::Ok || f.state == doc::FeatureState::Warning;
        if (built && (f.type == doc::FeatureType::Extrude || f.type == doc::FeatureType::Revolve ||
                      f.type == doc::FeatureType::Hole || f.type == doc::FeatureType::Sweep ||
                      f.type == doc::FeatureType::Loft || f.type == doc::FeatureType::Primitive)) {
            out.push_back(f.id);
        }
    }
    return out;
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
    panel.setMessage(m_mode == Mode::Faces
                         ? tr("Click the faces to mirror (each mirrors the feature that made it). To mirror about "
                              "a face, click the Plane face box first, then the face.")
                     : m_mode == Mode::Features
                         ? tr("Tick the features to mirror, and choose the mirror plane or click a flat face in "
                              "the graphics area.")
                         : tr("Choose the mirror plane, or click a flat face in the graphics area. Untick the "
                              "bodies that should stay as they are."));
    const doc::PartModel& m = m_host.activeDocument()->model();

    PanelGroup* what = panel.addGroup(tr("Mirror Of"));
    QComboBox* mode = what->addChoice(tr("Mirror"), {tr("Features"), tr("Faces"), tr("Bodies")},
                                      static_cast<int>(m_mode));
    connect(mode, &QComboBox::currentIndexChanged, this,
            [this](int i) { setMode(static_cast<Mode>(std::clamp(i, 0, 2))); });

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
    m_planeBox = nullptr;
    m_facesBox = nullptr;
    m_featureChecks.clear();
    m_bodyChecks.clear();
    if (m_mode == Mode::Faces) {
        m_planeBox = plane->addSelectionBox(tr("Plane face"), 1);
        m_planeBox->setEntries(m_params.plane.face ? QStringList{tr("Face<1>")} : QStringList{});
        connect(m_planeBox, &SelectionBox::activated, this, [this] {
            m_pickingPlane = true;
            m_planeBox->setActive(true);
            m_facesBox->setActive(false);
        });
        PanelGroup* faces = panel.addGroup(tr("Faces to Mirror"));
        m_facesBox = faces->addSelectionBox(tr("Faces"), 4);
        connect(m_facesBox, &SelectionBox::activated, this, [this] {
            m_pickingPlane = false;
            m_planeBox->setActive(false);
            m_facesBox->setActive(true);
        });
        connect(m_facesBox, &SelectionBox::removeRequested, this, [this](int row) {
            if (row >= 0 && row < static_cast<int>(m_params.faces.size())) {
                m_params.faces.erase(m_params.faces.begin() + row);
                showFaces();
                preview();
            }
        });
        connect(m_facesBox, &SelectionBox::clearRequested, this, [this] {
            m_params.faces.clear();
            showFaces();
            preview();
        });
        m_planeBox->setActive(m_pickingPlane);
        m_facesBox->setActive(!m_pickingPlane);
        showFaces();
    } else if (m_mode == Mode::Features) {
        PanelGroup* features = panel.addGroup(tr("Features to Mirror"));
        const std::vector<QUuid> eligible = eligibleFeatures();
        for (const QUuid& id : eligible) {
            const bool on = std::find(m_params.features.begin(), m_params.features.end(), id) != m_params.features.end();
            QCheckBox* check = features->addCheck(m.feature(id)->name, on);
            connect(check, &QCheckBox::toggled, this, [this] {
                m_params.features.clear();
                for (const auto& [id, box] : m_featureChecks) {
                    if (box->isChecked()) {
                        m_params.features.push_back(id);
                    }
                }
                preview();
            });
            m_featureChecks.emplace_back(id, check);
        }
        if (eligible.empty()) {
            features->addText(tr("No feature to mirror yet. Choose bodies to mirror."));
        }
    }

    PanelGroup* bodies = m_mode == Mode::Bodies ? panel.addGroup(tr("Bodies to Mirror")) : nullptr;
    static const std::vector<doc::BuiltBody> none;
    for (const doc::BuiltBody& b : bodies ? m_before->bodies : none) {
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
    m_merge = options->addCheck(m_mode == Mode::Bodies ? tr("Merge with the original") : tr("Merge result"),
                                m_params.merge);
    m_merge->setToolTip(m_mode == Mode::Bodies
                            ? tr("Join each mirror image to its body where they touch; untick to always make new bodies")
                            : tr("Join added material to the bodies it touches; untick to make new bodies"));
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

void MirrorCommand::showFaces() {
    if (m_facesBox) {
        QStringList entries;
        for (size_t i = 0; i < m_params.faces.size(); ++i) {
            entries << tr("Face<%1>").arg(i + 1);
        }
        m_facesBox->setEntries(entries);
    }
}

void MirrorCommand::setMode(Mode mode) {
    m_mode = mode;
    // Only what the mode uses is kept: the feature mirrors what it is given.
    if (mode != Mode::Features) {
        m_params.features.clear();
    }
    if (mode != Mode::Faces) {
        m_params.faces.clear();
    }
    m_pickingPlane = false;
    buildPanel();
    preview();
}

void MirrorCommand::setFeatures(const std::vector<QUuid>& features) {
    m_mode = Mode::Features;
    m_params.faces.clear();
    m_params.features = features;
    buildPanel();
    preview();
}

bool MirrorCommand::pickFace(const QUuid& body, const TopoDS_Face& face) {
    for (const doc::BuiltBody& b : m_before->bodies) {
        if (b.id == body) {
            if (m_mode != Mode::Faces) {
                setMode(Mode::Faces);
            }
            m_params.faces.push_back(kernel::referenceTo(b.shape, face));
            showFaces();
            preview();
            return true;
        }
    }
    return false;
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
    if (m_mode == Mode::Faces && !m_pickingPlane) {
        // A face to mirror (clicked again: dropped).
        for (const auto& pick : view->viewer()->selection()) {
            if (pick.shape.IsNull() || pick.shape.ShapeType() != TopAbs_FACE) {
                continue;
            }
            const QUuid id = view->bodyOf(pick.object);
            for (const doc::BuiltBody& b : m_before->bodies) {
                if (b.id != id) {
                    continue;
                }
                const kernel::FaceRef ref = kernel::referenceTo(b.shape, TopoDS::Face(pick.shape));
                const auto same = std::find(m_params.faces.begin(), m_params.faces.end(), ref);
                if (same != m_params.faces.end()) {
                    m_params.faces.erase(same);
                } else {
                    m_params.faces.push_back(ref);
                }
            }
        }
        m_selecting = true;
        view->viewer()->clearSelection();
        m_selecting = false;
        showFaces();
        preview();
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
                m_pickingPlane = false; // back to picking faces to mirror, in Faces mode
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
        showPreviewMessage(why);
        return;
    }
    Bnd_Box box;
    for (const doc::BuiltBody& b : m_before->bodies) {
        BRepBndLib::Add(b.shape.shape, box);
    }
    Handle(AIS_Shape) square = planeSquare(*axes, box, rgb(120, 160, 220), rgb(60, 100, 170));
    square->SetTransparency(0.75);
    view->viewer()->showTemporary(square);
    if (m_mode == Mode::Bodies && m_noBodies) {
        showPreviewMessage(tr("Tick the bodies to mirror."));
        return;
    }
    if (m_mode != Mode::Bodies && m_params.features.empty() && m_params.faces.empty()) {
        showPreviewMessage(m_mode == Mode::Faces ? tr("Click the faces to mirror.") : tr("Tick the features to mirror."));
        return;
    }
    QUuid id;
    const doc::PartModel next = applied(&id);
    const doc::Feature* f = next.feature(id);
    if (!f) {
        return;
    }
    showPreviewMessage(f->message);
    if (f->state == doc::FeatureState::Error) {
        return;
    }
    // The mirror images on their own, in yellow (merged, their faces blend into the bodies').
    const gp_Ax2 plane(axes->Location(), axes->Direction());
    BRep_Builder builder;
    TopoDS_Compound shapes;
    builder.MakeCompound(shapes);
    if (m_mode != Mode::Bodies) {
        // The faces the mirrored features left (a cut's walls, a boss's sides).
        const std::string prefix = doc::namingKey(id) + "/";
        for (const doc::BuiltBody& b : f->after->bodies) {
            builder.Add(shapes, kernel::facesNamed(b.shape, prefix));
        }
    }
    static const std::vector<doc::BuiltBody> none;
    for (const doc::BuiltBody& b : m_mode == Mode::Bodies ? m_before->bodies : none) {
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
    if (m_mode == Mode::Bodies && m_noBodies) {
        m_host.showStatus(tr("Tick at least one body to mirror."), 6000);
        return false;
    }
    if (m_mode != Mode::Bodies && m_params.features.empty() && m_params.faces.empty()) {
        m_host.showStatus(m_mode == Mode::Faces ? tr("Click the faces to mirror.") : tr("Tick the features to mirror."),
                          6000);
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
