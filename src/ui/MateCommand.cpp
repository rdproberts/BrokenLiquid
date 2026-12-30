#include "ui/MateCommand.h"

#include "assembly/AssemblyDocument.h"
#include "assembly/MateGeometry.h"
#include "assembly/SubAssembly.h"
#include "doc/Rebuild.h"
#include "ui/DocumentView.h"
#include "ui/PropertyPanel.h"

#include <AIS_Shape.hxx>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QScopedValueRollback>

#include <algorithm>

namespace bl::ui {
namespace {

using assembly::MateRef;
using assembly::MateType;

const Quantity_Color kAccent(0.133, 0.765, 0.902, Quantity_TOC_sRGB);

QString typeName(MateType type) {
    switch (type) {
    case MateType::Coincident: return QObject::tr("Coincident");
    case MateType::Parallel: return QObject::tr("Parallel");
    case MateType::Perpendicular: return QObject::tr("Perpendicular");
    case MateType::Tangent: return QObject::tr("Tangent");
    case MateType::Concentric: return QObject::tr("Concentric");
    case MateType::Distance: return QObject::tr("Distance");
    case MateType::Angle: return QObject::tr("Angle");
    case MateType::Lock: return QObject::tr("Lock");
    case MateType::Gear: return QObject::tr("Gear");
    case MateType::RackPinion: return QObject::tr("Rack and Pinion");
    case MateType::Screw: return QObject::tr("Screw");
    case MateType::Hinge: return QObject::tr("Hinge");
    case MateType::Slot: return QObject::tr("Slot");
    case MateType::Cam: return QObject::tr("Cam");
    }
    return {};
}

} // namespace

MateCommand::MateCommand(CommandHost& host, const QUuid& editing) : InteractiveCommand(host), m_editing(editing) {
    const assembly::AssemblyDocument* a = document();
    if (const assembly::Mate* m = a && !editing.isNull() ? a->model().mate(editing) : nullptr) {
        m_mate = *m;
        m_picks = {m->refs[0], m->refs[1]};
    } else {
        m_editing = {};
    }
}

assembly::AssemblyDocument* MateCommand::document() const {
    const DocumentView* view = m_host.activeView();
    return view ? view->assembly() : nullptr;
}

void MateCommand::start() {
    DocumentView* view = m_host.activeView();
    if (!view || !document()) {
        return;
    }
    const std::vector<render::OcctViewer::Pick> selected = view->viewer()->selection();
    {
        const QScopedValueRollback selecting(m_selecting, true);
        view->viewer()->clearSelection();
        view->viewer()->setSelectionFilter(true, true, false);
    }
    if (m_editing.isNull()) {
        buildPanel();
        showPicks();
        // What was selected before the command started, when it is the two sides of a mate.
        if (selected.size() <= 2) {
            for (const auto& p : selected) {
                const assembly::Component* c = document()->model().component(view->bodyOf(p.object));
                if (const auto ref = c ? assembly::referenceTo(*c, p.local) : std::nullopt) {
                    pick(*ref);
                }
            }
        }
        return;
    }
    picksChanged();
}

void MateCommand::unitsChanged() {
    if (!m_building && !m_previewing && !m_done) {
        buildPanel();
        showPicks(); // the components may have moved under the marks
    }
}

QString MateCommand::nameOf(const MateRef& ref) const {
    QString what;
    switch (ref.kind) {
    case MateRef::Kind::Face: what = tr("Face"); break;
    case MateRef::Kind::Edge: what = tr("Edge"); break;
    case MateRef::Kind::Plane: what = ref.plane == 0 ? tr("Front Plane") : ref.plane == 1 ? tr("Top Plane") : tr("Right Plane"); break;
    case MateRef::Kind::Origin: what = tr("Origin"); break;
    case MateRef::Kind::Component: what = tr("Component"); break;
    case MateRef::Kind::Datum: {
        const auto* owner = document()->model().component(ref.component);
        QString path;
        for (const auto& step : ref.inside) {
            owner = owner && owner->assembly ? owner->assembly->component(step.component) : nullptr;
            if (owner) path += owner->name + QLatin1Char('/');
        }
        const auto* feature = owner && owner->part ? owner->part->feature(ref.datum.feature) : nullptr;
        what = path + (feature ? owner->part->featureName(*feature) : tr("Missing reference"));
        const auto choices = frameChoices();
        for (qsizetype i = 1; i < choices.size(); ++i) {
            if (ref.datum.element == frameElements[i]) {
                what += QStringLiteral(" — ") + choices[i];
            }
        }
        break;
    }
    }
    const assembly::Component* c = document()->model().component(ref.component);
    return tr("%1 of %2").arg(what, c ? c->name : tr("the assembly"));
}

void MateCommand::buildPanel() {
    const QScopedValueRollback building(m_building, true);
    PropertyPanel& panel = m_host.panel();
    panel.clearContent();
    m_type = nullptr;
    m_distance = nullptr;
    m_alignment = nullptr;
    m_flip = nullptr;
    m_state = nullptr;
    panel.setMessage(m_picks.size() < 2
                         ? tr("Pick a face, edge, point or coordinate system on each component. You can also "
                              "pick references in the Assembly Tree.")
                     : m_editing.isNull() ? tr("OK adds this mate; then pick the next two, or press OK again to finish.")
                                          : tr("Change the mate, or pick another face or edge."));
    PanelGroup* picks = panel.addGroup(tr("Mate Selections"));
    m_box = picks->addSelectionBox(tr("Two references"), 2);
    m_box->setActive(true);
    QStringList entries;
    for (const MateRef& ref : m_picks) {
        entries << nameOf(ref);
    }
    m_box->setEntries(entries);
    connect(m_box, &SelectionBox::removeRequested, this, [this](int row) {
        if (row >= 0 && row < static_cast<int>(m_picks.size())) {
            m_picks.erase(m_picks.begin() + row);
            picksChanged();
        }
    });
    connect(m_box, &SelectionBox::clearRequested, this, [this] {
        m_picks.clear();
        picksChanged();
    });

    if (m_picks.size() < 2) {
        return;
    }
    PanelGroup* group = panel.addGroup(tr("Mate Type"));
    if (m_types.empty()) {
        group->addText(tr("These two cannot be mated with each other."));
        return;
    }
    QStringList names;
    for (const MateType t : m_types) {
        names << typeName(t);
    }
    const auto at = std::find(m_types.begin(), m_types.end(), m_mate.type);
    m_type = group->addChoice(tr("Type"), names, static_cast<int>(at - m_types.begin()));
    connect(m_type, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (i >= 0 && i < static_cast<int>(m_types.size())) {
            setType(m_types[static_cast<size_t>(i)]);
        }
    });
    const auto lengthBox = [this, group](const QString& label, double mm, double low, const std::function<void(double)>& set) {
        LengthField* field = group->addLength(label, mm, m_host.units());
        field->setRange(low, 1e7);
        connect(field, &LengthField::valueChanged, this, [this, set](double value) {
            set(value);
            preview();
        });
        return field;
    };
    const auto angleBox = [this, group](const QString& label, double degrees, double low, double high,
                                        const std::function<void(double)>& set) {
        auto* box = new QDoubleSpinBox;
        box->setRange(low, high);
        box->setDecimals(std::clamp(m_host.units().angleDecimals, 0, 4));
        box->setSuffix(QStringLiteral("Â°"));
        box->setValue(degrees);
        group->addRow(label, box);
        connect(box, &QDoubleSpinBox::valueChanged, this, [this, set](double value) {
            set(value);
            preview();
        });
    };
    const bool limited = m_mate.limited && assembly::hasLimits(m_mate.type);
    switch (m_mate.type) {
    case MateType::Distance:
        if (!limited) {
            m_distance = lengthBox(tr("Distance"), m_mate.value, 0.0, [this](double mm) { m_mate.value = mm; });
        }
        break;
    case MateType::Angle:
        if (!limited) {
            angleBox(tr("Angle"), m_mate.value, 0.0, 180.0, [this](double degrees) { m_mate.value = degrees; });
        }
        break;
    case MateType::Gear:
        lengthBox(tr("First's pitch diameter"), m_mate.value, 1e-3, [this](double mm) { m_mate.value = mm; });
        lengthBox(tr("Second's pitch diameter"), m_mate.value2, 1e-3, [this](double mm) { m_mate.value2 = mm; });
        break;
    case MateType::RackPinion:
        lengthBox(tr("Pinion's pitch diameter"), m_mate.value, 1e-3, [this](double mm) { m_mate.value = mm; });
        break;
    case MateType::Screw: lengthBox(tr("Pitch, a turn"), m_mate.value, 1e-3, [this](double mm) { m_mate.value = mm; }); break;
    default: break;
    }
    if (assembly::hasLimits(m_mate.type)) {
        QCheckBox* limits = group->addCheck(tr("Limits"), limited);
        limits->setToolTip(m_mate.type == MateType::Hinge ? tr("Turns only between two angles, counted from where it was made")
                                                          : tr("Kept between a smallest and a largest value instead of at one"));
        connect(limits, &QCheckBox::toggled, this, [this](bool on) {
            m_mate.limited = on;
            buildPanel();
            preview();
        });
        if (limited && m_mate.type == MateType::Distance) {
            lengthBox(tr("Smallest"), m_mate.minimum, 0.0, [this](double mm) { m_mate.minimum = mm; });
            lengthBox(tr("Largest"), m_mate.maximum, 0.0, [this](double mm) { m_mate.maximum = mm; });
        } else if (limited) {
            const bool hinge = m_mate.type == MateType::Hinge;
            angleBox(tr("Smallest"), m_mate.minimum, hinge ? -360.0 : 0.0, hinge ? 360.0 : 180.0,
                     [this](double degrees) { m_mate.minimum = degrees; });
            angleBox(tr("Largest"), m_mate.maximum, hinge ? -360.0 : 0.0, hinge ? 360.0 : 180.0,
                     [this](double degrees) { m_mate.maximum = degrees; });
        }
    }
    if (m_mate.type != MateType::Lock && m_mate.type != MateType::Gear && m_mate.type != MateType::RackPinion &&
        m_mate.type != MateType::Slot && m_mate.type != MateType::Cam) {
        m_alignment = group->addCheck(tr("Opposite directions"), m_mate.alignment == assembly::Alignment::AntiAligned);
        m_alignment->setToolTip(tr("Whether the two faces or axes point opposite ways (as two faces that touch do) or the same way"));
        connect(m_alignment, &QCheckBox::toggled, this, [this](bool on) {
            m_mate.alignment = on ? assembly::Alignment::AntiAligned : assembly::Alignment::Aligned;
            preview();
        });
    }
    QString flipLabel;
    switch (m_mate.type) {
    case MateType::Distance:
    case MateType::Tangent: flipLabel = tr("Other side"); break;
    case MateType::Angle: flipLabel = tr("Turn the other way"); break;
    case MateType::Gear: flipLabel = tr("Turn the same way"); break;
    case MateType::RackPinion: flipLabel = tr("Reverse"); break;
    case MateType::Screw: flipLabel = tr("Left-handed"); break;
    default: break;
    }
    if (!flipLabel.isEmpty()) {
        m_flip = group->addCheck(flipLabel, m_mate.flip);
        connect(m_flip, &QCheckBox::toggled, this, [this](bool on) {
            m_mate.flip = on;
            preview();
        });
    }

