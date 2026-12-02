#include "ui/BodyCommand.h"

#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "ui/DocumentView.h"
#include "ui/PropertyPanel.h"

#include <AIS_Shape.hxx>
#include <BRep_Builder.hxx>
#include <Prs3d_Drawer.hxx>
#include <Prs3d_LineAspect.hxx>
#include <TopoDS_Compound.hxx>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QSignalBlocker>

#include <algorithm>

namespace bl::ui {
namespace {

Quantity_Color rgb(int r, int g, int b) { return Quantity_Color(r / 255.0, g / 255.0, b / 255.0, Quantity_TOC_sRGB); }

bool contains(const std::vector<QUuid>& ids, const QUuid& id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); }

} // namespace

BodyCommand::BodyCommand(CommandHost& host, doc::FeatureType type, const QUuid& editing)
    : InteractiveCommand(host), m_type(type), m_editing(editing) {
    const doc::Document* d = host.activeDocument();
    if (!d) {
        return;
    }
    const doc::PartModel& m = d->model();
    int index = m.rollback >= 0 ? m.rollback : static_cast<int>(m.features.size());
    if (const doc::Feature* f = editing.isNull() ? nullptr : m.feature(editing)) {
        m_combine = f->combine;
        m_move = f->move;
        index = m.featureIndex(editing);
    }
    static const auto empty = std::make_shared<const doc::BuildState>();
    m_before = index > 0 && m.features[static_cast<size_t>(index - 1)].after
                   ? m.features[static_cast<size_t>(index - 1)].after
                   : empty;
    if (editing.isNull() && !m_before->bodies.empty()) {
        // New: the first body is the main one (Combine) or the one to move.
        m_combine.target = m_before->bodies.front().id;
        for (size_t i = 1; i < m_before->bodies.size(); ++i) {
            m_combine.tools.push_back(m_before->bodies[i].id);
        }
        if (m_before->bodies.size() == 1) {
            m_move.bodies = {m_before->bodies.front().id};
        }
    }
}

QString BodyCommand::id() const { return isCombine() ? QStringLiteral("features.combine") : QStringLiteral("features.moveCopy"); }
QString BodyCommand::title() const { return isCombine() ? tr("Combine") : tr("Move/Copy Body"); }
QString BodyCommand::iconName() const { return isCombine() ? QStringLiteral("combine") : QStringLiteral("move-copy"); }

void BodyCommand::start() {
    buildPanel();
    DocumentView* view = m_host.activeView();
    if (!view) {
        return;
    }
    m_selecting = true;
    view->viewer()->clearSelection();
    view->viewer()->setSelectionFilter(true, false, false); // a face click picks its body
    showBodies(*m_before, {});
    m_selecting = false;
    preview();
}

