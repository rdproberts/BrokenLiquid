#include "ui/SurfaceCommand.h"

#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "doc/Surface.h"
#include "kernel/ShapeInfo.h"
#include "sketch/Operations.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/PropertyPanel.h"

#include <AIS_Shape.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QPushButton>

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
    case Kind::Boundary: return tr("Boundary Surface");
    case Kind::Patch: return tr("N-sided Patch");
    case Kind::Knit: return tr("Knit Surfaces");
    case Kind::Trim: return tr("Trim Surface");
    case Kind::Untrim: return tr("Untrim Surface");
    case Kind::Extend: return tr("Extend Surface");
    case Kind::Thicken: return tr("Thicken Surface");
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
        if ((kind <= Kind::Lofted || kind == Kind::Boundary || kind == Kind::Trim) &&
            !sketch.isNull() && model.featureIndex(sketch) < m_index) {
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

void SurfaceCommand::sheetChoices(PanelGroup* group) {
    const auto& model = m_host.activeDocument()->model();
    const bool knit = m_params.kind == Kind::Knit;
    QStringList labels;
    std::vector<QUuid> ids;
    if (m_before) {
        for (const auto& b : m_before->bodies) {
            if (!b.isSurface()) {
                continue;
            }
            const auto* body = model.body(b.id);
            const auto label = body ? body->name : tr("Sheet %1").arg(ids.size() + 1);
            ids.push_back(b.id);
            labels << label;
            if (knit) {
                const auto& list = m_params.bodies;
                auto* box = group->addCheck(label, std::find(list.begin(), list.end(), b.id) != list.end());
                connect(box, &QCheckBox::toggled, this, [this, id = b.id](bool on) {
                    std::erase(m_params.bodies, id);
                    if (on) {
                        m_params.bodies.push_back(id);
                    }
                    preview();
                });
            }
        }
    }
    if (ids.empty()) {
        group->addText(tr("Make a surface body first."));
    } else if (!knit) {
        if (m_params.bodies.empty()) {
            m_params.bodies = {ids.front()};
        }
        const auto it = std::find(ids.begin(), ids.end(), m_params.bodies.front());
        auto* combo = group->addChoice(tr("Sheet"), labels, it == ids.end() ? -1 : int(it - ids.begin()));
        connect(combo, &QComboBox::currentIndexChanged, this, [this, ids](int i) {
            m_params.bodies = {ids.at(static_cast<size_t>(i))};
            m_params.pieces = {1};
            unitsChanged();
        });
    }
}

void SurfaceCommand::trimChoices(PanelGroup* group) {
    auto& p = m_params;
    const auto& model = m_host.activeDocument()->model();
    struct Cutter {
        doc::PlaneRef plane;
        QUuid sketch;
        QUuid body;
    };
    QStringList labels{tr("Front"), tr("Top"), tr("Right")};
    std::vector<Cutter> choices(3);
    choices[1].plane.standard = 1;
    choices[2].plane.standard = 2;
    for (int i = 0; i < m_index; ++i) {
        const auto& feature = model.features[static_cast<size_t>(i)];
        if (feature.type == doc::FeatureType::Sketch) {
            choices.emplace_back().sketch = feature.id;
        } else if (feature.type == doc::FeatureType::Plane) {
            choices.emplace_back().plane.feature = feature.id;
        } else {
            continue;
        }
        labels << model.featureName(feature);
    }
    if (p.plane.face) {
        labels << tr("Face plane");
        choices.emplace_back().plane = p.plane;
    }
    if (m_before) {
        for (const auto& b : m_before->bodies) {
            if (!p.bodies.empty() && b.id == p.bodies.front()) {
                continue;
            }
            const auto* body = model.body(b.id);
            labels << (body ? body->name : tr("Body %1").arg(choices.size() + 1));
            choices.emplace_back().body = b.id;
        }
    }
    const auto it = std::find_if(choices.begin(), choices.end(), [&](const Cutter& c) {
        return c.body == p.cutter && c.plane == p.plane &&
               c.sketch == (p.sketches.empty() ? QUuid{} : p.sketches.front());
    });
    auto* combo = group->addChoice(tr("Cutter"), labels, it == choices.end() ? -1 : int(it - choices.begin()));
    connect(combo, &QComboBox::currentIndexChanged, this, [this, choices](int i) {
        const auto& c = choices.at(static_cast<size_t>(i));
        m_params.cutter = c.body;
        m_params.plane = c.plane;
        m_params.sketches.clear();
        if (!c.sketch.isNull()) {
            m_params.sketches.push_back(c.sketch);
        }
        m_params.pieces = {1};
        unitsChanged();
    });
    auto* mode = group->addChoice(tr("Checked pieces"), {tr("Keep"), tr("Remove")}, p.remove);
    connect(mode, &QComboBox::currentIndexChanged, this, [this](int i) {
        m_params.remove = i == 1;
        preview();
    });
    if (!m_before) {
        return;
    }
    std::vector<kernel::NamedShape> parts;
    kernel::PieceMarks marks = p.marks;
    try {
        bool repaired = false;
        parts = doc::surfaceTrimPieces(model, *m_before, p, m_id, repaired, marks);
    } catch (const Standard_Failure&) {
        return; // The preview reports the rebuild error.
    } catch (const std::exception&) {
        return;
    }
    m_params.marks = marks; // the numbers shown stay these pieces'
    for (size_t i = 0; i < parts.size(); ++i) {
        const auto& piece = parts[i];
        const int number = marks[i].number;
        GProp_GProps props;
        kernel::surfaceProperties(piece.shape, props);
        const bool checked = std::find(p.pieces.begin(), p.pieces.end(), number) != p.pieces.end();
        auto* box = group->addCheck(tr("Piece %1 (%2 mm²)").arg(number).arg(props.Mass(), 0, 'g', 6), checked);
        connect(box, &QCheckBox::toggled, this, [this, number](bool on) {
            std::erase(m_params.pieces, number);
            if (on) {
                m_params.pieces.push_back(number);
            }
            preview();
        });
    }
}

void SurfaceCommand::patchPoints(PanelGroup* group) {
    const auto& model = m_host.activeDocument()->model();
    for (int i = 0; i < m_index; ++i) {
        const auto& f = model.features[static_cast<size_t>(i)];
        if (f.type != doc::FeatureType::Point) {
            continue;
        }
        const auto& points = m_params.points;
        const bool on = std::any_of(points.begin(), points.end(), [&](const auto& pt) {
            return pt.ref.feature == f.id;
        });
        auto* box = group->addCheck(model.featureName(f), on);
        connect(box, &QCheckBox::toggled, this, [this, id = f.id](bool checked) {
            std::erase_if(m_params.points, [&](const auto& pt) { return pt.ref.feature == id; });
            if (checked) {
                auto& pt = m_params.points.emplace_back();
                pt.kind = doc::PointKind::Reference;
                pt.ref.feature = id;
            }
            unitsChanged();
        });
    }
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
    const bool fill = kind == Kind::Boundary || kind == Kind::Patch;
    if (kind == Kind::Lofted || fill) {
        if (kind == Kind::Patch) {
            group->addText(tr("Pick a closed edge loop. Tick optional guide sketches and reference points."));
            patchPoints(group);
            for (size_t i = 0; i < p.points.size(); ++i) {
                auto& pt = p.points[i];
                if (pt.kind == doc::PointKind::Coordinates) {
                    length(tr("X"), pt.x);
                    length(tr("Y"), pt.y);
                    length(tr("Z"), pt.z);
                    auto* remove = new QPushButton(tr("Remove point"));
                    group->addRow({}, remove);
                    connect(remove, &QPushButton::clicked, this, [this, i] {
                        m_params.points.erase(m_params.points.begin() + i);
                        unitsChanged();
                    });
                }
            }
            auto* add = new QPushButton(tr("Add point"));
            group->addRow({}, add);
            connect(add, &QPushButton::clicked, this, [this] {
                m_params.points.emplace_back();
                unitsChanged();
            });
        } else {
            group->addText(fill ? tr("Choose two rails or a loop of up to four sketch curves or edges.")
                                : tr("Tick sketches in section order or pick edges in order."));
        }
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
                if (m_params.kind == Kind::Lofted) {
                    m_params.edges.clear();
                }
                std::erase(m_params.sketches, id);
                std::erase(m_params.rails, id);
                if (checked) {
                    m_params.sketches.push_back(id);
                }
                unitsChanged();
            });
        }
        if (kind == Kind::Lofted && p.sketches.size() + p.edges.size() > 1) {
            PanelGroup* rails = nullptr;
            for (int i = 0; i < m_index; ++i) {
                const auto& f = model.features[static_cast<size_t>(i)];
                if (f.type != doc::FeatureType::Sketch || std::ranges::find(p.sketches, f.id) != p.sketches.end()) {
                    continue;
                }
                if (!rails) {
                    rails = m_host.panel().addGroup(tr("Rails"));
                }
                auto* box = rails->addCheck(model.featureName(f), std::ranges::find(p.rails, f.id) != p.rails.end());
                box->setToolTip(tr("The sheet follows this curve, which has to touch every profile"));
                connect(box, &QCheckBox::toggled, this, [this, id = f.id](bool checked) {
                    std::erase(m_params.rails, id);
                    if (checked) {
                        m_params.rails.push_back(id);
                    }
                    unitsChanged();
                });
            }
        }
        if (kind == Kind::Boundary && p.sketches.size() + p.edges.size() <= 2) {
            auto* ends = group->addChoice(tr("Join ends"), {tr("Nearest"), tr("Start to start"), tr("Start to end")}, static_cast<int>(p.ends));
            ends->setToolTip(tr("Which ends of two open rails are joined. The nearest can change with their sizes; the others go by "
                                "the direction the rails were drawn in"));
            connect(ends, &QComboBox::currentIndexChanged, this, [this](int i) {
                m_params.ends = static_cast<doc::RailEnds>(i);
                preview();
            });
        }
        if (fill) {
            picks(group, true, tr("Optional tangent faces"));
        } else {
            check(tr("Straight spans"), p.ruled);
        }
    } else if (kind == Kind::Trim || kind == Kind::Knit || kind == Kind::Thicken) {
        sheetChoices(group);
        if (kind == Kind::Trim) {
            trimChoices(group);
        } else if (kind == Kind::Knit) {
            length(tr("Gap tolerance"), p.tolerance);
            check(tr("Make a solid"), p.solid);
        } else {
            length(tr("Total thickness"), p.length);
            auto* side = group->addChoice(tr("Side"), {tr("Forward"), tr("Reverse"), tr("Both")},
                                          p.both ? 2 : int(p.reverse));
            connect(side, &QComboBox::currentIndexChanged, this, [this](int i) {
                m_params.both = i == 2;
                m_params.reverse = i == 1;
                preview();
            });
            auto* mode = group->addChoice(tr("Result"), {tr("New body"), tr("Merge"), tr("Cut")},
                                          p.cut ? 2 : int(p.merge));
            connect(mode, &QComboBox::currentIndexChanged, this, [this](int i) {
                m_params.cut = i == 2;
                m_params.merge = i == 1;
                preview();
            });
        }
    } else if (kind == Kind::Untrim) {
        picks(group, true, tr("Pick the trimmed face"));
        check(tr("Fill inner holes only"), p.holesOnly);
    } else if (kind == Kind::Extend) {
        length(tr("Distance"), p.length);
        check(tr("Straight extension"), p.linear);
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
    const bool edges = kind == Kind::Planar || kind == Kind::Lofted || kind == Kind::Swept ||
                       kind == Kind::Ruled || fill || kind == Kind::Extend;
    if (edges) {
        picks(group, false, kind == Kind::Swept ? tr("Pick path edges") : tr("Pick edges"));
    }
    if (kind == Kind::Extruded || kind == Kind::Revolved || kind == Kind::Offset || kind == Kind::Ruled) {
        check(tr("Reverse"), p.reverse);
    }
    if (auto* view = m_host.activeView()) {
        const bool faces = fill || kind == Kind::Untrim || kind == Kind::Extruded ||
                           kind == Kind::Offset || kind == Kind::Revolved ||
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
                } else if (p.kind != Kind::Patch && p.kind != Kind::Boundary) {
                    p.sketches.clear();
                }
            }
        } else if (pick.shape.ShapeType() == TopAbs_FACE) {
            const auto ref = kernel::referenceTo(b.shape, TopoDS::Face(pick.shape));
            if (p.kind == Kind::Revolved) {
                p.axis.emplace().face = ref;
                p.line = 0;
            } else if (p.kind == Kind::Offset || p.kind == Kind::Boundary || p.kind == Kind::Patch) {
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
    for (const auto& body : f.after->bodies) {
        if (m_before && std::any_of(m_before->bodies.begin(), m_before->bodies.end(), [&](const auto& old) {
                return body.shape.shape.IsSame(old.shape.shape);
            })) {
            continue;
        }
        Handle(AIS_Shape) shown = new AIS_Shape(body.shape.shape);
        shown->SetDisplayMode(AIS_Shaded);
        shown->SetTransparency(0.35);
        shown->SetColor(Quantity_Color(0.13, 0.76, 0.90, Quantity_TOC_sRGB));
        view->viewer()->showTemporary(shown);
    }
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

void MainWindow::runSurfaceToolsDemo() {
    auto* d = activeDocument();
    if (!d) {
        return;
    }
    QUuid outline;
    d->transact(tr("Boundary curves"), [&](doc::PartModel& m) {
        auto& sk = m.sketches.emplace_back();
        sk.name = tr("Sketch%1").arg(++m.sketchCount);
        sketch::addRectangle(sk.sketch, {-20, -10}, {20, 10});
        auto& entry = m.features.emplace_back();
        entry.type = doc::FeatureType::Sketch;
        entry.id = outline = sk.id;
        return true;
    });
    const auto apply = [&](const doc::SurfaceParams& p) {
        auto command = std::make_unique<SurfaceCommand>(*this, p.kind);
        command->setParameters(p);
        startCommand(std::move(command));
        finishCommand(true);
        if (m_command || d->model().bodies.empty()) {
            spdlog::error("demo part-surface-tools: {} failed", doc::surfaceNames[static_cast<size_t>(p.kind)]);
            return false;
        }
        return true;
    };
    doc::SurfaceParams p;
    p.kind = Kind::Boundary;
    p.sketches = {outline};
    if (!apply(p)) {
        return;
    }
    const auto sheet = d->model().bodies.front().id;
    p = {};
    p.kind = Kind::Trim;
    p.bodies = {sheet};
    p.plane.standard = 2;
    if (!apply(p)) {
        return;
    }
    p = {};
    p.kind = Kind::Untrim;
    const auto& half = d->model().bodies.front().named;
    p.faces = {kernel::referenceTo(half, half.faces.front().first)};
    if (!apply(p)) {
        return;
    }
    p = {};
    p.kind = Kind::Extend;
    const auto& plate = d->model().bodies.front().named;
    const TopExp_Explorer edge(plate.shape, TopAbs_EDGE);
    p.edges = {kernel::edgeReferenceTo(plate, TopoDS::Edge(edge.Current()))};
    p.length = 6;
    if (!apply(p)) {
        return;
    }
    p = {};
    p.kind = Kind::Thicken;
    p.bodies = {sheet};
    p.length = 4;
    p.both = true;
    if (apply(p) && !d->model().bodies.front().isSurface()) {
        spdlog::info("demo part-surface-tools: trimmed, restored, extended and thickened a boundary sheet");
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
    for (size_t i = 0; i <= static_cast<size_t>(Kind::Ruled); ++i) {
        doc::SurfaceParams p;
        p.kind = static_cast<Kind>(i);
        switch (p.kind) {
        default: return;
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
