#include "ui/JointCommand.h"

#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "kernel/Features.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/PropertyPanel.h"

#include <AIS_InteractiveContext.hxx>
#include <AIS_Shape.hxx>
#include <BRep_Builder.hxx>
#include <Prs3d_Drawer.hxx>
#include <QCheckBox>
#include <QComboBox>
#include <QScopedValueRollback>
#include <QSpinBox>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <spdlog/spdlog.h>

namespace bl::ui {

JointCommand::JointCommand(CommandHost& host, Kind kind, const QUuid& editing)
    : InteractiveCommand(host), m_kind(kind), m_editing(!editing.isNull()) {
    const auto& m = host.activeDocument()->model();
    m_index = m.rollback < 0 ? static_cast<int>(m.features.size()) : m.rollback;
    if (m_editing) {
        m_feature = *m.feature(editing);
        m_index = m.featureIndex(editing);
    } else {
        m_feature.type = kind == Kind::Joint ? doc::FeatureType::Joint : doc::FeatureType::Dogbone;
    }
    if (m_index > 0) {
        m_before = m.features[static_cast<size_t>(m_index - 1)].after;
    }
    if (!m_before) {
        m_before = std::make_shared<doc::BuildState>();
    }
    if (!m_editing && kind == Kind::Joint && m_before->bodies.size() == 2) {
        m_feature.joint.first = m_before->bodies[0].id;
        m_feature.joint.second = m_before->bodies[1].id;
    }
}

QString JointCommand::id() const {
    return m_kind == Kind::Joint ? QStringLiteral("features.joint") : QStringLiteral("features.dogbone");
}

QString JointCommand::title() const {
    return m_kind == Kind::Joint ? tr("Plate Joint") : tr("Dogbones");
}

QString JointCommand::iconName() const {
    return m_kind == Kind::Joint ? QStringLiteral("joint") : QStringLiteral("dogbone");
}

QString JointCommand::bodyName(const doc::BuiltBody& b) const {
    const doc::PartModel& m = m_host.activeDocument()->model();
    if (const doc::Body* shown = m.body(b.id)) {
        return shown->name;
    }
    const doc::Feature* creator = m.feature(b.creator);
    return creator ? creator->name : tr("Body");
}

void JointCommand::start() {
    auto* view = m_host.activeView();
    auto* viewer = view->viewer();
    {
        QScopedValueRollback guard(m_busy, true);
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
            viewer->clearSelection();
            view->setBodiesOverride(std::move(bodies));
        }
        buildPanel();
    }
    // Faces for dogbones; whole bodies for a joint.
    viewer->setSelectionFilter(m_kind == Kind::Dogbone, false, false);
    for (const auto& b : m_before->bodies) {
        const auto object = view->objectOf(b.id);
        if (!object.IsNull() && !viewer->context().IsNull()) {
            viewer->context()->SetTransparency(object, 0.65, false);
        }
    }
    selectionChanged();
    preview();
}

void JointCommand::unitsChanged() {
    {
        QScopedValueRollback guard(m_busy, true);
        buildPanel();
    }
    preview();
}

void JointCommand::buildPanel() {
    auto& panel = m_host.panel();
    panel.clearContent();
    m_box = nullptr;
    m_plates[0] = m_plates[1] = nullptr;
    m_fingers = nullptr;
    if (m_kind == Kind::Joint) {
        auto& p = m_feature.joint;
        m_hint = tr("Choose two plates that run into each other: where they overlap is cut into fingers.");
        auto* group = panel.addGroup(tr("Plates"));
        QStringList names{tr("Choose a plate")};
        m_bodies.clear();
        for (const auto& b : m_before->bodies) {
            names << bodyName(b);
            m_bodies.push_back(b.id);
        }
        const auto indexOf = [this](const QUuid& id) {
            const auto it = std::find(m_bodies.begin(), m_bodies.end(), id);
            return it == m_bodies.end() ? 0 : static_cast<int>(it - m_bodies.begin()) + 1;
        };
        for (int k = 0; k < 2; ++k) {
            m_plates[k] = group->addChoice(k == 0 ? tr("First") : tr("Second"), names,
                                           indexOf(k == 0 ? p.first : p.second));
            connect(m_plates[k], &QComboBox::currentIndexChanged, this, [this, k](int i) {
                (k == 0 ? m_feature.joint.first : m_feature.joint.second) =
                    i <= 0 ? QUuid() : m_bodies.at(static_cast<size_t>(i - 1));
                preview();
            });
        }
        auto* sizes = panel.addGroup(tr("Fingers"));
        m_fingers = new QSpinBox;
        m_fingers->setRange(2, doc::kMaxJointFingers);
        m_fingers->setValue(p.fingers);
        m_fingers->setKeyboardTracking(false);
        sizes->addRow(tr("Count"), m_fingers);
        connect(m_fingers, &QSpinBox::valueChanged, this, [this](int n) {
            m_feature.joint.fingers = n;
            preview();
        });
        m_size = sizes->addLength(tr("Clearance"), p.clearance, m_host.units());
        m_size->setRange(0, 1e6);
        auto* flip = sizes->addCheck(tr("End fingers on the second plate"), p.flip);
        connect(flip, &QCheckBox::toggled, this, [this](bool on) {
            m_feature.joint.flip = on;
            preview();
        });
    } else {
        m_hint = tr("Pick a flat face on the side the tool comes from. Click again to remove one.");
        auto* group = panel.addGroup(tr("Dogbones"));
        m_box = group->addSelectionBox(tr("Faces"), 3);
        m_box->setActive(true);
        connect(m_box, &SelectionBox::clearRequested, this, [this] {
            m_feature.dogbone.faces.clear();
            preview();
        });
        connect(m_box, &SelectionBox::removeRequested, this, [this](int row) {
            auto& faces = m_feature.dogbone.faces;
            faces.erase(faces.begin() + row);
            preview();
        });
        m_size = group->addLength(tr("Tool diameter"), m_feature.dogbone.toolDiameter, m_host.units());
        m_size->setRange(1e-3, 1e6);
    }
    connect(m_size, &LengthField::valueChanged, this, [this](double mm) {
        (m_kind == Kind::Joint ? m_feature.joint.clearance : m_feature.dogbone.toolDiameter) = mm;
        preview();
    });
}

