#include "ui/FaceEditCommand.h"

#include "bench/BenchModels.h"
#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/PropertyPanel.h"

#include <AIS_Shape.hxx>
#include <Prs3d_Drawer.hxx>
#include <TopoDS.hxx>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QMouseEvent>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>

namespace bl::ui {
using Kind = doc::FaceEditKind;

QString FaceEditCommand::label(Kind kind) {
    switch (kind) {
    case Kind::Push: return tr("Push / Pull");
    case Kind::Offset: return tr("Offset Faces");
    case Kind::Move: return tr("Move Faces");
    case Kind::Replace: return tr("Replace Face");
    case Kind::Delete: return tr("Delete Faces");
    }
    return {};
}

QString FaceEditCommand::icon(Kind kind) {
    return QString::fromLatin1(doc::faceEditKeys.at(static_cast<size_t>(kind)));
}

FaceEditCommand::FaceEditCommand(CommandHost& host, Kind kind, const QUuid& editing)
    : InteractiveCommand(host), m_editing(!editing.isNull()) {
    const auto& model = host.activeDocument()->model();
    m_index = model.rollback < 0 ? int(model.features.size()) : model.rollback;
    if (m_editing) {
        m_feature = *model.feature(editing);
        m_index = model.featureIndex(editing);
    } else {
        m_feature.type = doc::FeatureType::FaceEdit;
        m_feature.faceEdit.kind = kind;
        if (kind == Kind::Replace) {
            m_feature.faceEdit.plane.face.emplace();
        }
    }
    if (m_index > 0) {
        m_before = model.features[static_cast<size_t>(m_index - 1)].after;
    }
    if (!m_before) {
        m_before = std::make_shared<doc::BuildState>();
    }
}

void FaceEditCommand::start() {
    auto* view = m_host.activeView();
    auto* viewer = view->viewer();
    {
        QScopedValueRollback guard(m_busy, true);
        if (m_editing) {
            viewer->clearSelection();
            std::vector<doc::Body> bodies;
            for (const auto& body : m_before->bodies) {
                auto& shown = bodies.emplace_back();
                shown.id = body.id;
                shown.named = body.shape;
                shown.shape = body.shape.shape;
            }
            view->setBodiesOverride(std::move(bodies));
        }
        viewer->setSelectionFilter(true, false, false);
        if (m_feature.faceEdit.kind == Kind::Push) {
            viewer->setInput(this);
        }
    }
    panel();
    if (viewer->selection().empty()) {
        preview();
    } else {
        selectionChanged();
    }
}

void FaceEditCommand::setParams(const doc::FaceEditParams& p) {
    m_feature.faceEdit = p;
    panel();
    preview();
}

void FaceEditCommand::unitsChanged() {
    for (auto* field : m_host.panel().findChildren<LengthField*>()) {
        field->setUnits(m_host.units());
    }
}

void FaceEditCommand::panel() {
    QScopedValueRollback guard(m_busy, true);
    auto& properties = m_host.panel();
    properties.clearContent();
    auto* group = properties.addGroup(title());
    auto& p = m_feature.faceEdit;
    auto& model = m_host.activeDocument()->model();
    m_faces = group->addSelectionBox(tr("Faces to edit"), p.kind == Kind::Push ? 1 : 3);
    m_faces->setActive(true);
    connect(m_faces, &SelectionBox::clearRequested, this, [this, &p] {
        p.faces.clear();
        preview();
    });
    connect(m_faces, &SelectionBox::removeRequested, this, [this, &p](int i) {
        p.faces.erase(p.faces.begin() + i);
        preview();
    });
    const auto length = [&](const QString& label, double& value) {
        auto* field = group->addLength(label, value, m_host.units());
        connect(field, &LengthField::valueChanged, this, [this, &value](double mm) {
            value = mm;
            preview();
        });
        return field;
    };
    m_target = nullptr;
    m_distance = nullptr;
    if (p.kind == Kind::Push || p.kind == Kind::Offset) {
        m_distance = length(tr("Distance"), p.distance);
        group->addText(p.kind == Kind::Push ? tr("Drag a flat face or enter a signed distance.")
                                           : tr("Positive values grow the material along the face normal."));
        if (p.kind == Kind::Push) {
            auto* tangent = group->addCheck(tr("Take rounds along"), p.tangent);
            tangent->setToolTip(tr("Rounds that run smoothly into the face move with it and keep their radius"));
            connect(tangent, &QCheckBox::toggled, this, [this, &p](bool on) {
                p.tangent = on;
                preview();
            });
        }
    } else if (p.kind == Kind::Move) {
        length(tr("Move X"), p.dx);
        length(tr("Move Y"), p.dy);
        length(tr("Move Z"), p.dz);
        QStringList names{tr("X"), tr("Y"), tr("Z")};
        std::vector<doc::AxisRef> axes;
        for (int i = 0; i < 3; ++i) {
            axes.push_back(doc::standardAxis(i));
        }
        for (int i = 0; i < m_index; ++i) {
            const auto& f = model.features[static_cast<size_t>(i)];
            if (f.type == doc::FeatureType::Axis) {
                names << model.featureName(f);
                axes.emplace_back().feature = f.id;
            }
        }
        if (p.axis.edge || p.axis.face) {
            names << tr("Picked axis");
            axes.push_back(p.axis);
        }
        const auto it = std::find(axes.begin(), axes.end(), p.axis);
        auto* axis = group->addChoice(tr("Turn about"), names, int(it - axes.begin()));
        connect(axis, &QComboBox::currentIndexChanged, this, [this, &p, axes](int i) {
            p.axis = axes.at(static_cast<size_t>(i));
            preview();
        });
        auto* angle = new QDoubleSpinBox;
        angle->setRange(-360, 360);
        angle->setValue(p.angle);
        angle->setSuffix(tr("°"));
        group->addRow(tr("Angle"), angle);
        connect(angle, &QDoubleSpinBox::valueChanged, this, [this, &p](double degrees) {
            p.angle = degrees;
            preview();
        });
    } else if (p.kind == Kind::Delete) {
        auto* heal = group->addCheck(tr("Heal the gap"), p.heal);
        connect(heal, &QCheckBox::toggled, this, [this, &p](bool on) {
            p.heal = on;
            preview();
        });
        group->addText(tr("To remove a detail, pick all its faces. Turn off healing to leave an open sheet."));
    } else {
        QStringList labels{tr("Pick a face"), tr("Front"), tr("Top"), tr("Right")};
        std::vector<doc::PlaneRef> planes(4);
        planes[2].standard = 1;
        planes[3].standard = 2;
        for (int i = 0; i < m_index; ++i) {
            const auto& f = model.features[static_cast<size_t>(i)];
            if (f.type == doc::FeatureType::Plane) {
                labels << model.featureName(f);
                planes.emplace_back().feature = f.id;
            }
        }
        std::vector<QUuid> sheets;
        for (const auto& body : m_before->bodies) {
            if (body.isSurface()) {
                const auto* shown = model.body(body.id);
                labels << (shown ? shown->name : tr("Sheet %1").arg(sheets.size() + 1));
                sheets.push_back(body.id);
            }
        }
        int index = 0;
        if (!p.surface.isNull()) {
            index = int(planes.size()) + int(std::find(sheets.begin(), sheets.end(), p.surface) - sheets.begin());
        } else if (!p.plane.face) {
            index = int(std::find(planes.begin() + 1, planes.end(), p.plane) - planes.begin());
        }
        auto* combo = group->addChoice(tr("Replace with"), labels, index);
        m_target = group->addSelectionBox(tr("Replacement face"), 1);
        m_target->setVisible(index == 0);
        const auto target = [this](bool on) {
            m_faces->setActive(!on);
            m_target->setActive(on);
        };
        connect(m_faces, &SelectionBox::activated, this, [target] { target(false); });
        connect(m_target, &SelectionBox::activated, this, [target] { target(true); });
        connect(combo, &QComboBox::currentIndexChanged, this, [this, &p, planes, sheets, target](int i) {
            p.surface = {};
            p.plane = {};
            if (i == 0) {
                p.plane.face.emplace();
            } else if (i < int(planes.size())) {
                p.plane = planes.at(i);
            } else {
                p.surface = sheets.at(i - planes.size());
            }
            m_target->setVisible(i == 0);
            target(i == 0);
            preview();
        });
        const auto clear = [this, &p, target] {
            p.plane.face.emplace();
            target(true);
            preview();
        };
        connect(m_target, &SelectionBox::clearRequested, this, clear);
        connect(m_target, &SelectionBox::removeRequested, this, clear);
    }
}

void FaceEditCommand::pick(const render::OcctViewer::Pick& hit) {
    if (hit.shape.IsNull() || hit.shape.ShapeType() != TopAbs_FACE) {
        return;
    }
    auto& p = m_feature.faceEdit;
    for (const auto& b : m_before->bodies) {
        if (b.id != m_host.activeView()->bodyOf(hit.object)) {
            continue;
        }
        auto ref = kernel::referenceTo(b.shape, TopoDS::Face(hit.shape));
        if (m_target && m_target->isActive()) {
            p.plane.face = ref;
        } else if (p.kind == Kind::Push) {
            p.faces = {ref};
        } else if (!std::erase(p.faces, ref)) {
            p.faces.push_back(ref);
        }
        return;
    }
}

void FaceEditCommand::selectionChanged() {
    if (m_busy || m_done || !m_host.activeView()) {
        return;
    }
    auto* viewer = m_host.activeView()->viewer();
    const auto picks = viewer->selection();
    if (!picks.empty()) {
        {
            QScopedValueRollback guard(m_busy, true);
            for (const auto& hit : picks) {
                pick(hit);
            }
            viewer->clearSelection();
        }
        preview();
    }
}

bool FaceEditCommand::mousePress(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) {
        return false;
    }
    auto* viewer = m_host.activeView()->viewer();
    const auto hit = viewer->detectAt(event->position());
    if (!hit || hit->shape.IsNull() || hit->shape.ShapeType() != TopAbs_FACE) {
        return false;
    }
    pick(*hit);
    preview();
    const auto plane = kernel::planeOfFace(hit->shape);
    if (plane) {
        m_start = event->position();
        m_initial = m_feature.faceEdit.distance;
        const gp_Vec normal(plane->Axis().Direction());
        // Project a long enough segment to keep pixel rounding small at any zoom.
        const double scale = 1.0 / viewer->pixelSize();
        const double length = 100 / scale;
        m_perMm = (viewer->toWidget(hit->point.Translated(length * normal)) -
                   viewer->toWidget(hit->point)) / length;
        // Looking straight down the normal, drag up to pull.
        if (m_perMm.manhattanLength() < 0.1 * scale) {
            m_perMm = QPointF(0, -scale);
        }
        m_drag = true;
    }
    return true;
}

