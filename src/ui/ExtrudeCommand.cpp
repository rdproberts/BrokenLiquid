#include "ui/ExtrudeCommand.h"

#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "kernel/Naming.h"
#include "ui/AxisPointCommand.h"
#include "ui/DocumentView.h"
#include "ui/LengthHandle.h"
#include "ui/PlaneCommand.h"
#include "ui/PropertyPanel.h"

#include <AIS_InteractiveContext.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepBndLib.hxx>
#include <BRep_Builder.hxx>
#include <Bnd_Box.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS.hxx>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QSignalBlocker>

#include <algorithm>

namespace bl::ui {
namespace {

Quantity_Color rgb(int r, int g, int b) { return Quantity_Color(r / 255.0, g / 255.0, b / 255.0, Quantity_TOC_sRGB); }

// The model state a new feature at the end of the history (or above the rollback bar) builds on.
const doc::BuildState* stateFor(const doc::PartModel& m, int index) {
    static const doc::BuildState empty;
    if (index <= 0 || m.features.empty()) {
        return &empty;
    }
    const doc::Feature& f = m.features[static_cast<size_t>(std::min<int>(index, static_cast<int>(m.features.size())) - 1)];
    return f.after ? f.after.get() : &empty;
}

// Whether a new cut starts out against the sketch's normal: that is where there is something to cut.
bool cutsBackwards(const doc::SketchFeature& sketch, const doc::BuildState& before) {
    if (sketch.face) {
        return true; // the face looks out of the material
    }
    Bnd_Box box;
    for (const doc::BuiltBody& b : before.bodies) {
        BRepBndLib::Add(b.shape.shape, box);
    }
    if (box.IsVoid()) {
        return false;
    }
    const gp_Pnt middle((box.CornerMin().XYZ() + box.CornerMax().XYZ()) / 2.0);
    return gp_Vec(sketch.plane.Location(), middle).Dot(gp_Vec(sketch.plane.Direction())) < -1e-6;
}

} // namespace

ExtrudeCommand::ExtrudeCommand(CommandHost& host, const QUuid& sketch, bool cut, const QUuid& editing)
    : InteractiveCommand(host), m_editing(editing) {
    m_params.sketch = sketch;
    m_params.cut = cut;
    if (const doc::Document* d = host.activeDocument(); d && !editing.isNull()) {
        if (const doc::Feature* f = d->model().feature(editing)) {
            m_params = f->extrude;
        }
    } else if (const doc::SketchFeature* s = d && cut ? d->model().sketch(sketch) : nullptr) {
        m_params.reverse = cutsBackwards(*s, before());
    }
}

const doc::BuildState& ExtrudeCommand::before() const {
    const doc::PartModel& m = m_host.activeDocument()->model();
    const int index = m_editing.isNull() ? (m.rollback >= 0 ? m.rollback : static_cast<int>(m.features.size()))
                                         : m.featureIndex(m_editing);
    return *stateFor(m, index);
}

void ExtrudeCommand::start() {
    buildPanel();
    if (DocumentView* view = m_host.activeView(); view && m_host.activeDocument()) {
        m_selecting = true;
        view->viewer()->clearSelection();
        view->viewer()->setSelectionFilter(true, true, true);
        if (!m_editing.isNull()) {
            // Show the model as the extrude found it, so what it goes up to can be picked.
            std::vector<doc::Body> bodies;
            const doc::PartModel& m = m_host.activeDocument()->model();
            for (const doc::BuiltBody& b : before().bodies) {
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
            m_overridden = true;
        }
        m_selecting = false;
    }
    preview();
}

void ExtrudeCommand::finish() {
    clearPreview();
    delete m_handle.data();
    if (DocumentView* view = m_host.activeView()) {
        m_selecting = true;
        view->viewer()->clearSelection();
        m_selecting = false;
        if (m_overridden) {
            view->setBodiesOverride(std::nullopt);
            m_overridden = false;
        }
    }
}

void ExtrudeCommand::unitsChanged() {
    if (!m_building) {
        buildPanel();
    }
}

void ExtrudeCommand::buildPanel() {
    m_building = true;
    PropertyPanel& panel = m_host.panel();
    panel.clearContent();
    const Units u = m_host.units();
    const doc::Document* d = m_host.activeDocument();
    const doc::SketchFeature* sketch = d ? d->model().sketch(m_params.sketch) : nullptr;
    const QString sketchName = sketch ? sketch->name : tr("(no sketch)");
    m_hint = m_params.cut ? tr("Cut %1 out of the bodies it meets. Use Thin for open curves.").arg(sketchName)
                          : tr("Extrude %1. Use Thin for open curves or hollow walls.").arg(sketchName);
    panel.setMessage(m_hint);

    PanelGroup* d1 = panel.addGroup(tr("Direction 1"));
    m_end = d1->addChoice(tr("End condition"),
                          {tr("Blind"), tr("Through All"), tr("Mid Plane"), tr("Up To Vertex"), tr("Up To Surface")},
                          static_cast<int>(m_params.end));
    m_reverse = d1->addCheck(tr("Reverse direction"), m_params.reverse);
    m_depth = d1->addLength(tr("Depth"), m_params.depth, u);
    m_depth->setRange(1e-4, 1e6);
    m_depth->setEnabled(m_params.end == doc::EndCondition::Blind || m_params.end == doc::EndCondition::MidPlane);
    m_upToBox = nullptr;
    if (d && m_params.end == doc::EndCondition::UpToVertex) {
        m_upToBox = d1->addSelectionBox(tr("Click a corner, an edge or a point"), 1);
        const QString text = pointRefText(m_params.upToPoint, d->model());
        m_upToBox->setEntries(text.isEmpty() ? QStringList{} : QStringList{text});
    } else if (d && m_params.end == doc::EndCondition::UpToSurface) {
        PlaneChoices choices = planeChoices(d->model(), before(), m_params.upToPlane);
        if (m_params.upToFace) {
            choices.names << tr("Picked face");
            choices.current = static_cast<int>(choices.refs.size());
            choices.refs.push_back(m_params.upToPlane); // stands for the face while it is set
        }
        m_planeChoices = choices.refs;
        QComboBox* upToPlane = d1->addChoice(tr("Up to"), choices.names, choices.current);
        upToPlane->setToolTip(tr("A plane, or click a face (flat or curved) in the graphics area"));
        connect(upToPlane, &QComboBox::currentIndexChanged, this, [this](int i) {
            if (i < 0 || i >= static_cast<int>(m_planeChoices.size())) {
                return;
            }
            if (m_params.upToFace && i == static_cast<int>(m_planeChoices.size()) - 1) {
                return; // the picked face
            }
            m_params.upToFace.reset();
            m_params.upToPlane = m_planeChoices[static_cast<size_t>(i)];
            preview();
        });
    }
    if (m_upToBox) {
        m_upToBox->setActive(true);
        auto drop = [this] {
            m_params.upToPoint = {};
            buildPanel();
            preview();
        };
        connect(m_upToBox, &SelectionBox::clearRequested, this, drop);
        connect(m_upToBox, &SelectionBox::removeRequested, this, drop);
    }
    m_draft = new QDoubleSpinBox;
    m_draft->setRange(-88.99, 88.99);
    m_draft->setDecimals(std::clamp(u.angleDecimals, 0, 4));
    m_draft->setSuffix(QStringLiteral("°"));
    m_draft->setValue(m_params.draft);
    m_draft->setToolTip(tr("Lean the sides in by this angle going away from the sketch (out, when negative)"));
    d1->addRow(tr("Draft"), m_draft);
    connect(m_draft, &QDoubleSpinBox::valueChanged, this, [this](double degrees) { setDraft(degrees); });

    m_direction2 = panel.addGroup(tr("Direction 2"), true);
    m_direction2->setChecked(m_params.direction2);
    m_depth2 = m_direction2->addLength(tr("Depth"), m_params.depth2, u);
    m_depth2->setRange(1e-4, 1e6);
    m_direction2->setEnabled(m_params.end != doc::EndCondition::MidPlane);
    m_direction2->setExpanded(m_params.direction2); // unchecked: just the header, as in the familiar panels

    m_thin.build(m_host, this, m_params.thin, [this] { preview(); });
    if (!m_params.cut) {
        PanelGroup* options = panel.addGroup(tr("Options"));
        QCheckBox* merge = options->addCheck(tr("Merge result"), m_params.merge);
        merge->setToolTip(tr("Join the new solid to the bodies it touches; off: always a new body."));
        connect(merge, &QCheckBox::toggled, this, [this](bool on) {
            m_params.merge = on;
            preview();
        });
    } else {
        PanelGroup* options = panel.addGroup(tr("Options"));
        QCheckBox* flip = options->addCheck(tr("Flip side to cut"), m_params.flipSide);
        flip->setToolTip(tr("Remove the material outside the contours (as deep as the cut goes) and keep what is "
                            "inside."));
        connect(flip, &QCheckBox::toggled, this, [this](bool on) { setFlipSide(on); });
    }

    connect(m_end, &QComboBox::currentIndexChanged, this, [this](int index) {
        setEnd(static_cast<doc::EndCondition>(index));
    });
    connect(m_reverse, &QCheckBox::toggled, this, [this](bool on) { setReverse(on); });
    connect(m_depth, &LengthField::valueChanged, this, [this](double mm) { setDepth(mm); });
    connect(m_direction2, &PanelGroup::toggled, this, [this](bool on) {
        m_params.direction2 = on;
        m_direction2->setExpanded(on);
        preview();
    });
    connect(m_depth2, &LengthField::valueChanged, this, [this](double mm) {
        m_params.depth2 = mm;
        preview();
    });
    m_building = false;
}

void ExtrudeCommand::setDepth(double mm) {
    if (mm <= 0.0) {
        return;
    }
    m_params.depth = mm;
    if (m_depth && m_depth->value() != mm) {
        const QSignalBlocker block(m_depth);
        m_depth->setValue(mm);
    }
    preview();
}

void ExtrudeCommand::setEnd(doc::EndCondition end) {
    const bool rebuildPanel = m_params.end != end && !m_building;
    m_params.end = end;
    if (rebuildPanel) {
        buildPanel(); // the Up To choices come and go
    }
    preview();
}

void ExtrudeCommand::setFlipSide(bool on) {
    m_params.flipSide = on;
    preview();
}

void ExtrudeCommand::setDraft(double degrees) {
    m_params.draft = degrees;
    if (m_draft && m_draft->value() != degrees) {
        const QSignalBlocker block(m_draft);
        m_draft->setValue(degrees);
    }
    preview();
}

void ExtrudeCommand::setParams(const doc::ExtrudeParams& params) {
    m_params = params;
    buildPanel();
    preview();
}

bool ExtrudeCommand::pickShape(const QUuid& bodyId, const TopoDS_Shape& shape) {
    if (!upTo() || shape.IsNull()) {
        return false;
    }
    const doc::BuiltBody* body = nullptr;
    for (const doc::BuiltBody& b : before().bodies) {
        if (b.id == bodyId) {
            body = &b;
        }
    }
    if (!body) {
        m_host.showStatus(tr("Pick on a body made before this extrude."), 6000);
        return false;
    }
    if (m_params.end == doc::EndCondition::UpToVertex) {
        const std::optional<doc::PointRef> r = pointRefFor(*body, shape);
        if (!r) {
            m_host.showStatus(tr("That gives no point: pick a corner, an edge or a face."), 6000);
            return false;
        }
        m_params.upToPoint = *r;
    } else {
        if (shape.ShapeType() != TopAbs_FACE) {
            m_host.showStatus(tr("Pick a face to extrude up to."), 6000);
            return false;
        }
        m_params.upToFace = kernel::referenceTo(body->shape, TopoDS::Face(shape));
    }
    buildPanel();
    preview();
    return true;
}

void ExtrudeCommand::selectionChanged() {
    if (m_selecting || !upTo()) {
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

void ExtrudeCommand::setReverse(bool on) {
    m_params.reverse = on;
    if (m_reverse && m_reverse->isChecked() != on) {
        const QSignalBlocker block(m_reverse);
        m_reverse->setChecked(on);
    }
    preview();
}

void ExtrudeCommand::clearPreview() {
    if (!m_preview.IsNull()) {
        if (DocumentView* view = m_host.activeView()) {
            view->viewer()->remove(m_preview);
        }
        m_preview.Nullify();
    }
}

void ExtrudeCommand::preview() {
    clearPreview();
    DocumentView* view = m_host.activeView();
    const doc::Document* d = m_host.activeDocument();
    if (!view || !d) {
        return;
    }
    const doc::PartModel& m = d->model();
    const doc::SketchFeature* sketch = m.sketch(m_params.sketch);
    if (!sketch) {
        m_host.showStatus(tr("The sketch to extrude is gone."));
        return;
    }
    QString error;
    const kernel::NamedShape tool = doc::extrudeTool(*sketch, m_params, before(), "preview", &error);
    const bool waiting = (m_params.end == doc::EndCondition::UpToVertex && !m_params.upToPoint.isSet());
    showPreviewMessage(waiting ? tr("Click the corner, edge or point to extrude up to.") : error);
    m_host.panel().setMessage(error.isEmpty() ? m_hint : error);
    if (tool.isNull() || view->viewer()->context().IsNull()) {
        return;
    }
    TopoDS_Shape shown = tool.shape;
    if (m_params.cut && m_params.flipSide) {
        // The flipped tool reaches past every body: show just the material that goes.
        BRep_Builder builder;
        TopoDS_Compound bodies;
        builder.MakeCompound(bodies);
        for (const doc::BuiltBody& b : before().bodies) {
            builder.Add(bodies, b.shape.shape);
        }
        BRepAlgoAPI_Common common(bodies, tool.shape);
        if (common.IsDone() && !common.HasErrors()) {
            shown = common.Shape();
        }
    }
    m_preview = new AIS_Shape(shown);
    m_preview->SetColor(m_params.cut ? rgb(235, 110, 70) : rgb(245, 200, 60));
    m_preview->SetTransparency(0.45);
    m_preview->SetDisplayMode(AIS_Shaded);
    view->viewer()->display(m_preview, false);
    view->viewer()->context()->Deactivate(m_preview); // not pickable

    Bnd_Box box;
    BRepBndLib::Add(tool.shape, box);
    if (!box.IsVoid()) {
        double x0, y0, z0, x1, y1, z1;
        box.Get(x0, y0, z0, x1, y1, z1);
        const gp_Ax3& plane = sketch->plane;
        const gp_Vec n(plane.Direction());
        const gp_Pnt centre((x0 + x1) / 2.0, (y0 + y1) / 2.0, (z0 + z1) / 2.0);
        if (m_modelSize < 0.0) {
            Bnd_Box model;
            for (const doc::BuiltBody& b : before().bodies) {
                BRepBndLib::Add(b.shape.shape, model);
            }
            m_modelSize = model.IsVoid() ? 0.0 : std::sqrt(model.SquareExtent());
        }
        showHandles(centre.Translated(-n * gp_Vec(plane.Location(), centre).Dot(n)),
                    std::max({2.0, 0.12 * std::sqrt(box.SquareExtent()), 0.12 * m_modelSize}));
    }
    view->viewer()->redraw();
}

void ExtrudeCommand::showHandles(const gp_Pnt& middle, double size) {
    DocumentView* view = m_host.activeView();
    const doc::Document* d = m_host.activeDocument();
    const doc::SketchFeature* sketch = d ? d->model().sketch(m_params.sketch) : nullptr;
    if (!view || !view->viewer() || !sketch) {
        return;
    }
    if (!m_handle || m_handle->viewer() != view->viewer()) {
        connect(lengthHandle(m_handle, *view->viewer(), this), &LengthHandle::dragged, this, [this](int arrow, double mm) {
            if (mm <= 0.0) {
                return; // a depth is never nothing or less
            }
            if (arrow == 1) {
                m_depth2->setValue(mm);
            } else {
                setDepth(m_params.end == doc::EndCondition::MidPlane ? 2.0 * mm : mm);
            }
        });
    }
    const gp_Dir normal = m_params.reverse ? sketch->plane.Direction().Reversed() : sketch->plane.Direction();
    const bool midPlane = m_params.end == doc::EndCondition::MidPlane;
    if (m_params.end == doc::EndCondition::Blind || midPlane) {
        m_handle->show(0, gp_Ax1(middle, normal), midPlane ? m_params.depth / 2.0 : m_params.depth, size);
    } else {
        m_handle->hide(0);
    }
    if (m_params.direction2 && !midPlane) {
        m_handle->show(1, gp_Ax1(middle, normal.Reversed()), m_params.depth2, size);
    } else {
        m_handle->hide(1);
    }
}

doc::PartModel ExtrudeCommand::applied(QUuid* featureId) const {
    const doc::Document* d = m_host.activeDocument();
    doc::PartModel next = d->model();
    *featureId = {};
    if (!m_editing.isNull()) {
        if (doc::Feature* f = next.feature(m_editing)) {
            f->extrude = m_params;
            *featureId = f->id;
        }
    } else {
        doc::Feature f;
        f.type = doc::FeatureType::Extrude;
        f.name = m_params.cut ? tr("ExtrudeCut%1").arg(++next.cutCount) : tr("Extrude%1").arg(++next.extrudeCount);
        f.body = QUuid::createUuid();
        f.extrude = m_params;
        *featureId = f.id;
        if (next.rollback >= 0 && next.rollback <= static_cast<int>(next.features.size())) {
            next.features.insert(next.features.begin() + next.rollback, f);
            ++next.rollback;
        } else {
            next.features.push_back(f);
        }
        if (doc::SketchFeature* s = next.sketch(m_params.sketch)) {
            s->visible = false; // the feature shows the result; the sketch goes out of the way
        }
    }
    doc::rebuild(next, &d->model());
    return next;
}

bool ExtrudeCommand::accept() {
    if (m_params.thin.enabled && !m_thin.valid(m_host)) {
        return false;
    }
    doc::Document* d = m_host.activeDocument();
    if (!d) {
        return true;
    }
    QUuid id;
    doc::PartModel next = applied(&id);
    const doc::Feature* f = next.feature(id);
    if (!f) {
        return true; // the edited feature is gone
    }
    if (f->state == doc::FeatureState::Error) {
        m_host.panel().setMessage(f->message);
        m_host.showStatus(f->message, 8000);
        return false; // stay open so the values can be fixed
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

void ExtrudeCommand::cancel() { finish(); }

} // namespace bl::ui
