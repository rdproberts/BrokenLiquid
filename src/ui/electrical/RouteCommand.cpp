#include "ui/electrical/RouteCommand.h"

#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/PropertyPanel.h"

#include <Graphic3d_ArrayOfSegments.hxx>
#include <Graphic3d_AspectLine3d.hxx>
#include <Graphic3d_Group.hxx>
#include <Prs3d_Presentation.hxx>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QLabel>
#include <QLineF>
#include <QListWidget>
#include <QMouseEvent>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTimer>
#include <V3d_View.hxx>
#include <algorithm>
#include <cmath>
#include <spdlog/spdlog.h>

namespace bl::ui {
namespace {
using Kind = doc::RouteNode::Kind;
const gp_Dir axes[] = {gp::DX(), gp::DY(), gp::DZ()};
gp_Pnt point(const route::Vector& p) {
    return {p.x(), p.y(), p.z()};
}
Quantity_Color ink(QColor c) {
    return {c.redF(), c.greenF(), c.blueF(), Quantity_TOC_sRGB};
}

// A single temporary presentation. Never make or tessellate a solid while dragging.
class CablePreview : public AIS_InteractiveObject {
    DEFINE_STANDARD_RTTI_INLINE(CablePreview, AIS_InteractiveObject)
public:
    struct Stroke {
        QColor colour;
        float width;
        std::vector<gp_Pnt> lines;
        void line(gp_Pnt a, gp_Pnt b) {
            lines.push_back(a);
            lines.push_back(b);
        }
        void cross(gp_Pnt p, double r) {
            for (const auto& axis : axes)
                line(p.Translated(gp_Vec(axis) * r), p.Translated(gp_Vec(axis) * -r));
        }
    };
    std::vector<Stroke> strokes;
    bool AcceptDisplayMode(int mode) const override { return mode == 0; }

private:
    void Compute(const Handle(PrsMgr_PresentationManager) &, const Handle(Prs3d_Presentation) & prs,
                 int) override {
        for (const auto& s : strokes) {
            if (s.lines.empty())
                continue;
            Handle(Graphic3d_ArrayOfSegments) lines = new Graphic3d_ArrayOfSegments(int(s.lines.size()));
            for (const auto& p : s.lines)
                lines->AddVertex(p);
            auto group = prs->NewGroup();
            group->SetGroupPrimitivesAspect(
                new Graphic3d_AspectLine3d(ink(s.colour), Aspect_TOL_SOLID, s.width));
            group->AddPrimitiveArray(lines);
        }
    }
    void ComputeSelection(const Handle(SelectMgr_Selection) &, int) override {}
};
} // namespace

RouteCommand::RouteCommand(CommandHost& host, QUuid edit, assembly::AssemblyDocument* assembly, QUuid owner)
    : InteractiveCommand(host), m_edit(edit), m_owner(owner), m_assembly(assembly) {}

const assembly::Component* RouteCommand::owner() const {
    return m_assembly ? m_assembly->model().component(m_owner) : nullptr;
}

void RouteCommand::start() {
    auto* d = m_host.activeDocument();
    if (!m_edit.isNull())
        m_draft.open(d->model(), *d->model().feature(m_edit));
    else
        m_draft.choose(QStringLiteral("UL 1007 24 AWG"));
    m_targets = electrical::routeTargets(d ? &d->model() : nullptr,
                                         m_assembly ? &m_assembly->model() : nullptr, owner());
    m_viewer = m_host.activeView()->viewer();
    if (!m_edit.isNull()) {
        auto bodies = d->model().bodies;
        std::erase_if(bodies, [&](const auto& b) { return b.feature == m_edit; });
        m_host.activeView()->setBodiesOverride(bodies);
    }
    m_previous = m_viewer->input();
    m_viewer->setInput(this);
    m_viewer->setSelectionFilter(true, true, true);
    m_host.panel().setMessage(tr("Pick a start, guides and an end. Drag a cross or a coloured arrow. Drag a "
                                 "middle dot to add a point."));
    buildPanel();
    refresh(-1);
}

void RouteCommand::buildPanel() {
    auto* group = m_host.panel().addGroup(tr("Wire or cable"));
    const auto& table = electrical::standardWires();
    QStringList types;
    for (const auto& w : table.wires)
        if (w.diameter)
            types << w.name;
    for (const auto& w : table.cables)
        if (w.diameter)
            types << w.name;
    const auto& first = m_draft.wires.front();
    if (!types.contains(first.name))
        types.prepend(first.name);
    const bool mixed =
        std::ranges::any_of(m_draft.wires, [&](const auto& w) { return w.name != first.name; });
    if (mixed)
        types.prepend(tr("Keep mixed bundle"));
    auto* type = group->addChoice(tr("Type"), types, mixed ? 0 : int(types.indexOf(first.name)));
    auto* count = new QSpinBox;
    count->setRange(1, std::max(1000, int(m_draft.wires.size())));
    count->setValue(int(m_draft.wires.size()));
    count->setEnabled(!mixed);
    group->addRow(tr("Wires"), count);
    QStringList colours{
        tr("As supplied"), "BK", "BN", "RD", "OG", "YE", "GN", "BU", "VT", "GY", "WH", "GNYE"};
    if (!m_edit.isNull())
        colours.prepend(tr("Keep colours"));
    auto* colour = group->addChoice(tr("Colour"), colours);
    const auto typesChanged = [this, type, colour, count, mixed] {
        try {
            const bool keep = mixed && !type->currentIndex();
            count->setEnabled(!keep);
            if (keep) {
                const auto& m = m_host.activeDocument()->model();
                m_draft.wires = m.feature(m_edit)->route->wires;
                m_draft.measureBundle();
            } else
                m_draft.choose(type->currentText(), count->value());
            if (!m_edit.isNull() && !colour->currentIndex()) {
                const auto& saved = m_host.activeDocument()->model().feature(m_edit)->route->wires;
                for (size_t i = 0; i < std::min(saved.size(), m_draft.wires.size()); ++i) {
                    m_draft.wires[i].colour = saved[i].colour;
                    m_draft.wires[i].stripe = saved[i].stripe;
                }
            } else {
                const int supplied = m_edit.isNull() ? 0 : 1;
                m_draft.colour(colour->currentIndex() == supplied ? QString() : colour->currentText());
            }
            m_colourError.clear();
        } catch (const std::exception& e) {
            m_colourError = QString::fromUtf8(e.what());
        }
        preview();
    };
    connect(type, &QComboBox::currentIndexChanged, this, typesChanged);
    connect(count, &QSpinBox::valueChanged, this, typesChanged);
    connect(colour, &QComboBox::currentIndexChanged, this, typesChanged);
    auto* style =
        group->addChoice(tr("Path"), {tr("Smooth"), tr("Straight with bends")}, m_draft.run.smooth ? 0 : 1);
    connect(style, &QComboBox::currentIndexChanged, this, [this](int i) {
        m_draft.run.smooth = !i;
        preview();
    });
    m_radius = group->addLength(tr("Bend radius"), m_draft.run.radius, m_host.units());
    m_radius->setRange(0, 1e6);
    m_radius->setToolTip(tr("Zero uses the wire data. Increase it to leave more room."));
    connect(m_radius, &LengthField::valueChanged, this, [this](double value) {
        m_draft.run.radius = value;
        preview();
    });
    m_note = group->addText();
    m_note->setWordWrap(true);

    group = m_host.panel().addGroup(tr("Points in order"));
    m_list = new QListWidget;
    m_list->setDragDropMode(QAbstractItemView::InternalMove);
    m_list->setDefaultDropAction(Qt::MoveAction);
    m_list->setMinimumHeight(105);
    group->addRow({}, m_list);
    connect(m_list, &QListWidget::currentRowChanged, this, [this] { selected(); });
    connect(m_list->model(), &QAbstractItemModel::rowsMoved, this,
            [this](const QModelIndex&, int from, int, const QModelIndex&, int to) {
                if (to > from)
                    --to;
                m_draft.reorder(from, to);
                QTimer::singleShot(0, this, [this, to] {
                    if (m_viewer)
                        refresh(to);
                });
            });
    auto* add = new QPushButton(tr("Pick before selected"));
    auto* remove = new QPushButton(tr("Remove"));
    group->addRow({}, add);
    group->addRow({}, remove);
    connect(add, &QPushButton::clicked, this, [this] {
        m_before = m_list->currentRow();
        m_host.showStatus(tr("Pick a guide to insert."));
    });
    connect(remove, &QPushButton::clicked, this, &RouteCommand::deletePressed);
    m_stick = group->addCheck(tr("Keep picked points on face while dragging"), false);
    connect(m_stick, &QCheckBox::toggled, this, [this](bool on) {
        if (!on)
            for (auto& p : m_draft.points)
                p.face.Nullify();
    });
    auto* xyz = m_host.panel().addGroup(tr("Free point"));
    for (int i = 0; i < 3; ++i) {
        auto* field = m_coords[i] = xyz->addLength(QString(QLatin1Char(char('X' + i))), 0, m_host.units());
        field->setRange(-1e6, 1e6);
        connect(field, &LengthField::valueChanged, this, [this, i](double value) {
            const int row = m_list->currentRow();
            if (row < 0 || m_busy)
                return;
            auto p = m_draft.points.at(row).node.at;
            p.SetCoord(i + 1, value);
            if (m_draft.drag(row, p))
                refresh(row);
        });
    }
}

void RouteCommand::refresh(int row) {
    const QSignalBlocker blocker(m_list);
    m_list->clear();
    for (const auto& p : m_draft.points) {
        auto at = p.node.at;
        const double scale = units::lengthFactor(m_host.units().system);
        const auto fmt = [&](double v) { return QString::number(v / scale, 'g', 5); };
        const auto text =
            p.label.isEmpty() ? tr("(%1, %2, %3)").arg(fmt(at.X()), fmt(at.Y()), fmt(at.Z())) : p.label;
        m_list->addItem(text);
        m_list->item(m_list->count() - 1)->setToolTip(text);
    }
    m_list->setCurrentRow(row);
    selected();
}

void RouteCommand::selected() {
    const int row = m_list->currentRow();
    const auto* p = row < 0 ? nullptr : &m_draft.points.at(row).node;
    m_busy = true;
    for (int i = 0; i < 3; ++i) {
        m_coords[i]->setEnabled(p && p->kind == Kind::Free);
        if (p)
            m_coords[i]->setValue(p->at.Coord(i + 1));
    }
    m_busy = false;
    preview();
}
void RouteCommand::preview(const Pick* hover) {
    if (!m_viewer)
        return;
    if (hover)
        m_draft.points.insert(
            m_draft.points.begin() + (m_before >= 0 ? m_before : int(m_draft.points.size())), *hover);
    std::optional<route::Path> path;
    QString message = m_colourError.isEmpty() ? m_draft.problem() : m_colourError;
    if (m_draft.points.size() >= 2) {
        try {
            path = m_draft.preview();
        } catch (const std::exception& e) {
            message = QString::fromUtf8(e.what());
        }
    }
    if (hover)
        m_draft.points.erase(m_draft.points.begin() +
                             (m_before >= 0 ? m_before : int(m_draft.points.size() - 1)));
    const bool tight = path && !path->tight.empty();
    const auto length = [&](double v) {
        return QString::fromStdString(units::formatLength(v, m_host.units()));
    };
    if (tight)
        message = tr("Bend radius %1, needs %2. Move a guide.")
                      .arg(length(path->tightest.radius), length(m_draft.radius()));
    else if (message.isEmpty() && path)
        message = tr("Length %1   Diameter %2").arg(length(path->length), length(m_draft.diameter()));
    m_note->setText(message);
    m_note->setStyleSheet(tight ? "color: #E87931;" : "");
    if (!m_viewer->isGlReady())
        return;
    const double unit = m_viewer->pixelSize();
    m_viewer->clearTemporary();
    Handle(CablePreview) draw = new CablePreview;
    auto& lines = draw->strokes;
    lines.reserve(10);
    auto& targets = lines.emplace_back(QColor(197, 77, 164), 2.f);
    for (const auto& target : m_targets)
        targets.cross(target.node.at, 4 * unit);
    auto& points = lines.emplace_back(QColor(57, 206, 248), 2.5f);
    for (const auto& p : m_draft.points)
        points.cross(p.node.at, 6 * unit);
    if (hover)
        points.cross(hover->node.at, 5 * unit);
    if (path) {
        const auto colour = m_draft.wires.front().colour.value_or(QColor(20, 195, 230));
        auto& cable = lines.emplace_back(colour, float(std::clamp(m_draft.diameter() / unit, 3., 14.)));
        const auto polyline = path->polyline(std::max(.01, unit * .35));
        for (size_t i = 1; i < polyline.size(); ++i)
            cable.line(point(polyline[i - 1]), point(polyline[i]));
        if (tight) {
            auto& hot = lines.emplace_back(QColor(255, 90, 16), 5.f);
            for (const auto& sample : path->tight) {
                hot.cross(point(sample.point), 9 * unit);
                for (int i = -8; i < 8; ++i)
                    hot.line(point(path->at(sample.distance + i * unit).point),
                             point(path->at(sample.distance + (i + 1) * unit).point));
            }
        }
        if (!hover) {
            m_mids.clear();
            auto& middle = lines.emplace_back(QColor(250, 187, 44), 3.f);
            double previous = 0;
            for (size_t i = 1; i < m_draft.points.size(); ++i) {
                const auto p = m_draft.points[i].node.at;
                const double next = i + 1 == m_draft.points.size()
                                        ? path->length
                                        : path->nearest({p.X(), p.Y(), p.Z()}).distance;
                const auto mid = point(path->at((previous + next) / 2).point);
                m_mids.push_back(mid);
                middle.cross(mid, 3 * unit);
                previous = next;
            }
        }
    } else if (!hover)
        m_mids.clear();
    m_arrows.clear();
    const int row = m_list->currentRow();
    if (row >= 0 && row < int(m_draft.points.size()) && m_draft.points[row].node.kind == Kind::Free) {
        const auto centre = m_draft.points[row].node.at;
        const QColor colours[] = {QColor(238, 72, 68), QColor(68, 202, 88), QColor(68, 130, 248)};
        for (int i = 0; i < 3; ++i) {
            const auto axis = gp_Vec(axes[i]);
            const auto tip = centre.Translated(axis * unit * 45);
            m_arrows.push_back(tip);
            auto& arrow = lines.emplace_back(colours[i], 2.5f);
            arrow.line(centre, tip);
            for (int j = 0; j < 3; ++j)
                if (j != i) {
                    for (int sign : {-1, 1})
                        arrow.line(tip, tip.Translated((axis * -9 + gp_Vec(axes[j]) * 4 * sign) * unit));
                }
        }
    }
    m_viewer->showTemporary(draw);
}

int RouteCommand::nearest(QPointF at, const std::vector<gp_Pnt>& positions, double pixels) const {
    int best = -1;
    for (size_t i = 0; i < positions.size(); ++i) {
        const double d = QLineF(at, m_viewer->toWidget(positions[i])).length();
        if (d < pixels) {
            pixels = d;
            best = int(i);
        }
    }
    return best;
}

RouteCommand::Pick RouteCommand::pick(QPointF at) const {
    const Pick* hit = nullptr;
    double best = 9;
    for (const auto& p : m_targets) {
        const double d = QLineF(at, m_viewer->toWidget(p.node.at)).length();
        if (d < best) {
            best = d;
            hit = &p;
        }
    }
    if (hit)
        return *hit;
    Pick p;
    if (const auto shape = m_viewer->detectAt(at)) {
        p.node.at = shape->point;
        if (m_stick->isChecked() && !shape->object.IsNull() && !shape->shape.IsNull() && shape->shape.ShapeType() == TopAbs_FACE)
            p.face = shape->shape.Moved(TopLoc_Location(shape->object->LocalTransformation()));
    } else {
        const auto centre = m_draft.points.empty() ? gp::Origin() : m_draft.points.back().node.at;
        const gp_Pln plane(centre, m_viewer->view()->Camera()->Direction());
        p.node.at = m_viewer->pointOnPlane(at, plane).value_or(centre);
    }
    return p;
}

void RouteCommand::add(Pick p) {
    int index = m_before < 0 ? int(m_draft.points.size()) : m_before;
    if (m_before < 0 && index >= 2 && m_draft.points.back().node.kind == Kind::Pin)
        --index;
    try {
        m_draft.insert(index, std::move(p));
        m_before = -1;
        refresh(index);
    } catch (const std::exception& e) {
        m_host.showStatus(QString::fromUtf8(e.what()));
    }
}

bool RouteCommand::mousePress(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton || !m_viewer->isGlReady() || m_viewer->zoomAreaArmed())
        return false;
    m_press = e->position();
    m_dragging = false;
    m_axis = nearest(m_press, m_arrows, 9);
    if (m_axis >= 0) {
        // An axis pointing straight at the eye must not steal a free drag.
        const auto centre = m_draft.points.at(m_list->currentRow()).node.at;
        if (QLineF(m_viewer->toWidget(centre), m_press).length() < 10) m_axis = -1;
    }
    m_split = -1;
    if (m_axis >= 0)
        m_held = m_list->currentRow();
    else {
        std::vector<gp_Pnt> positions;
        for (const auto& p : m_draft.points)
            positions.push_back(p.node.at);
        m_held = nearest(m_press, positions, 7);
        if (m_held < 0)
            m_split = nearest(m_press, m_mids, 8);
    }
    if (m_split >= 0)
        m_origin = m_mids[m_split];
    else if (m_held >= 0) {
        m_origin = m_draft.points[m_held].node.at;
        m_list->setCurrentRow(m_held);
    } else {
        add(pick(m_press));
        return true;
    }
    m_plane = gp_Pln(m_origin, m_viewer->view()->Camera()->Direction());
    return true;
}

