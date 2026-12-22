#include "ui/SplitScaleCommand.h"

#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "kernel/Features.h"
#include "kernel/ShapeInfo.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/PlaneCommand.h"
#include "ui/PropertyPanel.h"

#include <AIS_InteractiveContext.hxx>
#include <AIS_Shape.hxx>
#include <BRep_Builder.hxx>
#include <Prs3d_Drawer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <spdlog/spdlog.h>

#include <algorithm>

namespace bl::ui {
namespace {
using Type = doc::FeatureType;

template<class T>
bool contains(const std::vector<T>& items, const T& item) {
    return std::find(items.begin(), items.end(), item) != items.end();
}
} // namespace

SplitScaleCommand::SplitScaleCommand(CommandHost& host, Type type, const QUuid& editing)
    : InteractiveCommand(host), m_editing(!editing.isNull()) {
    const auto& m = host.activeDocument()->model();
    m_index = m.rollback < 0 ? static_cast<int>(m.features.size()) : m.rollback;
    if (m_editing) {
        m_feature = *m.feature(editing);
        m_index = m.featureIndex(editing);
    } else {
        m_feature.type = type;
        m_feature.split.plane.standard = type == Type::SplitFace ? 1 : 2;
        m_feature.scale.point.kind = doc::PointKind::Reference;
    }
    if (m_index > 0) {
        m_before = m.features[static_cast<size_t>(m_index - 1)].after;
    }
    if (!m_before) {
        m_before = std::make_shared<doc::BuildState>();
    }
    if (!m_editing && type != Type::SplitFace && m_before->bodies.size() == 1) {
        targets().push_back(m_before->bodies.front().id);
    }
}

QString SplitScaleCommand::id() const { return QStringLiteral("features.") + iconName(); }

QString SplitScaleCommand::iconName() const {
    return m_feature.type == Type::Scale ? QStringLiteral("scale-body")
           : m_feature.type == Type::SplitBody ? QStringLiteral("split-body") : QStringLiteral("split-face");
}

QString SplitScaleCommand::title() const {
    return m_feature.type == Type::Scale ? tr("Scale Body")
           : m_feature.type == Type::SplitBody ? tr("Split Body") : tr("Split Face");
}

std::vector<QUuid>& SplitScaleCommand::targets() {
    return m_feature.type == Type::Scale ? m_feature.scale.bodies : m_feature.split.bodies;
}

void SplitScaleCommand::start() {
    auto* view = m_host.activeView();
    {
        QScopedValueRollback guard(m_busy, true);
        view->viewer()->clearSelection();
        if (m_editing) {
            std::vector<doc::Body> bodies;
            for (const auto& b : m_before->bodies) {
                auto& body = bodies.emplace_back();
                body.id = b.id;
                body.shape = b.shape.shape;
                body.named = b.shape;
                if (const auto* shown = m_host.activeDocument()->model().body(b.id)) {
                    body.visible = shown->visible;
                    body.color = shown->color;
                }
            }
            view->setBodiesOverride(std::move(bodies));
        }
        view->viewer()->setSelectionFilter(true, false, false);
        if (!view->viewer()->context().IsNull()) {
            for (const auto& b : m_before->bodies) {
                const auto object = view->objectOf(b.id);
                if (!object.IsNull()) {
                    view->viewer()->context()->SetTransparency(object, 0.65, false);
                }
            }
        }
    }
    unitsChanged();
}

void SplitScaleCommand::unitsChanged() {
    if (!m_busy && !m_done) {
        buildPanel();
        preview();
    }
}

void SplitScaleCommand::buildPanel() {
    QScopedValueRollback guard(m_busy, true);
    auto& panel = m_host.panel();
    panel.clearContent();
    m_coords.clear();
    const auto& m = m_host.activeDocument()->model();
    if (m_feature.type == Type::SplitFace) {
        m_hint = tr("Click faces to split. Click a face again to remove it.");
        m_faces = panel.addGroup(tr("Faces"))->addSelectionBox(tr("Pick faces"), 3);
        m_faces->setActive(!m_pickPlane);
        connect(m_faces, &SelectionBox::removeRequested, this, [this](int i) {
            auto& faces = m_feature.split.faces;
            faces.erase(faces.begin() + i);
            preview();
        });
        connect(m_faces, &SelectionBox::clearRequested, this, [this] {
            m_feature.split.faces.clear();
            preview();
        });
        connect(m_faces, &SelectionBox::activated, this, [this] {
            m_pickPlane = false;
            unitsChanged();
        });
    } else {
        m_hint = tr("Tick bodies or click them in the view.");
        auto* bodies = panel.addGroup(tr("Bodies"));
        for (const auto& b : m_before->bodies) {
            const auto* shown = m.body(b.id);
            const auto* creator = m.feature(b.creator);
            const QString name = shown ? shown->name : creator ? creator->name : tr("Body");
            auto* box = bodies->addCheck(name, contains(targets(), b.id));
            connect(box, &QCheckBox::toggled, this, [this, id = b.id](bool checked) {
                if (checked) {
                    targets().push_back(id);
                } else {
                    std::erase(targets(), id);
                }
                m_feature.split.keep.clear();
                m_noneKept = false;
                preview();
            });
        }
    }
    if (m_feature.type == Type::Scale) {
        scalePanel();
    } else {
        cutterPanel();
    }
}

void SplitScaleCommand::cutterPanel() {
    auto& panel = m_host.panel();
    const auto& m = m_host.activeDocument()->model();
    auto& p = m_feature.split;
    auto choices = planeChoices(m, *m_before, p.plane);
    const int pick = static_cast<int>(choices.refs.size());
    choices.names << tr("Pick a flat face");
    std::vector<QUuid> sketches;
    for (const auto& s : m.sketches) {
        const int index = m.featureIndex(s.id);
        if (index >= 0 && index < m_index) {
            sketches.push_back(s.id);
            choices.names << s.name;
            if (p.sketch == s.id) {
                choices.current = pick + static_cast<int>(sketches.size());
            }
        }
    }
    auto* group = panel.addGroup(tr("Cutter"));
    auto* choice = group->addChoice(tr("Cut with"), choices.names, m_pickPlane ? pick : choices.current);
    connect(choice, &QComboBox::currentIndexChanged, this, [this, choices, sketches, pick](int i) {
        auto& p = m_feature.split;
        m_pickPlane = i == pick;
        if (!m_pickPlane) {
            p.sketch = i > pick ? sketches.at(static_cast<size_t>(i - pick - 1)) : QUuid{};
            p.plane = i < pick ? choices.refs.at(static_cast<size_t>(i)) : doc::PlaneRef{};
            p.keep.clear();
            m_noneKept = false;
        }
        if (m_faces) {
            m_faces->setActive(!m_pickPlane);
        }
        preview();
    });
    if (m_feature.type == Type::SplitBody) {
        m_pieces = new QListWidget;
        m_pieces->setFixedHeight(110);
        panel.addGroup(tr("Pieces to keep"))->addRow({}, m_pieces);
        connect(m_pieces, &QListWidget::itemChanged, this, [this] {
            auto& keep = m_feature.split.keep;
            keep.clear();
            for (int i = 0; i < m_pieces->count(); ++i) {
                if (m_pieces->item(i)->checkState() == Qt::Checked) {
                    keep.push_back(m_pieces->item(i)->data(Qt::UserRole).toInt());
                }
            }
            m_noneKept = keep.empty();
            if (keep.size() == static_cast<size_t>(m_pieces->count())) {
                keep.clear();
            }
            preview();
        });
    }
}

void SplitScaleCommand::scalePanel() {
    auto& p = m_feature.scale;
    auto* group = m_host.panel().addGroup(tr("Scale factors"));
    auto* uniform = group->addCheck(tr("Uniform"), p.uniform);
    connect(uniform, &QCheckBox::toggled, this, [this, &p](bool on) {
        p.uniform = on;
        unitsChanged();
    });
    const auto factor = [&](const QString& label, double& value) {
        auto* field = new QDoubleSpinBox;
        field->setDecimals(8);
        field->setRange(-1e9, 1e9);
        field->setSingleStep(0.1);
        field->setValue(value);
        group->addRow(label, field);
        connect(field, &QDoubleSpinBox::valueChanged, this, [this, &value](double x) {
            value = x;
            preview();
        });
    };
    factor(p.uniform ? tr("Factor") : tr("X"), p.x);
    if (!p.uniform) {
        factor(tr("Y"), p.y);
        factor(tr("Z"), p.z);
    }
    auto* centre = m_host.panel().addGroup(tr("Centre"));
    QStringList choices{tr("Origin"), tr("Centre of mass"), tr("Coordinates")};
    int current = p.aboutMass ? 1 : p.point.kind == doc::PointKind::Reference ? 0 : 2;
    for (const auto& pt : m_before->points) {
        const auto* f = m_host.activeDocument()->model().feature(pt.id);
        if (!p.aboutMass && pt.id == p.point.ref.feature) {
            current = static_cast<int>(choices.size());
        }
        choices << (f ? f->name : tr("Point"));
    }
    auto* about = centre->addChoice(tr("About"), choices, current);
    connect(about, &QComboBox::currentIndexChanged, this, [this, &p](int index) {
        p.aboutMass = index == 1;
        p.point = {};
        if (index != 2) {
            p.point.kind = doc::PointKind::Reference;
        }
        if (index >= 3) {
            p.point.ref.feature = m_before->points.at(static_cast<size_t>(index - 3)).id;
        }
        unitsChanged();
    });
    if (current == 2) {
        const auto coordinate = [&](const QString& label, double& value) {
            auto* field = centre->addLength(label, value, m_host.units());
            m_coords.push_back(field);
            connect(field, &LengthField::valueChanged, this, [this, &value](double mm) {
                value = mm;
                preview();
            });
        };
        coordinate(tr("X"), p.point.x);
        coordinate(tr("Y"), p.point.y);
        coordinate(tr("Z"), p.point.z);
    }
}

void SplitScaleCommand::setScale(const doc::ScaleParams& scale) {
    m_feature.scale = scale;
    unitsChanged();
}

void SplitScaleCommand::pickFace(const kernel::FaceRef& face) {
    auto& faces = m_feature.split.faces;
    if (contains(faces, face)) {
        std::erase(faces, face);
    } else {
        faces.push_back(face);
    }
    preview();
}

void SplitScaleCommand::selectionChanged() {
    auto* view = m_host.activeView();
    if (m_busy || m_done || !view) {
        return;
    }
    {
        QScopedValueRollback guard(m_busy, true);
        const auto picks = view->viewer()->selection();
        if (picks.empty()) {
            return;
        }
        const auto& pick = picks.back();
        view->viewer()->clearSelection();
        if (pick.shape.IsNull() || pick.shape.ShapeType() != TopAbs_FACE) {
            return;
        }
        const auto face = TopoDS::Face(pick.shape);
        const auto id = view->bodyOf(pick.object);
        for (const auto& b : m_before->bodies) {
            if (id != b.id) {
                continue;
            }
            if (m_pickPlane) {
                if (!kernel::planeOfFace(face)) {
                    m_host.panel().setMessage(tr("Pick a flat face for the cutter."));
                    return;
                }
                m_feature.split.plane = {};
                m_feature.split.plane.face = kernel::referenceTo(b.shape, face);
                m_feature.split.sketch = {};
                m_pickPlane = false;
            } else if (m_faces) {
                pickFace(kernel::referenceTo(b.shape, face));
            } else if (contains(targets(), id)) {
                std::erase(targets(), id);
            } else {
                targets().push_back(id);
            }
            m_feature.split.keep.clear();
            m_noneKept = false;
        }
    }
    unitsChanged();
}

void SplitScaleCommand::apply(doc::PartModel& m) const {
    if (m_editing) {
        *m.feature(m_feature.id) = m_feature;
    } else {
        auto f = m_feature;
        f.name = f.type == Type::Scale ? tr("Scale%1").arg(++m.scaleCount)
                 : f.type == Type::SplitBody ? tr("SplitBody%1").arg(++m.splitBodyCount)
                                             : tr("SplitFace%1").arg(++m.splitFaceCount);
        m.features.insert(m.features.begin() + m_index, f);
        if (m.rollback >= 0) {
            ++m.rollback;
        }
    }
    if (auto* s = m.sketch(m_feature.split.sketch)) {
        s->visible = false;
    }
}

void SplitScaleCommand::preview() {
    auto* view = m_host.activeView();
    if (m_busy || m_done || !view) {
        return;
    }
    QScopedValueRollback guard(m_busy, true);
    view->viewer()->clearTemporary();
    const auto& p = m_feature.split;
    if (m_faces) {
        QStringList entries;
        for (size_t i = 0; i < p.faces.size(); ++i) {
            entries << tr("Face %1").arg(i + 1);
        }
        m_faces->setEntries(entries);
    }
    if (m_pickPlane || (m_faces ? p.faces.empty() : targets().empty())) {
        m_host.panel().setMessage(m_pickPlane ? tr("Click a flat face to use as the cutter.") : m_hint);
        if (m_pieces) {
            m_pieces->clear();
        }
        return;
    }
    const auto& m = m_host.activeDocument()->model();
    auto next = m;
    apply(next);
    next.rollback = m_index + 1;
    auto& f = *next.feature(m_feature.id);
    f.suppressed = false;
    f.split.keep.clear(); // list all pieces, including ones that have been unticked
    doc::rebuild(next, &m);
    m_host.panel().setMessage(f.message.isEmpty() ? m_hint : f.message);
    if (f.state == doc::FeatureState::Error || !f.after) {
        if (m_pieces) {
            m_pieces->clear();
        }
        return;
    }
    BRep_Builder builder;
    TopoDS_Compound shapes;
    builder.MakeCompound(shapes);
    int i = 0;
    for (const auto& b : f.after->bodies) {
        if (m_pieces) {
            if (b.creator != f.id) {
                continue;
            }
            const QSignalBlocker block(m_pieces);
            const bool kept = !m_noneKept && (p.keep.empty() || contains(p.keep, b.piece));
            auto* item = m_pieces->item(i);
            if (!item) {
                item = new QListWidgetItem(m_pieces);
            }
            const auto volume = kernel::massProperties(b.shape.shape, 0).volume;
            ++i;
            item->setText(tr("%1. %2 (%3 mm³)").arg(b.piece).arg(b.pieceName).arg(volume, 0, 'g', 5));
            item->setData(Qt::UserRole, b.piece);
            item->setCheckState(kept ? Qt::Checked : Qt::Unchecked);
            if (!kept) {
                continue;
            }
        } else if (m_faces) {
            builder.Add(shapes, kernel::facesNamed(b.shape, doc::namingKey(f.id) + "/"));
            continue;
        } else if (!contains(targets(), b.id)) {
            continue;
        }
        builder.Add(shapes, b.shape.shape);
    }
    if (m_pieces) {
        while (m_pieces->count() > i) {
            delete m_pieces->takeItem(i);
        }
        if (m_noneKept) {
            m_host.panel().setMessage(tr("Keep at least one piece."));
            return;
        }
    }
    Handle(AIS_Shape) shown = new AIS_Shape(shapes);
    shown->SetColor(Quantity_Color(0.96, 0.78, 0.24, Quantity_TOC_sRGB));
    shown->SetDisplayMode(AIS_Shaded);
    shown->SetTransparency(0.3);
    shown->Attributes()->SetFaceBoundaryDraw(true);
    view->viewer()->showTemporary(shown);
}

bool SplitScaleCommand::accept() {
    if (m_pickPlane || m_noneKept) {
        m_host.panel().setMessage(m_pickPlane ? tr("Pick a flat face.") : tr("Keep at least one piece."));
        return false;
    }
    for (auto* field : m_coords) {
        if (field->property("invalid").toBool()) {
            m_host.panel().setMessage(tr("Enter a valid length for each coordinate."));
            field->setFocus();
            return false;
        }
    }
    QScopedValueRollback guard(m_busy, true);
    QString why;
    m_host.activeDocument()->transact(
        m_editing ? tr("Edit %1").arg(title()) : tr("New %1").arg(title()),
        [this](doc::PartModel& m) {
            apply(m);
            return true;
        },
        [&](const doc::PartModel& m) {
            const auto* f = m.feature(m_feature.id);
            if (f->state == doc::FeatureState::Error) {
                why = f->message;
                return false;
            }
            return true;
        });
    if (!why.isEmpty()) {
        m_host.panel().setMessage(why);
        return false;
    }
    cancel();
    return true;
}

void SplitScaleCommand::cancel() {
    m_done = true;
    if (auto* view = m_host.activeView()) {
        if (!view->viewer()->context().IsNull()) {
            for (const auto& b : m_before->bodies) {
                const auto object = view->objectOf(b.id);
                if (!object.IsNull()) {
                    view->viewer()->context()->UnsetTransparency(object, false);
                }
            }
        }
        view->viewer()->clearTemporary();
        view->viewer()->clearSelection();
        view->setBodiesOverride(std::nullopt);
    }
}

void MainWindow::runSplitScaleDemo() {
    auto* d = activeDocument();
    if (!d) {
        return;
    }
    d->transact(tr("Block"), [&](doc::PartModel& m) {
        auto& f = m.features.emplace_back();
        f.type = Type::Primitive;
        f.name = tr("Box%1").arg(++m.primitiveCounts[0]);
        f.primitive.x = 4;
        return true;
    });
    for (auto type : {Type::SplitFace, Type::SplitBody, Type::Scale}) {
        auto command = std::make_unique<SplitScaleCommand>(*this, type);
        auto* cmd = command.get();
        startCommand(std::move(command));
        const auto& m = d->model();
        if (m_command.get() != cmd || m.bodies.empty()) {
            spdlog::error("demo part-split-scale: could not start command");
            return;
        }
        if (type == Type::SplitFace) {
            const auto& body = m.bodies.front().named;
            const auto top = body.find(doc::namingKey(m.features.front().id) + "/EndCap");
            if (top.empty()) {
                return;
            }
            cmd->pickFace(kernel::referenceTo(body, top.front()));
        } else if (type == Type::Scale) {
            doc::ScaleParams scale;
            scale.bodies = {m.bodies.front().id};
            scale.aboutMass = true;
            scale.uniform = false;
            scale.z = 1.5;
            cmd->setScale(scale);
        }
        finishCommand(true);
        if (m_command || d->model().features.back().type != type) {
            spdlog::error("demo part-split-scale: command refused");
            return;
        }
    }
    if (d->model().bodies.size() == 2) {
        spdlog::info("demo part-split-scale: split face, split body and scaled one of two pieces");
    }
}

} // namespace bl::ui
