#include "ui/EdgeFeatureCommand.h"

#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "kernel/Features.h"
#include "ui/DocumentView.h"
#include "ui/PropertyPanel.h"

#include <AIS_Shape.hxx>
#include <BRep_Builder.hxx>
#include <Prs3d_Drawer.hxx>
#include <Prs3d_LineAspect.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QSignalBlocker>

#include <algorithm>

namespace bl::ui {
namespace {

Quantity_Color rgb(int r, int g, int b) { return Quantity_Color(r / 255.0, g / 255.0, b / 255.0, Quantity_TOC_sRGB); }

const doc::BuiltBody* bodyIn(const doc::BuildState& state, const QUuid& id) {
    for (const doc::BuiltBody& b : state.bodies) {
        if (b.id == id) {
            return &b;
        }
    }
    return nullptr;
}

} // namespace

EdgeFeatureCommand::EdgeFeatureCommand(CommandHost& host, doc::FeatureType type, const QUuid& editing,
                                       const QUuid& selected)
    : InteractiveCommand(host), m_type(type), m_editing(editing) {
    const doc::Document* d = host.activeDocument();
    if (!d) {
        return;
    }
    const doc::PartModel& m = d->model();
    m_index = m.rollback >= 0 ? m.rollback : static_cast<int>(m.features.size());
    if (const doc::Feature* f = editing.isNull() ? nullptr : m.feature(editing)) {
        m_fillet = f->fillet;
        m_chamfer = f->chamfer;
        m_index = m.featureIndex(editing);
        m_faceMode = m_fillet.faceFillet();
    }
    static const auto empty = std::make_shared<const doc::BuildState>();
    m_before = m_index > 0 && m.features[static_cast<size_t>(m_index - 1)].after
                   ? m.features[static_cast<size_t>(m_index - 1)].after
                   : empty;
    m_features = isFillet() ? m_fillet.features : m_chamfer.features;
    if (editing.isNull() && !selected.isNull()) {
        const std::vector<QUuid> eligible = eligibleFeatures();
        if (std::find(eligible.begin(), eligible.end(), selected) != eligible.end()) {
            m_features.push_back(selected);
        }
    }
}

std::vector<QUuid> EdgeFeatureCommand::eligibleFeatures() const {
    std::vector<QUuid> out;
    const doc::Document* d = m_host.activeDocument();
    if (!d) {
        return out;
    }
    const doc::PartModel& m = d->model();
    for (int i = 0; i < m_index && i < static_cast<int>(m.features.size()); ++i) {
        const doc::Feature& f = m.features[static_cast<size_t>(i)];
        if (f.state != doc::FeatureState::Ok && f.state != doc::FeatureState::Warning) {
            continue;
        }
        const std::string prefix = doc::namingKey(f.id) + "/";
        const bool hasFaces = std::any_of(m_before->bodies.begin(), m_before->bodies.end(), [&](const doc::BuiltBody& b) {
            return std::any_of(b.shape.faces.begin(), b.shape.faces.end(), [&](const auto& named) {
                return named.second.compare(0, prefix.size(), prefix) == 0;
            });
        });
        if (hasFaces) {
            out.push_back(f.id);
        }
    }
    return out;
}

void EdgeFeatureCommand::start() {
    buildPanel();
    DocumentView* view = m_host.activeView();
    if (!view) {
        return;
    }
    render::OcctViewer* viewer = view->viewer();
    // Edges and faces picked before the command started are used; anything else is dropped.
    std::vector<render::OcctViewer::Pick> keep;
    for (const auto& pick : viewer->selection()) {
        if (!pick.shape.IsNull() && (pick.shape.ShapeType() == TopAbs_EDGE || pick.shape.ShapeType() == TopAbs_FACE)) {
            keep.push_back(pick);
        }
    }
    m_selecting = true;
    viewer->clearSelection();
    viewer->setSelectionFilter(true, !faceMode(), false);
    viewer->setAdditivePicking(true);
    int lost = 0;
    if (!m_editing.isNull()) {
        // Show the model as the feature found it and pick its edges again.
        std::vector<doc::Body> bodies;
        const doc::PartModel& m = m_host.activeDocument()->model();
        for (const doc::BuiltBody& b : m_before->bodies) {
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
        if (faceMode()) {
            m_selecting = false;
            showSets();
            preview();
            return;
        }
        std::vector<const kernel::NamedShape*> shapes;
        for (const doc::BuiltBody& b : m_before->bodies) {
            shapes.push_back(&b.shape);
        }
        for (const kernel::EdgeRef& ref : isFillet() ? m_fillet.edges : m_chamfer.edges) {
            const kernel::ResolvedEdge r = kernel::resolveEdge(shapes, ref);
            if (r.status == kernel::RefStatus::Missing ||
                !viewer->select(view->objectOf(m_before->bodies[static_cast<size_t>(r.shape)].id), r.edge)) {
                ++lost;
            }
        }
        for (const kernel::FaceRef& ref : isFillet() ? m_fillet.faces : m_chamfer.faces) {
            const kernel::Resolved r = kernel::resolve(shapes, ref);
            bool shown = false;
            for (size_t i = 0; r.status != kernel::RefStatus::Missing && i < shapes.size() && !shown; ++i) {
                if (std::any_of(shapes[i]->faces.begin(), shapes[i]->faces.end(),
                                [&](const auto& named) { return named.first.IsSame(r.face); })) {
                    shown = viewer->select(view->objectOf(m_before->bodies[i].id), r.face);
                }
            }
            lost += shown ? 0 : 1;
        }
    } else {
        for (const auto& pick : keep) {
            viewer->select(pick.object, pick.shape);
        }
    }
    m_selecting = false;
    selectionChanged();
    if (lost > 0) {
        m_host.showStatus(tr("%n edge(s) or face(s) of this feature are gone; pick them again.", nullptr, lost), 8000);
    }
}

void EdgeFeatureCommand::unitsChanged() {
    if (!m_building) {
        buildPanel();
        selectionChanged();
    }
}

void EdgeFeatureCommand::buildPanel() {
    m_building = true;
    PropertyPanel& panel = m_host.panel();
    panel.clearContent();
    const Units u = m_host.units();
    panel.setMessage(isFillet() ? tr("Click the edges to round, or a face to round all its edges; click again to "
                                     "remove one. Edges that run on smoothly from a picked edge are rounded too.")
                                : tr("Click the edges to bevel, or a face to bevel all its edges; click again to "
                                     "remove one. Edges that run on smoothly from a picked edge are bevelled too."));
    PanelGroup* items = panel.addGroup(isFillet() ? tr("Items to Fillet") : tr("Items to Chamfer"));
    m_sets[0] = m_sets[1] = nullptr;
    if (isFillet()) {
        auto* round = items->addChoice(tr("Round"), {tr("Edges and faces"), tr("Where faces meet")}, m_faceMode ? 1 : 0);
        round->setToolTip(tr("Where faces meet: round every edge between the faces of the first box and those "
                             "of the second."));
        connect(round, &QComboBox::currentIndexChanged, this, [this](int i) { setFaceFillet(i == 1); });
    }
    if (faceMode()) {
        panel.setMessage(tr("Click the faces on one side, then click in the second box and pick the faces on the "
                            "other: the edges where they meet are rounded."));
        for (int k = 0; k < 2; ++k) {
            m_sets[k] = items->addSelectionBox(k == 0 ? tr("First faces") : tr("Second faces"), 3);
            m_sets[k]->setActive(m_activeSet == k);
            connect(m_sets[k], &SelectionBox::activated, this, [this, k] {
                m_activeSet = k;
                for (int j = 0; j < 2; ++j) {
                    m_sets[j]->setActive(j == k);
                }
            });
            connect(m_sets[k], &SelectionBox::clearRequested, this, [this, k] {
                (k == 0 ? m_fillet.faceSet1 : m_fillet.faceSet2).clear();
                showSets();
                preview();
            });
            connect(m_sets[k], &SelectionBox::removeRequested, this, [this, k](int row) {
                auto& set = k == 0 ? m_fillet.faceSet1 : m_fillet.faceSet2;
                set.erase(set.begin() + row);
                showSets();
                preview();
            });
        }
        showSets();
    }
    m_box = items->addSelectionBox(tr("Edges and faces"), 4);
    m_box->setVisible(!faceMode());
    m_box->setActive(!faceMode());
    connect(m_box, &SelectionBox::clearRequested, this, [this] {
        if (DocumentView* view = m_host.activeView()) {
            view->viewer()->clearSelection();
        }
    });
    connect(m_box, &SelectionBox::removeRequested, this, [this](int row) {
        if (DocumentView* view = m_host.activeView()) {
            view->viewer()->deselect(row);
        }
    });

    m_featureChecks.clear();
    m_whole = nullptr;
    const std::vector<QUuid> eligible = faceMode() ? std::vector<QUuid>{} : eligibleFeatures();
    if (!eligible.empty()) {
        // Whole features: collapsed unless one is ticked, so the list stays out of the way.
        PanelGroup* whole = m_whole = panel.addGroup(tr("Whole Features"));
        const doc::PartModel& m = m_host.activeDocument()->model();
        for (const QUuid& id : eligible) {
            QCheckBox* check = whole->addCheck(m.feature(id)->name,
                                               std::find(m_features.begin(), m_features.end(), id) != m_features.end());
            check->setToolTip(isFillet() ? tr("Round every corner edge of the faces this feature made")
                                         : tr("Bevel every corner edge of the faces this feature made"));
            connect(check, &QCheckBox::toggled, this, [this] {
                m_features.clear();
                for (const auto& [id, box] : m_featureChecks) {
                    if (box->isChecked()) {
                        m_features.push_back(id);
                    }
                }
                preview();
            });
            m_featureChecks.emplace_back(id, check);
        }
        whole->setExpanded(!m_features.empty());
    }

    PanelGroup* params = panel.addGroup(isFillet() ? tr("Fillet Parameters") : tr("Chamfer Parameters"));
    m_chamferType = nullptr;
    m_size2 = nullptr;
    m_flip = nullptr;
    m_angle = nullptr;
    m_endRadius = nullptr;
    m_radiusKind = nullptr;
    m_setback = nullptr;
    if (isFillet()) {
        auto* kind = params->addChoice(tr("Radius"), {tr("Constant"), tr("Variable")}, m_fillet.variable ? 1 : 0);
        kind->setToolTip(tr("Variable: the radius goes from the start radius at one end of each chain of edges to the "
                            "end radius at the other: slowly near the ends, faster in between."));
        m_radiusKind = kind;
        connect(kind, &QComboBox::currentIndexChanged, this, [this](int i) {
            m_fillet.variable = i == 1;
            m_endRadius->setEnabled(m_fillet.variable);
            preview();
        });
        m_size = params->addLength(tr("Radius"), m_fillet.radius, u);
        m_endRadius = params->addLength(tr("End radius"), m_fillet.endRadius, u);
        m_endRadius->setRange(1e-4, 1e5);
        m_endRadius->setEnabled(m_fillet.variable);
        m_endRadius->setToolTip(tr("The radius at the far end of each chain of edges"));
        connect(m_endRadius, &LengthField::valueChanged, this, [this](double mm) { setEndRadius(mm); });
        QCheckBox* setback = params->addCheck(tr("Setback corners"), m_fillet.setback);
        setback->setToolTip(tr("Where three or more rounded edges meet, cut the corner back and close it with one "
                               "smooth patch instead of a ball-shaped corner"));
        m_setback = params->addLength(tr("Setback"), m_fillet.setbackDistance, u);
        m_setback->setRange(1e-4, 1e5);
        m_setback->setEnabled(m_fillet.setback);
        m_setback->setToolTip(tr("How far from each corner's vertex the patch starts; more than the radius"));
        connect(setback, &QCheckBox::toggled, this, [this](bool on) {
            m_fillet.setback = on;
            m_setback->setEnabled(on);
            preview();
        });
        connect(m_setback, &LengthField::valueChanged, this, [this](double mm) {
            if (mm > 0.0) {
                m_fillet.setbackDistance = mm;
                preview();
            }
        });
    } else {
        m_chamferType = params->addChoice(tr("Chamfer type"),
                                          {tr("Equal distance"), tr("Distance distance"), tr("Angle distance")},
                                          static_cast<int>(m_chamfer.type));
        m_size = params->addLength(tr("Distance 1"), m_chamfer.distance, u);
        m_size2 = params->addLength(tr("Distance 2"), m_chamfer.distance2, u);
        m_size2->setRange(1e-4, 1e5);
        m_angle = new QDoubleSpinBox;
        m_angle->setRange(0.01, 89.99);
        m_angle->setDecimals(std::clamp(u.angleDecimals, 0, 4));
        m_angle->setSuffix(QStringLiteral("°"));
        m_angle->setValue(m_chamfer.angle);
        m_angle->setToolTip(tr("The angle between the bevel and the face the distance is measured on"));
        params->addRow(tr("Angle"), m_angle);
        m_flip = params->addCheck(tr("Flip direction"), m_chamfer.flip);
        showChamferType();
        connect(m_chamferType, &QComboBox::currentIndexChanged, this, [this](int index) {
            m_chamfer.type = static_cast<doc::ChamferType>(index);
            showChamferType();
            preview();
        });
        connect(m_angle, &QDoubleSpinBox::valueChanged, this, [this](double degrees) {
            m_chamfer.angle = degrees;
            preview();
        });
        connect(m_size2, &LengthField::valueChanged, this, [this](double mm) {
            m_chamfer.distance2 = mm;
            preview();
        });
        connect(m_flip, &QCheckBox::toggled, this, [this](bool on) {
            m_chamfer.flip = on;
            preview();
        });
    }
    m_size->setRange(1e-4, 1e5);
    connect(m_size, &LengthField::valueChanged, this, [this](double mm) { setSize(mm); });
    m_building = false;
}

void EdgeFeatureCommand::setEndRadius(double mm) {
    if (mm <= 0.0) {
        return;
    }
    m_fillet.endRadius = mm;
    m_fillet.variable = true;
    if (m_radiusKind) {
        const QSignalBlocker block(m_radiusKind);
        m_radiusKind->setCurrentIndex(1);
    }
    if (m_endRadius) {
        const QSignalBlocker block(m_endRadius);
        m_endRadius->setEnabled(true);
        m_endRadius->setValue(mm);
    }
    preview();
}

void EdgeFeatureCommand::setFaceFillet(bool on) {
    if (!isFillet() || m_faceMode == on) {
        return;
    }
    m_faceMode = on;
    m_activeSet = 0;
    if (DocumentView* view = m_host.activeView()) {
        m_selecting = true;
        view->viewer()->clearSelection();
        view->viewer()->setSelectionFilter(true, !on, false);
        m_selecting = false;
    }
    m_edges.clear();
    m_faces.clear();
    buildPanel();
    preview();
}

void EdgeFeatureCommand::pickIntoSet(int set, const QUuid& body, const TopoDS_Face& face) {
    const doc::BuiltBody* b = bodyIn(*m_before, body);
    if (!b || !faceMode()) {
        return;
    }
    auto& faces = set == 0 ? m_fillet.faceSet1 : m_fillet.faceSet2;
    const kernel::FaceRef ref = kernel::referenceTo(b->shape, face);
    if (!std::erase(faces, ref)) {
        faces.push_back(ref);
    }
    showSets();
    preview();
}

void EdgeFeatureCommand::showSets() {
    for (int k = 0; k < 2; ++k) {
        if (m_sets[k]) {
            QStringList entries;
            for (size_t i = 0; i < (k == 0 ? m_fillet.faceSet1 : m_fillet.faceSet2).size(); ++i) {
                entries << tr("Face<%1>").arg(i + 1);
            }
            m_sets[k]->setEntries(entries);
        }
    }
}

void EdgeFeatureCommand::setSize(double mm) {
    if (mm <= 0.0) {
        return;
    }
    (isFillet() ? m_fillet.radius : m_chamfer.distance) = mm;
    if (m_size && m_size->value() != mm) {
        const QSignalBlocker block(m_size);
        m_size->setValue(mm);
    }
    preview();
}

void EdgeFeatureCommand::showChamferType() {
    if (!m_chamferType) {
        return;
    }
    const doc::ChamferType type = m_chamfer.type;
    m_size2->setEnabled(type == doc::ChamferType::TwoDistances);
    m_angle->setEnabled(type == doc::ChamferType::AngleDistance);
    m_flip->setEnabled(type != doc::ChamferType::Distance);
}

void EdgeFeatureCommand::setAngleDistance(double distance, double degrees) {
    m_chamfer.type = doc::ChamferType::AngleDistance;
    m_chamfer.angle = degrees;
    if (m_chamferType) {
        const QSignalBlocker block(m_chamferType);
        m_chamferType->setCurrentIndex(static_cast<int>(doc::ChamferType::AngleDistance));
        showChamferType();
    }
    if (m_angle) {
        const QSignalBlocker block(m_angle);
        m_angle->setValue(degrees);
    }
    setSize(distance);
}

void EdgeFeatureCommand::setTwoDistances(double first, double second) {
    m_chamfer.type = doc::ChamferType::TwoDistances;
    m_chamfer.distance2 = second;
    if (m_chamferType) {
        const QSignalBlocker block(m_chamferType);
        m_chamferType->setCurrentIndex(1);
        showChamferType();
    }
    if (m_size2) {
        const QSignalBlocker block(m_size2);
        m_size2->setValue(second);
    }
    setSize(first);
}

bool EdgeFeatureCommand::pickEdge(const QUuid& body, const TopoDS_Edge& edge) {
    DocumentView* view = m_host.activeView();
    return view && view->viewer()->select(view->objectOf(body), edge);
}

bool EdgeFeatureCommand::pickFace(const QUuid& body, const TopoDS_Face& face) {
    DocumentView* view = m_host.activeView();
    return view && view->viewer()->select(view->objectOf(body), face);
}

void EdgeFeatureCommand::setFeatures(const std::vector<QUuid>& features) {
    m_features = features;
    for (const auto& [id, box] : m_featureChecks) {
        const QSignalBlocker block(box);
        box->setChecked(std::find(features.begin(), features.end(), id) != features.end());
    }
    if (m_whole && !features.empty()) {
        m_whole->setExpanded(true);
    }
    preview();
}

void EdgeFeatureCommand::selectionChanged() {
    if (m_selecting) {
        return;
    }
    DocumentView* view = m_host.activeView();
    if (!view || !m_box) {
        return;
    }
    if (faceMode()) {
        // A click adds a face to the active box, or takes it out again.
        std::vector<std::pair<QUuid, TopoDS_Face>> picked;
        for (const auto& pick : view->viewer()->selection()) {
            if (!pick.shape.IsNull() && pick.shape.ShapeType() == TopAbs_FACE) {
                picked.emplace_back(view->bodyOf(pick.object), TopoDS::Face(pick.shape));
            }
        }
        m_selecting = true;
        view->viewer()->clearSelection();
        m_selecting = false;
        for (const auto& [body, face] : picked) {
            pickIntoSet(m_activeSet, body, face);
        }
        return;
    }
    m_edges.clear();
    m_faces.clear();
    QStringList entries;
    for (const auto& pick : view->viewer()->selection()) {
        if (pick.shape.IsNull()) {
            continue;
        }
        const doc::BuiltBody* body = bodyIn(*m_before, view->bodyOf(pick.object));
        if (!body) {
            continue;
        }
        if (pick.shape.ShapeType() == TopAbs_EDGE) {
            m_edges.push_back(kernel::edgeReferenceTo(body->shape, TopoDS::Edge(pick.shape)));
            entries << tr("Edge<%1>").arg(m_edges.size());
        } else if (pick.shape.ShapeType() == TopAbs_FACE) {
            m_faces.push_back(kernel::referenceTo(body->shape, TopoDS::Face(pick.shape)));
            entries << tr("Face<%1>").arg(m_faces.size());
        }
    }
    m_box->setEntries(entries);
    preview();
}

doc::PartModel EdgeFeatureCommand::applied(QUuid* featureId) const {
    const doc::Document* d = m_host.activeDocument();
    doc::PartModel next = d->model();
    *featureId = {};
    doc::FilletParams fillet = m_fillet;
    doc::ChamferParams chamfer = m_chamfer;
    (isFillet() ? fillet.edges : chamfer.edges) = m_edges;
    (isFillet() ? fillet.faces : chamfer.faces) = m_faces;
    (isFillet() ? fillet.features : chamfer.features) = m_features;
    if (faceMode()) {
        fillet.edges.clear();
        fillet.faces.clear();
        fillet.features.clear();
    } else {
        fillet.faceSet1.clear();
        fillet.faceSet2.clear();
    }
    if (!m_editing.isNull()) {
        if (doc::Feature* f = next.feature(m_editing)) {
            f->fillet = fillet;
            f->chamfer = chamfer;
            *featureId = f->id;
        }
    } else {
        doc::Feature f;
        f.type = m_type;
        f.name = isFillet() ? tr("Fillet%1").arg(++next.filletCount) : tr("Chamfer%1").arg(++next.chamferCount);
        f.fillet = fillet;
        f.chamfer = chamfer;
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

void EdgeFeatureCommand::preview() {
    DocumentView* view = m_host.activeView();
    const doc::Document* d = m_host.activeDocument();
    if (!view || !d || m_building) {
        return;
    }
    view->viewer()->clearTemporary();
    if (nothingPicked()) {
        return;
    }
    QUuid id;
    const doc::PartModel next = applied(&id);
    const doc::Feature* f = next.feature(id);
    if (!f) {
        return;
    }
    showPreviewMessage(f->message);
    if (f->state == doc::FeatureState::Error) {
        return;
    }
    // The faces the feature made, on top of the model in yellow.
    const std::string prefix = doc::namingKey(id) + "/";
    BRep_Builder builder;
    TopoDS_Compound faces;
    builder.MakeCompound(faces);
    for (const doc::BuiltBody& b : f->after->bodies) {
        builder.Add(faces, kernel::facesNamed(b.shape, prefix));
    }
    Handle(AIS_Shape) shape = new AIS_Shape(faces);
    shape->SetColor(rgb(245, 200, 60));
    shape->SetDisplayMode(AIS_Shaded);
    shape->Attributes()->SetFaceBoundaryDraw(true);
    shape->Attributes()->SetFaceBoundaryAspect(new Prs3d_LineAspect(rgb(150, 110, 20), Aspect_TOL_SOLID, 1.0));
    view->viewer()->showTemporary(shape);
}

void EdgeFeatureCommand::finish() {
    if (DocumentView* view = m_host.activeView()) {
        view->viewer()->clearTemporary();
        view->viewer()->setAdditivePicking(false);
        m_selecting = true; // the selection belongs to the shown bodies, which may go away
        view->viewer()->clearSelection();
        view->setBodiesOverride(std::nullopt);
    }
}

bool EdgeFeatureCommand::accept() {
    doc::Document* d = m_host.activeDocument();
    if (!d) {
        return true;
    }
    if (nothingPicked()) {
        m_host.showStatus(faceMode()   ? tr("Pick the faces on both sides.")
                          : isFillet() ? tr("Pick the edges, faces or features to round.")
                                       : tr("Pick the edges, faces or features to bevel."),
                          6000);
        return false;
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

void EdgeFeatureCommand::cancel() { finish(); }

} // namespace bl::ui
