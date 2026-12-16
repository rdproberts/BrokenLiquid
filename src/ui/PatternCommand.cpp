#include "ui/PatternCommand.h"

#include "doc/Document.h"
#include "doc/PatternLayout.h"
#include "doc/Rebuild.h"
#include "kernel/Features.h"
#include "kernel/Naming.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/PropertyPanel.h"

#include <AIS_Shape.hxx>
#include <BRep_Builder.hxx>
#include <Prs3d_Drawer.hxx>
#include <Prs3d_LineAspect.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QLineEdit>
#include <QSignalBlocker>
#include <QSpinBox>

#include <spdlog/spdlog.h>

#include <algorithm>

namespace bl::ui {
namespace {

Quantity_Color rgb(int r, int g, int b) { return Quantity_Color(r / 255.0, g / 255.0, b / 255.0, Quantity_TOC_sRGB); }

Handle(AIS_Shape) overlay(const TopoDS_Shape& shape, const Quantity_Color& fill, const Quantity_Color& edges) {
    Handle(AIS_Shape) s = new AIS_Shape(shape);
    s->SetColor(fill);
    s->SetDisplayMode(AIS_Shaded);
    s->SetWidth(3.0);
    s->Attributes()->SetFaceBoundaryDraw(true);
    s->Attributes()->SetFaceBoundaryAspect(new Prs3d_LineAspect(edges, Aspect_TOL_SOLID, 1.0));
    return s;
}

std::vector<const kernel::NamedShape*> shapesOf(const doc::BuildState& state) {
    std::vector<const kernel::NamedShape*> out;
    for (const doc::BuiltBody& b : state.bodies) {
        out.push_back(&b.shape);
    }
    return out;
}

// The edge or face an axis reference was picked from (null for a model axis or a lost pick).
TopoDS_Shape pickedShape(const doc::AxisRef& ref, const doc::BuildState& state) {
    if (ref.edge) {
        const kernel::ResolvedEdge r = kernel::resolveEdge(shapesOf(state), *ref.edge);
        return r.status == kernel::RefStatus::Missing ? TopoDS_Shape() : TopoDS_Shape(r.edge);
    }
    if (ref.face) {
        const kernel::Resolved r = kernel::resolve(shapesOf(state), *ref.face);
        return r.status == kernel::RefStatus::Missing ? TopoDS_Shape() : TopoDS_Shape(r.face);
    }
    return {};
}

bool contains(const std::vector<QUuid>& ids, const QUuid& id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); }

} // namespace

PatternCommand::PatternCommand(CommandHost& host, doc::PatternType type, const QUuid& editing, const QUuid& selected)
    : InteractiveCommand(host), m_editing(editing) {
    m_params.type = type;
    m_params.direction2.standard = 1; // a second row along Y
    if (fill()) {
        m_params.angle = 0;
    } else if (type == doc::PatternType::Circular) {
        m_params.direction.standard = 2; // round the Z axis
        m_params.count = 4;
    }
    const doc::Document* d = host.activeDocument();
    if (!d) {
        return;
    }
    const doc::PartModel& m = d->model();
    m_index = m.rollback >= 0 ? m.rollback : static_cast<int>(m.features.size());
    if (const doc::Feature* f = editing.isNull() ? nullptr : m.feature(editing)) {
        m_params = f->pattern;
        m_index = m.featureIndex(editing);
        m_bodiesMode = m_params.features.empty();
    }
    static const auto empty = std::make_shared<const doc::BuildState>();
    m_before = m_index > 0 && m.features[static_cast<size_t>(m_index - 1)].after
                   ? m.features[static_cast<size_t>(m_index - 1)].after
                   : empty;
    if (editing.isNull() && !selected.isNull() && contains(eligibleFeatures(), selected)) {
        m_params.features.push_back(selected);
    }
}

QString PatternCommand::id() const {
    if (curve() || fill()) {
        return curve() ? QStringLiteral("features.curvePattern") : QStringLiteral("features.fillPattern");
    }
    return linear() ? QStringLiteral("features.linearPattern") : QStringLiteral("features.circularPattern");
}

