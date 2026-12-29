#include "bench/BenchAssemblies.h"

#include "assembly/AssemblyRebuild.h"
#include "assembly/Context.h"
#include "kernel/ShapeInfo.h"
#include "assembly/MateGeometry.h"
#include "doc/PartFile.h"
#include "doc/Thumbnail.h"
#include "doc/Rebuild.h"
#include "kernel/Naming.h"
#include "sketch/Geometry.h"
#include "sketch/Operations.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Quaternion.hxx>

#include <QDir>

#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <numbers>

namespace bl::bench {
namespace {

using assembly::MateRef;
using assembly::MateType;
using sketch::P2;

constexpr int kFront = 0, kTop = 1, kRight = 2;
constexpr double kPi = std::numbers::pi;

// A part made feature by feature from sketches on the standard planes.
//   Front: normal +Z, sketch (u, v) is (u, v, 0).
//   Top:   normal +Y, sketch (u, v) is (u, 0, -v).
//   Right: normal +X, sketch (u, v) is (0, v, -u).
struct PartBuilder {
    doc::PartModel m;

    QUuid sketch(int plane, const std::function<void(sketch::Sketch&)>& draw) {
        doc::SketchFeature s;
        s.name = s.planeName = QStringLiteral("Sketch%1").arg(m.sketches.size() + 1);
        s.plane = doc::standardPlane(plane);
        draw(s.sketch);
        doc::Feature entry;
        entry.id = s.id;
        entry.type = doc::FeatureType::Sketch;
        m.features.push_back(entry);
        m.sketches.push_back(std::move(s));
        return entry.id;
    }
    void extrude(const QUuid& sketch, double depth, const std::function<void(doc::ExtrudeParams&)>& more = {}) {
        doc::Feature f;
        f.type = doc::FeatureType::Extrude;
        f.name = QStringLiteral("Extrude%1").arg(m.features.size() + 1);
        f.body = QUuid::createUuid();
        f.extrude.sketch = sketch;
        f.extrude.depth = depth;
        if (more) {
            more(f.extrude);
        }
        m.features.push_back(f);
    }
    void cut(const QUuid& sketch, double depth, doc::EndCondition end) {
        extrude(sketch, depth, [end](doc::ExtrudeParams& e) {
            e.cut = true;
            e.end = end;
        });
    }
};

void midPlane(doc::ExtrudeParams& e) { e.end = doc::EndCondition::MidPlane; }
void reversed(doc::ExtrudeParams& e) { e.reverse = true; }

gp_Pnt centreOf(const TopoDS_Face& face) {
    GProp_GProps props;
    BRepGProp::SurfaceProperties(face, props);
    return props.CentreOfMass();
}

using Where = std::function<bool(const gp_Pnt&)>;
using Pick = std::function<bool(const TopoDS_Face&)>;

// A flat face whose outward normal is `normal` and that lies at `offset` along it.
Pick flat(const gp_Dir& normal, double offset, Where where = {}) {
    return [normal, offset, where](const TopoDS_Face& f) {
        const std::optional<gp_Pln> p = kernel::planeOfFace(f);
        return p && p->Axis().Direction().IsEqual(normal, 1e-9) &&
               std::abs(p->Location().XYZ().Dot(normal.XYZ()) - offset) < 1e-6 && (!where || where(centreOf(f)));
    };
}
// A cylindrical face of this radius.
Pick round(double radius, Where where = {}) {
    return [radius, where](const TopoDS_Face& f) {
        BRepAdaptor_Surface s(f);
        return s.GetType() == GeomAbs_Cylinder && std::abs(s.Cylinder().Radius() - radius) < 1e-6 &&
               (!where || where(centreOf(f)));
    };
}

const gp_Dir kX(1, 0, 0), kY(0, 1, 0), kZ(0, 0, 1), kMinusX(-1, 0, 0), kMinusY(0, -1, 0), kMinusZ(0, 0, -1);

assembly::Placement place(double x, double y, double z, const gp_Dir& axis = kZ, double degrees = 0.0) {
    assembly::Placement p;
    p.position = gp_XYZ(x, y, z);
    p.rotation = gp_Quaternion(gp_Vec(axis), degrees * kPi / 180.0);
    return p;
}

// Builds an assembly the way a user would: part files saved, components inserted near where they
// go, mates picked on their faces, each mate oriented to move its components least.
class AssemblyBuilder {
public:
    explicit AssemblyBuilder(QString folder) : m_folder(std::move(folder)) { QDir().mkpath(m_folder); }

    QString part(const QString& name, PartBuilder& builder) {
        doc::rebuild(builder.m);
        for (const doc::Feature& f : builder.m.features) {
            if (f.state != doc::FeatureState::Ok) {
                problem(name.toStdString() + ": " + f.name.toStdString() + " did not build (" + f.message.toStdString() + ")");
            }
        }
        const QString path = QDir(m_folder).filePath(name + QStringLiteral(".blpart"));
        QString error;
        if (!doc::savePart(builder.m, path, &error)) {
            problem(error.toStdString());
        }
        return path;
    }

    QUuid component(const QString& file, const assembly::Placement& placement, bool fixed = false) {
        assembly::Component c;
        c.file = file;
        c.name = assembly::componentName(m_out.model, file);
        c.placement = placement;
        c.fixed = fixed;
        m_out.model.components.push_back(c);
        m_loaded = false;
        return c.id;
    }

