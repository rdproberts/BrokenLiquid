#include "bench/BenchModels.h"
#include "doc/PartFile.h"

#include "doc/Rebuild.h"
#include "kernel/Naming.h"
#include "sketch/Geometry.h"
#include "sketch/Operations.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <NCollection_IndexedMap.hxx>
#include <TopExp.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <gp_Vec.hxx>

#include <cmath>
#include <functional>
#include <numbers>
#include <vector>

namespace bl::bench {

doc::PartModel scannedBlock() {
    doc::PartModel m;
    m.bodies.emplace_back().shape = BRepPrimAPI_MakeBox(40, 40, 40).Shape();
    auto cloud = std::make_shared<doc::PointCloud>();
    cloud->name = QStringLiteral("Block");
    for (int i = 0; i < 100000; ++i) {
        const double u = (i % 199 + 1) / 5., v = (i / 199 % 199 + 1) / 5.;
        const double w = (i / 3) % 2 ? 40 : 0;
        gp_Pnt q = i % 3 == 0 ? gp_Pnt(u, v, w) : i % 3 == 1 ? gp_Pnt(w, u, v) : gp_Pnt(v, w, u);
        cloud->points.push_back({gp_Pnt(50 - q.Y(), 3 + q.X(), 2 + q.Z()), {}, {}});
    }
    m.scan = cloud;
    return m;
}

doc::Comparison fitBlock(doc::PartModel& m) {
    const doc::PointPairs pairs{{{50, 3, 2}, {0, 0, 0}}, {{50, 43, 2}, {40, 0, 0}},
                                {{10, 3, 2}, {0, 40, 0}}};
    m.scan = doc::alignCloud(m, pairs, 10).scan;
    return doc::compareCloud(m);
}

QUuid addSketch(doc::PartModel& m, double z, const std::function<void(sketch::Sketch&)>& draw) {
    doc::SketchFeature s;
    s.name = s.planeName = QStringLiteral("Sketch%1").arg(m.sketches.size() + 1);
    s.plane = doc::standardPlane(0);
    s.plane.Translate(gp_Vec(0, 0, z));
    draw(s.sketch);
    doc::Feature entry;
    entry.id = s.id;
    entry.type = doc::FeatureType::Sketch;
    m.features.push_back(entry);
    m.sketches.push_back(std::move(s));
    return entry.id;
}

namespace {

doc::Feature extrudeOf(const QUuid& sketch, const QString& name, double depth) {
    doc::Feature f;
    f.type = doc::FeatureType::Extrude;
    f.name = name;
    f.body = QUuid::createUuid();
    f.extrude.sketch = sketch;
    f.extrude.depth = depth;
    return f;
}

} // namespace

doc::PartModel sheetEnclosure() {
    doc::PartModel m;
    const auto sketch = addSketch(m, 0, [](sketch::Sketch& s) {
        sketch::addRectangle(s, {0, 0}, {100, 80});
    });
    auto& base = m.features.emplace_back();
    base.type = doc::FeatureType::SheetMetal;
    base.sheet.sketch = sketch;
    base.name = QStringLiteral("BaseFlange1");
    for (bool hem : {false, true}) {
        doc::rebuild(m);
        if (!allBuilt(m) || m.bodies.size() != 1) {
            return m;
        }
        auto& feature = m.features.emplace_back();
        feature.type = doc::FeatureType::SheetMetal;
        feature.name = hem ? QStringLiteral("Hem1") : QStringLiteral("EdgeFlange1");
        auto& p = feature.sheet;
        p.kind = hem ? doc::SheetKind::Hem : doc::SheetKind::Edge;
        p.length = hem ? 6 : 24;
        p.gap = 1;
        const auto& body = m.bodies.front();
        NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> edges;
        TopExp::MapShapes(body.shape, TopAbs_EDGE, edges);
        for (const auto& shape : edges) {
            const auto edge = TopoDS::Edge(shape);
            const auto s = kernel::edgeSignatureOf(edge);
            const auto& mid = s.middle;
            if (s.straight && s.length > 60 && std::abs(mid.Z() - (hem ? 26.0 : 1.0)) < 1e-6 &&
                (!hem || mid.X() < -1.9 || mid.X() > 101.9 || mid.Y() < -1.9 || mid.Y() > 81.9)) {
                p.edges.push_back(kernel::edgeReferenceTo(body.named, edge));
            }
        }
    }
    doc::dropBuildResults(m);
    return m;
}

doc::PartModel weldTable() {
    doc::PartModel m;
    const auto rails = addSketch(m, 700, [](sketch::Sketch& s) {
        s.addLine(0, 0, 800, 0);
        s.addLine(800, 0, 800, 500);
        s.addLine(800, 500, 0, 500);
        s.addLine(0, 500, 0, 0);
    });
    std::vector<QUuid> legs;
    for (double y : {0., 500.}) {
        legs.push_back(addSketch(m, 0, [](sketch::Sketch& s) {
            s.addLine(0, 0, 0, -690);
            s.addLine(800, 0, 800, -690);
        }));
        auto& plane = m.sketches.back().plane;
        plane = doc::standardPlane(1);
        plane.Translate(gp_Vec(0, y, 0));
    }
    const auto weld = [&](doc::WeldKind kind) -> doc::WeldParams& {
        auto& f = m.features.emplace_back();
        f.type = doc::FeatureType::Weld;
        const auto index = static_cast<size_t>(kind);
        f.name = QString::fromLatin1(doc::weldNames[index]) + QString::number(++m.weldCounts[index]);
        f.weld.kind = kind;
        return f.weld;
    };
    for (const auto& paths : {std::vector{rails}, legs}) {
        auto& p = weld(doc::WeldKind::Member);
        p.paths = paths;
        p.section = {"SHS 20x20x2", "tube", 20, 20, 2};
    }
    doc::rebuild(m);
    if (m.bodies.size() == 8) {
        for (size_t i = 0; i < 4; ++i) {
            auto& plate = weld(doc::WeldKind::Gusset);
            plate.member = m.bodies[i].id;
            plate.other = m.bodies[(i + 1) % 4].id;
            auto& cap = weld(doc::WeldKind::Cap);
            cap.member = m.bodies[i + 4].id;
            cap.start = true;
        }
    }
    return m;
}

doc::PartModel plasticHousing() {
    doc::PartModel m;
    const auto outline = addSketch(m, 0, [](sketch::Sketch& s) {
        sketch::addRectangle(s, {0, 0}, {120, 80});
    });
    m.features.push_back(extrudeOf(outline, QStringLiteral("Extrude1"), 4));
    doc::rebuild(m);
    if (!allBuilt(m) || m.bodies.empty()) {
        return m;
    }
    const auto& body = m.bodies.front().named;
    const auto top = body.find(doc::namingKey(m.features.back().id) + "/EndCap").at(0);
    const auto make = [&](doc::PlasticKind kind) -> doc::PlasticParams& {
        auto& f = m.features.emplace_back();
        f.type = doc::FeatureType::Plastic;
        const auto i = static_cast<size_t>(kind);
        f.name = QString::fromLatin1(doc::plasticNames[i]) + QString::number(++m.plasticCounts[i]);
        f.plastic.kind = kind;
        f.plastic.face = kernel::referenceTo(body, top);
        return f.plastic;
    };
    auto& lip = make(doc::PlasticKind::Lip);
    lip.outside = true;
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> edges;
    TopExp::MapShapes(top, TopAbs_EDGE, edges);
    for (const auto& edge : edges) {
        lip.edges.push_back(kernel::edgeReferenceTo(body, TopoDS::Edge(edge)));
    }
    auto& bosses = make(doc::PlasticKind::Boss);
    bosses.positions = {{16, 16}, {104, 16}, {16, 64}, {104, 64}};
    bosses.height = 9;
    bosses.ribs = 4;
    for (double y : {8., 72.}) {
        auto& hook = make(doc::PlasticKind::Hook);
        hook.positions = {{60, y}};
        hook.direction = y < 40 ? -90 : 90;
        hook.width = 5;
    }
    doc::dropBuildResults(m);
    return m;
}

Plate platePattern(int cols, int rows, bool pins) {
    Plate p;
    doc::PartModel& m = p.model;
    const QUuid base = addSketch(m, 0.0, [cols, rows](sketch::Sketch& s) {
        sketch::addRectangle(s, {0, 0}, {cols * 20.0, rows * 20.0});
    });
    doc::Feature plate = extrudeOf(base, QStringLiteral("Extrude1"), 5.0);
    p.plate = plate.id;
    m.features.push_back(plate);

    // The hole's sketch is on the bottom; a pin's on the plate's top.
    const QUuid circle = addSketch(m, pins ? 5.0 : 0.0, [](sketch::Sketch& s) { s.addCircle(10, 10, 4); });
    doc::Feature c = extrudeOf(circle, QStringLiteral("Cut1"), 10.0);
    c.extrude.cut = !pins;
    c.extrude.end = pins ? doc::EndCondition::Blind : doc::EndCondition::ThroughAll;
    p.cut = c.id;
    m.features.push_back(c);

    doc::Feature pattern;
    pattern.type = doc::FeatureType::Pattern;
    pattern.name = QStringLiteral("Pattern1");
    pattern.pattern.features = {p.cut};
    pattern.pattern.direction.standard = 0;
    pattern.pattern.spacing = 20.0;
    pattern.pattern.count = cols;
    pattern.pattern.useDirection2 = true;
    pattern.pattern.direction2.standard = 1;
    pattern.pattern.spacing2 = 20.0;
    pattern.pattern.count2 = rows;
    p.pattern = pattern.id;
    m.features.push_back(pattern);
    return p;
}

QUuid addRimFillet(doc::PartModel& built, double radius, std::size_t* rims) {
    std::vector<kernel::EdgeRef> edges;
    if (!built.bodies.empty()) {
        const kernel::NamedShape& body = built.bodies.front().named;
        NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> all;
        TopExp::MapShapes(body.shape, TopAbs_EDGE, all);
        for (int i = 1; i <= all.Extent(); ++i) {
            const BRepAdaptor_Curve c(TopoDS::Edge(all(i)));
            if (c.GetType() == GeomAbs_Circle && std::abs(c.Circle().Location().Z() - 5.0) < 1e-6) {
                edges.push_back(kernel::edgeReferenceTo(body, TopoDS::Edge(all(i))));
            }
        }
    }
    if (rims) {
        *rims = edges.size();
    }
    doc::Feature fillet;
    fillet.type = doc::FeatureType::Fillet;
    fillet.name = QStringLiteral("Fillet1");
    fillet.fillet.radius = radius;
    fillet.fillet.edges = std::move(edges);
    built.features.push_back(fillet);
    return fillet.id;
}

sketch::Sketch rectangleGrid(int side, bool joined) {
    using sketch::ConstraintType;
    sketch::Sketch s;
    std::vector<sketch::Id> corners;
    for (int i = 0; i < side; ++i) {
        for (int j = 0; j < side; ++j) {
            const auto lines = sketch::addRectangle(s, {i * 20.0, j * 20.0}, {i * 20.0 + 10.0, j * 20.0 + 10.0});
            s.addDimension(ConstraintType::Distance, {lines[0]});
            s.addDimension(ConstraintType::Distance, {lines[1]});
            const sketch::Id corner = s.curve(lines[0])->p1;
            corners.push_back(corner);
            if (!joined || (i == 0 && j == 0)) {
                s.addRelation(ConstraintType::Fix, {corner});
            } else if (j > 0) {
                const sketch::Id below = corners[corners.size() - 2];
                s.addRelation(ConstraintType::Vertical, {below, corner});
                s.addDimension(ConstraintType::VerticalDistance, {below, corner});
            } else {
                const sketch::Id left = corners[corners.size() - 1 - static_cast<std::size_t>(side)];
                s.addRelation(ConstraintType::Horizontal, {left, corner});
                s.addDimension(ConstraintType::HorizontalDistance, {left, corner});
            }
        }
    }
    return s;
}

sketch::Sketch polygonOutline(int sides, double radius) {
    sketch::Sketch s;
    auto at = [&](int i) {
        const double a = 2.0 * std::numbers::pi * i / sides;
        return std::pair{radius * std::cos(a), radius * std::sin(a)};
    };
    for (int i = 0; i < sides; ++i) {
        const auto [x1, y1] = at(i);
        const auto [x2, y2] = at(i + 1);
        s.addLine(x1, y1, x2, y2);
    }
    return s;
}

sketch::Sketch squareGrid(int n) {
    sketch::Sketch s;
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j) {
            sketch::addRectangle(s, {10.0 * i, 10.0 * j}, {10.0 * i + 5.0, 10.0 * j + 5.0});
        }
    }
    return s;
}