QString PatternCommand::title() const {
    if (curve() || fill()) {
        return curve() ? tr("Curve Pattern") : tr("Fill Pattern");
    }
    return linear() ? tr("Linear Pattern") : tr("Circular Pattern");
}

QString PatternCommand::iconName() const {
    if (curve() || fill()) {
        return curve() ? QStringLiteral("curve-pattern") : QStringLiteral("fill-pattern");
    }
    return linear() ? QStringLiteral("linear-pattern") : QStringLiteral("circular-pattern");
}

std::vector<QUuid> PatternCommand::eligibleFeatures() const {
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

void PatternCommand::start() {
    DocumentView* view = m_host.activeView();
    buildPanel();
    if (!view) {
        return;
    }
    m_selecting = true;
    view->viewer()->clearSelection();
    view->viewer()->setSelectionFilter(true, true, false);
    if (!m_editing.isNull()) {
        // Show the model as the pattern found it, so its edges and faces can be picked.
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

void PatternCommand::unitsChanged() {
    if (!m_building && !m_done) {
        buildPanel();
        preview();
    }
}

void PatternCommand::buildPanel() {
    m_building = true;
    PropertyPanel& panel = m_host.panel();
    panel.clearContent();
    panel.setMessage(linear() ? tr("Tick what to copy, then set the direction: a model axis, or click a straight edge "
                                   "or a flat face in the graphics area.")
                              : tr("Tick what to copy, then set the axis: a model axis, or click a round edge or a "
                                   "cylindrical face in the graphics area."));
    const doc::PartModel& m = m_host.activeDocument()->model();

    if (curve() || fill()) {
        m_hint = curve() ? tr("Choose what to copy and pick joined edges or a path sketch.")
                         : tr("Tick features to fill a flat face or a closed sketch. The first feature sets the centre.");
        panel.setMessage(m_hint);
    }
    PanelGroup* items = panel.addGroup(tr("Copy"));
    m_mode = items->addChoice(tr("Pattern of"), {tr("Features"), tr("Bodies")}, m_bodiesMode ? 1 : 0);
    m_mode->setEnabled(!fill());
    connect(m_mode, &QComboBox::currentIndexChanged, this, [this](int i) {
        m_bodiesMode = i == 1;
        buildPanel();
        preview();
    });
    m_itemChecks.clear();
    if (m_bodiesMode) {
        for (const doc::BuiltBody& b : m_before->bodies) {
            const doc::Body* shown = m.body(b.id);
            const doc::Feature* creator = m.feature(b.creator);
            const QString name = shown ? shown->name : creator ? creator->name : tr("Body");
            QCheckBox* check =
                items->addCheck(name, !m_noBodies && (m_params.bodies.empty() || contains(m_params.bodies, b.id)));
            connect(check, &QCheckBox::toggled, this, [this] { itemsChanged(); });
            m_itemChecks.emplace_back(b.id, check);
        }
        if (m_before->bodies.empty()) {
            items->addText(tr("There is no body yet."));
        }
    } else {
        const std::vector<QUuid> eligible = eligibleFeatures();
        for (const QUuid& id : eligible) {
            QCheckBox* check = items->addCheck(m.feature(id)->name, contains(m_params.features, id));
            connect(check, &QCheckBox::toggled, this, [this] { itemsChanged(); });
            m_itemChecks.emplace_back(id, check);
        }
        if (eligible.empty()) {
            items->addText(fill() ? tr("Create a feature to fill with first.")
                                  : tr("No feature to copy yet. Choose bodies to pattern."));
        }
    }

    if (curve() || fill()) {
        addLayout();
    } else {
        addDirection(panel.addGroup(linear() ? tr("Direction 1") : tr("Axis")), false);
    }
    if (linear()) {
        m_second = panel.addGroup(tr("Direction 2"), true);
        addDirection(m_second, true);
        m_second->setChecked(m_params.useDirection2);
        connect(m_second, &PanelGroup::toggled, this, [this](bool on) { setUseDirection2(on); });
    } else {
        m_second = nullptr;
    }

    m_merge = nullptr;
    if (m_bodiesMode) {
        PanelGroup* options = panel.addGroup(tr("Options"));
        m_merge = options->addCheck(tr("Merge copies into the bodies they touch"), m_params.merge);
        m_merge->setToolTip(tr("Untick to make every copy a body of its own"));
        connect(m_merge, &QCheckBox::toggled, this, [this](bool on) { setMerge(on); });
    }
    m_building = false;
    updateBoxes();
}

void PatternCommand::setLayout(const doc::PatternParams& p) {
    m_params = p;
    m_bodiesMode = !fill() && p.features.empty();
    buildPanel();
    preview();
}

void PatternCommand::addLayout() {
    const auto& model = m_host.activeDocument()->model();
    auto* group = m_host.panel().addGroup(fill() ? tr("Fill region") : tr("Path"));
    QStringList names{fill() ? tr("Pick a flat face") : tr("Pick model edges")};
    std::vector<QUuid> ids{{}};
    int current = 0;
    for (const auto& s : model.sketches) {
        const int index = model.featureIndex(s.id);
        if (index >= 0 && index < m_index) {
            if (s.id == m_params.sketch) {
                current = static_cast<int>(ids.size());
            }
            names << s.name;
            ids.push_back(s.id);
        }
    }
    auto* choice = group->addChoice(tr("Source"), names, current);
    connect(choice, &QComboBox::currentIndexChanged, this, [this, ids](int i) {
        m_params.sketch = ids.at(static_cast<size_t>(i));
        m_params.face.reset();
        m_params.edges.clear();
        unitsChanged();
    });
    if (current == 0) {
        auto* picks = group->addSelectionBox(fill() ? tr("Pick face") : tr("Pick connected edges"), fill() ? 1 : 3);
        QStringList entries;
        if (m_params.face) {
            entries << tr("Face");
        }
        for (size_t i = 0; i < m_params.edges.size(); ++i) {
            entries << tr("Edge %1").arg(i + 1);
        }
        picks->setEntries(entries);
        picks->setActive(true);
        connect(picks, &SelectionBox::removeRequested, this, [this](int i) {
            if (fill()) {
                m_params.face.reset();
            } else {
                m_params.edges.erase(m_params.edges.begin() + i);
            }
            unitsChanged();
        });
        connect(picks, &SelectionBox::clearRequested, this, [this] {
            m_params.face.reset();
            m_params.edges.clear();
            unitsChanged();
        });
    }
    auto* size = m_host.panel().addGroup(tr("Instances"));
    if (fill()) {
        auto* layout = size->addChoice(tr("Layout"), {tr("Square"), tr("Staggered"), tr("Rings")},
                                       static_cast<int>(m_params.layout));
        connect(layout, &QComboBox::currentIndexChanged, this, [this](int i) {
            m_params.layout = static_cast<doc::FillLayout>(i);
            preview();
        });
        m_angle = new QDoubleSpinBox;
        m_angle->setRange(-360, 360);
        m_angle->setValue(m_params.angle);
        m_angle->setSuffix(tr("°"));
        size->addRow(tr("Angle"), m_angle);
        connect(m_angle, &QDoubleSpinBox::valueChanged, this, [this](double value) {
            m_params.angle = value;
            preview();
        });
        m_margin = size->addLength(tr("Margin"), m_params.margin, m_host.units());
        connect(m_margin, &LengthField::valueChanged, this, [this](double mm) {
            m_params.margin = mm;
            preview();
        });
        auto* limit = size->addCheck(tr("Limit count"), m_params.limitFill);
        connect(limit, &QCheckBox::toggled, this, [this](bool on) {
            m_params.limitFill = on;
            m_count[0]->setEnabled(on);
            preview();
        });
    } else {
        auto* equal = size->addCheck(tr("Equal spacing over the whole path"), m_params.equal);
        connect(equal, &QCheckBox::toggled, this, [this](bool on) {
            m_params.equal = on;
            m_spacing[0]->setEnabled(!on);
            preview();
        });
        auto* turn = size->addCheck(tr("Turn with the tangent"), m_params.turn);
        connect(turn, &QCheckBox::toggled, this, [this](bool on) {
            m_params.turn = on;
            preview();
        });
        m_reverse[0] = size->addCheck(tr("Reverse direction"), m_params.reverse);
        connect(m_reverse[0], &QCheckBox::toggled, this, [this](bool on) { setReverse(on); });
    }
    m_count[0] = new QSpinBox;
    m_count[0]->setRange(1, 1000);
    m_count[0]->setValue(m_params.count);
    m_count[0]->setEnabled(!fill() || m_params.limitFill);
    size->addRow(tr("Count"), m_count[0]);
    connect(m_count[0], &QSpinBox::valueChanged, this, [this](int n) { setCount(n); });
    m_spacing[0] = size->addLength(tr("Spacing"), m_params.spacing, m_host.units());
    m_spacing[0]->setEnabled(fill() || !m_params.equal);
    connect(m_spacing[0], &LengthField::valueChanged, this, [this](double mm) {
        m_params.spacing = mm;
        preview();
    });
    QStringList skip;
    for (int i : m_params.skip) {
        skip << QString::number(i);
    }
    auto* skipField = new QLineEdit(m_badSkip.isEmpty() ? skip.join(QStringLiteral(", ")) : m_badSkip);
    skipField->setPlaceholderText(tr("e.g. 1, 4"));
    size->addRow(tr("Skip"), skipField);
    connect(skipField, &QLineEdit::textChanged, this, [this](const QString& text) {
        m_params.skip.clear();
        m_badSkip.clear();
        for (const auto& item : text.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            const int i = item.trimmed().toInt();
            if (i <= 0 || i >= 1000) {
                m_badSkip = text;
                break;
            }
            m_params.skip.push_back(i);
        }
        preview();
    });
}

void PatternCommand::addDirection(PanelGroup* group, bool second) {
    const int k = second ? 1 : 0;
    const doc::AxisRef& ref = second ? m_params.direction2 : m_params.direction;
    // The default axes, the reference axes made before the pattern, then whatever was picked.
    QStringList names{tr("X axis"), tr("Y axis"), tr("Z axis")};
    std::vector<doc::AxisRef>& refs = m_axisRefs[k];
    refs.clear();
    for (int i = 0; i < 3; ++i) {
        doc::AxisRef r;
        r.standard = i;
        refs.push_back(r);
    }
    for (const doc::BuiltAxis& a : m_before->axes) {
        if (const doc::Feature* f = m_host.activeDocument()->model().feature(a.id)) {
            doc::AxisRef r;
            r.feature = a.id;
            refs.push_back(r);
            names << f->name;
        }
    }
    const bool picked = ref.edge || ref.face;
    names << tr("Picked edge or face");
    int current = picked ? static_cast<int>(refs.size()) : std::clamp(ref.standard, 0, 2);
    for (size_t i = 3; i < refs.size() && !picked; ++i) {
        if (refs[i].feature == ref.feature) {
            current = static_cast<int>(i);
        }
    }
    m_axis[k] = group->addChoice(linear() ? tr("Along") : tr("About"), names, current);
    connect(m_axis[k], &QComboBox::currentIndexChanged, this, [this, second](int i) {
        setPickingSecond(second);
        const std::vector<doc::AxisRef>& choices = m_axisRefs[second ? 1 : 0];
        if (i >= 0 && i < static_cast<int>(choices.size())) {
            setDirection(choices[static_cast<size_t>(i)], second);
        }
    });
    m_box[k] = group->addSelectionBox(linear() ? tr("Straight edge or flat face") : tr("Round edge or face"), 1);
    connect(m_box[k], &SelectionBox::activated, this, [this, second] { setPickingSecond(second); });
    const auto dropPick = [this, second] {
        doc::AxisRef r;
        r.standard = second ? 1 : (linear() ? 0 : 2);
        setDirection(r, second);
    };
    connect(m_box[k], &SelectionBox::clearRequested, this, dropPick);
    connect(m_box[k], &SelectionBox::removeRequested, this, dropPick);
    m_reverse[k] = group->addCheck(tr("Reverse direction"), second ? m_params.reverse2 : m_params.reverse);
    connect(m_reverse[k], &QCheckBox::toggled, this, [this, second](bool on) { setReverse(on, second); });

    if (linear()) {
        m_spacing[k] = group->addLength(tr("Spacing"), second ? m_params.spacing2 : m_params.spacing, m_host.units());
        m_spacing[k]->setRange(1e-3, 1e5);
        connect(m_spacing[k], &LengthField::valueChanged, this, [this, second](double mm) { setSpacing(mm, second); });
    } else {
        m_angle = new QDoubleSpinBox;
        m_angle->setRange(0.01, 360.0);
        m_angle->setDecimals(std::clamp(m_host.units().angleDecimals, 0, 4));
        m_angle->setSuffix(QStringLiteral("°"));
        m_angle->setValue(m_params.angle);
        m_angle->setToolTip(tr("The angle the copies spread over; 360° spaces them evenly all round"));
        group->addRow(tr("Angle"), m_angle);
        connect(m_angle, &QDoubleSpinBox::valueChanged, this, [this](double degrees) { setAngle(degrees); });
    }
    m_count[k] = new QSpinBox;
    m_count[k]->setRange(linear() ? 1 : 2, 1000);
    m_count[k]->setValue(second ? m_params.count2 : m_params.count);
    m_count[k]->setToolTip(tr("How many there are, the original included"));
    group->addRow(tr("Instances"), m_count[k]);
    connect(m_count[k], &QSpinBox::valueChanged, this, [this, second](int n) { setCount(n, second); });
}

void PatternCommand::updateBoxes() {
    for (int k = 0; k < 2; ++k) {
        if (!m_box[k] || (k == 1 && !m_second)) {
            continue;
        }
        const doc::AxisRef& ref = k == 1 ? m_params.direction2 : m_params.direction;
        m_box[k]->setEntries(ref.edge ? QStringList{tr("Edge<1>")} : ref.face ? QStringList{tr("Face<1>")} : QStringList{});
        m_box[k]->setActive((k == 1) == m_pickingSecond);
    }
}

void PatternCommand::setPickingSecond(bool second) {
    m_pickingSecond = second && linear();
    updateBoxes();
}

void PatternCommand::itemsChanged() {
    std::vector<QUuid> on;
    for (const auto& [id, check] : m_itemChecks) {
        if (check->isChecked()) {
            on.push_back(id);
        }
    }
    if (m_bodiesMode) {
        m_noBodies = on.empty();
        m_params.bodies = on.size() == m_itemChecks.size() ? std::vector<QUuid>{} : on;
    } else {
        m_params.features = on;
    }
    preview();
}

void PatternCommand::setFeatures(const std::vector<QUuid>& features) {
    m_bodiesMode = false;
    m_params.features = features;
    buildPanel();
    preview();
}

void PatternCommand::setBodies(const std::vector<QUuid>& bodies) {
    m_bodiesMode = true;
    m_noBodies = false;
    m_params.bodies = bodies;
    buildPanel();
    preview();
}

void PatternCommand::setDirection(const doc::AxisRef& axis, bool second) {
    (second ? m_params.direction2 : m_params.direction) = axis;
    if (second && linear()) {
        m_params.useDirection2 = true;
    }
    if (QComboBox* combo = m_axis[second ? 1 : 0]) {
        const QSignalBlocker block(combo);
        const std::vector<doc::AxisRef>& refs = m_axisRefs[second ? 1 : 0];
        int index = static_cast<int>(refs.size()); // "Picked edge or face"
        if (!axis.edge && !axis.face) {
            index = std::clamp(axis.standard, 0, 2);
            for (size_t i = 3; i < refs.size(); ++i) {
                if (!axis.feature.isNull() && refs[i].feature == axis.feature) {
                    index = static_cast<int>(i);
                }
            }
        }
        combo->setCurrentIndex(index);
    }
    if (second && m_second && !m_second->isChecked()) {
        const QSignalBlocker block(m_second);
        m_second->setChecked(true);
    }
    updateBoxes();
    preview();
}

void PatternCommand::setUseDirection2(bool on) {
    m_params.useDirection2 = on && linear();
    if (m_second && m_second->isChecked() != m_params.useDirection2) {
        const QSignalBlocker block(m_second);
        m_second->setChecked(m_params.useDirection2);
    }
    setPickingSecond(m_params.useDirection2);
    preview();
}

void PatternCommand::setReverse(bool reverse, bool second) {
    (second ? m_params.reverse2 : m_params.reverse) = reverse;
    if (QCheckBox* check = m_reverse[second ? 1 : 0]; check && check->isChecked() != reverse) {
        const QSignalBlocker block(check);
        check->setChecked(reverse);
    }
    preview();
}

void PatternCommand::setSpacing(double mm, bool second) {
    if (mm <= 0.0) {
        return;
    }
    (second ? m_params.spacing2 : m_params.spacing) = mm;
    if (LengthField* field = m_spacing[second ? 1 : 0]; field && field->value() != mm) {
        const QSignalBlocker block(field);
        field->setValue(mm);
    }
    preview();
}

void PatternCommand::setCount(int count, bool second) {
    (second ? m_params.count2 : m_params.count) = count;
    if (QSpinBox* spin = m_count[second ? 1 : 0]; spin && spin->value() != count) {
        const QSignalBlocker block(spin);
        spin->setValue(count);
    }
    preview();
}

void PatternCommand::setAngle(double degrees) {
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

void PatternCommand::setMerge(bool merge) {
    m_params.merge = merge;
    if (m_merge && m_merge->isChecked() != merge) {
        const QSignalBlocker block(m_merge);
        m_merge->setChecked(merge);
    }
    preview();
}

bool PatternCommand::pickShape(const QUuid& body, const TopoDS_Shape& shape) {
    DocumentView* view = m_host.activeView();
    return view && view->viewer()->select(view->objectOf(body), shape);
}

void PatternCommand::selectionChanged() {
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
    const render::OcctViewer::Pick& pick = picks.back();
    const QUuid id = view->bodyOf(pick.object);
    std::optional<doc::AxisRef> ref;
    for (const doc::BuiltBody& b : m_before->bodies) {
        if (b.id != id || pick.shape.IsNull()) {
            continue;
        }
        doc::AxisRef r;
        if (pick.shape.ShapeType() == TopAbs_EDGE) {
            r.edge = kernel::edgeReferenceTo(b.shape, TopoDS::Edge(pick.shape));
        } else if (pick.shape.ShapeType() == TopAbs_FACE) {
            r.face = kernel::referenceTo(b.shape, TopoDS::Face(pick.shape));
        } else {
            break;
        }
        ref = r;
        break;
    }
    // The pick only says which way; the selection is cleared for the next one.
    m_selecting = true;
    view->viewer()->clearSelection();
    m_selecting = false;
    if (!ref) {
        return;
    }
    if (curve() || fill()) {
        if (curve() && ref->edge) {
            auto& edges = m_params.edges;
            if (std::find(edges.begin(), edges.end(), *ref->edge) != edges.end()) {
                std::erase(edges, *ref->edge);
            } else {
                edges.push_back(*ref->edge);
            }
        } else if (fill() && ref->face && kernel::planeOfFace(pick.shape)) {
            m_params.face = ref->face;
        } else {
            m_host.panel().setMessage(curve() ? tr("Pick a path edge.") : tr("Pick a flat face."));
            return;
        }
        m_params.sketch = {};
        unitsChanged();
        return;
    }
    QString why;
    if (!doc::resolveAxis(*ref, *m_before, &why)) {
        m_host.showStatus(why, 6000);
        return;
    }
    setDirection(*ref, m_pickingSecond);
}

doc::PatternParams PatternCommand::params() const {
    doc::PatternParams p = m_params;
    if (m_bodiesMode) {
        p.features.clear();
    } else {
        p.bodies.clear();
    }
    if (!linear()) {
        p.useDirection2 = false;
    }
    return p;
}

doc::PartModel PatternCommand::applied(QUuid* featureId) const {
    const doc::Document* d = m_host.activeDocument();
    doc::PartModel next = d->model();
    *featureId = {};
    if (!m_editing.isNull()) {
        if (doc::Feature* f = next.feature(m_editing)) {
            f->pattern = params();
            *featureId = f->id;
        }
    } else {
        doc::Feature f;
        f.type = doc::FeatureType::Pattern;
        f.name = curve() ? tr("CurvePattern%1").arg(++next.curvePatternCount)
                 : fill() ? tr("FillPattern%1").arg(++next.fillPatternCount)
                 : linear() ? tr("LinearPattern%1").arg(++next.linearPatternCount)
                            : tr("CircularPattern%1").arg(++next.circularPatternCount);
        f.pattern = params();
        *featureId = f.id;
        if (next.rollback >= 0 && next.rollback <= static_cast<int>(next.features.size())) {
            next.features.insert(next.features.begin() + next.rollback, f);
            ++next.rollback;
        } else {
            next.features.push_back(f);
        }
    }
    if (auto* sketch = next.sketch(m_params.sketch)) {
        sketch->visible = false;
    }
    doc::rebuild(next, &d->model());
    return next;
}

int PatternCommand::instanceCount() const { return m_instances; }

void PatternCommand::preview() {
    DocumentView* view = m_host.activeView();
    const doc::Document* d = m_host.activeDocument();
    if (!view || !d || m_building || m_done) {
        return;
    }
    view->viewer()->clearTemporary();
    m_instances = 0;
    const doc::PatternParams p = params();
    if (m_bodiesMode ? m_before->bodies.empty() || m_noBodies : p.features.empty()) {
        showPreviewMessage({});
    }
    // The picked edges or faces giving the directions, in blue.
    for (const doc::AxisRef* ref : {&p.direction, p.useDirection2 ? &p.direction2 : nullptr}) {
        if (ref) {
            if (const TopoDS_Shape shape = pickedShape(*ref, *m_before); !shape.IsNull()) {
                view->viewer()->showTemporary(overlay(shape, rgb(70, 130, 220), rgb(30, 70, 150)));
            }
        }
    }
    if (m_bodiesMode ? m_before->bodies.empty() || m_noBodies : p.features.empty()) {
        return;
    }
    QString why;
    if (!m_badSkip.isEmpty()) {
        m_host.panel().setMessage(tr("Give copy numbers separated by commas, starting at 1."));
        return;
    }
    const auto moves = doc::layoutPattern(p, *m_before, d->model(), &why);
    if (curve() || fill()) {
        m_host.panel().setMessage(why.isEmpty() ? m_hint : why);
    }
    if (!moves) {
        showPreviewMessage(why);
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
    // The copies on their own, in yellow: the solids each copied feature adds or cuts, or the bodies.
    std::vector<kernel::NamedShape> originals;
    const doc::PartModel& m = d->model();
    if (m_bodiesMode) {
        for (const doc::BuiltBody& b : m_before->bodies) {
            if (p.bodies.empty() || contains(p.bodies, b.id)) {
                originals.push_back(b.shape);
            }
        }
    } else {
        for (const QUuid& seedId : p.features) {
            const doc::Feature* seed = m.feature(seedId);
            bool cut = false, merge = true;
            if (const kernel::NamedShape tool = seed ? doc::featureTool(m, *seed, *m_before, &cut, &merge)
                                                     : kernel::NamedShape{};
                !tool.isNull()) {
                originals.push_back(tool);
            }
        }
    }
    BRep_Builder builder;
    TopoDS_Compound shapes;
    builder.MakeCompound(shapes);
    const auto keep = [](const std::string& name) { return name; };
    for (const kernel::NamedShape& original : originals) {
        for (const auto& [n, move] : *moves) {
            const kernel::NamedShape copy = kernel::transformed(original, move, keep);
            if (!copy.isNull()) {
                builder.Add(shapes, copy.shape);
            }
        }
    }
    m_instances = static_cast<int>(moves->size());
    view->viewer()->showTemporary(overlay(shapes, rgb(245, 200, 60), rgb(150, 110, 20)));
}

void PatternCommand::finish() {
    m_done = true;
    if (DocumentView* view = m_host.activeView()) {
        view->viewer()->clearTemporary();
        m_selecting = true;
        view->viewer()->clearSelection();
        view->setBodiesOverride(std::nullopt);
    }
}

bool PatternCommand::accept() {
    if (!m_badSkip.isEmpty()) {
        m_host.panel().setMessage(tr("Give copy numbers separated by commas, starting at 1."));
        return false;
    }
    for (auto* field : {m_margin, m_spacing[0]}) {
        if ((curve() || fill()) && field && field->isEnabled() && field->property("invalid").toBool()) {
            m_host.panel().setMessage(tr("Enter a valid length."));
            field->setFocus();
            return false;
        }
    }
    doc::Document* d = m_host.activeDocument();
    if (!d) {
        return true;
    }
    const doc::PatternParams p = params();
    if (m_bodiesMode ? m_noBodies : p.features.empty()) {
        m_host.showStatus(m_bodiesMode ? tr("Tick at least one body to copy.") : tr("Tick at least one feature to copy."),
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

void PatternCommand::cancel() { finish(); }

void MainWindow::runCurveFillDemo() {
    auto* d = activeDocument();
    if (!d) {
        return;
    }
    QUuid plate, hole, block, path;
    d->transact(tr("Pattern seeds"), [&](doc::PartModel& m) {
        const auto cylinder = [&](double diameter, double height, bool cut) {
            auto& f = m.features.emplace_back();
            f.type = doc::FeatureType::Primitive;
            f.name = tr("Cylinder%1").arg(++m.primitiveCounts[1]);
            f.primitive.kind = doc::PrimitiveKind::Cylinder;
            f.primitive.diameter = diameter;
            f.primitive.height = height;
            f.primitive.cut = cut;
            return f.id;
        };
        plate = cylinder(50.4, 10, false);
        hole = cylinder(4, 20, true);
        auto& pin = m.features.emplace_back();
        pin.type = doc::FeatureType::Primitive;
        pin.name = tr("Box%1").arg(++m.primitiveCounts[0]);
        pin.primitive.merge = false;
        pin.primitive.x = 34;
        pin.primitive.width = 5;
        pin.primitive.depth = 2;
        pin.primitive.height = 10;
        pin.body = block = QUuid::createUuid();
        auto& sk = m.sketches.emplace_back();
        sk.name = tr("Sketch%1").arg(++m.sketchCount);
        sk.sketch.addCircle(0, 0, 34);
        auto& entry = m.features.emplace_back();
        entry.type = doc::FeatureType::Sketch;
        entry.id = path = sk.id;
        return true;
    });
    for (bool fill : {true, false}) {
        doc::PatternParams p;
        if (fill) {
            const auto& body = d->model().bodies.front().named;
            const auto top = body.find(doc::namingKey(plate) + "/EndCap");
            if (top.empty()) {
                return;
            }
            p.type = doc::PatternType::Fill;
            p.features = {hole};
            p.face = kernel::referenceTo(body, top.front());
            p.layout = doc::FillLayout::Staggered;
            p.margin = 3;
        } else {
            p.type = doc::PatternType::Curve;
            p.bodies = {block};
            p.sketch = path;
            p.count = 12;
            p.turn = true;
            p.merge = false;
        }
        startCommand(std::make_unique<PatternCommand>(*this, p.type));
        auto* cmd = dynamic_cast<PatternCommand*>(m_command.get());
        if (!cmd) {
            return;
        }
        cmd->setLayout(p);
        if (cmd->instanceCount() != (fill ? 18 : 11)) {
            spdlog::error("demo part-curve-fill: unexpected preview count {}", cmd->instanceCount());
            return;
        }
        finishCommand(true);
        if (m_command) {
            spdlog::error("demo part-curve-fill: pattern refused");
            return;
        }
    }
    if (d->model().bodies.size() == 13) {
        spdlog::info("demo part-curve-fill: 19 staggered bores and 12 blocks following the circle");
    }
}

} // namespace bl::ui
