#include "ui/EmbossCommand.h"

#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "kernel/Features.h"
#include "kernel/Fonts.h"
#include "kernel/Naming.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/PropertyPanel.h"

#include <AIS_InteractiveContext.hxx>
#include <AIS_Shape.hxx>
#include <BRep_Builder.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>

#include <QComboBox>
#include <QScopedValueRollback>

#include <spdlog/spdlog.h>

namespace bl::ui {

EmbossCommand::EmbossCommand(CommandHost& host, bool engrave, const QUuid& selected, const QUuid& editing)
    : InteractiveCommand(host), m_engrave(engrave), m_editing(!editing.isNull()) {
    const auto& m = host.activeDocument()->model();
    m_index = m.rollback < 0 ? static_cast<int>(m.features.size()) : m.rollback;
    if (m_editing) {
        m_feature = *m.feature(editing);
        m_index = m.featureIndex(editing);
        m_engrave = m_feature.emboss.engrave;
    } else {
        m_feature.type = doc::FeatureType::Emboss;
        m_feature.emboss.engrave = engrave;
        m_feature.emboss.height = engrave ? 0.5 : 1.0;
        // The sketch picked in the tree, else the newest one.
        for (int i = 0; i < m_index; ++i) {
            const auto& f = m.features[static_cast<size_t>(i)];
            if (f.type == doc::FeatureType::Sketch && !f.suppressed) {
                m_feature.emboss.sketch = f.id;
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

void EmbossCommand::start() {
    auto* view = m_host.activeView();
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
            view->viewer()->clearSelection();
            view->setBodiesOverride(std::move(bodies));
        }
        buildPanel();
    }
    view->viewer()->setSelectionFilter(true, false, false);
    selectionChanged(); // a face picked before the command started
}

void EmbossCommand::unitsChanged() {
    {
        QScopedValueRollback guard(m_busy, true);
        buildPanel();
    }
    preview();
}

void EmbossCommand::buildPanel() {
    auto& panel = m_host.panel();
    panel.clearContent();
    doc::EmbossParams& p = m_feature.emboss;

    auto* shapes = panel.addGroup(tr("Shapes"));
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
    auto* sketch = shapes->addChoice(tr("Sketch"), names, current);
    sketch->setToolTip(tr("Its closed shapes and text are raised or cut."));
    connect(sketch, &QComboBox::currentIndexChanged, this, [this, ids](int i) {
        m_feature.emboss.sketch = ids.at(static_cast<size_t>(i));
        preview();
    });

    auto* where = panel.addGroup(tr("Face"));
    m_box = where->addSelectionBox(tr("Click a flat face, or a cylinder to wrap round"), 1);
    m_box->setActive(true);
    connect(m_box, &SelectionBox::clearRequested, this, [this] {
        m_feature.emboss.face.reset();
        preview();
    });
    connect(m_box, &SelectionBox::removeRequested, this, [this](int) {
        m_feature.emboss.face.reset();
        preview();
    });
    auto* how = where->addChoice(tr("Shapes are"), {tr("Raised"), tr("Cut in")}, p.engrave ? 1 : 0);
    connect(how, &QComboBox::currentIndexChanged, this, [this](int i) {
        m_feature.emboss.engrave = i == 1;
        {
            QScopedValueRollback guard(m_busy, true);
            buildPanel();
        }
        preview();
    });
    auto* height = where->addLength(p.engrave ? tr("Depth") : tr("Height"), p.height, m_host.units());
    height->setRange(0.001, 1e4);
    height->setStep(0.1);
    connect(height, &LengthField::valueChanged, this, [this](double mm) {
        m_feature.emboss.height = mm;
        preview();
    });
}

void EmbossCommand::pick(const kernel::FaceRef& face) {
    m_feature.emboss.face = face;
    preview();
}

void EmbossCommand::selectionChanged() {
    auto* view = m_host.activeView();
    if (!view || m_busy || m_done) {
        return;
    }
    std::optional<kernel::FaceRef> picked;
    {
        QScopedValueRollback guard(m_busy, true);
        for (const auto& s : view->viewer()->selection()) {
            if (s.shape.IsNull() || s.shape.ShapeType() != TopAbs_FACE) {
                continue;
            }
            for (const auto& b : m_before->bodies) {
                if (view->bodyOf(s.object) == b.id) {
                    picked = kernel::referenceTo(b.shape, TopoDS::Face(s.shape));
                }
            }
        }
        view->viewer()->clearSelection();
    }
    if (picked) {
        pick(*picked);
    } else {
        preview();
    }
}

void EmbossCommand::apply(doc::PartModel& m) const {
    if (m_editing) {
        *m.feature(m_feature.id) = m_feature;
    } else {
        auto f = m_feature;
        f.name = title() + QString::number(++(m_engrave ? m.engraveCount : m.embossCount));
        m.features.insert(m.features.begin() + m_index, f);
        if (m.rollback >= 0) {
            ++m.rollback;
        }
    }
    if (auto* sketch = m.sketch(m_feature.emboss.sketch)) {
        sketch->visible = false;
    }
}

void EmbossCommand::preview() {
    auto* view = m_host.activeView();
    if (m_busy || m_done || !view) {
        return;
    }
    QScopedValueRollback guard(m_busy, true);
    view->viewer()->clearTemporary();
    if (m_box) {
        m_box->setEntries(m_feature.emboss.face ? QStringList{tr("Face")} : QStringList{});
    }
    const QString hint = tr("Pick a flat face parallel to the sketch, or a cylinder whose axis lies along the sketch "
                            "plane: the shapes wrap round it on the side the sketch's normal points to.");
    if (m_feature.emboss.sketch.isNull() || !m_feature.emboss.face) {
        m_host.panel().setMessage(m_feature.emboss.sketch.isNull() ? tr("Choose a sketch of closed shapes or text.")
                                                                   : hint);
        return;
    }
    const auto& m = m_host.activeDocument()->model();
    auto next = m;
    apply(next);
    next.rollback = m_index + 1;
    next.feature(m_feature.id)->suppressed = false;
    doc::rebuild(next, &m);
    const auto& f = *next.feature(m_feature.id);
    m_host.panel().setMessage(f.message.isEmpty() ? hint : f.message);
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
    view->viewer()->showTemporary(shown);
}

bool EmbossCommand::accept() {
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

void EmbossCommand::cancel() {
    m_done = true;
    if (auto* view = m_host.activeView()) {
        view->viewer()->clearTemporary();
        view->viewer()->clearSelection();
        view->setBodiesOverride(std::nullopt);
    }
}

// A rod with a label and a box wrapped round its side, and a block with a number cut into its top.
void MainWindow::runEmbossDemo() {
    auto* d = activeDocument();
    if (!d) {
        return;
    }
    QUuid rod, block, label, number;
    d->transact(tr("Rod, block and sketches"), [&](doc::PartModel& m) {
        auto& cylinder = m.features.emplace_back();
        cylinder.type = doc::FeatureType::Primitive;
        cylinder.name = tr("Cylinder%1").arg(++m.primitiveCounts[1]);
        cylinder.primitive.kind = doc::PrimitiveKind::Cylinder;
        cylinder.primitive.diameter = 20;
        cylinder.primitive.height = 30;
        rod = cylinder.id;
        auto& box = m.features.emplace_back();
        box.type = doc::FeatureType::Primitive;
        box.name = tr("Box%1").arg(++m.primitiveCounts[0]);
        box.primitive.x = 40;
        box.primitive.width = 30;
        box.primitive.depth = 20;
        box.primitive.height = 10;
        block = box.id;
        const auto addSketch = [&](int plane, const std::string& words, sketch::P2 at, bool frame) {
            auto& sk = m.sketches.emplace_back();
            sk.name = tr("Sketch%1").arg(++m.sketchCount);
            sk.plane = doc::standardPlane(plane);
            sketch::Text text;
            text.text = words;
            text.height = 6;
            text.align = sketch::TextAlign::Middle;
            if (kernel::layoutText(text)) {
                sk.sketch.addText(text, at);
            }
            if (frame) {
                sketch::addRectangle(sk.sketch, {at.x - 4, at.y + 9}, {at.x + 4, at.y + 12});
            }
            auto& entry = m.features.emplace_back();
            entry.type = doc::FeatureType::Sketch;
            entry.id = sk.id;
            return sk.id;
        };
        label = addSketch(1, "BL", {0, -22}, true); // on Top: round the rod's +Y side
        number = addSketch(0, "42", {40, -3}, false); // on Front: down onto the block's top
        return true;
    });
    const auto faceOf = [&](const QUuid& feature, const std::string& role) -> std::optional<kernel::FaceRef> {
        for (const auto& b : d->model().bodies) {
            const auto faces = b.named.find(doc::namingKey(feature) + role);
            if (!faces.empty()) {
                return kernel::referenceTo(b.named, faces.front());
            }
        }
        return std::nullopt;
    };
    const auto make = [&](bool engrave, const QUuid& sketch, const std::optional<kernel::FaceRef>& face) {
        if (!face) {
            return false;
        }
        auto command = std::make_unique<EmbossCommand>(*this, engrave, sketch);
        auto* cmd = command.get();
        startCommand(std::move(command));
        if (m_command.get() != cmd) {
            return false;
        }
        cmd->pick(*face);
        finishCommand(true);
        return !m_command && d->model().features.back().type == doc::FeatureType::Emboss &&
               d->model().features.back().state == doc::FeatureState::Ok;
    };
    if (!make(false, label, faceOf(rod, "/Side"))) {
        spdlog::error("demo part-emboss: emboss refused: {}", d->model().features.back().message.toStdString());
        return;
    }
    if (!make(true, number, faceOf(block, "/EndCap"))) {
        spdlog::error("demo part-emboss: engrave refused: {}", d->model().features.back().message.toStdString());
        return;
    }
    spdlog::info("demo part-emboss: {} embossed, {} engraved, {} bodies", d->model().embossCount,
                 d->model().engraveCount, d->model().bodies.size());
}

} // namespace bl::ui