void RouteCommand::mouseMove(QMouseEvent* e) {
    if (!m_viewer || !m_viewer->isGlReady())
        return;
    if (!(e->buttons() & Qt::LeftButton)) {
        if (!m_draft.points.empty() && e->buttons() == Qt::NoButton) {
            const auto p = pick(e->position());
            if (!p.label.isEmpty())
                m_host.showStatus(p.label, 1000);
            if (m_before >= 0 || m_draft.points.size() == 1 || m_draft.points.back().node.kind == Kind::Clip)
                preview(&p);
        }
        return;
    }
    if (m_held < 0 && m_split < 0)
        return;
    const auto delta = e->position() - m_press;
    if (!m_dragging && delta.manhattanLength() < QApplication::startDragDistance())
        return;
    if (m_split >= 0) {
        m_held = m_draft.split(m_split, m_origin);
        m_split = -1;
        refresh(m_held);
    }
    m_dragging = true;
    auto at = m_origin;
    if (m_axis >= 0) {
        const gp_Vec axis(axes[m_axis]);
        const auto step = m_viewer->toWidget(m_origin.Translated(axis)) - m_viewer->toWidget(m_origin);
        const double norm = QPointF::dotProduct(step, step);
        if (norm < 1e-12)
            return;
        at.Translate(axis * (QPointF::dotProduct(delta, step) / norm));
    } else if (const auto p = m_viewer->pointOnPlane(e->position(), m_plane))
        at = *p;
    if (m_draft.drag(m_held, at))
        preview();
}