    m_state = group->addText();
    m_state->setWordWrap(true);
}

void MateCommand::selectionChanged() {
    DocumentView* view = m_host.activeView();
    if (m_selecting || m_done || !view || !document()) {
        return;
    }
    const std::vector<render::OcctViewer::Pick> selected = view->viewer()->selection();
    if (selected.empty()) {
        return;
    }
    {
        const QScopedValueRollback selecting(m_selecting, true);
        view->viewer()->clearSelection();
    }
    for (const auto& p : selected) {
        const auto marker = std::ranges::find(m_datums, p.object, &DatumPick::object);
        if (marker != m_datums.end()) {
            MateRef ref;
            ref.kind = MateRef::Kind::Datum;
            ref.component = marker->component;
            ref.datum = marker->datum;
            ref.inside = marker->inside;
            if (chooseElement(ref.datum, view)) {
                pick(ref);
            }
            continue;
        }
        const assembly::Component* c = document()->model().component(view->bodyOf(p.object));
        if (const auto ref = c ? assembly::referenceTo(*c, p.local) : std::nullopt) {
            pick(*ref);
        }
    }
}

void MateCommand::pick(const MateRef& ref) {
    const assembly::AssemblyDocument* a = document();
    if (!a || m_done) {
        return;
    }
    if (const assembly::MateGeometry g = assembly::mateGeometry(ref, assembly::placeOf(a->model(), ref).part.get());
        !g.primitive) {
        m_host.showStatus(g.why, 6000);
        return;
    }
    if (const auto same = std::find(m_picks.begin(), m_picks.end(), ref); same != m_picks.end()) {
        m_picks.erase(same); // picked again: dropped
        picksChanged();
        return;
    }
    // Two sides on two components: another pick on the same component takes the first one's place.
    const auto other = std::find_if(m_picks.begin(), m_picks.end(),
                                    [&](const MateRef& p) { return assembly::onOnePart(a->model(), p, ref); });
    if (other != m_picks.end()) {
        *other = ref;
    } else if (m_picks.size() == 2) {
        m_picks[1] = ref;
    } else {
        m_picks.push_back(ref);
    }
    picksChanged();
}