sketch::Sketch bareSquares(int n) {
    sketch::Sketch s;
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j) {
            const double x0 = 10.0 * i + 1.0, y0 = 10.0 * j + 1.0, x1 = x0 + 5.0, y1 = y0 + 5.0;
            s.addLine(x0, y0, x1, y0);
            s.addLine(x1, y0, x1, y1);
            s.addLine(x1, y1, x0, y1);
            s.addLine(x0, y1, x0, y0);
        }
    }
    return s;
}

FiftyFeatures fiftyFeaturePart() {
    FiftyFeatures out;
    doc::PartModel& m = out.model;
    const QUuid base = addSketch(m, 0.0, [](sketch::Sketch& s) { sketch::addRectangle(s, {0, 0}, {240, 40}); });
    doc::Feature plate = extrudeOf(base, QStringLiteral("Extrude1"), 5.0);
    out.plate = plate.id;
    m.features.push_back(plate);
    for (int i = 0; i < 24; ++i) {
        const bool pin = i % 2 == 1;
        const QUuid sk = addSketch(m, pin ? 5.0 : 0.0, [i](sketch::Sketch& s) { s.addCircle(5.0 + 10.0 * i, 20.0, 3.0); });
        doc::Feature f = extrudeOf(sk, QStringLiteral("Feature%1").arg(i + 1), 4.0);
        f.extrude.cut = !pin;
        f.extrude.end = pin ? doc::EndCondition::Blind : doc::EndCondition::ThroughAll;
        m.features.push_back(f);
    }
    return out;
}

