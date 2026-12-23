#include "ui/ExplodeCommand.h"

#include "assembly/AssemblyDocument.h"
#include "assembly/MateGeometry.h"
#include "assembly/SubAssembly.h"
#include "doc/Rebuild.h"
#include "ui/DocumentView.h"
#include "ui/PropertyPanel.h"

#include <AIS_Shape.hxx>
#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QPushButton>
#include <QScopedValueRollback>
#include <algorithm>

namespace bl::ui {
namespace {

using assembly::MateRef;

const Quantity_Color kAccent(0.133, 0.765, 0.902, Quantity_TOC_sRGB);

QString refName(const assembly::AssemblyModel& model, const MateRef& ref) {
    QString what;
    switch (ref.kind) {
    case MateRef::Kind::Face:
        what = QObject::tr("Face");
        break;
    case MateRef::Kind::Edge:
        what = QObject::tr("Edge");
        break;
    case MateRef::Kind::Plane:
        what = ref.plane == 0   ? QObject::tr("Front Plane")
               : ref.plane == 1 ? QObject::tr("Top Plane")
                                : QObject::tr("Right Plane");
        break;
    default:
        what = QObject::tr("Reference");
        break;
    }
    const assembly::Component* c = model.component(ref.component);
    return QObject::tr("%1 of %2").arg(what, c ? c->name : QObject::tr("the assembly"));
}

} // namespace

ExplodeCommand::ExplodeCommand(CommandHost& host, const QUuid& editing)
    : InteractiveCommand(host), m_editing(editing) {
    const assembly::AssemblyDocument* a = document();
    if (const assembly::ExplodedView* v =
            a && !editing.isNull() ? a->model().explodedView(editing) : nullptr) {
        m_view = *v;
        m_directed.assign(m_view.steps.size(), true);
    } else {
        m_editing = {};
    }
    if (m_view.steps.empty()) {
        m_view.steps.emplace_back();
        m_directed.push_back(false);
    }
    m_current = static_cast<int>(m_view.steps.size()) - 1;
}

QString ExplodeCommand::id() const {
    return QStringLiteral("assembly.explode");
}

QString ExplodeCommand::title() const {
    return tr("Exploded View");
}

QString ExplodeCommand::iconName() const {
    return QStringLiteral("exploded-view");
}

namespace {
// What a step moves: components, then parts of sub-assemblies.
QStringList movedNames(const assembly::AssemblyModel& model, const assembly::ExplodeStep& step) {
    QStringList names;
    for (const QUuid& id : step.components) {
        const assembly::Component* c = model.component(id);
        names << (c ? c->name : ExplodeCommand::tr("(deleted)"));
    }
    for (const auto& [id, part] : step.inside) {
        const assembly::Component* c = model.component(id);
        const assembly::Component* inner = c && c->assembly ? c->assembly->component(part) : nullptr;
        names << (inner ? c->name + QLatin1Char('/') + inner->name : ExplodeCommand::tr("(deleted)"));
    }
    return names;
}
} // namespace

assembly::AssemblyDocument* ExplodeCommand::document() const {
    const DocumentView* view = m_host.activeView();
    return view ? view->assembly() : nullptr;
}

bool ExplodeCommand::hasDirection() const {
    return m_directed[static_cast<size_t>(m_current)];
}

void ExplodeCommand::start() {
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
        // The components selected before the command started are the first step's.
        for (const auto& p : selected) {
            if (const assembly::Component* c = document()->model().component(view->bodyOf(p.object))) {
                if (std::ranges::find(step().components, c->id) == step().components.end()) {
                    step().components.push_back(c->id);
                }
            }
        }
    }
    m_directionActive = !step().empty() && !hasDirection();
    buildPanel();
    preview();
}

void ExplodeCommand::unitsChanged() {
    if (!m_building && !m_previewing && !m_done) {
        buildPanel();
    }
}