void FaceEditCommand::mouseMove(QMouseEvent* event) {
    if (!m_drag) {
        return;
    }
    if (!event->buttons().testFlag(Qt::LeftButton)) {
        m_drag = false;
        return;
    }
    const auto delta = event->position() - m_start;
    const double mm = QPointF::dotProduct(delta, m_perMm) / QPointF::dotProduct(m_perMm, m_perMm);
    {
        QSignalBlocker guard(m_distance);
        m_feature.faceEdit.distance = m_editing ? m_initial + mm : mm;
        m_distance->setValue(m_feature.faceEdit.distance);
    }
    preview();
}

bool FaceEditCommand::mouseRelease(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || !m_drag) {
        return false;
    }
    m_drag = false;
    return true;
}

void FaceEditCommand::apply(doc::PartModel& m) const {
    if (m_editing) {
        m.feature(m_feature.id)->faceEdit = m_feature.faceEdit;
    } else {
        auto f = m_feature;
        const auto i = static_cast<size_t>(f.faceEdit.kind);
        f.name = tr(doc::faceEditNames.at(i)) + QString::number(++m.faceEditCounts.at(i));
        m.features.insert(m.features.begin() + m_index, f);
        if (m.rollback >= 0) {
            ++m.rollback;
        }
    }
}