bool finishSheet(doc::PartModel& model, const QString& path) {
    if (model.bodies.size() != 1) {
        return false;
    }
    const auto& body = model.bodies.front();
    const auto library = doc::appearanceLibrary();
    if (!library.contains("Copper") || !library.contains("Aluminium")) {
        return false;
    }
    for (const auto& [face, name] : body.named.faces) {
        const auto& key = model.scene.finishes.size() % 2 ? "Copper" : "Aluminium";
        model.scene.paint(body.id, kernel::referenceTo(body.named, face), library.value(key));
    }
    return model.scene.finishes.size() >= 100 && doc::savePart(model, path);
}

doc::PartModel perforatedSheet(int n) {
    doc::PartModel m;
    const QUuid sk = addSketch(m, 0.0, [n](sketch::Sketch& s) {
        sketch::addRectangle(s, {0, 0}, {10.0 * n, 10.0 * n});
        for (int i = 0; i < n; ++i) {
            for (int j = 0; j < n; ++j) {
                s.addCircle(5.0 + 10.0 * i, 5.0 + 10.0 * j, 3.0);
            }
        }
    });
    m.features.push_back(extrudeOf(sk, QStringLiteral("Extrude1"), 2.0));
    return m;
}

doc::PartModel circlesSketchPart(int n) {
    doc::PartModel m;
    addSketch(m, 0.0, [n](sketch::Sketch& s) {
        sketch::addRectangle(s, {0, 0}, {10.0 * n, 10.0 * n});
        for (int i = 0; i < n; ++i) {
            for (int j = 0; j < n; ++j) {
                const sketch::Id c = s.addCircle(5.0 + 10.0 * i, 5.0 + 10.0 * j, 3.0);
                s.addDimension(sketch::ConstraintType::Radius, {c});
            }
        }
    });
    return m;
}

