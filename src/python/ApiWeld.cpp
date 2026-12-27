#include "python/Api.h"

#include "doc/Weld.h"

namespace bl::python {
namespace {

doc::Feature plate(const PyPart& part, const PyBody& body, doc::WeldKind kind) {
    if (!(part == body.part) || !body.get().stock) {
        throw Error("Choose a structural member of this part.");
    }
    doc::Feature f;
    f.type = doc::FeatureType::Weld;
    f.weld.kind = kind;
    f.weld.member = body.id;
    return f;
}

kernel::StockSection section(const py::object& profile) {
    const auto name = py::str(profile).cast<std::string>();
    for (const auto& s : doc::sections()) {
        if (s.name == name) {
            return s;
        }
    }
    try {
        return doc::readSection(pathOf(profile));
    } catch (const std::exception&) {
        throw Error("Choose a name from profiles() or a saved profile file.");
    }
}

} // namespace

void defineWeld(py::class_<PyPart, PyDocument>& cls,
                PyFeature (*add)(const PyPart&, doc::Feature, const std::string&)) {
    using namespace py::literals;
    cls.def("profiles", [](const PyPart&) {
        std::vector<std::string> names;
        for (const auto& s : doc::sections()) {
            names.push_back(s.name);
        }
        return names;
    }, "Names of the built-in metric and inch structural sections.")
    .def("save_profile", [](const PyPart& part, const PySketch& sk, const py::object& file) {
        if (!(sk.part == part)) {
            throw Error("Choose a section sketch from this part.");
        }
        try {
            doc::saveSection(sk.get(), outputPath(file));
        } catch (const std::exception& e) {
            throw Error(e.what());
        }
    }, "sketch"_a, "file"_a, "Save a closed section sketch as a .blprofile file. Its origin locates the section.")
    .def("structural_member", [add](const PyPart& part, const py::object& paths, const py::object& profile,
                                    const std::string& corner, const py::object& gap, const py::object& angle,
                                    const py::sequence& at, bool rounded, const std::string& name) {
        doc::Feature f;
        f.type = doc::FeatureType::Weld;
        auto& p = f.weld;
        const auto sketches = py::isinstance<PySketch>(paths) ? std::vector{paths.cast<PySketch>()}
                                                             : paths.cast<std::vector<PySketch>>();
        for (const auto& sk : sketches) {
            if (!(sk.part == part)) {
                throw Error("Choose paths from this part.");
            }
            sk.get();
            p.paths.push_back(sk.id);
        }
        p.section = section(profile);
        if (!rounded) {
            p.section = doc::withCorners(p.section, false);
        }
        if (corner == "first") {
            p.joint = kernel::JointStyle::First;
        } else if (corner == "second") {
            p.joint = kernel::JointStyle::Second;
        } else if (corner == "separate") {
            p.joint = kernel::JointStyle::Separate;
        } else if (corner != "mitre") {
            throw Error("Choose mitre, first, second or separate for the corners.");
        }
        if (at.size() != 2) {
            throw Error("Give the locating point as (x, y) on the section.");
        }
        p.x = lengthOf(at[0], part.get().units());
        p.y = lengthOf(at[1], part.get().units());
        p.angle = degreesOf(angle);
        p.gap = lengthOf(gap, part.get().units());
        return add(part, std::move(f), name);
    }, "paths"_a, "profile"_a, py::kw_only(), "corner"_a = "mitre", "gap"_a = 0., "angle"_a = 0.,
       "at"_a = py::make_tuple(0, 0), "rounded"_a = true, "name"_a = "",
       "Make one member per line or arc of one or more sketches. Use a profile name or file. "
       "Straight corners take mitre, first or second through, or separate. Locate at a section point and turn in degrees. "
       "Tubes and rolled sections have the rounded corners they have in reality; rounded=False makes them sharp.")
    .def("trim_extend", [add](const PyPart& part, const PyBody& member, const py::object& to, bool start,
                              const py::object& gap, const std::string& name) {
        auto f = plate(part, member, doc::WeldKind::Trim);
        if (py::isinstance<PyFace>(to)) {
            const auto face = to.cast<PyFace>();
            if (!(face.document == part) || face.owner == member.id) {
                throw Error("Choose a face on another body of this part.");
            }
            f.weld.face = face.ref;
        } else if (py::isinstance<PyBody>(to)) {
            f.weld.other = plate(part, to.cast<PyBody>(), doc::WeldKind::Trim).weld.member;
        } else {
            throw Error("Trim to a member or a flat face.");
        }
        f.weld.start = start;
        f.weld.gap = lengthOf(gap, part.get().units());
        return add(part, std::move(f), name);
    }, "member"_a, "to"_a, py::kw_only(), "start"_a = false, "gap"_a = 0., "name"_a = "",
       "Trim or extend the end of a straight member to another member or flat face, leaving a weld gap.")
    .def("end_cap", [add](const PyPart& part, const PyBody& member, const py::object& thickness, bool start,
                          const py::object& inset, const py::object& chamfer, const std::string& name) {
        auto f = plate(part, member, doc::WeldKind::Cap);
        const auto units = part.get().units();
        f.weld.start = start;
        f.weld.thickness = lengthOf(thickness, units);
        f.weld.inset = lengthOf(inset, units);
        f.weld.chamfer = lengthOf(chamfer, units);
        return add(part, std::move(f), name);
    }, "member"_a, "thickness"_a, py::kw_only(), "start"_a = false, "inset"_a = 0., "chamfer"_a = 0.,
       "name"_a = "", "Cap an open end of a hollow member with a separate plate: a tube, a pipe or a section drawn with an "
       "opening. `inset`, less than the wall, is measured from the outside edges; `chamfer` cuts square corners.")
    .def("gusset", [add](const PyPart& part, const PyBody& first, const PyBody& second, const py::object& size,
                         const py::object& thickness, const py::object& position, const py::object& clip,
                         const std::string& name) {
        auto f = plate(part, first, doc::WeldKind::Gusset);
        f.weld.other = plate(part, second, doc::WeldKind::Gusset).weld.member;
        const auto units = part.get().units();
        f.weld.size = lengthOf(size, units);
        f.weld.thickness = lengthOf(thickness, units);
        f.weld.position = lengthOf(position, units);
        f.weld.chamfer = lengthOf(clip, units);
        return add(part, std::move(f), name);
    }, "first"_a, "second"_a, "size"_a, "thickness"_a, py::kw_only(), "position"_a = 0., "clip"_a = 0.,
       "name"_a = "", "Add a triangular gusset between two members. Clip both tips for a polygon.")
    .def("cut_list", [](const PyPart& part) {
        py::list rows;
        for (const auto& r : doc::cutList(part.part().model())) {
            rows.append(py::dict("profile"_a=u8(r.profile), "length"_a=r.length, "angle1"_a=r.angle1,
                                 "angle2"_a=r.angle2, "count"_a=r.count,
                                 "cuts"_a=u8(r.cuts.isEmpty() ? QStringLiteral("square") : r.cuts)));
        }
        return rows;
    }, "Group structural members by section, stock length in mm and end angles from square in degrees. 'cuts' says how "
       "the two ends lie to each other: 'parallel' (the piece is a parallelogram), 'opposed' (a trapezium), 'turned' "
       "(cut over different sides), 'one end' or 'square'; 'across 40' is the size of the section that the angle is "
       "seen on, and the second hand of a piece that has two is 'mirrored'.");
}

} // namespace bl::python