void FaceEditCommand::preview() {
    auto* view = m_host.activeView();
    if (m_done || m_busy || !view) {
        return;
    }
    QScopedValueRollback guard(m_busy, true);
    view->viewer()->clearTemporary();
    const auto& p = m_feature.faceEdit;
    QStringList labels;
    for (const auto& face : p.faces) {
        labels << tr("Face %1 · %2 mm²").arg(labels.size() + 1).arg(face.signature.area, 0, 'g', 5);
    }
    m_faces->setEntries(labels);
    if (m_target && p.plane.face) {
        const bool empty = p.plane.face->isNull();
        m_target->setEntries(empty ? QStringList{} : QStringList{tr("Target face")});
        if (empty) {
            m_host.panel().setMessage(tr("Pick the replacement face."));
            return;
        }
    }
    if (labels.empty()) {
        m_host.panel().setMessage(tr("Pick the faces to change."));
        return;
    }
    const auto& m = m_host.activeDocument()->model();
    auto next = m;
    apply(next);
    next.rollback = m_index + 1;
    auto* f = next.feature(m_feature.id);
    f->suppressed = false;
    doc::rebuild(next, &m);
    m_host.panel().setMessage(f->message);
    if (f->state != doc::FeatureState::Error && f->after) {
        for (const auto& body : m_before->bodies) {
            const auto* changed = next.body(body.id);
            if (changed && !changed->shape.IsSame(body.shape.shape)) {
                Handle(AIS_Shape) preview = new AIS_Shape(changed->shape);
                preview->SetDisplayMode(AIS_Shaded);
                preview->SetColor(Quantity_Color(0.96, 0.78, 0.24, Quantity_TOC_sRGB));
                preview->SetTransparency(0.35);
                preview->Attributes()->SetFaceBoundaryDraw(true);
                view->viewer()->showTemporary(preview);
            }
        }
    }
}

