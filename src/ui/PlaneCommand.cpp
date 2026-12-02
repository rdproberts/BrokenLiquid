#include "ui/PlaneCommand.h"

#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "kernel/Naming.h"
#include "ui/DocumentView.h"
#include "ui/PropertyPanel.h"
#include "ui/SketchEditor.h"

#include <BRepBndLib.hxx>
#include <TopoDS.hxx>

#include <QCheckBox>
#include <QComboBox>
#include <QSignalBlocker>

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
    view->viewer()->setSelectionFilter(true, false, false);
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

void PlaneCommand::buildPanel() {
    m_building = true;
    PropertyPanel& panel = m_host.panel();
    panel.clearContent();
    panel.setMessage(tr("Choose the plane to start from, or click a flat face in the graphics area. "
                        "Then set how far away the new plane is."));

    // What the plane can start from: the default planes, reference planes made before it, and
    // the face picked (if any).
    const PlaneChoices choices = planeChoices(m_host.activeDocument()->model(), *m_before, m_params.base, m_editing);
    m_choices = choices.refs;
    PanelGroup* base = panel.addGroup(tr("Reference"));
    m_base = base->addChoice(tr("From"), choices.names, choices.current);
    connect(m_base, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (i >= 0 && i < static_cast<int>(m_choices.size())) {
            m_params.base = m_choices[static_cast<size_t>(i)];
            preview();
        }
    });

    PanelGroup* params = panel.addGroup(tr("Parameters"));
    m_distance = params->addLength(tr("Distance"), m_params.distance, m_host.units());
    m_distance->setRange(0.0, 1e5);
    connect(m_distance, &LengthField::valueChanged, this, [this](double mm) { setDistance(mm); });
    m_flip = params->addCheck(tr("Flip side"), m_params.flip);
    m_flip->setToolTip(tr("Put the plane on the other side of the one it starts from"));
    connect(m_flip, &QCheckBox::toggled, this, [this](bool on) { setFlip(on); });
    m_building = false;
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

void PlaneCommand::selectionChanged() {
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
                setBase(r);
                return;
            }
        }
    }
    if (!view->viewer()->selection().empty()) {
        m_host.showStatus(tr("Pick a flat face."));
    }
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
    const std::optional<gp_Ax3> base = doc::resolvePlane(m_params.base, *m_before, &why);
    if (!base) {
        m_host.showStatus(why, 6000);
        return;
    }
    gp_Ax3 axes = *base;
    axes.Translate(gp_Vec(base->Direction()) * (m_params.flip ? -m_params.distance : m_params.distance));
    Bnd_Box box;
    for (const doc::BuiltBody& b : m_before->bodies) {
        BRepBndLib::Add(b.shape.shape, box);
    }
    Handle(AIS_Shape) square = planeSquare(axes, box, Quantity_Color(0.96, 0.78, 0.24, Quantity_TOC_sRGB),
                                           Quantity_Color(0.59, 0.43, 0.08, Quantity_TOC_sRGB));
    square->SetTransparency(0.6);
    view->viewer()->showTemporary(square);
}

void PlaneCommand::finish() {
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