sketch::Sketch splineProfiles(int n) {
    sketch::Sketch s;
    for (int i = 0; i < n; ++i) {
        const double x = 30.0 * i;
        const sketch::Id base = s.addLine(x, 0, x + 20, 0);
        const sketch::Id right = s.addLine(x + 20, 0, x + 20, 10);
        const sketch::Id left = s.addLine(x, 10, x, 0);
        const sketch::Id top = s.addSpline({{x + 20, 10}, {x + 15, 16}, {x + 10, 12}, {x + 5, 15}, {x, 10}}, true);
        const sketch::Curve* b = s.curve(base);
        const sketch::Curve* r = s.curve(right);
        const sketch::Curve* l = s.curve(left);
        const sketch::Curve* t = s.curve(top);
        s.addRelation(sketch::ConstraintType::Coincident, {b->p2, r->p1});
        s.addRelation(sketch::ConstraintType::Coincident, {r->p2, t->p1});
        s.addRelation(sketch::ConstraintType::Coincident, {t->p2, l->p1});
        s.addRelation(sketch::ConstraintType::Coincident, {l->p2, b->p1});
        s.addRelation(sketch::ConstraintType::Horizontal, {base});
        s.addRelation(sketch::ConstraintType::Vertical, {right});
        s.addRelation(sketch::ConstraintType::Vertical, {left});
        s.addRelation(sketch::ConstraintType::Tangent, {right, top});
        s.addRelation(sketch::ConstraintType::Fix, {base});
        s.addDimension(sketch::ConstraintType::Distance, {right}, 10.0);
        s.addDimension(sketch::ConstraintType::Distance, {left}, 10.0);
    }
    return s;
}

