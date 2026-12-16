#include "ui/RevolveCommand.h"

#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "kernel/Naming.h"
#include "ui/DocumentView.h"
#include "ui/PropertyPanel.h"

#include <AIS_InteractiveContext.hxx>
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

} // namespace

RevolveCommand::RevolveCommand(CommandHost& host, const QUuid& sketch, bool cut, const QUuid& editing)
    : InteractiveCommand(host), m_editing(editing) {
    m_params.sketch = sketch;
    m_params.cut = cut;
    const doc::Document* d = host.activeDocument();
    if (!d) {
        return;
    }
    if (!editing.isNull()) {
        if (const doc::Feature* f = d->model().feature(editing)) {
            m_params = f->revolve;
        }
    } else if (const doc::SketchFeature* s = d->model().sketch(sketch)) {
        m_params.axis = doc::revolveAxis(s->sketch, 0); // the centerline, stored so later lines do not change it
    }
}

const doc::BuildState& RevolveCommand::before() const {
    const doc::PartModel& m = m_host.activeDocument()->model();
    const int index = m_editing.isNull() ? (m.rollback >= 0 ? m.rollback : static_cast<int>(m.features.size()))
                                         : m.featureIndex(m_editing);
    return *stateFor(m, index);
}

void RevolveCommand::start() {
    buildPanel();
    if (DocumentView* view = m_host.activeView(); view && m_host.activeDocument()) {
        m_selecting = true;
        view->viewer()->clearSelection();
        view->viewer()->setSelectionFilter(true, true, false); // an edge or a face gives the axis
        if (!m_editing.isNull()) {
            // Show the model as the revolve found it, so its axis can be picked there.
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

void RevolveCommand::finish() {
    clearPreview();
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

void RevolveCommand::selectionChanged() {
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
    pickAxis(view->bodyOf(pick.object), pick.shape);
}

bool RevolveCommand::pickAxis(const QUuid& bodyId, const TopoDS_Shape& shape) {
    if (shape.IsNull()) {
        return false;
    }
    for (const doc::BuiltBody& b : before().bodies) {
        if (b.id != bodyId) {
            continue;
        }
        doc::AxisRef r;
        if (shape.ShapeType() == TopAbs_EDGE) {
            r.edge = kernel::edgeReferenceTo(b.shape, TopoDS::Edge(shape));
        } else if (shape.ShapeType() == TopAbs_FACE) {
            r.face = kernel::referenceTo(b.shape, TopoDS::Face(shape));
        } else {
            break;
        }
        setAxisRef(r);
        return true;
    }
    m_host.showStatus(tr("Pick a straight or round edge, or a flat, cylindrical or conical face, of a body made "
                         "before this revolve."),
                      6000);
    return false;
}

void RevolveCommand::setAxisRef(const std::optional<doc::AxisRef>& ref) {
    m_params.axisRef = ref;
    if (!m_building) {
        buildPanel();
    }
    preview();
}

void RevolveCommand::showPick() {
    if (!m_pickBox) {
        return;
    }
    const std::optional<doc::AxisRef>& r = m_params.axisRef;
    m_pickBox->setEntries(r && r->edge ? QStringList{tr("Edge<1>")}
                          : r && r->face ? QStringList{tr("Face<1>")}
                                         : QStringList{});
    m_pickBox->setActive(true);
}

void RevolveCommand::unitsChanged() {
    if (!m_building) {
        buildPanel();
    }
}

void RevolveCommand::buildPanel() {
    m_building = true;
    PropertyPanel& panel = m_host.panel();
    panel.clearContent();
    const doc::Document* d = m_host.activeDocument();
    const doc::SketchFeature* sketch = d ? d->model().sketch(m_params.sketch) : nullptr;
    const QString sketchName = sketch ? sketch->name : tr("(no sketch)");
    m_hint = tr("Keep %1 on one side of the axis. Use Thin for open curves or hollow walls.").arg(sketchName);
    panel.setMessage(m_hint);

    // Centerlines first, then the other lines of the sketch.
    m_axes.clear();
    QStringList names;
    if (sketch) {
        for (int pass = 0; pass < 2; ++pass) {
            for (const sketch::Curve& c : sketch->sketch.curves()) {
                if (c.type == sketch::CurveType::Line && c.construction == (pass == 0)) {
                    m_axes.push_back(c.id);
                    names << QString::fromStdString(sketch->sketch.name(c.id)) +
                                 (c.construction ? tr(" (centreline)") : QString());
                }
            }
        }
    }
    // Then the default axes, the reference axes made before the revolve, and a picked edge or face.
    m_axisRefs.clear();
    names << tr("X axis") << tr("Y axis") << tr("Z axis");
    for (int i = 0; i < 3; ++i) {
        doc::AxisRef r;
        r.standard = i;
        m_axisRefs.push_back(r);
    }
    if (d) {
        for (const doc::BuiltAxis& a : before().axes) {
            if (const doc::Feature* f = d->model().feature(a.id)) {
                doc::AxisRef r;
                r.feature = a.id;
                m_axisRefs.push_back(r);
                names << f->name;
            }
        }
    }
    names << tr("Picked edge or face");
    int current = 0;
    if (const std::optional<doc::AxisRef>& r = m_params.axisRef) {
        current = static_cast<int>(m_axes.size() + m_axisRefs.size()); // picked
        if (!r->edge && !r->face) {
            const auto same = std::find(m_axisRefs.begin(), m_axisRefs.end(), *r);
            current = same == m_axisRefs.end() ? current : static_cast<int>(m_axes.size() + (same - m_axisRefs.begin()));
        }
    } else if (const auto line = std::find(m_axes.begin(), m_axes.end(), m_params.axis); line != m_axes.end()) {
        current = static_cast<int>(line - m_axes.begin());
    }
    PanelGroup* axis = panel.addGroup(tr("Axis of Revolution"));
    m_axis = axis->addChoice(tr("Axis"), names, current);
    if (m_axes.empty() && !m_params.axisRef) {
        m_axis->setCurrentIndex(-1); // no centreline: an axis has to be chosen
    }
    m_axis->setToolTip(tr("A line of the sketch, a default or reference axis, or click a straight or round edge, or "
                          "a flat, cylindrical or conical face, in the graphics area"));
    m_pickBox = axis->addSelectionBox(tr("Edge or face"), 1);
    connect(m_pickBox, &SelectionBox::clearRequested, this, [this] { setAxisRef(std::nullopt); });
    connect(m_pickBox, &SelectionBox::removeRequested, this, [this] { setAxisRef(std::nullopt); });
    showPick();

    PanelGroup* d1 = panel.addGroup(tr("Direction 1"));
    m_type = d1->addChoice(tr("Revolve type"), {tr("Blind"), tr("Mid Plane")}, m_params.midPlane ? 1 : 0);
    m_reverse = d1->addCheck(tr("Reverse direction"), m_params.reverse);
    m_angle = new QDoubleSpinBox;
    m_angle->setRange(0.01, 360.0);
    m_angle->setDecimals(std::clamp(m_host.units().angleDecimals, 0, 4));
    m_angle->setSuffix(QStringLiteral("°"));
    m_angle->setValue(m_params.angle);
    d1->addRow(tr("Angle"), m_angle);

    // Direction 2: turning the other way from the sketch plane too (not with Mid Plane).
    m_direction2 = panel.addGroup(tr("Direction 2"), true);
    m_direction2->setChecked(m_params.direction2);
    m_angle2 = new QDoubleSpinBox;
    m_angle2->setRange(0.01, 360.0);
    m_angle2->setDecimals(std::clamp(m_host.units().angleDecimals, 0, 4));
    m_angle2->setSuffix(QStringLiteral("°"));
    m_angle2->setValue(m_params.angle2);
    m_direction2->addRow(tr("Angle"), m_angle2);
    m_direction2->setEnabled(!m_params.midPlane);
    m_direction2->setExpanded(m_params.direction2);
    connect(m_direction2, &PanelGroup::toggled, this, [this](bool on) {
        m_direction2->setExpanded(on);
        setDirection2(on, m_params.angle2);
    });
    connect(m_angle2, &QDoubleSpinBox::valueChanged, this,
            [this](double degrees) { setDirection2(m_params.direction2, degrees); });

    m_thin.build(m_host, this, m_params.thin, [this] { preview(); });
    if (!m_params.cut) {
        PanelGroup* options = panel.addGroup(tr("Options"));
        QCheckBox* merge = options->addCheck(tr("Merge result"), m_params.merge);
        merge->setToolTip(tr("Join the new solid to the bodies it touches; off: always a new body."));
        connect(merge, &QCheckBox::toggled, this, [this](bool on) {
            m_params.merge = on;
            preview();
        });
    }

    connect(m_axis, &QComboBox::currentIndexChanged, this, [this](int index) {
        const int lines = static_cast<int>(m_axes.size());
        if (index >= 0 && index < lines) {
            m_params.axis = m_axes[static_cast<size_t>(index)];
            setAxisRef(std::nullopt);
        } else if (index >= lines && index < lines + static_cast<int>(m_axisRefs.size())) {
            setAxisRef(m_axisRefs[static_cast<size_t>(index - lines)]);
        } else {
            m_host.showStatus(tr("Click a straight or round edge, or a flat, cylindrical or conical face."), 6000);
        }
    });
    connect(m_type, &QComboBox::currentIndexChanged, this, [this](int index) { setMidPlane(index == 1); });
    connect(m_reverse, &QCheckBox::toggled, this, [this](bool on) { setReverse(on); });
    connect(m_angle, &QDoubleSpinBox::valueChanged, this, [this](double degrees) { setAngle(degrees); });
    m_building = false;
}

void RevolveCommand::setAngle(double degrees) {
    if (degrees <= 0.0 || degrees > 360.0) {
        return;
    }
    m_params.angle = degrees;
    if (m_angle && m_angle->value() != degrees) {
        const QSignalBlocker block(m_angle);
        m_angle->setValue(degrees);
    }
    preview();
}

void RevolveCommand::setDirection2(bool on, double degrees) {
    m_params.direction2 = on;
    if (degrees > 0.0 && degrees <= 360.0) {
        m_params.angle2 = degrees;
    }
    if (m_direction2 && m_direction2->isChecked() != on) {
        const QSignalBlocker block(m_direction2);
        m_direction2->setChecked(on);
        m_direction2->setExpanded(on);
    }
    if (m_angle2 && m_angle2->value() != m_params.angle2) {
        const QSignalBlocker block(m_angle2);
        m_angle2->setValue(m_params.angle2);
    }
    preview();
}

void RevolveCommand::setMidPlane(bool on) {
    m_params.midPlane = on;
    if (m_direction2) {
        m_direction2->setEnabled(!on);
    }
    if (m_type && m_type->currentIndex() != (on ? 1 : 0)) {
        const QSignalBlocker block(m_type);
        m_type->setCurrentIndex(on ? 1 : 0);
    }
    preview();
}

void RevolveCommand::setReverse(bool on) {
    m_params.reverse = on;
    if (m_reverse && m_reverse->isChecked() != on) {
        const QSignalBlocker block(m_reverse);
        m_reverse->setChecked(on);
    }
    preview();
}

void RevolveCommand::clearPreview() {
    if (!m_preview.IsNull()) {
        if (DocumentView* view = m_host.activeView()) {
            view->viewer()->remove(m_preview);
        }
        m_preview.Nullify();
    }
}

void RevolveCommand::preview() {
    clearPreview();
    DocumentView* view = m_host.activeView();
    const doc::Document* d = m_host.activeDocument();
    if (!view || !d) {
        return;
    }
    const doc::SketchFeature* sketch = d->model().sketch(m_params.sketch);
    if (!sketch) {
        m_host.showStatus(tr("The sketch to revolve is gone."));
        return;
    }
    QString error;
    const kernel::NamedShape tool = doc::revolveTool(*sketch, m_params, &before(), "preview", &error);
    showPreviewMessage(error);
    m_host.panel().setMessage(error.isEmpty() ? m_hint : error);
    if (tool.isNull() || view->viewer()->context().IsNull()) {
        return;
    }
    m_preview = new AIS_Shape(tool.shape);
    m_preview->SetColor(m_params.cut ? rgb(235, 110, 70) : rgb(245, 200, 60));
    m_preview->SetTransparency(0.45);
    m_preview->SetDisplayMode(AIS_Shaded);
    view->viewer()->display(m_preview, false);
    view->viewer()->context()->Deactivate(m_preview); // not pickable
    view->viewer()->redraw();
}

doc::PartModel RevolveCommand::applied(QUuid* featureId) const {
    const doc::Document* d = m_host.activeDocument();
    doc::PartModel next = d->model();
    *featureId = {};
    if (!m_editing.isNull()) {
        if (doc::Feature* f = next.feature(m_editing)) {
            f->revolve = m_params;
            *featureId = f->id;
        }
    } else {
        doc::Feature f;
        f.type = doc::FeatureType::Revolve;
        f.name = m_params.cut ? tr("RevolveCut%1").arg(++next.revolveCutCount) : tr("Revolve%1").arg(++next.revolveCount);
        f.body = QUuid::createUuid();
        f.revolve = m_params;
        *featureId = f.id;
        if (next.rollback >= 0 && next.rollback <= static_cast<int>(next.features.size())) {
            next.features.insert(next.features.begin() + next.rollback, f);
            ++next.rollback;
        } else {
            next.features.push_back(f);
        }
        if (doc::SketchFeature* s = next.sketch(m_params.sketch)) {
            s->visible = false;
        }
    }
    doc::rebuild(next, &d->model());
    return next;
}

bool RevolveCommand::accept() {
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
        return true;
    }
    if (f->state == doc::FeatureState::Error) {
        m_host.panel().setMessage(f->message);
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

void RevolveCommand::cancel() { finish(); }

} // namespace bl::ui