bool RouteCommand::mouseRelease(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton)
        return false;
    if (m_dragging)
        refresh(m_held);
    m_axis = m_held = m_split = -1;
    m_dragging = false;
    return true;
}

void RouteCommand::deletePressed() {
    const int row = m_list->currentRow();
    if (row < 0)
        return;
    m_draft.remove(row);
    m_before = -1;
    refresh(std::min(row, int(m_draft.points.size()) - 1));
}

void RouteCommand::viewChanged() {
    if (m_list && m_viewer)
        preview();
}
void RouteCommand::unitsChanged() {
    m_radius->setUnits(m_host.units());
    for (auto* field : m_coords)
        field->setUnits(m_host.units());
    refresh(m_list->currentRow());
}

bool RouteCommand::accept() {
    auto why = m_colourError.isEmpty() ? m_draft.problem() : m_colourError;
    if (!why.isEmpty()) {
        m_host.showStatus(why);
        return false;
    }
    try {
        if (auto* d = m_host.activeDocument()) {
            QUuid id;
            const auto ok = d->transact(
                tr("Route Cable"),
                [&](doc::PartModel& part) {
                    id = m_draft.apply(part, m_assembly ? &m_assembly->model() : nullptr, owner());
                    return true;
                },
                [&](const doc::PartModel& part) {
                    const auto* f = part.feature(id);
                    if (f && f->routed)
                        return true;
                    why = f ? f->message : tr("The route is missing.");
                    return false;
                });
            if (!ok && why.isEmpty())
                why = d->editError();
        } else if (m_assembly) {
            const auto path = QFileDialog::getSaveFileName(m_host.activeView(), tr("New Harness Part"), {},
                                                           tr("BrokenLiquid parts (*.blpart)"));
            if (path.isEmpty())
                return false;
            why = electrical::saveHarness(*m_assembly, m_draft, path);
        }
    } catch (const std::exception& e) {
        why = QString::fromUtf8(e.what());
    }
    if (!why.isEmpty()) {
        m_host.showStatus(why, 8000);
        return false;
    }
    finish();
    return true;
}