    MateRef face(const QUuid& component, const Pick& pick, const char* what) {
        load();
        MateRef ref;
        ref.kind = MateRef::Kind::Face;
        ref.component = component;
        const assembly::Component* c = m_out.model.component(component);
        if (!c || !c->part) {
            problem(std::string("no part for ") + what);
            return ref;
        }
        for (const doc::Body& b : c->part->bodies) {
            for (TopExp_Explorer it(b.named.shape, TopAbs_FACE); it.More(); it.Next()) {
                const TopoDS_Face f = TopoDS::Face(it.Current());
                if (pick(f)) {
                    ref.face = kernel::referenceTo(b.named, f);
                    return ref;
                }
            }
        }
        problem(c->name.toStdString() + ": no face for " + what);
        return ref;
    }

    MateRef edge(const QUuid& component, const std::function<bool(const TopoDS_Edge&)>& pick, const char* what) {
        load();
        const assembly::Component* c = m_out.model.component(component);
        if (c && c->part) {
            for (const doc::Body& b : c->part->bodies) {
                for (TopExp_Explorer it(b.named.shape, TopAbs_EDGE); it.More(); it.Next()) {
                    if (pick(TopoDS::Edge(it.Current()))) {
                        if (const std::optional<MateRef> ref = assembly::referenceTo(*c, it.Current())) {
                            return *ref;
                        }
                    }
                }
            }
        }
        problem(std::string("no edge for ") + what);
        return {};
    }

    void mate(MateType type, const MateRef& first, const MateRef& second, double value = 0.0, double value2 = 0.0) {
        load();
        assembly::Mate m;
        m.type = type;
        m.name = assembly::mateName(m_out.model, type);
        m.refs = {first, second};
        m.value = value;
        m.value2 = value2;
        assembly::orient(m_out.model, m);
        m_out.model.mates.push_back(m);
    }

    BenchAssembly finish() {
        for (assembly::Component& c : m_out.model.components) {
            c.part.reset(); // the caller rebuilds with its own cache
        }
        return std::move(m_out);
    }

private:
    void load() {
        if (!m_loaded) {
            assembly::rebuild(m_out.model, m_cache, m_folder);
            m_loaded = true;
        }
    }
    void problem(std::string text) { m_out.problems.push_back(std::move(text)); }