void BodyCommand::showBodies(const doc::BuildState& state, const QUuid& skip) {
    DocumentView* view = m_host.activeView();
    if (!view) {
        return;
    }
    std::vector<doc::Body> bodies;
    const doc::PartModel& m = m_host.activeDocument()->model();
    for (const doc::BuiltBody& b : state.bodies) {
        if (b.id == skip) {
            continue;
        }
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

void BodyCommand::unitsChanged() {
    if (!m_building && !m_done) {
        buildPanel();
        preview();
    }
}

QString BodyCommand::bodyName(const doc::BuiltBody& b) const {
    const doc::PartModel& m = m_host.activeDocument()->model();
    if (const doc::Body* shown = m.body(b.id)) {
        return shown->name;
    }
    const doc::Feature* creator = m.feature(b.creator);
    return creator ? creator->name : tr("Body");
}

void BodyCommand::buildPanel() {
    m_building = true;
    m_host.panel().clearContent();
    m_checks.clear();
    if (isCombine()) {
        buildCombinePanel();
    } else {
        buildMovePanel();
    }
    m_building = false;
}

void BodyCommand::buildCombinePanel() {
    PropertyPanel& panel = m_host.panel();
    panel.setMessage(tr("Choose the main body and the bodies to combine with it (tick them, or click them in "
                        "the graphics area)."));
    PanelGroup* group = panel.addGroup(tr("Combine"));
    QComboBox* op = group->addChoice(tr("Operation"), {tr("Add"), tr("Subtract"), tr("Common")},
                                     static_cast<int>(m_combine.op));
    op->setToolTip(tr("Add: join them into the main body. Subtract: cut them out of it. Common: keep only what "
                      "they all share."));
    connect(op, &QComboBox::currentIndexChanged, this, [this](int i) {
        m_combine.op = static_cast<doc::CombineOp>(std::clamp(i, 0, 2));
        buildPanel();
        preview();
    });
    QStringList names;
    int current = 0;
    for (size_t i = 0; i < m_before->bodies.size(); ++i) {
        names << bodyName(m_before->bodies[i]);
        if (m_before->bodies[i].id == m_combine.target) {
            current = static_cast<int>(i);
        }
    }
    QComboBox* main = group->addChoice(tr("Main body"), names, current);
    connect(main, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (i >= 0 && i < static_cast<int>(m_before->bodies.size())) {
            const QUuid id = m_before->bodies[static_cast<size_t>(i)].id;
            m_combine.tools.erase(std::remove(m_combine.tools.begin(), m_combine.tools.end(), id), m_combine.tools.end());
            m_combine.target = id;
            buildPanel();
            preview();
        }
    });
    PanelGroup* tools = panel.addGroup(m_combine.op == doc::CombineOp::Subtract ? tr("Bodies to Subtract")
                                                                               : tr("Bodies to Combine"));
    for (const doc::BuiltBody& b : m_before->bodies) {
        if (b.id == m_combine.target) {
            continue;
        }
        QCheckBox* check = tools->addCheck(bodyName(b), contains(m_combine.tools, b.id));
        connect(check, &QCheckBox::toggled, this, [this] { checksChanged(); });
        m_checks.emplace_back(b.id, check);
    }
    if (m_checks.empty()) {
        tools->addText(tr("There is only one body: make another one first."));
    }
    if (m_combine.op != doc::CombineOp::Add) {
        QCheckBox* keep = tools->addCheck(tr("Keep these bodies"), m_combine.keepTools);
        keep->setToolTip(tr("Leave the bodies used for cutting as they are, instead of using them up"));
        connect(keep, &QCheckBox::toggled, this, [this](bool on) {
            m_combine.keepTools = on;
            preview();
        });
    }
}

void BodyCommand::buildMovePanel() {
    PropertyPanel& panel = m_host.panel();
    panel.setMessage(tr("Tick the bodies to move (or click them in the graphics area), then give the distances "
                        "and the angle."));
    PanelGroup* bodies = panel.addGroup(tr("Bodies"));
    for (const doc::BuiltBody& b : m_before->bodies) {
        QCheckBox* check = bodies->addCheck(bodyName(b), contains(m_move.bodies, b.id));
        connect(check, &QCheckBox::toggled, this, [this] { checksChanged(); });
        m_checks.emplace_back(b.id, check);
    }
    if (m_checks.empty()) {
        bodies->addText(tr("There are no bodies yet."));
    }

    PanelGroup* translate = panel.addGroup(tr("Move"));
    QCheckBox* copy = translate->addCheck(tr("Copy (keep the originals)"), m_move.copy);
    copy->setToolTip(tr("Leave the bodies where they are and put copies at the new place"));
    connect(copy, &QCheckBox::toggled, this, [this](bool on) {
        m_move.copy = on;
        preview();
    });
    double* values[3] = {&m_move.dx, &m_move.dy, &m_move.dz};
    const QString labels[3] = {tr("Along X"), tr("Along Y"), tr("Along Z")};
    for (int k = 0; k < 3; ++k) {
        LengthField* field = translate->addLength(labels[k], *values[k], m_host.units());
        field->setRange(-1e5, 1e5);
        connect(field, &LengthField::valueChanged, this, [this, k](double mm) {
            (k == 0 ? m_move.dx : k == 1 ? m_move.dy : m_move.dz) = mm;
            preview();
        });
    }

    PanelGroup* rotate = panel.addGroup(tr("Rotate"));
    QStringList names{tr("X axis"), tr("Y axis"), tr("Z axis")};
    m_axisChoices.clear();
    for (int i = 0; i < 3; ++i) {
        doc::AxisRef r;
        r.standard = i;
        m_axisChoices.push_back(r);
    }
    for (const doc::BuiltAxis& a : m_before->axes) {
        if (const doc::Feature* f = m_host.activeDocument()->model().feature(a.id)) {
            doc::AxisRef r;
            r.feature = a.id;
            m_axisChoices.push_back(r);
            names << f->name;
        }
    }
    int current = std::clamp(m_move.axis.standard, 0, 2);
    for (size_t i = 3; i < m_axisChoices.size(); ++i) {
        if (!m_move.axis.feature.isNull() && m_axisChoices[i].feature == m_move.axis.feature) {
            current = static_cast<int>(i);
        }
    }
    QComboBox* axis = rotate->addChoice(tr("About"), names, current);
    connect(axis, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (i >= 0 && i < static_cast<int>(m_axisChoices.size())) {
            m_move.axis = m_axisChoices[static_cast<size_t>(i)];
            preview();
        }
    });
    auto* angle = new QDoubleSpinBox;
    angle->setRange(-360.0, 360.0);
    angle->setDecimals(std::clamp(m_host.units().angleDecimals, 0, 4));
    angle->setSuffix(QStringLiteral("°"));
    angle->setValue(m_move.angle);
    angle->setToolTip(tr("Turned about the axis first, then moved"));
    rotate->addRow(tr("Angle"), angle);
    connect(angle, &QDoubleSpinBox::valueChanged, this, [this](double degrees) {
        m_move.angle = degrees;
        preview();
    });
}