sketch::Sketch ellipseProfiles(int n) {
    using sketch::ConstraintType;
    sketch::Sketch s;
    for (int i = 0; i < n; ++i) {
        const double x = 30.0 * i;
        const sketch::Id base = s.addLine(x, 0, x + 20, 0);
        const sketch::Id top = s.addConic({x + 20, 0}, {x + 10, 15}, {x, 0}, 0.4);
        const sketch::Curve* b = s.curve(base);
        const sketch::Curve* t = s.curve(top);
        s.addRelation(ConstraintType::Coincident, {b->p2, t->p1});
        s.addRelation(ConstraintType::Coincident, {t->p2, b->p1});
        s.addRelation(ConstraintType::Fix, {base});
        s.addRelation(ConstraintType::Fix, {t->points[0]});
        // An oval hole resting on a line across the profile, its major axis level and sized.
        const sketch::Id hole = s.addEllipse({x + 10, 4}, {x + 14, 4}, 2);
        const sketch::Id floor = s.addLine(x + 3, 1.5, x + 17, 1.5);
        const sketch::Curve* e = s.curve(hole);
        s.curve(floor)->construction = true;
        s.addRelation(ConstraintType::Horizontal, {floor});
        s.addRelation(ConstraintType::Fix, {s.curve(floor)->p1});
        s.addRelation(ConstraintType::Tangent, {floor, hole});
        s.addRelation(ConstraintType::Horizontal, {e->center, e->points[0]});
        s.addDimension(ConstraintType::Distance, {e->center, e->points[0]}, 4.0);
        s.addDimension(ConstraintType::Distance, {e->center, e->points[1]}, 2.0);
    }
    return s;
}

sketch::Sketch splineWeave(int n) {
    sketch::Sketch s;
    const double size = 10.0 * (n - 1);
    for (const bool across : {true, false}) {
        for (int i = 0; i < n; ++i) {
            std::vector<sketch::P2> pts;
            for (int k = 0; k <= 8; ++k) {
                const double along = -5.0 + (size + 10.0) * k / 8.0;
                const double off = 10.0 * i + (k % 2 == 0 ? 1.5 : -1.5);
                pts.push_back(across ? sketch::P2{along, off} : sketch::P2{off, along});
            }
            s.addSpline(pts, true);
        }
    }
    return s;
}