void MateCommand::picksChanged() {
    m_types.clear();
    const assembly::AssemblyModel& model = document()->model();
    if (m_picks.size() == 2) {
        m_types = assembly::matesFor(model, m_picks[0], m_picks[1]);
        if (m_types.empty() && !m_editing.isNull()) {
            m_types = {m_mate.type}; // a lost reference: pick another face to repair the mate
        }
        const bool keep = std::find(m_types.begin(), m_types.end(), m_mate.type) != m_types.end();
        const bool unchanged = m_picks[0] == m_mate.refs[0] && m_picks[1] == m_mate.refs[1];
        m_mate.refs = {m_picks[0], m_picks[1]};
        if (!m_types.empty() && !(m_editing.isNull() ? false : keep)) {
            m_mate.type = m_types.front();
            typeChanged();
        } else if (!unchanged) {
            orient();
        }
    }
    buildPanel();
    preview();
}

void MateCommand::orient() {
    // From where the components were before this command moved them.
    assembly::orient(document()->committed(), m_mate);
}

void MateCommand::typeChanged() {
    assembly::startValues(document()->committed(), m_mate);
    if (m_mate.type != MateType::Lock) {
        orient();
    }
}

void MateCommand::setType(MateType type) {
    if (std::find(m_types.begin(), m_types.end(), type) == m_types.end()) {
        return;
    }
    m_mate.type = type;
    typeChanged();
    buildPanel();
    preview();
}