void BodyCommand::checksChanged() {
    std::vector<QUuid> on;
    for (const auto& [id, check] : m_checks) {
        if (check->isChecked()) {
            on.push_back(id);
        }
    }
    (isCombine() ? m_combine.tools : m_move.bodies) = on;
    preview();
}

void BodyCommand::setCombine(const doc::CombineParams& params) {
    m_combine = params;
    buildPanel();
    preview();
}

void BodyCommand::setMove(const doc::MoveParams& params) {
    m_move = params;
    buildPanel();
    preview();
}

void BodyCommand::selectionChanged() {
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
    const QUuid id = view->bodyOf(picks.back().object);
    m_selecting = true;
    view->viewer()->clearSelection();
    m_selecting = false;
    // A click ticks or unticks the body.
    for (const auto& [body, check] : m_checks) {
        if (body == id) {
            check->setChecked(!check->isChecked());
            return;
        }
    }
    if (isCombine() && id == m_combine.target) {
        m_host.showStatus(tr("That is the main body."));
    }
}

doc::PartModel BodyCommand::applied(QUuid* featureId) const {
    const doc::Document* d = m_host.activeDocument();
    doc::PartModel next = d->model();
    *featureId = {};
    if (!m_editing.isNull()) {
        if (doc::Feature* f = next.feature(m_editing)) {
            f->combine = m_combine;
            f->move = m_move;
            *featureId = f->id;
        }
    } else {
        doc::Feature f;
        f.type = m_type;
        f.name = isCombine() ? tr("Combine%1").arg(++next.combineCount)
                             : (m_move.copy ? tr("Copy%1") : tr("Move%1")).arg(++next.moveCount);
        f.combine = m_combine;
        f.move = m_move;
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

void BodyCommand::preview() {
    DocumentView* view = m_host.activeView();
    if (!view || m_building || m_done) {
        return;
    }
    view->viewer()->clearTemporary();
    QUuid id;
    const doc::PartModel next = applied(&id);
    const doc::Feature* f = next.feature(id);
    const bool ok = f && f->state != doc::FeatureState::Error && f->after;
    if (isCombine()) {
        // The bodies as they will be: the ones used up go, the main body shows in yellow alone.
        m_selecting = true;
        showBodies(ok ? *f->after : *m_before, ok ? m_combine.target : QUuid());
        m_selecting = false;
    }
    if (!f) {
        return;
    }
    showPreviewMessage(f->message);
    if (!ok) {
        return;
    }
    // What the feature makes, in yellow: the combined main body, or the moved bodies / copies.
    BRep_Builder builder;
    TopoDS_Compound shapes;
    builder.MakeCompound(shapes);
    int count = 0;
    for (const doc::BuiltBody& b : f->after->bodies) {
        const bool made = isCombine() ? b.id == m_combine.target
                                      : (m_move.copy ? b.creator == id : contains(m_move.bodies, b.id));
        if (made) {
            builder.Add(shapes, b.shape.shape);
            ++count;
        }
    }
    if (count == 0) {
        return;
    }
    Handle(AIS_Shape) result = new AIS_Shape(shapes);
    result->SetColor(rgb(245, 200, 60));
    result->SetDisplayMode(AIS_Shaded);
    result->SetTransparency(isCombine() ? 0.0 : 0.35);
    result->Attributes()->SetFaceBoundaryDraw(true);
    result->Attributes()->SetFaceBoundaryAspect(new Prs3d_LineAspect(rgb(150, 110, 20), Aspect_TOL_SOLID, 1.0));
    view->viewer()->showTemporary(result);
}

void BodyCommand::finish() {
    m_done = true;
    if (DocumentView* view = m_host.activeView()) {
        view->viewer()->clearTemporary();
        m_selecting = true;
        view->viewer()->clearSelection();
        view->setBodiesOverride(std::nullopt);
    }
}

bool BodyCommand::accept() {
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

void BodyCommand::cancel() { finish(); }

} // namespace bl::ui