void ExplodeCommand::buildPanel() {
    const QScopedValueRollback building(m_building, true);
    PropertyPanel& panel = m_host.panel();
    panel.clearContent();
    const assembly::AssemblyModel& model = document()->model();
    panel.setMessage(step().empty() ? tr("Pick the components this step moves.")
                     : !hasDirection()
                         ? tr("Pick a straight edge, an axis or a flat face to move them along.")
                         : tr("New Step moves more components, or these further. OK keeps the "
                              "exploded view; the components' mates are not changed."));

    PanelGroup* steps = panel.addGroup(tr("Steps"));
    QStringList names;
    for (size_t i = 0; i < m_view.steps.size(); ++i) {
        const assembly::ExplodeStep& s = m_view.steps[i];
        const QStringList moved = movedNames(model, s);
        names << (moved.isEmpty() ? tr("Step %1").arg(i + 1)
                                  : tr("Step %1: %2%3")
                                        .arg(i + 1)
                                        .arg(moved.front(), moved.size() > 1 ? tr(" and more") : QString()));
    }
    QComboBox* which = steps->addChoice(tr("Step"), names, m_current);
    connect(which, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (!m_building && i >= 0 && i < static_cast<int>(m_view.steps.size())) {
            m_current = i;
            m_directionActive = !step().empty() && !hasDirection();
            buildPanel();
            showPicks();
        }
    });
    auto* buttons = new QWidget;
    auto* row = new QHBoxLayout(buttons);
    row->setContentsMargins(0, 0, 0, 0);
    auto* add = new QPushButton(tr("New Step"));
    add->setToolTip(tr("Keep this step and start the next one"));
    add->setEnabled(!step().empty() && hasDirection());
    auto* remove = new QPushButton(tr("Delete Step"));
    remove->setEnabled(m_view.steps.size() > 1);
    row->addWidget(add);
    row->addWidget(remove);
    steps->addRow(QString(), buttons);
    connect(add, &QPushButton::clicked, this, [this] { newStep(); });
    connect(remove, &QPushButton::clicked, this, [this] {
        if (m_view.steps.size() > 1) {
            m_view.steps.erase(m_view.steps.begin() + m_current);
            m_directed.erase(m_directed.begin() + m_current);
            m_current = std::min(m_current, static_cast<int>(m_view.steps.size()) - 1);
            buildPanel();
            preview();
        }
    });

    PanelGroup* moved = panel.addGroup(tr("Components to Move"));
    m_componentBox = moved->addSelectionBox(tr("Components"), 4);
    m_componentBox->setEntries(movedNames(model, step()));
    connect(m_componentBox, &SelectionBox::activated, this, [this] {
        m_directionActive = false;
        m_componentBox->setActive(true);
        m_directionBox->setActive(false);
    });
    connect(m_componentBox, &SelectionBox::removeRequested, this, [this](int i) {
        const int whole = static_cast<int>(step().components.size());
        if (i >= 0 && i < whole + static_cast<int>(step().inside.size())) {
            if (i < whole) {
                step().components.erase(step().components.begin() + i);
            } else {
                step().inside.erase(step().inside.begin() + (i - whole));
            }
            buildPanel();
            preview();
        }
    });
    connect(m_componentBox, &SelectionBox::clearRequested, this, [this] {
        step().components.clear();
        step().inside.clear();
        buildPanel();
        preview();
    });
    if (std::ranges::any_of(model.components, [](const assembly::Component& c) { return c.assembly != nullptr; })) {
        QCheckBox* parts = moved->addCheck(tr("Pick parts inside sub-assemblies"), m_pickInside);
        parts->setToolTip(tr("A click on a sub-assembly takes the part under the pointer instead of all of it"));
        connect(parts, &QCheckBox::toggled, this, [this](bool on) { m_pickInside = on; });
    }

    PanelGroup* along = panel.addGroup(tr("Direction"));
    m_directionBox = along->addSelectionBox(tr("A straight edge, an axis or a flat face, to move along"), 1);
    if (hasDirection()) {
        m_directionBox->setEntries({refName(model, step().direction)});
    }
    connect(m_directionBox, &SelectionBox::activated, this, [this] {
        m_directionActive = true;
        m_componentBox->setActive(false);
        m_directionBox->setActive(true);
    });
    const auto clearDirection = [this] {
        m_directed[static_cast<size_t>(m_current)] = false;
        buildPanel();
        preview();
    };
    connect(m_directionBox, &SelectionBox::removeRequested, this, clearDirection);
    connect(m_directionBox, &SelectionBox::clearRequested, this, clearDirection);
    m_componentBox->setActive(!m_directionActive);
    m_directionBox->setActive(m_directionActive);
    QCheckBox* reverse = along->addCheck(tr("Reverse direction"), step().reverse);
    connect(reverse, &QCheckBox::toggled, this, [this](bool on) {
        step().reverse = on;
        preview();
    });
    LengthField* distance = along->addLength(tr("Distance"), step().distance, m_host.units());
    distance->setRange(-1e6, 1e6);
    distance->setStep(10.0);
    connect(distance, &LengthField::valueChanged, this, [this](double mm) {
        step().distance = mm;
        preview();
    });

    PanelGroup* options = panel.addGroup(tr("Options"));
    QCheckBox* lines = options->addCheck(tr("Explode lines"), m_view.lines);
    lines->setToolTip(tr("Lines from where each component was to where it is shown"));
    connect(lines, &QCheckBox::toggled, this, [this](bool on) {
        m_view.lines = on;
        preview();
    });
}

void ExplodeCommand::selectionChanged() {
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
            const auto ref = m_pickInside && c->assembly ? assembly::referenceTo(*c, p.local) : std::nullopt;
            pickComponent(c->id, ref ? assembly::innerIdOf(*ref) : QUuid());
        } else if (const auto ref = assembly::referenceTo(*c, p.local)) {
            pickDirection(*ref);
        }
    }
}

