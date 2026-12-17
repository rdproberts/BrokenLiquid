#include "ui/SurfaceCommand.h"

#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/PropertyPanel.h"

#include <AIS_Shape.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>

#include <spdlog/spdlog.h>

#include <algorithm>

namespace bl::ui {
using Kind = doc::SurfaceKind;

QString SurfaceCommand::label(Kind kind) {
    switch (kind) {
    case Kind::Planar: return tr("Planar Surface");
    case Kind::Extruded: return tr("Extruded Surface");
    case Kind::Revolved: return tr("Revolved Surface");
    case Kind::Swept: return tr("Swept Surface");
    case Kind::Lofted: return tr("Lofted Surface");
    case Kind::Offset: return tr("Offset Surface");
    case Kind::Ruled: return tr("Ruled Surface");
    }
    return {};
}

QString SurfaceCommand::icon(Kind kind) {
    return QString::fromLatin1(doc::surfaceNames.at(static_cast<size_t>(kind))).toLower() + QStringLiteral("-surface");
}

SurfaceCommand::SurfaceCommand(CommandHost& host, Kind kind, const QUuid& sketch, const QUuid& editing)
    : InteractiveCommand(host), m_id(editing.isNull() ? QUuid::createUuid() : editing), m_editing(!editing.isNull()) {
    const auto& model = host.activeDocument()->model();
    m_index = model.rollback >= 0 ? model.rollback : static_cast<int>(model.features.size());
    if (m_editing) {
        m_index = model.featureIndex(editing);
        m_params = model.feature(editing)->surface;
    } else {
        m_params.kind = kind;
        if (kind == Kind::Offset) {
            m_params.length = 0;
        }
        if (kind != Kind::Offset && kind != Kind::Ruled && !sketch.isNull() && model.featureIndex(sketch) < m_index) {
            m_params.sketches = {sketch};
        }
    }
    if (m_index > 0) {
        m_before = model.features[static_cast<size_t>(m_index - 1)].after;
    }
}

void SurfaceCommand::start() {
    auto* view = m_host.activeView();
    if (view) {
        m_selecting = true;
        view->viewer()->clearSelection();
        if (m_editing && m_before) {
            std::vector<doc::Body> bodies;
            for (const auto& b : m_before->bodies) {
                auto& body = bodies.emplace_back();
                body.id = b.id;
                body.named = b.shape;
                body.shape = b.shape.shape;
            }
            view->setBodiesOverride(std::move(bodies));
        }
        m_selecting = false;
    }
    unitsChanged();
}

void SurfaceCommand::unitsChanged() {
    if (!m_done && !m_building) {
        buildPanel();
        preview();
    }
}

void SurfaceCommand::picks(PanelGroup* group, bool faces, const QString& prompt) {
    auto* box = group->addSelectionBox(prompt, 2);
    QStringList entries;
    const auto count = faces ? m_params.faces.size() : m_params.edges.size();
    for (size_t i = 0; i < count; ++i) {
        entries << (faces ? tr("Face %1") : tr("Edge %1")).arg(i + 1);
    }
    box->setActive(true);
    box->setEntries(entries);
    connect(box, &SelectionBox::removeRequested, this, [this, faces](int i) {
        if (faces) {
            m_params.faces.erase(m_params.faces.begin() + i);
        } else {
            m_params.edges.erase(m_params.edges.begin() + i);
        }
        unitsChanged();
    });
    connect(box, &SelectionBox::clearRequested, this, [this, faces] {
        if (faces) {
            m_params.faces.clear();
        } else {
            m_params.edges.clear();
        }
        unitsChanged();
    });
}

void SurfaceCommand::buildPanel() {
    m_building = true;
    m_fields.clear();
    auto& panel = m_host.panel();
    panel.clearContent();
    auto* group = panel.addGroup(title());
    auto& p = m_params;
    const auto kind = p.kind;
    const auto& model = m_host.activeDocument()->model();
    const auto check = [this, group](const QString& text, bool& flag) {
        auto* box = group->addCheck(text, flag);
        connect(box, &QCheckBox::toggled, this, [this, &flag](bool on) {
            flag = on;
            preview();
        });
    };
    const auto length = [this, group](const QString& text, double& value) {
        auto* field = group->addLength(text, value, m_host.units());
        m_fields.push_back(field);
        connect(field, &LengthField::valueChanged, this, [this, &value](double mm) {
            value = mm;
            preview();
        });
    };
    const auto sketchChoice = [&](bool path) {
        QStringList names{path ? tr("Pick path edges") : tr("Choose a sketch")};
        std::vector<QUuid> ids{QUuid()};
        for (int i = 0; i < m_index; ++i) {
            const auto& f = model.features[static_cast<size_t>(i)];
            if (f.type == doc::FeatureType::Sketch || (path && f.type == doc::FeatureType::Curve)) {
                names << model.featureName(f);
                ids.push_back(f.id);
            }
        }
        const size_t pos = path ? 1 : 0;
        p.sketches.resize(std::max(p.sketches.size(), pos + 1));
        const auto it = std::find(ids.begin(), ids.end(), p.sketches[pos]);
        auto* combo = group->addChoice(path ? tr("Path") : tr("Profile"), names,
                                       it == ids.end() ? 0 : static_cast<int>(it - ids.begin()));
        connect(combo, &QComboBox::currentIndexChanged, this, [this, ids, pos](int i) {
            m_params.sketches[pos] = ids.at(static_cast<size_t>(i));
            if (pos == 1 || m_params.kind == Kind::Planar) {
                m_params.edges.clear();
                unitsChanged();
            } else {
                preview();
            }
        });
    };
    if (kind == Kind::Lofted) {
        group->addText(tr("Tick sketches in section order or pick edges in order."));
        for (int i = 0; i < m_index; ++i) {
            const auto& f = model.features[static_cast<size_t>(i)];
            if (f.type != doc::FeatureType::Sketch) {
                continue;
            }
            const auto it = std::find(p.sketches.begin(), p.sketches.end(), f.id);
            const bool on = it != p.sketches.end();
            const auto prefix = on ? QStringLiteral("%1. ").arg(it - p.sketches.begin() + 1) : QString();
            auto* box = group->addCheck(prefix + model.featureName(f), on);
            connect(box, &QCheckBox::toggled, this, [this, id = f.id](bool checked) {
                m_params.edges.clear();
                std::erase(m_params.sketches, id);
                if (checked) {
                    m_params.sketches.push_back(id);
                }
                unitsChanged();
            });
        }
        check(tr("Straight spans"), p.ruled);
    } else if (kind != Kind::Offset && kind != Kind::Ruled) {
        sketchChoice(false);
    }
    if (kind == Kind::Extruded) {
        if (p.faces.empty()) {
            length(tr("Depth"), p.length);
        }
        length(tr("Second depth"), p.back);
        picks(group, true, tr("Optional end face"));
    } else if (kind == Kind::Revolved) {
        auto* angle = new QDoubleSpinBox;
        angle->setRange(0, 360);
        angle->setSuffix(tr("°"));
        angle->setValue(p.angle);
        group->addRow(tr("Angle"), angle);
        connect(angle, &QDoubleSpinBox::valueChanged, this, [this](double degrees) {
            m_params.angle = degrees;
            preview();
        });
    } else if (kind == Kind::Swept) {
        sketchChoice(true);
        check(tr("Keep normal"), p.keepNormal);
    } else if (kind == Kind::Offset) {
        picks(group, true, tr("Pick faces to offset"));
        length(tr("Distance"), p.length);
    } else if (kind == Kind::Ruled) {
        length(tr("Length"), p.length);
        auto* mode = group->addChoice(tr("Along"), {tr("Direction"), tr("Face normal"), tr("Face tangent")},
                                      static_cast<int>(p.ruling));
        connect(mode, &QComboBox::currentIndexChanged, this, [this](int i) {
            m_params.ruling = static_cast<doc::Ruling>(i);
            m_params.faces.clear();
            unitsChanged();
        });
        if (p.ruling != doc::Ruling::Direction) {
            picks(group, true, tr("Pick the support face"));
        }
    }
    if (kind == Kind::Revolved || (kind == Kind::Ruled && p.ruling == doc::Ruling::Direction)) {
        QStringList names{tr("X"), tr("Y"), tr("Z")};
        std::vector<std::optional<doc::AxisRef>> axes;
        for (int i = 0; i < 3; ++i) {
            axes.push_back(doc::standardAxis(i));
        }
        if (kind == Kind::Revolved) {
            names << tr("Sketch centreline");
            axes.push_back(std::nullopt);
            group->addText(tr("You can also pick an axis from an edge or face."));
        }
        for (int i = 0; i < m_index; ++i) {
            const auto& f = model.features[static_cast<size_t>(i)];
            if (f.type == doc::FeatureType::Axis) {
                names << f.name;
                doc::AxisRef ref;
                ref.feature = f.id;
                axes.push_back(ref);
            }
        }
        if (p.axis && (p.axis->edge || p.axis->face)) {
            names << tr("Picked axis");
            axes.push_back(p.axis);
        }
        if (!p.axis && kind == Kind::Ruled) {
            p.axis = doc::standardAxis(2);
        }
        const auto it = std::find(axes.begin(), axes.end(), p.axis);
        auto* axis = group->addChoice(tr("Axis"), names, static_cast<int>(it - axes.begin()));
        connect(axis, &QComboBox::currentIndexChanged, this, [this, axes](int i) {
            m_params.line = 0;
            m_params.axis = axes.at(static_cast<size_t>(i));
            preview();
        });
    }
    const bool edges = kind == Kind::Planar || kind == Kind::Lofted || kind == Kind::Swept || kind == Kind::Ruled;
    if (edges) {
        picks(group, false, kind == Kind::Swept ? tr("Pick path edges") : tr("Pick edges"));
    }
    if (kind == Kind::Extruded || kind == Kind::Revolved || kind == Kind::Offset || kind == Kind::Ruled) {
        check(tr("Reverse"), p.reverse);
    }
    if (auto* view = m_host.activeView()) {
        const bool faces = kind == Kind::Extruded || kind == Kind::Offset || kind == Kind::Revolved ||
                           (kind == Kind::Ruled && p.ruling != doc::Ruling::Direction);
        view->viewer()->setSelectionFilter(faces, edges || kind == Kind::Revolved, false);
    }
    m_building = false;
}

void SurfaceCommand::selectionChanged() {
    auto* view = m_host.activeView();
    if (!view || !m_before || m_done || m_selecting || m_building) {
        return;
    }
    const auto selected = view->viewer()->selection();
    if (selected.empty()) {
        return;
    }
    const auto& pick = selected.back();
    const auto owner = view->bodyOf(pick.object);
    m_selecting = true;
    view->viewer()->clearSelection();
    m_selecting = false;
    for (const auto& b : m_before->bodies) {
        if (b.id != owner || pick.shape.IsNull()) {
            continue;
        }
        auto& p = m_params;
        const auto toggle = [](auto& list, const auto& item) {
            if (!std::erase(list, item)) {
                list.push_back(item);
            }
        };
        if (pick.shape.ShapeType() == TopAbs_EDGE) {
            const auto ref = kernel::edgeReferenceTo(b.shape, TopoDS::Edge(pick.shape));
            if (p.kind == Kind::Revolved) {
                p.axis.emplace().edge = ref;
                p.line = 0;
            } else {
                toggle(p.edges, ref);
                if (p.kind == Kind::Swept) {
                    p.sketches.resize(1);
                } else {
                    p.sketches.clear();
                }
            }
        } else if (pick.shape.ShapeType() == TopAbs_FACE) {
            const auto ref = kernel::referenceTo(b.shape, TopoDS::Face(pick.shape));
            if (p.kind == Kind::Revolved) {
                p.axis.emplace().face = ref;
                p.line = 0;
            } else if (p.kind == Kind::Offset) {
                toggle(p.faces, ref);
            } else {
                p.faces = {ref};
            }
        }
        unitsChanged();
        break;
    }
}

doc::PartModel SurfaceCommand::applied() const {
    const auto& original = m_host.activeDocument()->model();
    auto model = original;
    if (!m_editing) {
        auto& f = *model.features.emplace(model.features.begin() + m_index);
        f.type = doc::FeatureType::Surface;
        f.id = m_id;
        const auto i = static_cast<size_t>(m_params.kind);
        f.name = QString::fromLatin1(doc::surfaceNames.at(i)) + tr("Surface%1").arg(++model.surfaceCounts.at(i));
        if (model.rollback >= 0) {
            ++model.rollback;
        }
    }
    auto& p = model.features[static_cast<size_t>(m_index)].surface;
    p = m_params;
    if (!p.edges.empty() && (p.kind == Kind::Planar || p.kind == Kind::Swept)) {
        p.sketches.resize(p.kind == Kind::Planar ? 0 : 1);
    }
    for (const auto& id : p.sketches) {
        if (auto* s = model.sketch(id)) {
            s->visible = false;
        }
    }
    doc::rebuild(model, &original);
    return model;
}

void SurfaceCommand::preview() {
    auto* view = m_host.activeView();
    if (!view || m_done || m_building) {
        return;
    }
    view->viewer()->clearTemporary();
    const auto model = applied();
    const auto& f = model.features[static_cast<size_t>(m_index)];
    m_host.panel().setMessage(f.message);
    if (f.state == doc::FeatureState::Error || !f.after || f.after->bodies.empty()) {
        return;
    }
    Handle(AIS_Shape) shown = new AIS_Shape(f.after->bodies.back().shape.shape);
    shown->SetDisplayMode(AIS_Shaded);
    shown->SetTransparency(0.35);
    shown->SetColor(Quantity_Color(0.13, 0.76, 0.90, Quantity_TOC_sRGB));
    view->viewer()->showTemporary(shown);
}

bool SurfaceCommand::accept() {
    for (auto* field : m_fields) {
        if (field->property("invalid").toBool()) {
            field->setFocus();
            m_host.panel().setMessage(tr("Enter a valid length."));
            return false;
        }
    }
    auto model = applied();
    const auto& f = model.features[static_cast<size_t>(m_index)];
    if (f.state == doc::FeatureState::Error) {
        m_host.panel().setMessage(f.message);
        return false;
    }
    cancel();
    return m_host.activeDocument()->transact(m_editing ? tr("Edit %1").arg(f.name) : tr("New %1").arg(f.name),
                                              [&](doc::PartModel& next) {
                                                  next = std::move(model);
                                                  return true;
                                              });
}

void SurfaceCommand::cancel() {
    m_done = true;
    if (auto* view = m_host.activeView()) {
        view->viewer()->clearTemporary();
        view->viewer()->clearSelection();
        view->setBodiesOverride(std::nullopt);
    }
}

void MainWindow::runSurfaceDemo() {
    auto* d = activeDocument();
    if (!d) {
        return;
    }
    QUuid plate, flange, wall, section, path, lower, upper;
    d->transact(tr("Surface profiles"), [&](doc::PartModel& m) {
        const auto add = [&](QUuid& id) -> doc::SketchFeature& {
            auto& sk = m.sketches.emplace_back();
            sk.name = tr("Sketch%1").arg(++m.sketchCount);
            auto& entry = m.features.emplace_back();
            entry.type = doc::FeatureType::Sketch;
            entry.id = id = sk.id;
            return sk;
        };
        add(plate).sketch.addCircle(-32, 0, 10);
        auto& bent = add(flange).sketch;
        bent.addLine(15, 0, 15, 18);
        bent.addLine(15, 18, 9, 25);
        add(wall).sketch.addLine(8, 0, 5, 14);
        add(section).sketch.addLine(27, 0, 36, 0);
        auto& guide = add(path);
        guide.plane = gp_Ax3(gp_Pnt(), gp_Dir(0, -1, 0), gp_Dir(1, 0, 0));
        guide.sketch.addLine(27, 0, 27, 14);
        add(lower).sketch.addLine(-12, -20, 12, -20);
        auto& top = add(upper);
        top.plane.SetLocation(gp_Pnt(0, 0, 14));
        top.sketch.addLine(-6, -23, 6, -17);
        return true;
    });
    for (size_t i = 0; i < doc::surfaceNames.size(); ++i) {
        doc::SurfaceParams p;
        p.kind = static_cast<Kind>(i);
        switch (p.kind) {
        case Kind::Planar: p.sketches = {plate}; break;
        case Kind::Extruded: p.sketches = {flange}; break;
        case Kind::Revolved:
            p.sketches = {wall};
            p.axis = doc::standardAxis(1);
            break;
        case Kind::Swept: p.sketches = {section, path}; break;
        case Kind::Lofted: p.sketches = {lower, upper}; break;
        case Kind::Offset:
        case Kind::Ruled: {
            const auto& source = d->model().bodies.front().named;
            if (p.kind == Kind::Offset) {
                p.faces = {kernel::referenceTo(source, source.faces.front().first)};
            } else {
                const TopExp_Explorer edge(source.shape, TopAbs_EDGE);
                p.edges = {kernel::edgeReferenceTo(source, TopoDS::Edge(edge.Current()))};
                p.length = 6;
            }
            break;
        }
        }
        auto command = std::make_unique<SurfaceCommand>(*this, p.kind);
        command->setParameters(p);
        startCommand(std::move(command));
        finishCommand(true);
        const auto& bodies = d->model().bodies;
        if (m_command || bodies.size() != i + 1 || !bodies.back().isSurface()) {
            spdlog::error("demo part-surfaces: {} surface failed", doc::surfaceNames[i]);
            return;
        }
    }
    spdlog::info("demo part-surfaces: built seven sheets through the seven surface panels");
}

} // namespace bl::ui