void MateCommand::setValue(double value) {
    m_mate.value = value;
    buildPanel();
    preview();
}

void MateCommand::apply(assembly::AssemblyModel& model) const {
    assembly::Mate mate = m_mate;
    if (mate.type == MateType::Hinge && (m_editing.isNull() || !model.mate(m_editing) || model.mate(m_editing)->type != MateType::Hinge)) {
        assembly::lockWhereTheyAre(model, mate); // a new hinge's angles count from here
    }
    if (mate.type == MateType::Lock) {
        // Locked: the components as a whole, the way they stand to each other now.
        std::array<gp_Trsf, 2> at;
        for (size_t k = 0; k < 2; ++k) {
            if (const assembly::Component* c = model.component(mate.refs[k].component)) {
                at[k] = c->placement.trsf();
            }
            const QUuid component = mate.refs[k].component;
            mate.refs[k] = MateRef{};
            mate.refs[k].kind = MateRef::Kind::Component;
            mate.refs[k].component = component;
        }
        mate.lock = assembly::Placement::of(at[0].Inverted() * at[1]);
    }
    if (assembly::Mate* existing = m_editing.isNull() ? nullptr : model.mate(m_editing)) {
        // Its name follows its type while it is the automatic one.
        if (existing->type != mate.type && existing->name.startsWith(QLatin1String(assembly::mateTypeName(existing->type)))) {
            mate.name = assembly::mateName(model, mate.type);
        }
        *existing = mate;
        return;
    }
    mate.name = assembly::mateName(model, mate.type);
    model.mates.push_back(mate);
}

void MateCommand::preview() {
    assembly::AssemblyDocument* a = document();
    if (!a || m_done || m_building) {
        return;
    }
    const QScopedValueRollback previewing(m_previewing, true);
    if (complete()) {
        a->preview([this](assembly::AssemblyModel& m) { apply(m); });
        const assembly::Mate* shown = a->model().mate(m_mate.id);
        if (m_state && shown) {
            const bool fine = shown->state == assembly::MateState::Ok;
            m_state->setText(shown->message);
            m_state->setVisible(!shown->message.isEmpty());
            showPreviewMessage(fine ? QString() : shown->message, 8000);
        }
    } else {
        a->cancelDrag();
        showPreviewMessage({});
    }
    showPicks();
}