void RouteCommand::finish() {
    if (!m_viewer)
        return;
    m_viewer->setInput(m_previous);
    m_viewer->clearTemporary();
    if (!m_edit.isNull())
        m_host.activeView()->setBodiesOverride(std::nullopt);
    m_viewer = nullptr;
}
void RouteCommand::cancel() {
    finish();
}

void RouteCommand::demo(bool bare) {
    if (!bare) m_draft.choose(QStringLiteral("YSLY-OZ 2 x 0.5 mm²"));
    Pick a, b;
    b.node.at.SetX(200);
    add(a);
    if (!bare) {
        for (const auto& p : m_targets)
            if (p.node.kind == Kind::Clip)
                add(p);
    }
    add(b);
    if (!bare && m_draft.points.size() == 5) {
        const auto row = m_draft.split(1, {75, 0, 0});
        m_draft.drag(row, {75, 15, 8});
        refresh(row);
    }
}

void MainWindow::registerRouteCable() {
    m_registry->add({"electrical.route", tr("Route Cable"),
                     tr("Pick pins or points and route wires through clips (Preview)"), "route-cable"},
                    [this] { startRouteCable(); });
}

void MainWindow::startRouteCable(QUuid edit) {
    if (!activeAssembly() && !activeDocument())
        return;
    if (!edit.isNull()) {
        auto* f = activeDocument()->model().feature(edit);
        if (!f || !f->route || f->route->wires.empty() || f->route->segments.size() != 1) {
            refuse(tr("Choose one cable run to edit."));
            return;
        }
    }
    auto* a = activeAssembly();
    QUuid owner;
    if (!a) {
        owner = activeView()->property("harnessOwner").toUuid();
        if (!owner.isNull()) {
            for (auto* view : views()) {
                if (view->assembly() && view->assembly()->model().component(owner)) {
                    a = view->assembly();
                    break;
                }
            }
        }
    }
    startCommand(std::make_unique<RouteCommand>(*this, edit, a, owner));
}