void ExplodeCommand::pickComponent(const QUuid& id, const QUuid& inner) {
    const assembly::AssemblyDocument* a = document();
    if (!a || m_done || !a->model().component(id)) {
        return;
    }
    const auto toggle = [](auto& moved, const auto& picked) {
        if (const auto same = std::ranges::find(moved, picked); same != moved.end()) {
            moved.erase(same); // picked again: dropped
        } else {
            moved.push_back(picked);
        }
    };
    if (inner.isNull()) {
        toggle(step().components, id);
    } else {
        toggle(step().inside, std::pair(id, inner));
    }
    buildPanel();
    preview();
}

void ExplodeCommand::pickDirection(const MateRef& ref) {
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
    step().direction = ref;
    m_directed[static_cast<size_t>(m_current)] = true;
    m_directionActive = false; // more picks add components
    buildPanel();
    preview();
}

void ExplodeCommand::setDistance(double mm) {
    step().distance = mm;
    buildPanel();
    preview();
}

void ExplodeCommand::newStep() {
    if (step().empty() || !hasDirection()) {
        return;
    }
    assembly::ExplodeStep next;
    next.direction = step().direction; // often the same way
    next.distance = step().distance;
    m_view.steps.push_back(next);
    m_directed.push_back(true);
    m_current = static_cast<int>(m_view.steps.size()) - 1;
    m_directionActive = false;
    buildPanel();
    preview();
}

void ExplodeCommand::apply(assembly::AssemblyModel& model) const {
    assembly::ExplodedView v = m_view;
    v.steps.clear();
    for (size_t i = 0; i < m_view.steps.size(); ++i) {
        if (!m_view.steps[i].empty() && m_directed[i]) {
            v.steps.push_back(m_view.steps[i]);
        }
    }
    if (assembly::ExplodedView* existing = model.explodedView(v.id)) {
        *existing = v;
    } else {
        v.name = assembly::explodedViewName(model);
        model.explodedViews.push_back(v);
    }
    model.exploded = v.id;
}

void ExplodeCommand::preview() {
    assembly::AssemblyDocument* a = document();
    if (!a || m_done || m_building) {
        return;
    }
    const QScopedValueRollback previewing(m_previewing, true);
    a->preview([this](assembly::AssemblyModel& m) { apply(m); });
    const assembly::ExplodedView* shown = a->model().explodedView(m_view.id);
    showPreviewMessage(shown ? shown->message : QString(), 8000);
    showPicks();
}

void ExplodeCommand::showPicks() {
    DocumentView* view = m_host.activeView();
    const assembly::AssemblyDocument* a = document();
    view->viewer()->clearTemporary();
    // The components of the step, tinted where they are shown.
    const auto tinted = [view](const std::shared_ptr<const doc::PartModel>& part, const gp_Trsf& at) {
        for (const doc::Body& b : part ? part->bodies : std::vector<doc::Body>()) {
            if (b.shape.IsNull() || !b.visible) {
                continue;
            }
            Handle(AIS_Shape) tint = new AIS_Shape(b.shape);
            tint->SetColor(kAccent);
            tint->SetLocalTransformation(at);
            view->viewer()->showTemporary(tint);
            view->viewer()->context()->SetDisplayMode(tint, AIS_Shaded, false);
            view->viewer()->context()->SetTransparency(tint, 0.55, false);
        }
    };
    for (const QUuid& id : step().components) {
        if (const assembly::Component* c = a->model().component(id)) {
            tinted(c->shownPart(), c->shown());
        }
    }
    for (const auto& [id, part] : step().inside) {
        const assembly::Component* c = a->model().component(id);
        const auto& own = c && c->apart ? c->apart->assembly : c ? c->assembly : nullptr;
        if (const assembly::Component* inner = own ? own->component(part) : nullptr) {
            tinted(inner->part, c->shown() * (c->apart ? inner->shown() : inner->placement.trsf()));
        }
    }
    if (hasDirection()) {
        const MateRef& ref = step().direction;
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

bool ExplodeCommand::accept() {
    assembly::AssemblyDocument* a = document();
    if (!a) {
        return true;
    }
    const bool any = std::ranges::any_of(
        m_view.steps, [](const assembly::ExplodeStep& s) { return !s.empty(); });
    if (!any || std::ranges::none_of(m_directed, [](bool d) { return d; })) {
        m_host.showStatus(tr("Pick the components to move and the direction they go."));
        return false;
    }
    const QScopedValueRollback previewing(m_previewing, true);
    a->cancelDrag();
    a->transact(m_editing.isNull() ? title() : tr("Edit Exploded View"), [this](assembly::AssemblyModel& m) {
        apply(m);
        return true;
    });
    m_done = true;
    if (DocumentView* view = m_host.activeView()) {
        view->viewer()->clearTemporary();
        view->viewer()->fitAll(); // what moved may be out of sight; Previous View goes back
    }
    return true;
}

void ExplodeCommand::cancel() {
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