    QString m_folder;
    BenchAssembly m_out;
    assembly::PartCache m_cache;
    bool m_loaded = false;
};

} // namespace

BenchAssembly hingeAssembly(const QString& folder) {
    AssemblyBuilder a(folder);

    // A leaf: a 40 x 28 x 3 plate with a knuckle (a tube along X, 20 long) on half of one edge, the
    // other half clear of the other leaf's knuckle.
    PartBuilder leaf;
    leaf.extrude(leaf.sketch(kFront, [](sketch::Sketch& s) { sketch::addRectangle(s, P2{0, 5.5}, P2{40, 33}); }), 3.0);
    leaf.extrude(leaf.sketch(kFront, [](sketch::Sketch& s) { sketch::addRectangle(s, P2{0, 3}, P2{20, 6}); }), 3.0);
    leaf.extrude(leaf.sketch(kRight,
                             [](sketch::Sketch& s) {
                                 s.addCircle(-1.5, 0, 5.0); // axis at y 0, z 1.5
                                 s.addCircle(-1.5, 0, 2.1);
                             }),
                 20.0);
    const QString leafFile = a.part(QStringLiteral("hinge-leaf"), leaf);

    PartBuilder pin;
    pin.extrude(pin.sketch(kRight, [](sketch::Sketch& s) { s.addCircle(0, 0, 2.0); }), 40.0);
    const QString pinFile = a.part(QStringLiteral("hinge-pin"), pin);

    const QUuid first = a.component(leafFile, place(0, 0, 0), true);
    // The other leaf turned round so its knuckle fills the gap (x 20..40), opened a little and off.
    assembly::Placement second = place(40, -6, 4, kZ, 180.0);
    second.rotation = gp_Quaternion(gp_Vec(kX), 0.2) * second.rotation;
    const QUuid other = a.component(leafFile, second);
    const QUuid rod = a.component(pinFile, place(-12, 7, 6, kY, 8.0));

    a.mate(MateType::Concentric, a.face(other, round(2.1), "leaf hole"), a.face(first, round(2.1), "leaf hole"));
    a.mate(MateType::Coincident, a.face(other, flat(kX, 20.0), "knuckle end"), a.face(first, flat(kX, 20.0), "knuckle end"));
    a.mate(MateType::Concentric, a.face(rod, round(2.0), "pin"), a.face(first, round(2.1), "leaf hole"));
    a.mate(MateType::Coincident, a.face(rod, flat(kMinusX, 0.0), "pin end"), a.face(first, flat(kMinusX, 0.0), "leaf end"));
    return a.finish();
}

BenchAssembly linkedPlates(const QString& folder) {
    BenchAssembly out;
    for (int i = 0; i < 10; ++i) {
        assembly::Component c;
        c.name = QStringLiteral("Plate%1").arg(i + 1);
        c.file = QDir(folder).filePath(c.name + QStringLiteral(".blpart"));
        c.fixed = true;
        auto part = std::make_shared<doc::PartModel>();
        c.fileId = part->fileId;
        QString why;
        if (i == 0) {
            auto& base = part->features.emplace_back();
            base.type = doc::FeatureType::Primitive;
            base.name = QStringLiteral("Box1");
            base.primitive.kind = doc::PrimitiveKind::Box;
            base.primitive.width = 40;
            base.primitive.depth = 30;
            base.primitive.height = 5;
            ++part->primitiveCounts[static_cast<size_t>(doc::PrimitiveKind::Box)];
        } else {
            const auto& last = out.model.components.back();
            const auto& shape = last.part->bodies.front().named;
            const auto top = shape.find(doc::namingKey(last.part->features.back().id) + "/EndCap");
            if (top.size() != 1) {
                out.problems.push_back("Missing top of plate");
                break;
            }
            doc::ExternalReference support;
            support.source = last.id;
            support.face = kernel::referenceTo(shape, top.front());
            why = assembly::addReference(out.model, c, *part, support);
            doc::ExternalReference rim;
            rim.kind = doc::ExternalReference::Kind::Projection;
            rim.feature = support.feature;
            rim.source = last.id;
            for (TopExp_Explorer it(top.front(), TopAbs_EDGE); it.More(); it.Next()) {
                rim.edges.push_back(kernel::edgeReferenceTo(shape, TopoDS::Edge(it.Current())));
            }
            if (why.isEmpty()) {
                why = assembly::addReference(out.model, c, *part, rim);
            }
            auto& f = part->features.emplace_back();
            f.type = doc::FeatureType::Extrude;
            f.name = QStringLiteral("Extrude1");
            ++part->extrudeCount;
            f.extrude.sketch = support.feature;
            f.extrude.depth = 5;
        }
        doc::rebuild(*part);
        if (!why.isEmpty() || part->bodies.empty() || !doc::savePart(*part, c.file, &why)) {
            out.problems.push_back(c.name.toStdString() + " " + why.toStdString());
            break;
        }
        c.part = part;
        out.model.components.push_back(c);
    }
    return out;
}

bool changeFirstPlate(assembly::AssemblyModel& m, assembly::PartCache& cache, double width) {
    if (m.components.size() != 10 || !m.components.front().part) {
        return false;
    }
    const auto& base = m.components.front();
    auto part = std::make_shared<doc::PartModel>(*base.part);
    part->features.front().primitive.width = width;
    doc::rebuild(*part);
    cache.put(base.file, part);
    assembly::rebuild(m, cache);
    const auto& lid = m.components.back().part;
    return lid && lid->bodies.size() == 1 &&
           std::abs(kernel::computeStats(lid->bodies.front().shape).volume - width * 30 * 5) < 1e-5;
}

// The plates grow upwards. Each except the last then adds one more layer on the
// way back, on the return layer of its neighbour.
BenchAssembly returningPlates(const QString& folder, int count) {
    auto out = linkedPlates(folder);
    auto& stack = out.model.components;
    if (count < 2 || count > static_cast<int>(stack.size())) {
        out.problems.emplace_back("Missing plates");
        return out;
    }
    stack.resize(static_cast<size_t>(count));
    for (size_t i = stack.size() - 1; i > 0; --i) {
        auto& owner = stack[i - 1];
        const auto& source = stack[i];
        const auto& shape = source.part->bodies.back().named;
        const auto top = shape.find(doc::namingKey(source.part->features.back().id) + "/EndCap");
        if (top.size() != 1) {
            out.problems.emplace_back("Missing top of return layer");
            break;
        }
        auto part = std::make_shared<doc::PartModel>(*owner.part);
        doc::ExternalReference support;
        support.source = source.id;
        support.face = kernel::referenceTo(shape, top.front());
        QString why = assembly::addReference(out.model, owner, *part, support);
        if (!why.isEmpty()) {
            out.problems.push_back(why.toStdString());
            break;
        }
        part->sketch(support.feature)->sketch.addCircle(0, 0, 2);
        auto& layer = part->features.emplace_back();
        layer.type = doc::FeatureType::Extrude;
        layer.name = QStringLiteral("Return");
        layer.extrude.sketch = support.feature;
        layer.extrude.merge = false;
        layer.extrude.depth = 1;
        doc::rebuild(*part);
        if (part->bodies.size() != 2 || !doc::savePart(*part, owner.file, &why)) {
            out.problems.push_back("Bad return layer " + why.toStdString());
            break;
        }
        owner.part = part;
    }
    return out;
}

bool raiseStack(assembly::AssemblyModel& model, assembly::PartCache& cache) {
    if (model.components.size() != 10 || !model.components.front().part) {
        return false;
    }
    const auto& first = model.components.front();
    auto part = std::make_shared<doc::PartModel>(*first.part);
    part->features.front().primitive.height = 8;
    doc::rebuild(*part, first.part.get());
    cache.put(first.file, part);
    assembly::rebuild(model, cache);
    return first.part && first.part->bodies.size() == 2 &&
           std::abs(kernel::computeStats(first.part->bodies.back().shape).bbox[5] - (8 + 9 * 5 + 9)) < 1e-5;
}

BenchAssembly shaftAssembly(const QString& folder) {
    AssemblyBuilder a(folder);

    // Frame: a 120 x 40 base with an upright at each end, each with a 20 mm bore at height 45.
    PartBuilder frame;
    frame.extrude(frame.sketch(kTop, [](sketch::Sketch& s) { sketch::addRectangle(s, P2{0, -20}, P2{120, 20}); }), 10.0);
    frame.extrude(frame.sketch(kFront,
                               [](sketch::Sketch& s) {
                                   sketch::addRectangle(s, P2{0, 5}, P2{10, 60});
                                   sketch::addRectangle(s, P2{110, 5}, P2{120, 60});
                               }),
                  40.0, midPlane);
    frame.cut(frame.sketch(kRight, [](sketch::Sketch& s) { s.addCircle(0, 45, 10.0); }), 10.0,
              doc::EndCondition::ThroughAll);
    const QString frameFile = a.part(QStringLiteral("shaft-frame"), frame);

    PartBuilder bearing; // 20 / 12 mm, 10 wide
    bearing.extrude(bearing.sketch(kRight,
                                   [](sketch::Sketch& s) {
                                       s.addCircle(0, 0, 10.0);
                                       s.addCircle(0, 0, 6.0);
                                   }),
                    10.0);
    const QString bearingFile = a.part(QStringLiteral("bearing"), bearing);

    PartBuilder shaft; // 12 mm, 160 long
    shaft.extrude(shaft.sketch(kRight, [](sketch::Sketch& s) { s.addCircle(0, 0, 6.0); }), 160.0);
    const QString shaftFile = a.part(QStringLiteral("shaft"), shaft);

    PartBuilder pulley; // 50 mm, 12 wide, 12 mm bore
    pulley.extrude(pulley.sketch(kRight,
                                 [](sketch::Sketch& s) {
                                     s.addCircle(0, 0, 25.0);
                                     s.addCircle(0, 0, 6.0);
                                 }),
                   12.0);
    const QString pulleyFile = a.part(QStringLiteral("pulley"), pulley);

    const QUuid base = a.component(frameFile, place(0, 0, 0), true);
    const QUuid b1 = a.component(bearingFile, place(-15, 52, 8, kY, 10.0));
    const QUuid b2 = a.component(bearingFile, place(125, 40, -6, kZ, -8.0));
    const QUuid rod = a.component(shaftFile, place(-28, 60, 12, kY, 5.0));
    const QUuid p1 = a.component(pulleyFile, place(-45, 45, 20));
    const QUuid p2 = a.component(pulleyFile, place(150, 30, -10, kZ, 12.0));

    const Where left = [](const gp_Pnt& p) { return p.X() < 60.0; };
    const Where right = [](const gp_Pnt& p) { return p.X() > 60.0; };
    a.mate(MateType::Concentric, a.face(b1, round(10.0), "bearing"), a.face(base, round(10.0, left), "left bore"));
    a.mate(MateType::Coincident, a.face(b1, flat(kMinusX, 0.0), "bearing side"), a.face(base, flat(kMinusX, 0.0), "frame side"));
    a.mate(MateType::Concentric, a.face(b2, round(10.0), "bearing"), a.face(base, round(10.0, right), "right bore"));
    a.mate(MateType::Coincident, a.face(b2, flat(kX, 10.0), "bearing side"), a.face(base, flat(kX, 120.0), "frame side"));
    a.mate(MateType::Concentric, a.face(rod, round(6.0), "shaft"), a.face(b1, round(6.0), "bearing bore"));
    a.mate(MateType::Distance, a.face(rod, flat(kMinusX, 0.0), "shaft end"), a.face(base, flat(kMinusX, 0.0), "frame side"),
           20.0);
    a.mate(MateType::Concentric, a.face(p1, round(6.0), "pulley bore"), a.face(rod, round(6.0), "shaft"));
    a.mate(MateType::Coincident, a.face(p1, flat(kMinusX, 0.0), "pulley side"), a.face(rod, flat(kMinusX, 0.0), "shaft end"));
    a.mate(MateType::Concentric, a.face(p2, round(6.0), "pulley bore"), a.face(rod, round(6.0), "shaft"));
    a.mate(MateType::Coincident, a.face(p2, flat(kX, 12.0), "pulley side"), a.face(rod, flat(kX, 160.0), "shaft end"));
    return a.finish();
}

BenchAssembly explodedVice(const QString& folder) {
    BenchAssembly vice = viceAssembly(folder);
    assembly::AssemblyModel& m = vice.model;
    assembly::ExplodedView v;
    v.name = QStringLiteral("Taken apart");
    const auto step = [&m, &v](std::vector<int> components, int plane, double distance) {
        assembly::ExplodeStep s;
        for (const int i : components) {
            s.components.push_back(m.components.at(static_cast<size_t>(i)).id);
        }
        s.direction = assembly::MateRef{.kind = assembly::MateRef::Kind::Plane, .plane = plane};
        s.distance = distance;
        v.steps.push_back(std::move(s));
    };
    step({2, 3, 4, 5}, 2, -120.0); // the screw and handle, along -X
    step({1, 7}, 2, 80.0);         // the sliding jaw, along X
    step({6, 8, 9}, 1, 70.0);      // the fixed jaw's plate, up
    step({8, 9}, 2, 40.0);         // the cap screws out of it
    m.explodedViews.push_back(v);
    m.exploded = v.id;
    return vice;
}

// The bench vice, with a screw mate driving its jaw or not.
static BenchAssembly vice(const QString& folder, bool driven);

BenchAssembly screwVice(const QString& folder) { return vice(folder, true); }

BenchAssembly gearTrain(const QString& folder) {
    AssemblyBuilder a(folder);

    // Plate: 140 x 70 x 6 with 6 mm bores for the gears' shafts at x 0, 30 and 65.
    PartBuilder plate;
    plate.extrude(plate.sketch(kFront,
                               [](sketch::Sketch& s) {
                                   sketch::addRectangle(s, P2{-20, -40}, P2{120, 30});
                                   s.addCircle(0, 0, 3.0);
                                   s.addCircle(30, 0, 3.0);
                                   s.addCircle(65, 0, 3.0);
                               }),
                  6.0);
    const QString plateFile = a.part(QStringLiteral("gear-plate"), plate);
    // A gear: a 5 mm disc of its pitch radius on a 6 mm shaft 8 long below it.
    const auto gear = [&a](double radius, const char* name) {
        PartBuilder g;
        g.extrude(g.sketch(kFront, [radius](sketch::Sketch& s) { s.addCircle(0, 0, radius); }), 5.0);
        g.extrude(g.sketch(kFront, [](sketch::Sketch& s) { s.addCircle(0, 0, 3.0); }), 8.0, reversed);
        return a.part(QLatin1String(name), g);
    };
    const QString small = gear(10.0, "gear-20"), big = gear(20.0, "gear-40"), middle = gear(15.0, "gear-30");
    // Rack: 100 x 8 x 5, its pitch line the top edge.
    PartBuilder bar;
    bar.extrude(bar.sketch(kFront, [](sketch::Sketch& s) { sketch::addRectangle(s, P2{0, -8}, P2{100, 0}); }), 5.0);
    const QString rackFile = a.part(QStringLiteral("gear-rack"), bar);

    const QUuid base = a.component(plateFile, place(0, 0, 0), true);
    const std::array<double, 3> at{0.0, 30.0, 65.0};
    const std::array<QUuid, 3> gears{a.component(small, place(at[0], 1, 9, kZ, 10.0)), a.component(big, place(at[1], -1, 8, kZ, 25.0)),
                                     a.component(middle, place(at[2], 0, 7, kZ, -5.0))};
    const QUuid rack = a.component(rackFile, place(62, -16, 7)); // clear of the middle gear
    for (size_t i = 0; i < 3; ++i) {
        const double x = at[i];
        const Where here = [x](const gp_Pnt& p) { return std::abs(p.X() - x) < 1e-6; };
        a.mate(MateType::Concentric, a.face(gears[i], round(3.0), "shaft"), a.face(base, round(3.0, here), "bore"));
        a.mate(MateType::Coincident, a.face(gears[i], flat(kMinusZ, 0.0), "gear underside"), a.face(base, flat(kZ, 6.0), "plate top"));
    }
    a.mate(MateType::Coincident, a.face(rack, flat(kMinusZ, 0.0), "rack underside"), a.face(base, flat(kZ, 6.0), "plate top"));
    MateRef top; // the assembly's Top plane: the rack's pitch line 15 below the gears' axes
    top.kind = MateRef::Kind::Plane;
    top.plane = kTop;
    a.mate(MateType::Distance, a.face(rack, flat(kY, 0.0), "rack top"), top, 15.0);
    a.mate(MateType::Gear, a.face(gears[0], round(10.0), "gear 20"), a.face(gears[1], round(20.0), "gear 40"), 20.0, 40.0);
    a.mate(MateType::Gear, a.face(gears[1], round(20.0), "gear 40"), a.face(gears[2], round(15.0), "gear 30"), 40.0, 30.0);
    const auto pitchLine = [](const TopoDS_Edge& e) {
        BRepAdaptor_Curve c(e);
        const gp_Pnt mid = c.Value(0.5 * (c.FirstParameter() + c.LastParameter()));
        return c.GetType() == GeomAbs_Line && c.Line().Direction().IsParallel(kX, 1e-9) && std::abs(mid.Y()) < 1e-6 &&
               std::abs(mid.Z() - 5.0) < 1e-6;
    };
    a.mate(MateType::RackPinion, a.face(gears[2], round(15.0), "gear 30"), a.edge(rack, pitchLine, "rack pitch line"), 30.0);
    return a.finish();
}

BenchAssembly drivenCam(const QString& folder) {
    auto gears = gearTrain(folder);
    auto cam = camFollower(folder);
    gears.problems.insert(gears.problems.end(), cam.problems.begin(), cam.problems.end());
    auto& m = gears.model;
    for (auto& c : cam.model.components) {
        c.placement.position += gp_XYZ(180, 0, 0);
        m.components.push_back(c);
    }
    for (auto& mate : cam.model.mates) {
        mate.name = assembly::mateName(m, mate.type);
        m.mates.push_back(mate);
    }
    assembly::Mate link;
    link.type = MateType::Gear;
    link.name = assembly::mateName(m, link.type);
    link.refs = {m.mates.front().refs[0], cam.model.mates.front().refs[0]};
    link.value = link.value2 = 20;
    m.mates.push_back(link);

    auto& study = m.studies.emplace_back();
    study.name = QStringLiteral("Cam cycle");
    study.fps = 60;
    study.seconds = 359.0 / study.fps; // 360 frames including the two endpoints
    auto& motor = study.motors.emplace_back();
    motor.mate = m.mates.front().id;
    motor.speed = 360 / study.seconds;
    return gears;
}

BenchAssembly camFollower(const QString& folder) {
    AssemblyBuilder a(folder);

    // Plate: 80 x 100 x 6 with the shaft's 6 mm bore at the origin and the follower's slot along Y.
    PartBuilder plate;
    plate.extrude(plate.sketch(kFront,
                               [](sketch::Sketch& s) {
                                   sketch::addRectangle(s, P2{-40, -40}, P2{40, 60});
                                   s.addCircle(0, 0, 3.0);
                                   sketch::addSlot(s, P2{0, 20}, P2{0, 45}, 3.0);
                               }),
                  6.0);
    const QString plateFile = a.part(QStringLiteral("cam-plate"), plate);
    // Cam: 6 thick, round ends of radius 20 at the origin and 10 along Y, on a 6 mm shaft 8 long below.
    PartBuilder cam;
    cam.extrude(cam.sketch(kFront, [](sketch::Sketch& s) { sketch::addSlot(s, P2{0, 0}, P2{0, 10}, 20.0); }), 6.0);
    cam.extrude(cam.sketch(kFront, [](sketch::Sketch& s) { s.addCircle(0, 0, 3.0); }), 8.0, reversed);
    const QString camFile = a.part(QStringLiteral("cam"), cam);
    // Follower: a 10 mm roller 6 thick on a 6 mm pin 8 long below it.
    PartBuilder follower;
    follower.extrude(follower.sketch(kFront, [](sketch::Sketch& s) { s.addCircle(0, 0, 5.0); }), 6.0);
    follower.extrude(follower.sketch(kFront, [](sketch::Sketch& s) { s.addCircle(0, 0, 3.0); }), 8.0, reversed);
    const QString followerFile = a.part(QStringLiteral("cam-follower"), follower);

    const QUuid base = a.component(plateFile, place(0, 0, 0), true);
    const QUuid turning = a.component(camFile, place(1, -1, 8, kZ, 5.0));
    const QUuid riding = a.component(followerFile, place(0.5, 37, 7));
    a.mate(MateType::Concentric, a.face(turning, round(3.0), "cam shaft"),
           a.face(base, round(3.0, [](const gp_Pnt& p) { return p.Distance(gp_Pnt(0, 0, 3)) < 1e-6; }), "bore"));
    a.mate(MateType::Coincident, a.face(turning, flat(kMinusZ, 0.0), "cam underside"), a.face(base, flat(kZ, 6.0), "plate top"));
    a.mate(MateType::Slot, a.face(riding, round(3.0), "follower pin"), a.face(base, flat(kMinusX, -3.0), "slot side"));
    a.mate(MateType::Coincident, a.face(riding, flat(kMinusZ, 0.0), "roller underside"), a.face(base, flat(kZ, 6.0), "plate top"));
    a.mate(MateType::Cam, a.face(turning, flat(kX, 20.0), "cam side"), a.face(riding, round(5.0), "roller"));
    return a.finish();
}

BenchAssembly viceAssembly(const QString& folder) { return vice(folder, false); }

static BenchAssembly vice(const QString& folder, bool driven) {
    AssemblyBuilder a(folder);

    // Base: 160 x 60 x 15 with the fixed jaw (x 0..25, up to 55) and the screw's bore at height 35.
    PartBuilder base;
    base.extrude(base.sketch(kTop, [](sketch::Sketch& s) { sketch::addRectangle(s, P2{0, -30}, P2{160, 30}); }), 15.0);
    base.extrude(base.sketch(kFront, [](sketch::Sketch& s) { sketch::addRectangle(s, P2{0, 10}, P2{25, 55}); }), 60.0,
                 midPlane);
    base.cut(base.sketch(kRight, [](sketch::Sketch& s) { s.addCircle(0, 35, 6.0); }), 10.0, doc::EndCondition::ThroughAll);
    const QString baseFile = a.part(QStringLiteral("vice-base"), base);

    // Sliding jaw: 30 x 40 x 60 with a threaded bore for the screw.
    PartBuilder jaw;
    jaw.extrude(jaw.sketch(kFront, [](sketch::Sketch& s) { sketch::addRectangle(s, P2{0, 0}, P2{30, 40}); }), 60.0, midPlane);
    jaw.cut(jaw.sketch(kRight, [](sketch::Sketch& s) { s.addCircle(0, 20, 6.0); }), 10.0, doc::EndCondition::ThroughAll);
    const QString jawFile = a.part(QStringLiteral("vice-jaw"), jaw);

    // Screw: 12 mm, 120 long, with a 20 mm head and a cross hole for the handle.
    PartBuilder screw;
    screw.extrude(screw.sketch(kRight, [](sketch::Sketch& s) { s.addCircle(0, 0, 6.0); }), 120.0);
    screw.extrude(screw.sketch(kRight, [](sketch::Sketch& s) { s.addCircle(0, 0, 10.0); }), 10.0, reversed);
    screw.cut(screw.sketch(kFront, [](sketch::Sketch& s) { s.addCircle(-5, 0, 3.0); }), 40.0, doc::EndCondition::MidPlane);
    const QString screwFile = a.part(QStringLiteral("vice-screw"), screw);

    PartBuilder handle; // 6 mm, 100 long, along Z
    handle.extrude(handle.sketch(kFront, [](sketch::Sketch& s) { s.addCircle(0, 0, 3.0); }), 100.0, midPlane);
    const QString handleFile = a.part(QStringLiteral("vice-handle"), handle);

    PartBuilder knob; // 10 mm, 8 long
    knob.extrude(knob.sketch(kFront, [](sketch::Sketch& s) { s.addCircle(0, 0, 5.0); }), 8.0);
    const QString knobFile = a.part(QStringLiteral("vice-knob"), knob);

    // Jaw plate: 4 x 30 x 60 with two 6 mm holes, and one the screw passes through.
    PartBuilder plate;
    plate.extrude(plate.sketch(kRight,
                               [](sketch::Sketch& s) {
                                   sketch::addRectangle(s, P2{-30, 0}, P2{30, 30});
                                   s.addCircle(-18, 15, 3.0);
                                   s.addCircle(18, 15, 3.0);
                                   s.addCircle(0, 10, 6.5);
                               }),
                  4.0);
    const QString plateFile = a.part(QStringLiteral("vice-jaw-plate"), plate);

    PartBuilder cap; // cap screw: 6 mm shank 4 long under a 10 mm head
    cap.extrude(cap.sketch(kRight, [](sketch::Sketch& s) { s.addCircle(0, 0, 3.0); }), 4.0);
    cap.extrude(cap.sketch(kRight, [](sketch::Sketch& s) { s.addCircle(0, 0, 5.0); }), 3.0, reversed);
    const QString capFile = a.part(QStringLiteral("vice-cap-screw"), cap);

    const QUuid baseC = a.component(baseFile, place(0, 0, 0), true);
    const QUuid jawC = a.component(jawFile, place(62, 20, 5, kY, 6.0));
    const QUuid screwC = a.component(screwFile, place(-8, 38, 4, kZ, 5.0));
    const QUuid handleC = a.component(handleFile, place(-12, 40, 6, kX, 6.0));
    const QUuid knob1 = a.component(knobFile, place(-6, 36, 60));
    const QUuid knob2 = a.component(knobFile, place(-6, 33, -62, kX, 180.0));
    const QUuid plate1 = a.component(plateFile, place(32, 22, 4, kZ, 4.0));
    const QUuid plate2 = a.component(plateFile, place(52, 28, -4, kY, 176.0));
    const QUuid cap1 = a.component(capFile, place(36, 42, 22, kY, 180.0));
    const QUuid cap2 = a.component(capFile, place(36, 38, -20, kY, 180.0));

    a.mate(MateType::Coincident, a.face(jawC, flat(kMinusY, 0.0), "jaw bottom"), a.face(baseC, flat(kY, 15.0), "base top"));
    a.mate(MateType::Coincident, a.face(jawC, flat(kZ, 30.0), "jaw side"), a.face(baseC, flat(kZ, 30.0), "base side"));
    a.mate(MateType::Concentric, a.face(screwC, round(6.0), "screw"), a.face(baseC, round(6.0), "screw bore"));
    a.mate(MateType::Coincident, a.face(screwC, flat(kX, 0.0), "screw head"), a.face(baseC, flat(kMinusX, 0.0), "base end"));
    a.mate(MateType::Concentric, a.face(handleC, round(3.0), "handle"), a.face(screwC, round(3.0), "cross hole"));
    a.mate(MateType::Concentric, a.face(knob1, round(5.0), "knob"), a.face(handleC, round(3.0), "handle"));
    a.mate(MateType::Coincident, a.face(knob1, flat(kMinusZ, 0.0), "knob base"), a.face(handleC, flat(kZ, 50.0), "handle end"));
    a.mate(MateType::Concentric, a.face(knob2, round(5.0), "knob"), a.face(handleC, round(3.0), "handle"));
    a.mate(MateType::Coincident, a.face(knob2, flat(kMinusZ, 0.0), "knob base"),
           a.face(handleC, flat(kMinusZ, 50.0), "handle end"));
    a.mate(MateType::Coincident, a.face(plate1, flat(kMinusX, 0.0), "plate back"), a.face(baseC, flat(kX, 25.0), "fixed jaw"));
    a.mate(MateType::Coincident, a.face(plate1, flat(kY, 30.0), "plate top"), a.face(baseC, flat(kY, 55.0), "fixed jaw top"));
    a.mate(MateType::Coincident, a.face(plate1, flat(kZ, 30.0), "plate side"), a.face(baseC, flat(kZ, 30.0), "base side"));
    a.mate(MateType::Coincident, a.face(plate2, flat(kMinusX, 0.0), "plate back"), a.face(jawC, flat(kMinusX, 0.0), "jaw face"));
    a.mate(MateType::Coincident, a.face(plate2, flat(kY, 30.0), "plate top"), a.face(jawC, flat(kY, 40.0), "jaw top"));
    a.mate(MateType::Coincident, a.face(plate2, flat(kMinusZ, 30.0), "plate side"), a.face(jawC, flat(kZ, 30.0), "jaw side"));
    const Where plusZ = [](const gp_Pnt& p) { return p.Z() > 0.0; };
    const Where minusZ = [](const gp_Pnt& p) { return p.Z() < 0.0; };
    a.mate(MateType::Concentric, a.face(cap1, round(3.0), "cap screw"), a.face(plate1, round(3.0, plusZ), "plate hole"));
    a.mate(MateType::Coincident, a.face(cap1, flat(kX, 0.0), "cap head"), a.face(plate1, flat(kX, 4.0), "plate front"));
    a.mate(MateType::Concentric, a.face(cap2, round(3.0), "cap screw"), a.face(plate1, round(3.0, minusZ), "plate hole"));
    a.mate(MateType::Coincident, a.face(cap2, flat(kX, 0.0), "cap head"), a.face(plate1, flat(kX, 4.0), "plate front"));
    if (driven) {
        a.mate(MateType::Screw, a.face(screwC, round(6.0), "screw"), a.face(jawC, round(6.0), "jaw bore"), 1.75); // M12
    }
    return a.finish();
}

QStringList tutorialParts(const QString& folder) {
    PartBuilder plate; // standing up, its hole along Z
    plate.extrude(plate.sketch(kFront, [](sketch::Sketch& s) { sketch::addRectangle(s, P2{-40, -25}, P2{40, 25}); }), 10.0);
    plate.cut(plate.sketch(kFront, [](sketch::Sketch& s) { s.addCircle(0, 0, 6.0); }), 10.0, doc::EndCondition::ThroughAll);
    PartBuilder pin; // its head in front: it goes into the plate without being turned round
    pin.extrude(pin.sketch(kFront, [](sketch::Sketch& s) { s.addCircle(0, 0, 10.0); }), 5.0);
    pin.extrude(pin.sketch(kFront, [](sketch::Sketch& s) { s.addCircle(0, 0, 6.0); }), 30.0, reversed);
    QStringList files;
    if (!QDir().mkpath(folder)) {
        return files;
    }
    for (auto& [name, builder] : {std::pair(QStringLiteral("plate"), &plate), std::pair(QStringLiteral("pin"), &pin)}) {
        const QString path = QDir(folder).filePath(name + QStringLiteral(".blpart"));
        if (!QFileInfo::exists(path)) {
            doc::rebuild(builder->m);
            if (!doc::savePart(builder->m, path, nullptr, doc::thumbnailOf(builder->m))) {
                return {};
            }
        }
        files << path;
    }
    return files;
}

BenchAssembly largeAssembly(const QString& folder, int count) {
    AssemblyBuilder a(folder);

    PartBuilder plate; // 20 x 20 x 5 with an 8 mm hole in the middle
    plate.extrude(plate.sketch(kTop,
                               [](sketch::Sketch& s) {
                                   sketch::addRectangle(s, P2{0, -20}, P2{20, 0});
                                   s.addCircle(10, -10, 4.0);
                               }),
                  5.0);
    const QString plateFile = a.part(QStringLiteral("grid-plate"), plate);

    PartBuilder pin; // 8 mm, 15 long, along Y
    pin.extrude(pin.sketch(kTop, [](sketch::Sketch& s) { s.addCircle(0, 0, 4.0); }), 15.0);
    const QString pinFile = a.part(QStringLiteral("grid-pin"), pin);

    // Plates in a row along X (each placed by mates on the assembly's planes), a pin in each.
    MateRef front{.kind = MateRef::Kind::Plane, .plane = kFront};
    MateRef top{.kind = MateRef::Kind::Plane, .plane = kTop};
    MateRef right{.kind = MateRef::Kind::Plane, .plane = kRight};
    const int pairs = std::max(1, count / 2);
    std::vector<std::pair<QUuid, QUuid>> made;
    for (int i = 0; i < pairs; ++i) {
        const double x = 25.0 * i;
        const QUuid p = a.component(plateFile, i == 0 ? place(0, 0, 0) : place(x + 1.0, 0.5, -0.5, kY, 2.0), i == 0);
        const QUuid q = a.component(pinFile, place(x + 12.0, 3.0, 9.0, kX, 3.0));
        made.emplace_back(p, q);
    }
    for (int i = 0; i < pairs; ++i) {
        const auto [p, q] = made[static_cast<size_t>(i)];
        if (i > 0) {
            a.mate(MateType::Coincident, a.face(p, flat(kMinusY, 0.0), "plate bottom"), top);
            a.mate(MateType::Coincident, a.face(p, flat(kMinusZ, 0.0), "plate front"), front);
            a.mate(MateType::Distance, a.face(p, flat(kMinusX, 0.0), "plate side"), right, 25.0 * i);
        }
        a.mate(MateType::Concentric, a.face(q, round(4.0), "pin"), a.face(p, round(4.0), "plate hole"));
        a.mate(MateType::Coincident, a.face(q, flat(kMinusY, 0.0), "pin end"), a.face(p, flat(kMinusY, 0.0), "plate bottom"));
    }
    return a.finish();
}

} // namespace bl::bench