doc::PartModel splineSheet(int n) {
    doc::PartModel m;
    const QUuid sk = addSketch(m, 0.0, [n](sketch::Sketch& s) {
        sketch::addRectangle(s, {0, 0}, {10.0 * n, 10.0 * n});
        for (int i = 0; i < n; ++i) {
            for (int j = 0; j < n; ++j) {
                const double cx = 5.0 + 10.0 * i, cy = 5.0 + 10.0 * j;
                std::vector<sketch::P2> blob;
                for (int k = 0; k < 6; ++k) {
                    const double a = 2.0 * std::numbers::pi * k / 6.0, r = k % 2 == 0 ? 3.0 : 2.2;
                    blob.push_back({cx + r * std::cos(a), cy + r * std::sin(a)});
                }
                s.addSpline(blob, true, 3, true);
            }
        }
    });
    m.features.push_back(extrudeOf(sk, QStringLiteral("Extrude1"), 2.0));
    return m;
}

doc::PartModel editedImport() {
    doc::PartModel m;
    doc::addImport(m, BRepPrimAPI_MakeBox(40, 30, 10).Shape(), QStringLiteral("Stock"), {});
    const auto& source = m.features.front();
    const auto block = kernel::namedImport(source.import.shape, doc::namingKey(source.id));
    for (const auto& [face, name] : block.faces) {
        auto& edit = m.features.emplace_back();
        edit.type = doc::FeatureType::FaceEdit;
        edit.name = QStringLiteral("PushPull%1").arg(++m.faceEditCounts[0]);
        edit.faceEdit.faces = {kernel::referenceTo(block, face)};
        edit.faceEdit.distance = 1;
    }
    return m;
}

doc::PartModel splitScaleBlock() {
    doc::PartModel m;
    auto& block = m.features.emplace_back();
    block.type = doc::FeatureType::Primitive;
    block.body = QUuid::createUuid();
    doc::rebuild(m);
    const auto& body = m.bodies.front().named;
    const auto top = kernel::referenceTo(body, body.find(doc::namingKey(block.id) + "/EndCap").at(0));
    auto& face = m.features.emplace_back();
    face.type = doc::FeatureType::SplitFace;
    face.split.faces = {top};
    face.split.plane.standard = 1;
    auto& cut = m.features.emplace_back();
    cut.type = doc::FeatureType::SplitBody;
    cut.split.bodies = {m.bodies.front().id};
    cut.split.plane.standard = 2;
    doc::rebuild(m);
    auto& scale = m.features.emplace_back();
    scale.type = doc::FeatureType::Scale;
    scale.scale.aboutMass = true;
    scale.scale.uniform = false;
    scale.scale.z = 1.5;
    for (const auto& piece : m.bodies) {
        scale.scale.bodies.push_back(piece.id);
    }
    return m;
}

