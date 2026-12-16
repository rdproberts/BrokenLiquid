#include "ui/ThreadCommand.h"

#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "kernel/Features.h"
#include "kernel/Naming.h"
#include "kernel/Threads.h"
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
#include <QLabel>
#include <QScopedValueRollback>

#include <spdlog/spdlog.h>

namespace bl::ui {

namespace {

// The picked face as the model has it just before the thread.
std::optional<kernel::ThreadSeat> seatOf(const doc::BuildState& before, const kernel::FaceRef& ref) {
    std::vector<const kernel::NamedShape*> shapes;
    for (const auto& b : before.bodies) {
        shapes.push_back(&b.shape);
    }
    const kernel::Resolved found = kernel::resolve(shapes, ref);
    if (found.face.IsNull()) {
        return std::nullopt;
    }
    return kernel::threadSeat(found.face);
}

} // namespace

ThreadCommand::ThreadCommand(CommandHost& host, const QUuid& editing)
    : InteractiveCommand(host), m_editing(!editing.isNull()) {
    const auto& m = host.activeDocument()->model();
    m_index = m.rollback < 0 ? static_cast<int>(m.features.size()) : m.rollback;
    if (m_editing) {
        m_feature = *m.feature(editing);
        m_index = m.featureIndex(editing);
        m_sizeChosen = true;
    } else {
        m_feature.type = doc::FeatureType::Thread;
    }
    if (m_index > 0) {
        m_before = m.features[static_cast<size_t>(m_index - 1)].after;
    }
    if (!m_before) {
        m_before = std::make_shared<doc::BuildState>();
    }
}

void ThreadCommand::start() {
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

void ThreadCommand::unitsChanged() {
    {
        QScopedValueRollback guard(m_busy, true);
        buildPanel();
    }
    preview();
}

void ThreadCommand::buildPanel() {
    auto& panel = m_host.panel();
    panel.clearContent();
    doc::ThreadParams& p = m_feature.thread;
    const Units& units = m_host.units();

    auto* where = panel.addGroup(tr("Face"));
    m_box = where->addSelectionBox(tr("Click the side of a shaft or the wall of a hole"), 1);
    m_box->setActive(true);
    connect(m_box, &SelectionBox::clearRequested, this, [this] {
        m_feature.thread.face.reset();
        preview();
    });
    connect(m_box, &SelectionBox::removeRequested, this, [this](int) {
        m_feature.thread.face.reset();
        preview();
    });
    QString kind;
    if (const auto seat = p.face ? seatOf(*m_before, *p.face) : std::nullopt) {
        kind = seat->internal ? tr("Internal thread, in a hole of Ø%1 mm").arg(2 * seat->radius, 0, 'f', 2)
                              : tr("External thread, on a shaft of Ø%1 mm").arg(2 * seat->radius, 0, 'f', 2);
    }
    where->addText(kind);
    auto* flip = where->addCheck(tr("Start from the other end"), p.flip);
    connect(flip, &QCheckBox::toggled, this, [this](bool on) {
        m_feature.thread.flip = on;
        preview();
    });

    auto* sizeGroup = panel.addGroup(tr("Size"));
    QStringList families;
    for (int i = 0; i < doc::kThreadFamilies; ++i) {
        families << doc::familyName(static_cast<doc::ThreadFamily>(i));
    }
    auto* family = sizeGroup->addChoice(tr("Standard"), families, static_cast<int>(p.family));
    connect(family, &QComboBox::currentIndexChanged, this, [this](int i) {
        m_feature.thread.family = static_cast<doc::ThreadFamily>(i);
        m_sizeChosen = false;
        suggestSize();
        {
            QScopedValueRollback guard(m_busy, true);
            buildPanel();
        }
        preview();
    });
    QStringList sizes;
    for (const doc::ThreadSpec& s : doc::threadSpecs(p.family)) {
        sizes << QString::fromLatin1(s.name);
    }
    sizes << tr("Custom");
    const int current = p.size.isEmpty() ? static_cast<int>(sizes.size()) - 1 : std::max(0, static_cast<int>(sizes.indexOf(p.size)));
    auto* size = sizeGroup->addChoice(tr("Size"), sizes, current);
    connect(size, &QComboBox::currentIndexChanged, this, [this, sizes](int i) {
        m_sizeChosen = true;
        setSize(i == sizes.size() - 1 ? QString() : sizes.at(i));
        {
            QScopedValueRollback guard(m_busy, true);
            buildPanel();
        }
        preview();
    });
    if (p.size.isEmpty()) {
        auto* major = sizeGroup->addLength(tr("Diameter"), p.major, units);
        connect(major, &LengthField::valueChanged, this, [this](double mm) {
            m_feature.thread.major = mm;
            preview();
        });
        auto* pitch = sizeGroup->addLength(tr("Pitch"), p.pitch, units);
        pitch->setStep(0.05);
        connect(pitch, &LengthField::valueChanged, this, [this](double mm) {
            m_feature.thread.pitch = mm;
            preview();
        });
    }
    auto* clearance = sizeGroup->addLength(tr("Clearance"), p.clearance, units);
    clearance->setRange(0, 10);
    clearance->setStep(0.05);
    clearance->setToolTip(tr("Play between mating threads for 3D printing: a shaft's thread gets thinner, a hole's "
                             "wider. 0.1 to 0.3 mm suits most printers."));
    connect(clearance, &LengthField::valueChanged, this, [this](double mm) {
        m_feature.thread.clearance = mm;
        preview();
    });
    auto* left = sizeGroup->addCheck(tr("Left-hand"), p.leftHand);
    connect(left, &QCheckBox::toggled, this, [this](bool on) {
        m_feature.thread.leftHand = on;
        preview();
    });

    auto* extent = panel.addGroup(tr("Length"));
    auto* how = extent->addChoice(tr("Thread"), {tr("Whole face"), tr("Blind")}, p.fullLength ? 0 : 1);
    connect(how, &QComboBox::currentIndexChanged, this, [this](int i) {
        m_feature.thread.fullLength = i == 0;
        {
            QScopedValueRollback guard(m_busy, true);
            buildPanel();
        }
        preview();
    });
    if (!p.fullLength) {
        auto* length = extent->addLength(tr("Length"), p.length, units);
        length->setRange(0.01, 1e6);
        connect(length, &LengthField::valueChanged, this, [this](double mm) {
            m_feature.thread.length = mm;
            preview();
        });
    }
    auto* offset = extent->addLength(tr("Offset"), p.offset, units);
    offset->setRange(0, 1e6);
    offset->setToolTip(tr("How far from the end of the face the thread starts."));
    connect(offset, &LengthField::valueChanged, this, [this](double mm) {
        m_feature.thread.offset = mm;
        preview();
    });
}

void ThreadCommand::setSize(const QString& size) {
    doc::ThreadParams& p = m_feature.thread;
    p.size = size;
    if (const doc::ThreadSpec* spec = size.isEmpty() ? nullptr : doc::findThreadSpec(p.family, size)) {
        p.major = spec->major;
        p.pitch = spec->pitch;
    }
}

void ThreadCommand::suggestSize() {
    doc::ThreadParams& p = m_feature.thread;
    if (m_sizeChosen || !p.face) {
        return;
    }
    if (const auto seat = seatOf(*m_before, *p.face)) {
        if (const doc::ThreadSpec* spec = doc::nearestThreadSpec(p.family, 2 * seat->radius, seat->internal)) {
            setSize(QString::fromLatin1(spec->name));
        }
    }
}

void ThreadCommand::pick(const kernel::FaceRef& face, const QString& size) {
    m_feature.thread.face = face;
    if (!size.isEmpty()) {
        if (const auto family = doc::familyOf(size)) {
            m_feature.thread.family = *family;
            m_sizeChosen = true;
            setSize(QString::fromLatin1(doc::findThreadSpec(*family, size)->name));
        }
    }
    suggestSize();
    {
        QScopedValueRollback guard(m_busy, true);
        buildPanel();
    }
    preview();
}

void ThreadCommand::selectionChanged() {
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

void ThreadCommand::apply(doc::PartModel& m) const {
    if (m_editing) {
        *m.feature(m_feature.id) = m_feature;
    } else {
        auto f = m_feature;
        f.name = title() + QString::number(++m.threadCount);
        m.features.insert(m.features.begin() + m_index, f);
        if (m.rollback >= 0) {
            ++m.rollback;
        }
    }
}

void ThreadCommand::preview() {
    auto* view = m_host.activeView();
    if (m_busy || m_done || !view) {
        return;
    }
    QScopedValueRollback guard(m_busy, true);
    view->viewer()->clearTemporary();
    if (m_box) {
        m_box->setEntries(m_feature.thread.face ? QStringList{tr("Face")} : QStringList{});
    }
    const QString hint = tr("Pick the side of a shaft or the wall of a hole. The thread runs from the end nearest "
                            "where it starts; tick \"Start from the other end\" to turn it round.");
    if (!m_feature.thread.face) {
        m_host.panel().setMessage(hint);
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

bool ThreadCommand::accept() {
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

void ThreadCommand::cancel() {
    m_done = true;
    if (auto* view = m_host.activeView()) {
        view->viewer()->clearTemporary();
        view->viewer()->clearSelection();
        view->setBodiesOverride(std::nullopt);
    }
}

// A shaft threaded M8 from its end, and a block with a tapped M6 hole threaded inside.
void MainWindow::runThreadDemo() {
    auto* d = activeDocument();
    if (!d) {
        return;
    }
    QUuid shaft, block;
    d->transact(tr("Shaft and block"), [&](doc::PartModel& m) {
        auto& rod = m.features.emplace_back();
        rod.type = doc::FeatureType::Primitive;
        rod.name = tr("Cylinder%1").arg(++m.primitiveCounts[1]);
        rod.primitive.kind = doc::PrimitiveKind::Cylinder;
        rod.primitive.diameter = 8;
        rod.primitive.height = 25;
        shaft = rod.id;
        auto& box = m.features.emplace_back();
        box.type = doc::FeatureType::Primitive;
        box.name = tr("Box%1").arg(++m.primitiveCounts[0]);
        box.primitive.x = 30;
        box.primitive.width = 16;
        box.primitive.depth = 16;
        box.primitive.height = 10;
        block = box.id;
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
    const auto side = faceOf(shaft, "/Side");
    if (!side) {
        spdlog::error("demo part-thread: no shaft side");
        return;
    }
    const auto make = [&](const kernel::FaceRef& face, const QString& size) {
        auto command = std::make_unique<ThreadCommand>(*this);
        auto* cmd = command.get();
        startCommand(std::move(command));
        if (m_command.get() != cmd) {
            return false;
        }
        cmd->pick(face, size);
        finishCommand(true);
        return !m_command && d->model().features.back().type == doc::FeatureType::Thread &&
               d->model().features.back().state == doc::FeatureState::Ok;
    };
    if (!make(*side, {})) {
        spdlog::error("demo part-thread: shaft thread refused: {}", d->model().features.back().message.toStdString());
        return;
    }
    // A plain M6 tap-drill hole through the block (a cylinder cut), threaded inside.
    QUuid drill;
    d->transact(tr("Drill"), [&](doc::PartModel& m) {
        auto& hole = m.features.emplace_back();
        hole.type = doc::FeatureType::Primitive;
        hole.name = tr("Cylinder%1").arg(++m.primitiveCounts[1]);
        hole.primitive.kind = doc::PrimitiveKind::Cylinder;
        hole.primitive.x = 30;
        hole.primitive.diameter = 5;
        hole.primitive.height = 10;
        hole.primitive.cut = true;
        drill = hole.id;
        return true;
    });
    const auto bore = faceOf(drill, "/Side");
    if (!bore || !make(*bore, QStringLiteral("M6x1"))) {
        spdlog::error("demo part-thread: hole thread refused");
        return;
    }
    spdlog::info("demo part-thread: {} threads, {} bodies", d->model().threadCount, d->model().bodies.size());
}

} // namespace bl::ui
