#include "ui/ComponentPatternCommand.h"

#include "assembly/AssemblyDocument.h"
#include "assembly/MateGeometry.h"
#include "doc/Rebuild.h"
#include "ui/DocumentView.h"
#include "ui/PropertyPanel.h"

#include <AIS_Shape.hxx>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QScopedValueRollback>
#include <QSpinBox>
#include <algorithm>

namespace bl::ui {
namespace {

using assembly::ComponentPattern;
using assembly::MateRef;
using Kind = assembly::ComponentPattern::Kind;

const Quantity_Color kAccent(0.133, 0.765, 0.902, Quantity_TOC_sRGB);

} // namespace

ComponentPatternCommand::ComponentPatternCommand(CommandHost& host, Kind kind, const QUuid& editing)
    : InteractiveCommand(host), m_editing(editing) {
    m_pattern.kind = kind;
    m_pattern.count = kind == Kind::Circular ? 4 : kind == Kind::Mirror ? 2 : 3;
    m_pattern.spacing = kind == Kind::Circular ? 0.0 : 20.0;
    const assembly::AssemblyDocument* a = document();
    if (const ComponentPattern* p = a && !editing.isNull() ? a->model().pattern(editing) : nullptr) {
        m_pattern = *p;
        m_hasDirection = true;
    } else {
        m_editing = {};
    }
}

QString ComponentPatternCommand::id() const {
    return m_pattern.kind == Kind::Mirror ? QStringLiteral("assembly.mirror")
                                          : QStringLiteral("assembly.pattern");
}

QString ComponentPatternCommand::title() const {
    return m_pattern.kind == Kind::Mirror ? tr("Mirror Components") : tr("Component Pattern");
}

QString ComponentPatternCommand::iconName() const {
    switch (m_pattern.kind) {
    case Kind::Linear:
        return QStringLiteral("linear-pattern");
    case Kind::Circular:
        return QStringLiteral("circular-pattern");
    case Kind::Mirror:
        return QStringLiteral("mirror");
    }
    return {};
}

assembly::AssemblyDocument* ComponentPatternCommand::document() const {
    const DocumentView* view = m_host.activeView();
    return view ? view->assembly() : nullptr;
}

void ComponentPatternCommand::start() {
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
        // The components selected before the command started are the ones to copy.
        for (const auto& p : selected) {
            if (const assembly::Component* c = document()->model().component(view->bodyOf(p.object));
                c && !c->isCopy()) {
                if (std::ranges::find(m_pattern.seeds, c->id) == m_pattern.seeds.end()) {
                    m_pattern.seeds.push_back(c->id);
                }
            }
        }
        m_directionActive = !m_pattern.seeds.empty();
    } else {
        m_directionActive = true;
    }
    buildPanel();
    preview();
}

void ComponentPatternCommand::unitsChanged() {
    if (!m_building && !m_previewing && !m_done) {
        buildPanel();
        showPicks();
    }
}