void JointCommand::setPlates(const QUuid& first, const QUuid& second) {
    m_feature.joint.first = first;
    m_feature.joint.second = second;
    {
        QScopedValueRollback guard(m_busy, true);
        buildPanel();
    }
    preview();
}

void JointCommand::setFingers(int fingers) {
    if (m_fingers) {
        m_fingers->setValue(fingers); // previews
    }
}

void JointCommand::pick(const kernel::FaceRef& face) {
    auto& faces = m_feature.dogbone.faces;
    if (!std::erase(faces, face)) {
        faces.push_back(face);
    }
    preview();
}

void JointCommand::selectionChanged() {
    auto* view = m_host.activeView();
    if (!view || m_busy || m_done) {
        return;
    }
    {
        QScopedValueRollback guard(m_busy, true);
        for (const auto& picked : view->viewer()->selection()) {
            const QUuid body = view->bodyOf(picked.object);
            for (const auto& b : m_before->bodies) {
                if (body != b.id) {
                    continue;
                }
                if (m_kind == Kind::Dogbone) {
                    if (!picked.shape.IsNull() && picked.shape.ShapeType() == TopAbs_FACE) {
                        pick(kernel::referenceTo(b.shape, TopoDS::Face(picked.shape)));
                    }
                    continue;
                }
                // A clicked plate fills the first free place, else takes the second.
                auto& p = m_feature.joint;
                if (b.id == p.first || b.id == p.second) {
                    continue;
                }
                (p.first.isNull() ? p.first : p.second) = b.id;
                buildPanel();
            }
        }
        view->viewer()->clearSelection();
    }
    preview();
}

void JointCommand::apply(doc::PartModel& m) const {
    if (m_editing) {
        *m.feature(m_feature.id) = m_feature;
        return;
    }
    auto f = m_feature;
    f.name =
        m_kind == Kind::Joint ? tr("Joint%1").arg(++m.jointCount) : tr("Dogbone%1").arg(++m.dogboneCount);
    m.features.insert(m.features.begin() + m_index, f);
    if (m.rollback >= 0) {
        ++m.rollback;
    }
}

void JointCommand::preview() {
    auto* view = m_host.activeView();
    if (m_busy || m_done || !view) {
        return;
    }
    QScopedValueRollback guard(m_busy, true);
    view->viewer()->clearTemporary();
    if (m_box) {
        QStringList names;
        for (size_t i = 0; i < m_feature.dogbone.faces.size(); ++i) {
            names << tr("Face %1").arg(i + 1);
        }
        m_box->setEntries(names);
    }
    const bool ready = m_kind == Kind::Joint
                           ? !m_feature.joint.first.isNull() && !m_feature.joint.second.isNull()
                           : !m_feature.dogbone.faces.empty();
    if (!ready) {
        m_host.panel().setMessage(m_hint);
        return;
    }
    const auto& m = m_host.activeDocument()->model();
    auto next = m;
    apply(next);
    next.rollback = m_index + 1;
    next.feature(m_feature.id)->suppressed = false;
    doc::rebuild(next, &m);
    const auto& f = *next.feature(m_feature.id);
    m_host.panel().setMessage(f.message.isEmpty() ? m_hint : f.message);
    if (f.state == doc::FeatureState::Error || !f.after) {
        return;
    }
    BRep_Builder builder;
    TopoDS_Compound faces;
    builder.MakeCompound(faces);
    for (const auto& b : f.after->bodies) {
        builder.Add(faces, kernel::facesNamed(b.shape, doc::namingKey(f.id) + "/"));
    }
    Handle(AIS_Shape) shown = new AIS_Shape(faces);
    shown->SetColor(Quantity_Color(0.96, 0.78, 0.24, Quantity_TOC_sRGB));
    shown->SetDisplayMode(AIS_Shaded);
    shown->Attributes()->SetFaceBoundaryDraw(true);
    view->viewer()->showTemporary(shown);
}

