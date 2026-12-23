#include "python/Api.h"

#include "kernel/Analysis.h"
#include "kernel/Measure.h"

#include <Standard_Failure.hxx>

namespace bl::python {
namespace {

template <typename F>
auto measure(F fn) {
    try {
        return fn();
    } catch (const Standard_Failure&) {
        throw Error("The geometry could not be measured.");
    } catch (const std::exception& e) {
        throw Error(e.what());
    }
}

const doc::Body& bodyOf(const PyPart& part, const PyBody& b) {
    if (!(part == b.part)) {
        throw Error("Choose a body of this part.");
    }
    return b.get();
}

TopoDS_Shape shapeOf(const PyPart& part, const py::object& item) {
    if (py::isinstance<PyBody>(item)) {
        return bodyOf(part, item.cast<PyBody>()).shape;
    }
    if (py::isinstance<PyFace>(item)) {
        const auto f = item.cast<PyFace>();
        if (f.document == part) {
            return f.shape;
        }
    }
    if (py::isinstance<PyEdge>(item)) {
        const auto e = item.cast<PyEdge>();
        if (e.document == part) {
            return e.shape;
        }
    }
    throw Error("Choose a body, face or edge of this part.");
}

std::optional<doc::SectionSpec> sectionOn(const PyPart& p, const py::object& on) {
    doc::SectionSpec spec;
    if (py::isinstance<py::str>(on)) {
        const auto name = q(on.cast<std::string>()).trimmed().toLower();
        if (name == QLatin1String("front")) {
            return spec;
        }
        if (name == QLatin1String("top")) {
            spec.reference = doc::SectionSpec::Top;
            return spec;
        }
        if (name == QLatin1String("right")) {
            spec.reference = doc::SectionSpec::Right;
            return spec;
        }
    } else if (py::isinstance<PyFace>(on)) {
        if (const auto plane = kernel::planeOfFace(shapeOf(p, on))) {
            return doc::SectionSpec{doc::SectionSpec::Face, *plane};
        }
    } else if (py::isinstance<PyFeature>(on)) {
        const auto f = on.cast<PyFeature>();
        for (const auto& plane : p.part().model().planes) {
            if (f.part == p && f.id == plane.id) {
                return doc::SectionSpec{doc::SectionSpec::Face, gp_Pln(plane.axes)};
            }
        }
    }
    return std::nullopt;
}

gp_Dir pullDirection(const PyPart& p, const py::object& direction) {
    if (auto section = sectionOn(p, direction)) {
        return section->basePlane().Axis().Direction();
    }
    if (py::isinstance<PyFeature>(direction)) {
        const auto f = direction.cast<PyFeature>();
        for (const auto& axis : p.part().model().axes) {
            if (p == f.part && axis.id == f.id) {
                return axis.axis.Direction();
            }
        }
    }
    if (py::isinstance<py::str>(direction) || py::isinstance<py::sequence>(direction)) {
        return directionOf(direction);
    }
    throw Error("Choose an axis, plane, flat face or direction.");
}

py::dict stats(const kernel::Field& field) {
    using namespace py::literals;
    return py::dict("min"_a = field.minimum, "max"_a = field.maximum, "mean"_a = field.mean, "rms"_a = field.rms);
}

py::dict sectionInfo(const doc::SectionSpec& spec) {
    using namespace py::literals;
    const auto plane = spec.basePlane();
    return py::dict("origin"_a = tupleOf(plane.Location().XYZ()), "normal"_a = tupleOf(plane.Axis().Direction().XYZ()),
                    "offset"_a = spec.offset, "flip"_a = spec.flip, "cap"_a = spec.cap);
}

} // namespace

void defineAnalysis(py::class_<PyPart, PyDocument>& part) {
    using namespace py::literals;
    part.def("minimum_distance", [](const PyPart& p, const py::object& a, const py::object& b) {
        const auto pair = kernel::measurePair(shapeOf(p, a), shapeOf(p, b));
        if (!pair.valid) {
            throw Error("The closest points could not be found.");
        }
        return py::dict("distance"_a = pair.distance, "first"_a = tupleOf(pair.p1.XYZ()),
                        "second"_a = tupleOf(pair.p2.XYZ()));
    }, "first"_a, "second"_a, "Minimum distance and closest points first and second on bodies, faces or edges, in mm.")
    .def("curvature", [](const PyPart& p, const PyFace& face, double u, double v) {
        if (!(p == face.document)) {
            throw Error("Choose a face of this part.");
        }
        const auto c = measure([&] { return kernel::curvatureAt(face.shape, u, v); });
        return py::dict("minimum"_a = c.minimum, "maximum"_a = c.maximum, "mean"_a = c.mean(),
                        "gaussian"_a = c.gaussian());
    }, "face"_a, "u"_a, "v"_a, "Principal, mean and Gaussian curvature at surface parameters u and v. Convex is positive.")
    .def("curvature_map", [](const PyPart& p, const py::object& item, const std::string& mode) {
        using Kind = kernel::CurvatureKind;
        const auto kind = mode == "mean" ? Kind::Mean : mode == "gaussian" ? Kind::Gaussian
                        : mode == "minimum" ? Kind::Minimum : mode == "maximum" ? Kind::Maximum
                        : throw Error("Use mean, gaussian, minimum or maximum.");
        const auto shape = shapeOf(p, item);
        return stats(measure([&] { return kernel::curvatureMap(shape, kind); }));
    }, "shape"_a, "kind"_a = "mean", "Sample mean, gaussian, minimum or maximum curvature on a face or body. Returns min, max, mean and rms.")
    .def("curvature_comb", [](const PyPart& p, const PyEdge& edge, int count) {
        if (!(p == edge.document)) {
            throw Error("Choose an edge of this part.");
        }
        py::list out;
        for (const auto& t : measure([&] { return kernel::curvatureComb(edge.shape, count); })) {
            out.append(py::make_tuple(tupleOf(t.point.XYZ()), tupleOf(t.curvature.XYZ())));
        }
        return out;
    }, "edge"_a, "samples"_a = 32, "Pairs of points (mm) and curvature vectors (1/mm) at equal distances along an edge.")
    .def("draft_analysis", [](const PyPart& p, const PyBody& item, const py::object& pull, const py::object& angle) {
        const auto& body = bodyOf(p, item);
        const auto dir = pullDirection(p, pull);
        const double degrees = degreesOf(angle);
        const auto groups = measure([&] { return kernel::draftAnalysis(body.shape, dir, degrees); });
        const char* names[] = {"positive", "negative", "insufficient", "straddling"};
        py::dict result;
        for (size_t i = 0; i < groups.size(); ++i) {
            py::list faces;
            for (const auto& f : groups[i]) {
                faces.append(kernel::referenceTo(body.named, f).name);
            }
            result[names[i]] = faces;
        }
        return result;
    }, "body"_a, "pull"_a = "Z", "angle"_a = 3.0, "Group face names by draft in degrees along an axis, direction, plane normal or flat face normal.")
    .def("deviation", [](const PyPart& p, const PyBody& source, const PyBody& target, bool sides) {
        const auto& a = bodyOf(p, source);
        const auto& b = bodyOf(p, target);
        return stats(measure([&] { return kernel::deviation(a.shape, b.shape, sides); }));
    }, "source"_a, "target"_a, py::kw_only(), "signed"_a = false,
       "Sample the distance from source to the surface of target in mm. Returns min, max, area-weighted mean and rms. "
       "signed=True makes what lies inside the target negative, so min is the deepest and max the proudest place.")
    .def("save_section", [](const PyPart& p, const std::string& name, const py::object& on,
                            const py::object& offset, bool flip, bool cap) {
        const auto key = q(name).trimmed();
        auto spec = sectionOn(p, on);
        if (!spec || key.isEmpty()) {
            throw Error("Give a section name and a plane or flat face.");
        }
        spec->offset = lengthOf(offset, p.get().units());
        spec->flip = flip;
        spec->cap = cap;
        p.part().transact(QStringLiteral("Save section"), [&](doc::PartModel& m) {
            m.sections.insert(key, *spec);
            return true;
        });
    }, "name"_a, "on"_a = "Front", "offset"_a = 0.0, py::kw_only(), "flip"_a = false, "cap"_a = true,
       "Save or update a named section at a plane or flat face with a signed offset in mm.")
    .def("section_views", [](const PyPart& p) {
        py::dict result;
        const auto& sections = p.part().model().sections;
        for (auto it = sections.cbegin(); it != sections.cend(); ++it) {
            result[py::str(u8(it.key()))] = sectionInfo(it.value());
        }
        return result;
    }, "Saved section settings keyed by name.")
    .def("show_section", [](const PyPart& p, const py::object& name) {
        std::optional<doc::SectionSpec> spec;
        if (!name.is_none()) {
            const auto& sections = p.part().model().sections;
            const auto it = sections.constFind(q(name.cast<std::string>()).trimmed());
            if (it == sections.cend()) {
                throw Error("There is no section by that name.");
            }
            spec = it.value();
        }
        host().showSection(p.get(), spec);
        return spec ? sectionInfo(*spec) : py::dict();
    }, "name"_a = py::none(), "Return a saved section and show it in the window. Omit the name to clear the cut.")
    .def("delete_section", [](const PyPart& p, const std::string& name) {
        p.part().transact(QStringLiteral("Delete section"), [&](doc::PartModel& m) {
            if (!m.sections.remove(q(name).trimmed())) {
                throw Error("There is no section by that name.");
            }
            return true;
        });
    }, "name"_a, "Remove a saved section as one undo step.");
}

} // namespace bl::python