void ComponentPatternCommand::buildPanel() {
    const QScopedValueRollback building(m_building, true);
    PropertyPanel& panel = m_host.panel();
    panel.clearContent();
    m_state = nullptr;
    const assembly::AssemblyModel& model = document()->model();
    const QString direction =
        m_pattern.kind == Kind::Linear     ? tr("A straight edge or a flat face, to go along")
        : m_pattern.kind == Kind::Circular ? tr("A round face or edge, or a straight edge, to go round")
                                           : tr("A flat face or a plane, to mirror about");
    panel.setMessage(m_pattern.seeds.empty() ? tr("Pick the components to copy.")
                     : !m_hasDirection       ? tr("Pick %1.").arg(direction.toLower())
                                       : tr("OK adds the copies. They follow the components they copy; they "
                                            "can be mated to, but not moved on their own."));

    PanelGroup* seeds = panel.addGroup(tr("Components to Copy"));
    m_seedBox = seeds->addSelectionBox(tr("Components"), 4);
    QStringList names;
    for (const QUuid& id : m_pattern.seeds) {
        const assembly::Component* c = model.component(id);
        names << (c ? c->name : tr("(deleted)"));
    }
    m_seedBox->setEntries(names);
    connect(m_seedBox, &SelectionBox::activated, this, [this] {
        m_directionActive = false;
        m_seedBox->setActive(true);
        m_directionBox->setActive(false);
    });
    connect(m_seedBox, &SelectionBox::removeRequested, this, [this](int row) {
        if (row >= 0 && row < static_cast<int>(m_pattern.seeds.size())) {
            m_pattern.seeds.erase(m_pattern.seeds.begin() + row);
            buildPanel();
            preview();
        }
    });
    connect(m_seedBox, &SelectionBox::clearRequested, this, [this] {
        m_pattern.seeds.clear();
        buildPanel();
        preview();
    });

    PanelGroup* along = panel.addGroup(m_pattern.kind == Kind::Linear     ? tr("Direction")
                                       : m_pattern.kind == Kind::Circular ? tr("Axis")
                                                                          : tr("Mirror Plane"));
    m_directionBox = along->addSelectionBox(direction, 1);
    if (m_hasDirection) {
        QString what;
        switch (m_pattern.direction.kind) {
        case MateRef::Kind::Face:
            what = tr("Face");
            break;
        case MateRef::Kind::Edge:
            what = tr("Edge");
            break;
        case MateRef::Kind::Plane:
            what = m_pattern.direction.plane == 0   ? tr("Front Plane")
                   : m_pattern.direction.plane == 1 ? tr("Top Plane")
                                                    : tr("Right Plane");
            break;
        default:
            what = tr("Reference");
            break;
        }
        const assembly::Component* c = model.component(m_pattern.direction.component);
        m_directionBox->setEntries({tr("%1 of %2").arg(what, c ? c->name : tr("the assembly"))});
    }
    connect(m_directionBox, &SelectionBox::activated, this, [this] {
        m_directionActive = true;
        m_seedBox->setActive(false);
        m_directionBox->setActive(true);
    });
    const auto clearDirection = [this] {
        m_hasDirection = false;
        buildPanel();
        preview();
    };
    connect(m_directionBox, &SelectionBox::removeRequested, this, clearDirection);
    connect(m_directionBox, &SelectionBox::clearRequested, this, clearDirection);
    m_seedBox->setActive(!m_directionActive);
    m_directionBox->setActive(m_directionActive);

    PanelGroup* last = along;
    if (m_pattern.kind != Kind::Mirror) {
        QCheckBox* reverse = along->addCheck(tr("Reverse direction"), m_pattern.reverse);
        connect(reverse, &QCheckBox::toggled, this, [this](bool on) {
            m_pattern.reverse = on;
            preview();
        });
        PanelGroup* copies = panel.addGroup(tr("Copies"));
        last = copies;
        auto* count = new QSpinBox;
        count->setRange(2, assembly::kMaxPatternCount);
        count->setValue(m_pattern.count);
        count->setToolTip(tr("How many of each component, with the one copied"));
        copies->addRow(tr("Number"), count);
        connect(count, &QSpinBox::valueChanged, this, [this](int n) {
            m_pattern.count = n;
            preview();
        });
        if (m_pattern.kind == Kind::Linear) {
            LengthField* spacing = copies->addLength(tr("Spacing"), m_pattern.spacing, m_host.units());
            spacing->setRange(-1e6, 1e6);
            connect(spacing, &LengthField::valueChanged, this, [this](double mm) {
                m_pattern.spacing = mm;
                preview();
            });
        } else {
            QCheckBox* even = copies->addCheck(tr("Evenly all the way round"), m_pattern.spacing == 0.0);
            auto* angle = new QDoubleSpinBox;
            angle->setRange(-360.0, 360.0);
            angle->setDecimals(std::clamp(m_host.units().angleDecimals, 0, 4));
            angle->setSuffix(QStringLiteral("°"));
            angle->setValue(m_pattern.spacing == 0.0 ? 360.0 / m_pattern.count : m_pattern.spacing);
            angle->setEnabled(m_pattern.spacing != 0.0);
            copies->addRow(tr("Angle between"), angle);
            connect(even, &QCheckBox::toggled, this, [this, angle](bool on) {
                angle->setEnabled(!on);
                m_pattern.spacing = on ? 0.0 : angle->value();
                preview();
            });
            connect(angle, &QDoubleSpinBox::valueChanged, this, [this](double degrees) {
                if (degrees != 0.0) {
                    m_pattern.spacing = degrees;
                    preview();
                }
            });
        }
    }
    m_state = last->addText(); // what the pattern says about its copies
    m_state->setWordWrap(true);
    m_state->hide();
}

void ComponentPatternCommand::selectionChanged() {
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
        const assembly::Component* c = document()->model().component(view->bodyOf(p.object));
        if (!c) {
            continue;
        }
        if (!m_directionActive) {
            pickComponent(c->id);
        } else if (const auto ref = assembly::referenceTo(*c, p.local)) {
            pickDirection(*ref);
        }
    }
}

void ComponentPatternCommand::pickComponent(const QUuid& id) {
    const assembly::AssemblyDocument* a = document();
    const assembly::Component* c = a ? a->model().component(id) : nullptr;
    if (!c || m_done) {
        return;
    }
    if (c->isCopy()) {
        m_host.showStatus(tr("%1 is a copy a pattern makes: pick the component it copies.").arg(c->name),
                          6000);
        return;
    }
    if (const auto same = std::ranges::find(m_pattern.seeds, id); same != m_pattern.seeds.end()) {
        m_pattern.seeds.erase(same); // picked again: dropped
    } else {
        m_pattern.seeds.push_back(id);
    }
    buildPanel();
    preview();
}

void ComponentPatternCommand::pickDirection(const MateRef& ref) {
    const assembly::AssemblyDocument* a = document();
    if (!a || m_done) {
        return;
    }
    const assembly::Component* c = a->model().component(ref.component);
    if (const assembly::MateGeometry g = assembly::mateGeometry(ref, c ? c->part.get() : nullptr);
        !g.primitive) {
        m_host.showStatus(g.why, 6000);
        return;
    }
    m_pattern.direction = ref;
    m_hasDirection = true;
    m_directionActive = true;
    buildPanel();
    preview();
}

