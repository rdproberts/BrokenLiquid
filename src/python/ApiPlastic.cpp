#include "python/Api.h"

namespace bl::python {
namespace {

using Kind = doc::PlasticKind;

doc::Feature plastic(const PyPart& part, Kind kind, const PyFace& face) {
    if (!(face.document == part)) {
        throw Error("Choose a face from this part.");
    }
    doc::Feature f;
    f.type = doc::FeatureType::Plastic;
    f.plastic.kind = kind;
    f.plastic.face = face.ref;
    return f;
}

QUuid target(const PyPart& part, const PyBody& body) {
    if (!(body.part == part)) {
        throw Error("Choose a body from this part.");
    }
    return body.get().id;
}

std::array<double, 2> position(const py::handle& value, const Units& units) {
    const auto xy = value.cast<py::sequence>();
    if (py::len(xy) != 2) {
        throw Error("Give a position as (x, y) in the face's sketch plane.");
    }
    return {lengthOf(xy[0], units), lengthOf(xy[1], units)};
}

} // namespace

void definePlastic(py::class_<PyPart, PyDocument>& cls,
                   PyFeature (*add)(const PyPart&, doc::Feature, const std::string&)) {
    using namespace py::literals;
    cls.def("lip_groove",
        [add](const PyPart& part, const PyFace& face, const py::object& edges, py::object width,
              py::object height, py::object mate, py::object clearance, bool outside, bool grooveOnly,
              const std::string& name) {
            auto f = plastic(part, Kind::Lip, face);
            auto& p = f.plastic;
            const auto picks = py::isinstance<PyEdge>(edges) ? std::vector{edges.cast<PyEdge>()}
                                                             : edges.cast<std::vector<PyEdge>>();
            for (const auto& e : picks) {
                if (!(e.document == part) || e.owner != face.owner) {
                    throw Error("Choose edges on the same body as the parting face.");
                }
                p.edges.push_back(e.ref());
            }
            if (!mate.is_none()) {
                if (grooveOnly) {
                    throw Error("Omit mate to cut just the groove on the picked face.");
                }
                p.target = target(part, mate.cast<PyBody>());
                p.mode = kernel::LipMode::Pair;
            } else if (grooveOnly) {
                p.mode = kernel::LipMode::GrooveOnly;
            }
            p.width = lengthOf(width, part.get().units());
            p.height = lengthOf(height, part.get().units());
            p.clearance = lengthOf(clearance, part.get().units());
            p.outside = outside;
            return add(part, f, name);
        }, "face"_a, "edges"_a, "width"_a, "height"_a, py::kw_only(), "mate"_a = py::none(),
        "clearance"_a = .2, "outside"_a = false, "groove_only"_a = false, "name"_a = "",
        "Raise a lip along joined edges and optionally cut the mating body. The outside lip is flush, "
        "the inside lip inset by one width. Use groove_only on a single body to cut into the face.")
    .def("snap_hook",
        [add](const PyPart& part, const PyFace& face, py::object at, py::object direction, py::object length,
              py::object width, py::object root, py::object tip, py::object depth, py::object angle,
              const std::string& name) {
            auto f = plastic(part, Kind::Hook, face);
            auto& p = f.plastic;
            const auto u = part.get().units();
            p.positions.push_back(position(at, u));
            p.direction = degreesOf(direction);
            p.length = lengthOf(length, u);
            p.width = lengthOf(width, u);
            p.root = lengthOf(root, u);
            p.tip = lengthOf(tip, u);
            p.catchDepth = lengthOf(depth, u);
            p.catchAngle = degreesOf(angle);
            return add(part, f, name);
        }, "face"_a, "at"_a, "direction"_a = 0., py::kw_only(), "length"_a = 12., "width"_a = 5.,
        "root_thickness"_a = 2., "tip_thickness"_a = 1., "catch_depth"_a = 1.5, "catch_angle"_a = 45.,
        "name"_a = "", "Place a tapered hook at (x, y) on a flat face. Direction is the catch angle "
        "from the face X axis in degrees. Catch_angle is the entry ramp angle above the face.")
    .def("snap_hook_groove",
        [add](const PyPart& part, const PyFeature& hook, const PyBody& body, py::object clearance,
              const std::string& name) {
            if (!(part == hook.part) || hook.get().type != doc::FeatureType::Plastic ||
                hook.get().plastic.kind != Kind::Hook) {
                throw Error("Choose a snap hook from this part.");
            }
            doc::Feature f;
            f.type = doc::FeatureType::Plastic;
            f.plastic.kind = Kind::Groove;
            f.plastic.target = target(part, body);
            f.plastic.hook = hook.id;
            f.plastic.clearance = lengthOf(clearance, part.get().units());
            return add(part, f, name);
        }, "hook"_a, "body"_a, "clearance"_a = .2, py::kw_only(), "name"_a = "",
        "Cut a pocket around the hook in a mating body. Clearance is measured normal to its sides.")
    .def("mounting_boss",
        [add](const PyPart& part, const PyFace& face, const py::object& positions, const py::object& sketch,
              const std::string& size, bool pin, py::object diameter, py::object height, py::object draft,
              py::object fillet, py::object pinHeight, int ribs, py::object thickness, py::object ribHeight,
              py::object ribLength, bool toWalls, py::object direction, const std::string& name) {
            auto f = plastic(part, Kind::Boss, face);
            auto& p = f.plastic;
            const auto u = part.get().units();
            if (sketch.is_none() == positions.is_none()) {
                throw Error("Give positions or a sketch of points on the face.");
            }
            if (sketch.is_none()) {
                for (const auto at : positions.cast<py::iterable>()) {
                    p.positions.push_back(position(at, u));
                }
            } else {
                const auto sk = sketch.cast<PySketch>();
                if (!(sk.part == part)) {
                    throw Error("Choose a sketch from this part.");
                }
                p.sketch = sk.get().id;
            }
            p.size = q(size);
            p.pin = pin;
            p.diameter = lengthOf(diameter, u);
            p.height = lengthOf(height, u);
            p.draft = degreesOf(draft);
            p.fillet = lengthOf(fillet, u);
            p.pinHeight = lengthOf(pinHeight, u);
            p.ribs = ribs;
            p.ribThickness = lengthOf(thickness, u);
            p.ribHeight = lengthOf(ribHeight, u);
            p.ribLength = lengthOf(ribLength, u);
            p.toWalls = toWalls;
            p.direction = degreesOf(direction);
            return add(part, f, name);
        }, "face"_a, "positions"_a = py::none(), py::kw_only(), "sketch"_a = py::none(), "size"_a = "M3",
        "pin"_a = false, "diameter"_a = 8., "height"_a = 8., "draft"_a = 1., "fillet"_a = .5,
        "pin_height"_a = 3., "ribs"_a = 0, "rib_thickness"_a = 1., "rib_height"_a = 4.,
        "rib_length"_a = 5., "to_walls"_a = false, "direction"_a = 0., "name"_a = "",
        "Add drafted bosses at face positions or sketch points. Size selects a clearance hole or nominal pin. "
        "Ribs run radially from direction in degrees, by rib_length or to the first wall.");
}

} // namespace bl::python
