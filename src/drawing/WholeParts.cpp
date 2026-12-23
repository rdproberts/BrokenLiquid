#include "drawing/WholeParts.h"

#include "assembly/StandardParts.h"

#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepGProp.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <NCollection_DataMap.hxx>
#include <OSD_Parallel.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <gp_Ax1.hxx>
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Sphere.hxx>
#include <gp_Torus.hxx>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>

namespace bl::drawing {
namespace {

struct Turned {
    gp_Ax1 axis;
    double area = 0.0;   // of the faces that go round it
    double radius = 0.0; // of the widest cylinder
};

// The axis most of a body's curved faces go round; nothing if it has none.
std::optional<Turned> turnedAxis(const TopoDS_Shape& shape) {
    std::vector<Turned> all;
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        const BRepAdaptor_Surface s(TopoDS::Face(it.Current()));
        gp_Ax1 axis;
        double radius = 0.0;
        switch (s.GetType()) {
        case GeomAbs_Cylinder:
            axis = s.Cylinder().Axis();
            radius = s.Cylinder().Radius();
            break;
        case GeomAbs_Cone: axis = s.Cone().Axis(); break;
        case GeomAbs_Torus: axis = s.Torus().Axis(); break;
        default: continue;
        }
        GProp_GProps props;
        BRepGProp::SurfaceProperties(it.Current(), props);
        auto same = std::ranges::find_if(all, [&](const Turned& t) {
            return t.axis.IsCoaxial(axis, 1e-6, 1e-5) || t.axis.IsCoaxial(axis.Reversed(), 1e-6, 1e-5);
        });
        if (same == all.end()) {
            all.push_back({axis, 0.0, 0.0});
            same = std::prev(all.end());
        }
        same->area += std::abs(props.Mass());
        same->radius = std::max(same->radius, radius);
    }
    const auto best = std::ranges::max_element(all, {}, &Turned::area);
    return best == all.end() ? std::nullopt : std::optional(*best);
}

// The axis of a long bar, round for the most part and solid along the middle. A drilled end or a keyway still leaves
// it one; a tube or a disc is none.
std::optional<gp_Ax1> shaftAxis(const TopoDS_Shape& shape) {
    const std::optional<Turned> turned = turnedAxis(shape);
    if (!turned) {
        return std::nullopt;
    }
    GProp_GProps solid, skin;
    BRepGProp::VolumeProperties(shape, solid);
    BRepGProp::SurfaceProperties(shape, skin);
    // Its box along the axis.
    gp_Trsf upright;
    upright.SetTransformation(gp_Ax3(turned->axis.Location(), turned->axis.Direction()));
    Bnd_Box box;
    BRepBndLib::AddOptimal(shape.Moved(TopLoc_Location(upright)), box, false, false);
    if (box.IsVoid() || solid.Mass() <= 0.0) {
        return std::nullopt;
    }
    const double low = box.CornerMin().Z(), length = box.CornerMax().Z() - low;
    const double across = std::sqrt(4.0 * solid.Mass() / (std::numbers::pi * std::max(length, 1e-9)));
    double flat = 0.0; // the ends and shoulders are part of a turned shape too
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        const BRepAdaptor_Surface s(TopoDS::Face(it.Current()));
        if (s.GetType() == GeomAbs_Plane && s.Plane().Axis().IsParallel(turned->axis, 1e-6)) {
            GProp_GProps props;
            BRepGProp::SurfaceProperties(it.Current(), props);
            flat += std::abs(props.Mass());
        }
    }
    if (length < 2.5 * across || turned->area + flat < 0.7 * skin.Mass()) {
        return std::nullopt;
    }
    BRepClass3d_SolidClassifier in(shape);
    int inside = 0;
    constexpr int kPlaces = 9;
    for (int i = 0; i < kPlaces; ++i) {
        in.Perform(turned->axis.Location().Translated(gp_Vec(turned->axis.Direction()) * (low + length * (i + 0.5) / kPlaces)), 1e-6);
        inside += in.State() == TopAbs_IN ? 1 : 0;
    }
    return inside * 3 >= kPlaces * 2 ? std::optional(turned->axis) : std::nullopt;
}

// The component a body belongs to, from "<component>|<component inside it>|...|<face>".
const assembly::Component* componentOf(const assembly::AssemblyModel& assembly, const kernel::NamedShape& body) {
    const assembly::Component* found = nullptr;
    if (body.faces.empty()) {
        return found;
    }
    const std::string& name = body.faces.front().second;
    const assembly::AssemblyModel* in = &assembly;
    for (size_t from = 0, bar = 0; in && (bar = name.find('|', from)) != std::string::npos; from = bar + 1) {
        const assembly::Component* c = in->component(QUuid::fromString(QString::fromStdString(name.substr(from, bar - from))));
        if (!c) {
            break;
        }
        found = c;
        in = c->assembly.get();
    }
    return found;
}

// A screw, nut, washer or pin from the standard parts, whose axis is Z.
bool isFastener(const assembly::Component* c) {
    if (!c || !c->part) {
        return false;
    }
    for (const doc::CustomProperty& p : c->part->properties) {
        if (p.name.compare(QLatin1String("Part number"), Qt::CaseInsensitive) != 0) {
            continue;
        }
        for (const assembly::StandardFamily& f : assembly::standardFamilies()) {
            if (f.kind != assembly::StandardKind::BallBearing && p.value.startsWith(f.id + QLatin1Char(' '))) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

std::vector<char> leftWhole(const assembly::AssemblyModel& assembly, const std::vector<kernel::NamedShape>& bodies, const gp_Pln& plane) {
    std::vector<char> out(bodies.size(), 0);
    // Copies of a part share its shape: looked at once each.
    struct Kind {
        TopoDS_Shape shape;
        bool fastener = false;
        std::optional<gp_Ax1> axis;
    };
    std::vector<Kind> kinds;
    std::vector<int> of(bodies.size(), -1);
    NCollection_DataMap<TopoDS_Shape, int, TopTools_ShapeMapHasher> known;
    for (size_t i = 0; i < bodies.size(); ++i) {
        if (bodies[i].isNull()) {
            continue;
        }
        const TopoDS_Shape own = bodies[i].shape.Located(TopLoc_Location());
        if (const int* same = known.Seek(own)) {
            of[i] = *same;
            continue;
        }
        of[i] = static_cast<int>(kinds.size());
        known.Bind(own, of[i]);
        kinds.push_back({own, isFastener(componentOf(assembly, bodies[i])), std::nullopt});
    }
    OSD_Parallel::For(0, static_cast<int>(kinds.size()), [&kinds](int i) {
        Kind& k = kinds[static_cast<size_t>(i)];
        try {
            if (k.fastener) {
                const std::optional<Turned> t = turnedAxis(k.shape);
                k.axis = t ? std::optional(t->axis) : std::nullopt;
            } else {
                k.axis = shaftAxis(k.shape);
            }
        } catch (const Standard_Failure&) {
            k.axis.reset();
        }
    });
    for (size_t i = 0; i < bodies.size(); ++i) {
        if (of[i] >= 0 && kinds[static_cast<size_t>(of[i])].axis) {
            const gp_Ax1 axis = kinds[static_cast<size_t>(of[i])].axis->Transformed(bodies[i].shape.Location().Transformation());
            out[i] = std::abs(axis.Direction().Dot(plane.Axis().Direction())) < 0.02 ? 1 : 0;
        }
    }
    return out;
}

} // namespace bl::drawing