bool JointCommand::accept() {
    if (m_size && m_size->property("invalid").toBool()) {
        m_host.panel().setMessage(tr("Enter a valid length."));
        m_size->setFocus();
        return false;
    }
    QScopedValueRollback guard(m_busy, true);
    auto* d = m_host.activeDocument();
    QString why;
    d->transact(
        m_editing ? tr("Edit %1").arg(title()) : tr("New %1").arg(title()),
        [this](doc::PartModel& m) {
            apply(m);
            return true;
        },
        [&](const doc::PartModel& m) {
            const auto& f = *m.feature(m_feature.id);
            if (f.state == doc::FeatureState::Error) {
                why = f.message;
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

void JointCommand::cancel() {
    m_done = true;
    if (auto* view = m_host.activeView()) {
        auto* viewer = view->viewer();
        if (!viewer->context().IsNull()) {
            for (const auto& b : m_before->bodies) {
                const auto object = view->objectOf(b.id);
                if (!object.IsNull()) {
                    viewer->context()->UnsetTransparency(object, false);
                }
            }
        }
        viewer->clearTemporary();
        viewer->clearSelection();
        view->setBodiesOverride(std::nullopt);
    }
}

// A floor and a wall standing on its back edge, joined with 7 fingers, then the floor's slots
// relieved for a 6 mm tool. With `stopInPanel` the dogbones' panel stays open for the screenshot.
void MainWindow::runJointDemo(bool stopInPanel) {
    auto* d = activeDocument();
    if (!d) {
        return;
    }
    const size_t had = d->model().bodies.size();
    QUuid floorFeature;
    d->transact(tr("Plates"), [&](doc::PartModel& m) {
        const auto plate = [&](double y, double depth, double height) {
            auto& f = m.features.emplace_back();
            f.type = doc::FeatureType::Primitive;
            f.name = tr("Box%1").arg(++m.primitiveCounts[0]);
            f.primitive.x = 150; // clear of what the part has
            f.primitive.y = y;
            f.primitive.width = 120;
            f.primitive.depth = depth;
            f.primitive.height = height;
            f.primitive.merge = false;
        };
        plate(0, 80, 8);
        floorFeature = m.features.back().id;
        plate(-36, 8, 60);
        return true;
    });
    if (d->model().bodies.size() != had + 2) {
        spdlog::error("demo part-joint: {} bodies instead of {}", d->model().bodies.size(), had + 2);
        return;
    }
    auto joint = std::make_unique<JointCommand>(*this, JointCommand::Kind::Joint);
    auto* cmd = joint.get();
    startCommand(std::move(joint));
    if (m_command.get() != cmd) {
        return;
    }
    cmd->setPlates(d->model().bodies[had].id, d->model().bodies[had + 1].id);
    cmd->setFingers(7);
    finishCommand(true);
    if (m_command || d->model().features.back().type != doc::FeatureType::Joint ||
        d->model().features.back().state != doc::FeatureState::Ok) {
        spdlog::error("demo part-joint: joint refused");
        return;
    }
    const auto& floor = d->model().bodies[had].named;
    const auto tops = floor.find(doc::namingKey(floorFeature) + "/EndCap");
    if (tops.empty()) {
        spdlog::error("demo part-joint: no top face");
        return;
    }
    auto dogbones = std::make_unique<JointCommand>(*this, JointCommand::Kind::Dogbone);
    auto* bones = dogbones.get();
    startCommand(std::move(dogbones));
    if (m_command.get() != bones) {
        return;
    }
    bones->pick(kernel::referenceTo(floor, tops.front()));
    if (stopInPanel) {
        spdlog::info("demo part-joint: dogbones panel open");
        return;
    }
    finishCommand(true);
    if (!m_command && d->model().features.back().type == doc::FeatureType::Dogbone &&
        d->model().features.back().state == doc::FeatureState::Ok) {
        spdlog::info("demo part-joint: 7 fingers and dogbones, {} bodies", d->model().bodies.size());
    } else {
        spdlog::error("demo part-joint: dogbones refused");
    }
}

} // namespace bl::ui