bool FaceEditCommand::accept() {
    QScopedValueRollback guard(m_busy, true);
    for (auto* field : m_host.panel().findChildren<LengthField*>()) {
        if (field->isVisible() && field->property("invalid").toBool()) {
            m_host.panel().setMessage(tr("Enter a valid length in the highlighted field."));
            field->setFocus();
            return false;
        }
    }
    QString why;
    m_host.activeDocument()->transact(m_editing ? tr("Edit %1").arg(title()) : tr("New %1").arg(title()),
        [&](doc::PartModel& m) {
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

void FaceEditCommand::cancel() {
    m_done = true;
    if (auto* view = m_host.activeView()) {
        if (view->viewer()->input() == this) {
            view->viewer()->setInput(nullptr);
        }
        view->viewer()->clearTemporary();
        view->viewer()->clearSelection();
        view->setBodiesOverride(std::nullopt);
    }
}

void MainWindow::runFaceEditDemo() {
    auto* document = activeDocument();
    if (!document) {
        return;
    }
    const auto model = bench::editedImport();
    document->transact(tr("Import stock"), [&](doc::PartModel& m) {
        m.features.push_back(model.features.front());
        return true;
    });
    for (size_t i = 1; i < model.features.size(); ++i) {
        const auto& p = model.features[i].faceEdit;
        startCommand(std::make_unique<FaceEditCommand>(*this, p.kind));
        auto* cmd = dynamic_cast<FaceEditCommand*>(m_command.get());
        if (!cmd) {
            return;
        }
        cmd->setParams(p);
        finishCommand(true);
        if (m_command) {
            return;
        }
    }
    activeView()->viewer()->fitAll();
    if (document->model().features.size() == 7 && document->model().bodies.size() == 1) {
        spdlog::info("part-face-edits: extended all six faces of imported stock through the panel");
    }
}

} // namespace bl::ui