void MateCommand::showPicks() {
    DocumentView* view = m_host.activeView();
    const assembly::AssemblyDocument* a = document();
    view->viewer()->clearTemporary();
    Bnd_Box box;
    view->bounds(box);
    m_datums.clear();
    for (const auto& c : a->model().components) {
        appendDatums(m_datums, c, c.shown(), box);
    }
    for (const auto& marker : m_datums) {
        view->viewer()->showTemporary(marker.object);
        view->viewer()->context()->Activate(marker.object, 0);
    }
    for (const MateRef& ref : m_picks) {
        const assembly::Component* c = a->model().component(ref.component);
        const gp_Trsf at = c ? c->shown() : gp_Trsf();
        if (ref.kind == MateRef::Kind::Plane) {
            Handle(AIS_Shape) square = planeSquare(doc::standardPlane(ref.plane).Transformed(at), box, kAccent, kAccent);
            view->viewer()->showTemporary(square);
            view->viewer()->context()->SetDisplayMode(square, AIS_Shaded, false);
            view->viewer()->context()->SetTransparency(square, 0.8, false);
            continue;
        }
        if (ref.kind == MateRef::Kind::Datum && c && c->part) {
            if (const auto axes = assembly::datumAxes(*c->part, assembly::flatDatum(ref))) {
                const auto placed = axes->Transformed(at);
                if (ref.datum.element == "frame") {
                    view->viewer()->showTemporary(csysMarker(placed, box, kAccent));
                } else if (ref.datum.element.size() == 1) {
                    view->viewer()->showTemporary(axisLine(placed.Axis(), box, kAccent));
                } else if (ref.datum.element.size() == 2) {
                    view->viewer()->showTemporary(planeSquare(placed, box, kAccent, kAccent));
                } else {
                    view->viewer()->showTemporary(pointMarker(placed.Location(), kAccent));
                }
            }
            continue;
        }
        if (ref.kind == MateRef::Kind::Origin) {
            view->viewer()->showTemporary(pointMarker(gp_Pnt().Transformed(at), kAccent));
            continue;
        }
        const TopoDS_Shape sub = assembly::referencedShape(ref, c ? c->part.get() : nullptr);
        if (sub.IsNull()) {
            continue;
        }
        Handle(AIS_Shape) mark = new AIS_Shape(sub);
        mark->SetColor(kAccent);
        mark->SetWidth(3.0);
        mark->SetLocalTransformation(at);
        view->viewer()->showTemporary(mark);
        if (ref.kind == MateRef::Kind::Face) {
            view->viewer()->context()->SetDisplayMode(mark, AIS_Shaded, false);
            view->viewer()->context()->SetTransparency(mark, 0.35, false);
        }
    }
    view->viewer()->redraw();
}

bool MateCommand::accept() {
    assembly::AssemblyDocument* a = document();
    if (!a) {
        return true;
    }
    if (m_editing.isNull() && m_picks.empty()) {
        m_done = true; // nothing more to add
        return true;
    }
    if (!complete()) {
        m_host.showStatus(m_picks.size() < 2 ? tr("Pick a face or edge on each of two components.")
                                             : tr("These two cannot be mated with each other."));
        return false;
    }
    const assembly::Mate* shown = a->model().mate(m_mate.id);
    if (shown && (shown->state == assembly::MateState::Conflicting || shown->state == assembly::MateState::Unsupported)) {
        m_host.showStatus(shown->message, 8000);
        return false;
    }
    const QScopedValueRollback previewing(m_previewing, true);
    a->cancelDrag();
    a->transact(m_editing.isNull() ? tr("Mate") : tr("Edit Mate"), [this](assembly::AssemblyModel& m) {
        apply(m);
        return true;
    });
    if (!m_editing.isNull()) {
        m_done = true;
        return true;
    }
    const assembly::Mate* added = a->model().mate(m_mate.id);
    ++m_added;
    m_host.showStatus(tr("Added %1.").arg(added ? added->name : QString()));
    m_mate = assembly::Mate{};
    m_picks.clear();
    m_types.clear();
    buildPanel();
    showPicks();
    return false; // ready for the next one
}

void MateCommand::cancel() {
    m_done = true;
    if (assembly::AssemblyDocument* a = document()) {
        a->cancelDrag();
    }
}

} // namespace bl::ui