void MainWindow::runRouteCableDemo(bool bare) {
    auto* d = newPart();
    if (!bare)
        d->transact(tr("Clips"), [](doc::PartModel& m) {
            for (int i = 1; i <= 3; ++i) {
                auto& f = m.features.emplace_back();
                f.name = QStringLiteral("Clip%1").arg(++m.clipCount);
                f.type = doc::FeatureType::Connection;
                f.connection.kind = doc::ConnectionKind::Clip;
                f.connection.at.x = 50 * i;
                f.connection.at.y = i == 2 ? -12 : 12;
                f.connection.out.along = {1, 0, 0};
            }
            return true;
        });
    startRouteCable();
    auto* cmd = dynamic_cast<RouteCommand*>(m_command.get());
    if (!cmd)
        return;
    cmd->demo(bare);
    finishCommand(true);
    if (!d->model().features.empty()) {
        const auto& f = d->model().features.back();
        if (f.routed) {
            activeView()->viewer()->fitAll();
            spdlog::info("demo route-cable: {} points, {} clips, {} bodies, {:.2f} mm", f.route->nodes.size(),
                         d->model().clipCount, d->model().bodies.size(), f.routed->paths.first()->length);
            return;
        }
    }
    spdlog::error("demo route-cable: no route built");
}
} // namespace bl::ui