doc::PartModel curveFillPlate() {
    doc::PartModel m;
    auto& plate = m.features.emplace_back();
    plate.type = doc::FeatureType::Primitive;
    plate.primitive.width = 80;
    plate.primitive.depth = 60;
    plate.primitive.height = 10;
    auto& hole = m.features.emplace_back();
    hole.type = doc::FeatureType::Primitive;
    hole.primitive.kind = doc::PrimitiveKind::Cylinder;
    hole.primitive.diameter = 4;
    hole.primitive.cut = true;
    const auto seed = hole.id;
    auto& boundary = m.sketches.emplace_back();
    sketch::addRectangle(boundary.sketch, {-35, -25}, {35, 25});
    auto& outline = m.features.emplace_back();
    outline.type = doc::FeatureType::Sketch;
    outline.id = boundary.id;
    auto& fill = m.features.emplace_back();
    fill.type = doc::FeatureType::Pattern;
    fill.pattern.type = doc::PatternType::Fill;
    fill.pattern.sketch = boundary.id;
    fill.pattern.features = {seed};
    fill.pattern.spacing = 10;
    fill.pattern.margin = 2;
    auto& pin = m.features.emplace_back();
    pin.type = doc::FeatureType::Primitive;
    pin.primitive.merge = false;
    pin.primitive.y = 50;
    pin.primitive.width = 4;
    pin.primitive.depth = 2;
    pin.body = QUuid::createUuid();
    const auto body = pin.body;
    auto& path = m.sketches.emplace_back();
    path.sketch.addArc(0, 70, 0, 50, 0, 90);
    auto& arc = m.features.emplace_back();
    arc.type = doc::FeatureType::Sketch;
    arc.id = path.id;
    auto& curve = m.features.emplace_back();
    curve.type = doc::FeatureType::Pattern;
    curve.pattern.type = doc::PatternType::Curve;
    curve.pattern.sketch = path.id;
    curve.pattern.bodies = {body};
    curve.pattern.count = 4;
    curve.pattern.turn = true;
    curve.pattern.merge = false;
    return m;
}

std::pair<TopoDS_Shape, TopoDS_Shape> analysisPlate() {
    auto p = platePattern(6, 5);
    doc::rebuild(p.model);
    if (!allBuilt(p.model) || p.model.bodies.empty()) {
        return {};
    }
    const auto& stock = p.model.feature(p.plate)->after->bodies.front();
    return {p.model.bodies.front().shape, stock.shape.shape};
}

doc::PartModel surfaceSheets() {
    doc::PartModel m;
    std::vector<QUuid> sections;
    for (int i = 0; i < 8; ++i) {
        auto& sk = m.sketches.emplace_back();
        sk.plane.SetLocation(gp_Pnt(0, 0, i * 10));
        sk.sketch.addLine(10, 0, 10, 20 + i);
        sections.push_back(sk.id);
        auto& entry = m.features.emplace_back();
        entry.id = sk.id;
        entry.type = doc::FeatureType::Sketch;
        auto& f = m.features.emplace_back();
        f.type = doc::FeatureType::Surface;
        f.surface.kind = doc::SurfaceKind::Extruded;
        f.surface.sketches = {sk.id};
        f.surface.length = 5;
    }
    auto& loft = m.features.emplace_back();
    loft.type = doc::FeatureType::Surface;
    loft.surface.kind = doc::SurfaceKind::Lofted;
    loft.surface.sketches = sections;
    return m;
}

doc::PartModel trimmedSheets() {
    doc::PartModel m;
    const auto add = [&](doc::SurfaceKind kind) -> doc::Feature& {
        auto& f = m.features.emplace_back();
        f.type = doc::FeatureType::Surface;
        f.surface.kind = kind;
        return f;
    };
    for (int i = 0; i < 6; ++i) {
        auto& sk = m.sketches.emplace_back();
        sk.plane.SetLocation(gp_Pnt(0, 0, i * 5));
        sketch::addRectangle(sk.sketch, {-10, -5}, {10, 5});
        auto& entry = m.features.emplace_back();
        entry.type = doc::FeatureType::Sketch;
        entry.id = sk.id;
        auto& flat = add(doc::SurfaceKind::Boundary);
        flat.surface.sketches = {sk.id};
        const auto sheet = flat.body = QUuid::createUuid();
        auto& trim = add(doc::SurfaceKind::Trim).surface;
        trim.bodies = {sheet};
        trim.plane.standard = 2;
        trim.remove = i % 2 != 0;
        auto& solid = add(doc::SurfaceKind::Thicken).surface;
        solid.bodies = {sheet};
        solid.length = 2;
        solid.both = true;
    }
    return m;
}

bool allBuilt(const doc::PartModel& built) {
    for (const doc::Feature& f : built.features) {
        if (f.state != doc::FeatureState::Ok) {
            return false;
        }
    }
    return true;
}

} // namespace bl::bench
