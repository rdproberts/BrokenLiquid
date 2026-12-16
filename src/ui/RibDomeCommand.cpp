#include "ui/RibDomeCommand.h"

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
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QScopedValueRollback>

#include <spdlog/spdlog.h>

namespace bl::ui {

RibDomeCommand::RibDomeCommand(CommandHost& host, Kind kind, const QUuid& selected, const QUuid& editing)
    : InteractiveCommand(host), m_kind(kind), m_editing(!editing.isNull()) {
    const auto& m = host.activeDocument()->model();
    m_index = m.rollback < 0 ? static_cast<int>(m.features.size()) : m.rollback;
    if (m_editing) {
        m_feature = *m.feature(editing);
        m_index = m.featureIndex(editing);
    } else if (kind == Kind::Dome) {
        m_feature.type = doc::FeatureType::Dome;
    } else {
        m_feature.type = doc::FeatureType::Rib;
        m_feature.rib.web = kind == Kind::Web;
        for (int i = 0; i < m_index; ++i) {
            const auto& f = m.features[static_cast<size_t>(i)];
            if (f.type == doc::FeatureType::Sketch && !f.suppressed) {
                m_feature.rib.sketch = f.id;
                if (f.id == selected) {
                    break;
                }
            }
        }
    }
    if (m_index > 0) {
        m_before = m.features[static_cast<size_t>(m_index - 1)].after;
    }
    if (!m_before) {
        m_before = std::make_shared<doc::BuildState>();
    }
}

QString RibDomeCommand::title() const {
    return m_kind == Kind::Rib ? tr("Rib") : m_kind == Kind::Web ? tr("Web") : tr("Dome");
}

QString RibDomeCommand::iconName() const {
    return m_kind == Kind::Rib ? QStringLiteral("rib")
           : m_kind == Kind::Web ? QStringLiteral("web") : QStringLiteral("dome");
}

void RibDomeCommand::start() {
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
    if (m_kind == Kind::Dome) {
        selectionChanged();
        for (const auto& b : m_before->bodies) {
            const auto object = view->objectOf(b.id);
            if (!object.IsNull() && !viewer->context().IsNull()) {
                viewer->context()->SetTransparency(object, 0.65, false);
            }
        }
    }
    viewer->setSelectionFilter(m_kind == Kind::Dome, false, false);
    preview();
}

void RibDomeCommand::unitsChanged() {
    {
        QScopedValueRollback guard(m_busy, true);
        buildPanel();
    }
    preview();
}

void RibDomeCommand::buildPanel() {
    auto& panel = m_host.panel();
    panel.clearContent();
    if (m_kind == Kind::Dome) {
        m_hint = tr("Pick flat faces. Click again to remove one. A negative height makes a dent.");
        auto* group = panel.addGroup(tr("Dome"));
        m_box = group->addSelectionBox(tr("Faces"), 3);
        m_box->setActive(true);
        connect(m_box, &SelectionBox::clearRequested, this, [this] {
            m_feature.dome.faces.clear();
            preview();
        });
        connect(m_box, &SelectionBox::removeRequested, this, [this](int row) {
            auto& faces = m_feature.dome.faces;
            faces.erase(faces.begin() + row);
            preview();
        });
        m_size = group->addLength(tr("Height"), m_feature.dome.height, m_host.units());
        auto* join = group->addChoice(tr("Profile"), {tr("Elliptical"), tr("Continuous")},
                                      m_feature.dome.continuous ? 1 : 0);
        connect(join, &QComboBox::currentIndexChanged, this, [this](int i) {
            m_feature.dome.continuous = i == 1;
            preview();
        });
    } else {
        auto& p = m_feature.rib;
        m_hint = p.web ? tr("Choose an open sketch with its ends on the two walls of the gap.")
                       : tr("Choose an open chain of lines or arcs. Reverse the direction to reach the body.");
        auto* group = panel.addGroup(tr("Wall"));
        const auto& m = m_host.activeDocument()->model();
        QStringList names{tr("Choose a sketch")};
        std::vector<QUuid> ids(1);
        int current = 0;
        for (int i = 0; i < m_index; ++i) {
            const auto& f = m.features[static_cast<size_t>(i)];
            if (f.type == doc::FeatureType::Sketch && !f.suppressed) {
                if (f.id == p.sketch) {
                    current = static_cast<int>(ids.size());
                }
                names << m.featureName(f);
                ids.push_back(f.id);
            }
        }
        auto* sketch = group->addChoice(tr("Sketch"), names, current);
        connect(sketch, &QComboBox::currentIndexChanged, this, [this, ids](int i) {
            m_feature.rib.sketch = ids.at(static_cast<size_t>(i));
            preview();
        });
        m_size = group->addLength(tr("Thickness"), p.thickness, m_host.units());
        auto* side = group->addChoice(tr("Side"), {tr("Both"), tr("First"), tr("Second")},
                                      static_cast<int>(p.side));
        connect(side, &QComboBox::currentIndexChanged, this, [this](int i) {
            m_feature.rib.side = static_cast<kernel::RibSide>(i);
            preview();
        });
        auto* grow = group->addChoice(tr("Growth"), {tr("In sketch plane"), tr("Normal to plane")},
                                      p.normal ? 1 : 0);
        connect(grow, &QComboBox::currentIndexChanged, this, [this](int i) {
            m_feature.rib.normal = i == 1;
            preview();
        });
        auto* reverse = group->addCheck(tr("Reverse direction"), p.reverse);
        connect(reverse, &QCheckBox::toggled, this, [this](bool on) {
            m_feature.rib.reverse = on;
            preview();
        });
        auto* draft = new QDoubleSpinBox;
        draft->setRange(0, 88.99);
        draft->setSuffix(QStringLiteral("°"));
        draft->setKeyboardTracking(false);
        draft->setValue(p.draft);
        group->addRow(tr("Draft"), draft);
        connect(draft, &QDoubleSpinBox::valueChanged, this, [this](double value) {
            m_feature.rib.draft = value;
            preview();
        });
    }
    connect(m_size, &LengthField::valueChanged, this, [this](double mm) {
        (m_kind == Kind::Dome ? m_feature.dome.height : m_feature.rib.thickness) = mm;
        preview();
    });
}

void RibDomeCommand::pick(const kernel::FaceRef& face) {
    auto& faces = m_feature.dome.faces;
    if (!std::erase(faces, face)) {
        faces.push_back(face);
    }
    preview();
}

void RibDomeCommand::selectionChanged() {
    auto* view = m_host.activeView();
    if (!view || m_busy || m_done || m_kind != Kind::Dome) {
        return;
    }
    {
        QScopedValueRollback guard(m_busy, true);
        for (const auto& picked : view->viewer()->selection()) {
            if (picked.shape.IsNull() || picked.shape.ShapeType() != TopAbs_FACE) {
                continue;
            }
            for (const auto& b : m_before->bodies) {
                if (view->bodyOf(picked.object) == b.id) {
                    pick(kernel::referenceTo(b.shape, TopoDS::Face(picked.shape)));
                }
            }
        }
        view->viewer()->clearSelection();
    }
    preview();
}

void RibDomeCommand::apply(doc::PartModel& m) const {
    if (m_editing) {
        *m.feature(m_feature.id) = m_feature;
    } else {
        auto f = m_feature;
        int& count = m_kind == Kind::Dome ? m.domeCount : m_kind == Kind::Web ? m.webCount : m.ribCount;
        f.name = title() + QString::number(++count);
        m.features.insert(m.features.begin() + m_index, f);
        if (m.rollback >= 0) {
            ++m.rollback;
        }
    }
    if (auto* sketch = m.sketch(m_feature.rib.sketch)) {
        sketch->visible = false;
    }
}

void RibDomeCommand::preview() {
    auto* view = m_host.activeView();
    if (m_busy || m_done || !view) {
        return;
    }
    QScopedValueRollback guard(m_busy, true);
    view->viewer()->clearTemporary();
    if (m_box) {
        QStringList names;
        for (size_t i = 0; i < m_feature.dome.faces.size(); ++i) {
            names << tr("Face %1").arg(i + 1);
        }
        m_box->setEntries(names);
    }
    if (m_box && m_feature.dome.faces.empty()) {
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

bool RibDomeCommand::accept() {
    if (m_size->property("invalid").toBool()) {
        m_host.panel().setMessage(tr("Enter a valid length."));
        m_size->setFocus();
        return false;
    }
    QScopedValueRollback guard(m_busy, true);
    auto* d = m_host.activeDocument();
    QString why;
    d->transact(m_editing ? tr("Edit %1").arg(title()) : tr("New %1").arg(title()),
                [this](doc::PartModel& m) {
                    apply(m);
                    return true;
                }, [&](const doc::PartModel& m) {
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

void RibDomeCommand::cancel() {
    m_done = true;
    if (auto* view = m_host.activeView()) {
        auto* viewer = view->viewer();
        if (m_kind == Kind::Dome && !viewer->context().IsNull()) {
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

void MainWindow::runRibDomeDemo() {
    using Kind = RibDomeCommand::Kind;
    auto* d = activeDocument();
    if (!d) {
        return;
    }
    QUuid rib, web, post;
    d->transact(tr("Bracket"), [&](doc::PartModel& m) {
        const auto block = [&](double x, double width, double height) {
            auto& f = m.features.emplace_back();
            f.type = doc::FeatureType::Primitive;
            f.name = tr("Box%1").arg(++m.primitiveCounts[0]);
            f.primitive.x = x;
            f.primitive.width = width;
            f.primitive.height = height;
        };
        block(0, 70, 4);
        block(-30, 4, 20);
        block(0, 4, 20);
        auto& boss = m.features.emplace_back();
        boss.type = doc::FeatureType::Primitive;
        boss.name = tr("Cylinder%1").arg(++m.primitiveCounts[1]);
        boss.primitive.kind = doc::PrimitiveKind::Cylinder;
        boss.primitive.x = 22;
        boss.primitive.height = 15;
        post = boss.id;
        for (bool bridge : {false, true}) {
            auto& sk = m.sketches.emplace_back();
            sk.name = tr("Sketch%1").arg(++m.sketchCount);
            sk.plane = doc::standardPlane(1);
            if (bridge) {
                sk.sketch.addLine(-2, -17, -28, -17);
            } else {
                sk.sketch.addLine(11, -6, 2, -19);
            }
            auto& entry = m.features.emplace_back();
            entry.type = doc::FeatureType::Sketch;
            entry.id = sk.id;
            (bridge ? web : rib) = sk.id;
        }
        return true;
    });
    for (const auto kind : {Kind::Rib, Kind::Web}) {
        startCommand(std::make_unique<RibDomeCommand>(*this, kind, kind == Kind::Rib ? rib : web));
        finishCommand(true);
        if (m_command || d->model().features.back().type != doc::FeatureType::Rib) {
            spdlog::error("demo part-rib-web-dome: wall refused");
            return;
        }
    }
    const auto& solid = d->model().bodies.front().named;
    const auto cap = solid.find(doc::namingKey(post) + "/EndCap");
    if (cap.empty()) {
        spdlog::error("demo part-rib-web-dome: missing cap");
        return;
    }
    auto dome = std::make_unique<RibDomeCommand>(*this, Kind::Dome);
    auto* cmd = dome.get();
    startCommand(std::move(dome));
    if (m_command.get() != cmd) {
        return;
    }
    cmd->pick(kernel::referenceTo(solid, cap.front()));
    finishCommand(true);
    if (!m_command && d->model().features.back().type == doc::FeatureType::Dome) {
        spdlog::info("demo part-rib-web-dome: rib, web and dome built, {} body", d->model().bodies.size());
    } else {
        spdlog::error("demo part-rib-web-dome: dome refused");
    }
}

} // namespace bl::ui