void ComponentPatternCommand::setCount(int count) {
    m_pattern.count = std::max(count, 2);
    buildPanel();
    preview();
}

void ComponentPatternCommand::setSpacing(double value) {
    m_pattern.spacing = value;
    buildPanel();
    preview();
}

void ComponentPatternCommand::apply(assembly::AssemblyModel& model) const {
    if (ComponentPattern* existing = m_editing.isNull() ? nullptr : model.pattern(m_editing)) {
        *existing = m_pattern;
        return;
    }
    ComponentPattern p = m_pattern;
    p.name = assembly::patternName(model);
    model.patterns.push_back(p);
}

void ComponentPatternCommand::preview() {
    assembly::AssemblyDocument* a = document();
    if (!a || m_done || m_building) {
        return;
    }
    const QScopedValueRollback previewing(m_previewing, true);
    if (complete()) {
        a->preview([this](assembly::AssemblyModel& m) { apply(m); });
        const ComponentPattern* shown = a->model().pattern(m_pattern.id);
        if (m_state && shown) {
            m_state->setText(shown->message);
            m_state->setVisible(!shown->message.isEmpty());
        }
        showPreviewMessage(shown ? shown->message : QString(), 8000);
    } else {
        a->cancelDrag();
        showPreviewMessage({});
    }
    showPicks();
}

void ComponentPatternCommand::showPicks() {
    DocumentView* view = m_host.activeView();
    const assembly::AssemblyDocument* a = document();
    view->viewer()->clearTemporary();
    // The components to copy, tinted.
    for (const QUuid& id : m_pattern.seeds) {
        const assembly::Component* c = a->model().component(id);
        if (!c || !c->part) {
            continue;
        }
        for (const doc::Body& b : c->part->bodies) {
            if (b.shape.IsNull() || !b.visible) {
                continue;
            }
            Handle(AIS_Shape) tint = new AIS_Shape(b.shape);
            tint->SetColor(kAccent);
            tint->SetLocalTransformation(c->shown());
            view->viewer()->showTemporary(tint);
            view->viewer()->context()->SetDisplayMode(tint, AIS_Shaded, false);
            view->viewer()->context()->SetTransparency(tint, 0.55, false);
        }
    }
    if (m_hasDirection) {
        const MateRef& ref = m_pattern.direction;
        const assembly::Component* c = a->model().component(ref.component);
        const gp_Trsf at = c ? c->shown() : gp_Trsf();
        if (ref.kind == MateRef::Kind::Plane) {
            Bnd_Box box;
            view->bounds(box);
            Handle(AIS_Shape) square =
                planeSquare(doc::standardPlane(ref.plane).Transformed(at), box, kAccent, kAccent);
            view->viewer()->showTemporary(square);
            view->viewer()->context()->SetDisplayMode(square, AIS_Shaded, false);
            view->viewer()->context()->SetTransparency(square, 0.8, false);
        } else if (const TopoDS_Shape sub = assembly::referencedShape(ref, c ? c->part.get() : nullptr);
                   !sub.IsNull()) {
            Handle(AIS_Shape) mark = new AIS_Shape(sub);
            mark->SetColor(kAccent);
            mark->SetWidth(3.0);
            mark->SetLocalTransformation(at);
            view->viewer()->showTemporary(mark);
        }
    }
    view->viewer()->redraw();
}

bool ComponentPatternCommand::accept() {
    assembly::AssemblyDocument* a = document();
    if (!a) {
        return true;
    }
    if (!complete()) {
        m_host.showStatus(m_pattern.seeds.empty() ? tr("Pick the components to copy.")
                                                  : tr("Pick the edge, axis or plane the copies go by."));
        return false;
    }
    const ComponentPattern* shown = a->model().pattern(m_pattern.id);
    const bool none = std::ranges::none_of(
        a->model().components, [this](const assembly::Component& c) { return c.pattern == m_pattern.id; });
    if (shown && none && !shown->message.isEmpty()) {
        m_host.showStatus(shown->message, 8000); // it would make no copies
        return false;
    }
    const QScopedValueRollback previewing(m_previewing, true);
    a->cancelDrag();
    a->transact(m_editing.isNull() ? title() : tr("Edit Pattern"), [this](assembly::AssemblyModel& m) {
        apply(m);
        return true;
    });
    m_done = true;
    if (DocumentView* view = m_host.activeView()) {
        view->viewer()->clearTemporary();
        view->viewer()->redraw();
    }
    return true;
}

void ComponentPatternCommand::cancel() {
    m_done = true;
    if (assembly::AssemblyDocument* a = document()) {
        a->cancelDrag();
    }
    if (DocumentView* view = m_host.activeView()) {
        view->viewer()->clearTemporary();
        view->viewer()->redraw();
    }
}

} // namespace bl::ui
