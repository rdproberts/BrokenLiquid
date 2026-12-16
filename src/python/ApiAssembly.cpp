#include "python/Api.h"

#include "assembly/AssemblyExchange.h"
#include "assembly/Bom.h"
#include "assembly/Interference.h"
#include "assembly/Mass.h"
#include "assembly/MateGeometry.h"
#include "assembly/Urdf.h"
#include "doc/PartExchange.h"
#include "kernel/Export.h"
#include "kernel/StepAssembly.h"

#include <QDir>
#include <QFileInfo>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace bl::python {
namespace {

using namespace py::literals;

struct PyComponent {
    PyAssembly assembly;
    QUuid id;

    const assembly::Component& get() const {
        const assembly::Component* c = assembly.assembly().model().component(id);
        if (!c) {
            throw Error("The component has been deleted.");
        }
        return *c;
    }
    const doc::PartModel& part() const {
        const assembly::Component& c = get();
        if (!c.part) {
            fail(QStringLiteral("%1: %2").arg(c.name, c.message));
        }
        return *c.part;
    }
};

struct PyMate {
    PyAssembly assembly;
    QUuid id;

    const assembly::Mate& get() const {
        const assembly::Mate* m = assembly.assembly().model().mate(id);
        if (!m) {
            throw Error("The mate has been deleted.");
        }
        return *m;
    }
};

// One side of a mate that is a plane or the origin: component.plane("Front"), assembly.origin ...
struct PySide {
    PyAssembly assembly;
    assembly::MateRef ref;
};

void change(const PyAssembly& a, const QString& what, const std::function<void(assembly::AssemblyModel&)>& edit) {
    a.assembly().transact(what, [&edit](assembly::AssemblyModel& m) {
        edit(m);
        return true;
    });
}

void changeComponent(const PyComponent& c, const QString& what, const std::function<void(assembly::Component&)>& edit) {
    c.get();
    change(c.assembly, what, [&](assembly::AssemblyModel& m) { edit(*m.component(c.id)); });
}

PySide planeSide(const PyAssembly& a, const QUuid& component, const std::string& name) {
    PySide side{a, {}};
    side.ref.kind = assembly::MateRef::Kind::Plane;
    side.ref.component = component;
    const QString wanted = q(name).trimmed().toLower();
    const std::array<const char*, 3> names{"front", "top", "right"};
    for (size_t i = 0; i < names.size(); ++i) {
        if (wanted == QLatin1String(names[i]) || wanted == QLatin1String(names[i]) + QLatin1String(" plane")) {
            side.ref.plane = static_cast<int>(i);
            return side;
        }
    }
    throw Error("A plane is \"Front\", \"Top\" or \"Right\", not '" + name + "'.");
}

PySide originSide(const PyAssembly& a, const QUuid& component) {
    PySide side{a, {}};
    side.ref.kind = assembly::MateRef::Kind::Origin;
    side.ref.component = component;
    return side;
}

assembly::MateRef mateRef(const PyAssembly& a, const py::handle& value) {
    const auto own = [&a](const PyDocument& d) {
        if (d.base != a.base) {
            throw Error("That belongs to another document: take the faces from the assembly's components.");
        }
    };
    assembly::MateRef ref;
    if (py::isinstance<PyFace>(value)) {
        const auto f = value.cast<PyFace>();
        own(f.document);
        ref.kind = assembly::MateRef::Kind::Face;
        ref.component = f.owner;
        ref.face = f.ref;
    } else if (py::isinstance<PyEdge>(value)) {
        const auto e = value.cast<PyEdge>();
        own(e.document);
        ref.kind = assembly::MateRef::Kind::Edge;
        ref.component = e.owner;
        ref.edge = e.ref();
    } else if (py::isinstance<PySide>(value)) {
        const auto s = value.cast<PySide>();
        own(s.assembly);
        ref = s.ref;
    } else if (py::isinstance<PyComponent>(value)) {
        const auto c = value.cast<PyComponent>();
        own(c.assembly);
        ref.kind = assembly::MateRef::Kind::Component;
        ref.component = c.id;
    } else if (py::isinstance<py::str>(value)) {
        ref = planeSide(a, QUuid(), value.cast<std::string>()).ref;
    } else {
        throw py::type_error("a mate joins faces and edges of components, their plane() or origin, or planes of the assembly");
    }
    return ref;
}

PyMate addMate(const PyAssembly& a, const std::string& type, const py::object& first, const py::object& second,
               const py::object& value, const py::object& flip, const py::object& aligned, const std::string& name) {
    assembly::Mate mate;
    bool known = false;
    for (const assembly::MateType t :
         {assembly::MateType::Coincident, assembly::MateType::Parallel, assembly::MateType::Perpendicular,
          assembly::MateType::Tangent, assembly::MateType::Concentric, assembly::MateType::Distance, assembly::MateType::Angle,
          assembly::MateType::Lock}) {
        if (q(type).compare(QLatin1String(assembly::mateTypeName(t)), Qt::CaseInsensitive) == 0) {
            mate.type = t;
            known = true;
        }
    }
    if (!known) {
        throw Error("There is no mate '" + type + "': \"coincident\", \"parallel\", \"perpendicular\", \"tangent\", "
                    "\"concentric\", \"distance\", \"angle\" or \"lock\".");
    }
    assembly::AssemblyDocument& d = a.assembly();
    mate.refs = {mateRef(a, first), mateRef(a, second)};
    if (mate.refs[0].component == mate.refs[1].component) {
        throw Error("A mate joins two different components.");
    }
    if (mate.type == assembly::MateType::Lock) {
        for (assembly::MateRef& ref : mate.refs) {
            const QUuid component = ref.component;
            ref = {};
            ref.kind = assembly::MateRef::Kind::Component;
            ref.component = component;
        }
        const auto at = [&d](const assembly::MateRef& ref) {
            const assembly::Component* c = d.model().component(ref.component);
            return c ? c->placement.trsf() : gp_Trsf();
        };
        mate.lock = assembly::Placement::of(at(mate.refs[0]).Inverted() * at(mate.refs[1]));
    }
    if (mate.type == assembly::MateType::Distance) {
        mate.value = value.is_none() ? 0.0 : lengthOf(value, d.units());
    } else if (mate.type == assembly::MateType::Angle) {
        mate.value = value.is_none() ? 0.0 : degreesOf(value);
    } else if (!value.is_none()) {
        throw Error("Only distance and angle mates have a value.");
    }
    if (mate.value < 0.0) {
        throw Error("The value of a mate cannot be negative: use flip=True for the other side.");
    }
    if (mate.type != assembly::MateType::Lock) {
        assembly::orient(d.model(), mate);
    }
    if (!flip.is_none() && flip.cast<bool>()) {
        mate.flip = !mate.flip;
    }
    if (!aligned.is_none()) {
        mate.alignment = aligned.cast<bool>() ? assembly::Alignment::Aligned : assembly::Alignment::AntiAligned;
    }
    const bool changed = d.transact(QStringLiteral("New Mate"), [&](assembly::AssemblyModel& m) {
        mate.name = name.empty() ? assembly::mateName(m, mate.type) : q(name);
        m.mates.push_back(mate);
        return true;
    });
    const assembly::Mate& made = *d.model().mate(mate.id);
    if (made.state != assembly::MateState::Ok && made.state != assembly::MateState::Redundant) {
        const QString why = QStringLiteral("%1 (%2): %3")
                                .arg(made.name, QLatin1String(assembly::mateStateName(made.state)).toString().toLower(), made.message);
        if (changed) {
            d.undo();
        }
        fail(why);
    }
    return {a, mate.id};
}

PyComponent insert(const PyAssembly& a, const py::object& source, const py::object& at, const py::object& fixed) {
    assembly::AssemblyDocument& d = a.assembly();
    QString path;
    if (py::isinstance<PyDocument>(source)) {
        const doc::DocumentBase& other = source.cast<PyDocument&>().get();
        path = other.filePath();
        if (path.isEmpty() || other.isModified()) {
            fail(QStringLiteral("Save %1 first: an assembly uses files.").arg(other.title()));
        }
        path = QFileInfo(path).absoluteFilePath();
    } else {
        path = pathOf(source);
    }
    const assembly::PartCache::Opening own(d.cache(), d.filePath());
    const assembly::PartCache::Entry& entry = d.cache().get(path);
    if (!entry.part) {
        fail(entry.error);
    }
    assembly::Component c;
    c.file = path;
    c.fileId = entry.part->fileId;
    c.fixed = fixed.is_none() ? d.model().components.empty() : fixed.cast<bool>();
    if (!at.is_none()) {
        c.placement.position = pointOf(at).XYZ();
    }
    change(a, QStringLiteral("Insert Component"), [&](assembly::AssemblyModel& m) {
        c.name = assembly::componentName(m, path);
        m.components.push_back(c);
    });
    return {a, c.id};
}

template <class T, class Get>
std::vector<T> ofBodies(const PyComponent& c, Get&& get) {
    std::vector<T> all;
    const TopLoc_Location placed(c.get().placement.trsf());
    for (const doc::Body& b : c.part().bodies) {
        std::vector<T> some = get(b.named, placed);
        all.insert(all.end(), std::make_move_iterator(some.begin()), std::make_move_iterator(some.end()));
    }
    return all;
}

std::vector<PyFace> componentFaces(const PyComponent& c, const ShapeFilter& filter) {
    return ofBodies<PyFace>(c, [&](const kernel::NamedShape& body, const TopLoc_Location& placed) {
        return facesOf(c.assembly, c.id, body, placed, filter);
    });
}
std::vector<PyEdge> componentEdges(const PyComponent& c, const ShapeFilter& filter) {
    return ofBodies<PyEdge>(c, [&](const kernel::NamedShape& body, const TopLoc_Location& placed) {
        return edgesOf(c.assembly, c.id, body, placed, filter);
    });
}

void exportTo(const PyAssembly& a, const py::object& path, const std::string& quality) {
    const QString file = pathOf(path);
    if (QFileInfo(file).suffix().compare(QLatin1String("urdf"), Qt::CaseInsensitive) == 0) {
        const assembly::AssemblyDocument& d = a.assembly();
        const assembly::UrdfResult r = assembly::exportUrdf(d.model(), d.title(), file, qualityFrom(quality));
        if (!r.ok) {
            fail(r.error);
        }
        for (const QString& note : r.notes) {
            py::module_::import("warnings").attr("warn")(u8(note), py::arg("stacklevel") = 2);
        }
        return;
    }
    const std::optional<kernel::ExportFormat> format = kernel::exportFormatFor(file.toStdWString());
    if (!format) {
        throw Error("The file name has to end in .step, .iges, .brep, .stl, .obj, .glb, .3mf or .urdf.");
    }
    kernel::ExportOptions options;
    options.quality = qualityFrom(quality);
    const assembly::AssemblyDocument& d = a.assembly();
    const assembly::AssemblyExport whole =
        assembly::exportOf(d.model(), kernel::isMeshFormat(*format));
    if (whole.instances.empty()) {
        throw Error("The assembly has no visible components to export.");
    }
    const kernel::ExportResult r =
        kernel::exportAssembly(u8(d.title()), whole.parts, whole.instances, file.toStdWString(), *format, options);
    if (!r.ok) {
        throw Error(r.error);
    }
}

} // namespace

void defineAssembly(py::module_& m) {
    py::class_<PySide>(m, "Reference", "A standard plane or the origin, to mate to.");

    py::class_<PyComponent>(m, "Component", "A part or sub-assembly in an assembly.")
        .def_property(
            "name", [](const PyComponent& c) { return u8(c.get().name); },
            [](const PyComponent& c, const std::string& name) {
                changeComponent(c, QStringLiteral("Rename"), [&](assembly::Component& x) { x.name = q(name); });
            })
        .def_property_readonly("path", [](const PyComponent& c) { return u8(QDir::toNativeSeparators(c.get().file)); })
        .def_property(
            "position", [](const PyComponent& c) { return tupleOf(c.get().placement.position); },
            [](const PyComponent& c, const py::object& at) {
                const gp_XYZ to = pointOf(at).XYZ();
                changeComponent(c, QStringLiteral("Move Component"), [&](assembly::Component& x) { x.placement.position = to; });
            },
            "Where its part's origin is. Mates put a floating component back where it fits, as near as they allow.")
        .def(
            "rotate",
            [](const PyComponent& c, const py::object& axis, const py::object& angle, const py::object& about) {
                gp_Trsf turn;
                turn.SetRotation(gp_Ax1(about.is_none() ? gp_Pnt(c.get().placement.position) : pointOf(about), directionOf(axis)),
                                 degreesOf(angle) * std::numbers::pi / 180.0);
                changeComponent(c, QStringLiteral("Rotate Component"), [&](assembly::Component& x) {
                    x.placement = assembly::Placement::of(turn * x.placement.trsf());
                });
            },
            "axis"_a, "angle"_a, "about"_a = py::none(), "Turns it about a direction through its origin (or the point `about`).")
        .def_property_readonly(
            "matrix",
            [](const PyComponent& c) {
                const gp_Trsf t = c.get().placement.trsf();
                py::list rows;
                for (int i = 1; i <= 3; ++i) {
                    rows.append(py::make_tuple(t.Value(i, 1), t.Value(i, 2), t.Value(i, 3), t.Value(i, 4)));
                }
                return py::tuple(rows);
            },
            "Where it sits: three rows of four numbers.")
        .def_property(
            "fixed", [](const PyComponent& c) { return c.get().fixed; },
            [](const PyComponent& c, bool on) {
                changeComponent(c, on ? QStringLiteral("Fix") : QStringLiteral("Float"), [on](assembly::Component& x) { x.fixed = on; });
            })
        .def_property(
            "hidden", [](const PyComponent& c) { return c.get().hidden; },
            [](const PyComponent& c, bool on) {
                changeComponent(c, on ? QStringLiteral("Hide") : QStringLiteral("Show"), [on](assembly::Component& x) { x.hidden = on; });
            })
        .def_property(
            "suppressed", [](const PyComponent& c) { return c.get().suppressed; },
            [](const PyComponent& c, bool on) {
                changeComponent(c, on ? QStringLiteral("Suppress") : QStringLiteral("Unsuppress"),
                                [on](assembly::Component& x) { x.suppressed = on; });
            })
        .def_property_readonly("freedom", [](const PyComponent& c) { return c.get().freedom; },
                               "How many ways it can still move: 0 is fully placed, 6 is free.")
        .def_property_readonly("message", [](const PyComponent& c) { return u8(c.get().message); }, "What is wrong, if something is.")
        .def("plane", [](const PyComponent& c, const std::string& name) { return planeSide(c.assembly, c.get().id, name); }, "name"_a,
             "Its \"Front\", \"Top\" or \"Right\" plane, to mate.")
        .def_property_readonly("origin", [](const PyComponent& c) { return originSide(c.assembly, c.get().id); })
        .def(
            "faces",
            [](const PyComponent& c, const py::kwargs& kwargs) {
                return componentFaces(c, filterOf(kwargs, c.assembly.get().units()));
            },
            "Its faces. Filters as for Part.faces(), in the part's own directions.")
        .def(
            "edges",
            [](const PyComponent& c, const py::kwargs& kwargs) {
                return componentEdges(c, filterOf(kwargs, c.assembly.get().units()));
            },
            "Its edges. Filters as for Part.edges(), in the part's own directions.")
        .def("face_at", [](const PyComponent& c, const py::object& at) { return nearest(componentFaces(c, {}), pointOf(at)); },
             "point"_a, "The face nearest to a point, in the part's own coordinates.")
        .def("edge_at", [](const PyComponent& c, const py::object& at) { return nearest(componentEdges(c, {}), pointOf(at)); },
             "point"_a, "The edge nearest to a point, in the part's own coordinates.")
        .def(
            "delete",
            [](const PyComponent& c) {
                c.get();
                change(c.assembly, QStringLiteral("Delete"), [&](assembly::AssemblyModel& m) {
                    std::erase_if(m.components, [&](const assembly::Component& x) { return x.id == c.id; });
                    std::erase_if(m.mates, [&](const assembly::Mate& x) {
                        return x.refs[0].component == c.id || x.refs[1].component == c.id;
                    });
                });
            },
            "Deletes it with its mates.")
        .def("__eq__", [](const PyComponent& a, const PyComponent& b) { return a.id == b.id; })
        .def("__hash__", [](const PyComponent& c) { return qHash(c.id); })
        .def("__repr__", [](const PyComponent& c) {
            return reprOf("Component", [&] { return "<Component " + u8(c.get().name) + ">"; });
        });

    py::class_<PyMate>(m, "Mate")
        .def_property_readonly("name", [](const PyMate& m) { return u8(m.get().name); })
        .def_property_readonly("type", [](const PyMate& m) { return u8(QString::fromLatin1(assembly::mateTypeName(m.get().type)).toLower()); })
        .def_property_readonly("state", [](const PyMate& m) { return u8(QString::fromLatin1(assembly::mateStateName(m.get().state)).toLower()); })
        .def_property_readonly("message", [](const PyMate& m) { return u8(m.get().message); })
        .def_property(
            "value", [](const PyMate& m) { return m.get().value; },
            [](const PyMate& m, const py::object& value) {
                const bool angle = m.get().type == assembly::MateType::Angle;
                if (!angle && m.get().type != assembly::MateType::Distance) {
                    throw Error("Only distance and angle mates have a value.");
                }
                const double v = angle ? degreesOf(value) : lengthOf(value, m.assembly.get().units());
                if (v < 0.0) {
                    throw Error("The value of a mate cannot be negative: use flip for the other side.");
                }
                change(m.assembly, QStringLiteral("Edit Mate"), [&](assembly::AssemblyModel& model) { model.mate(m.id)->value = v; });
            },
            "mm of a distance mate, degrees of an angle mate.")
        .def_property(
            "flip", [](const PyMate& m) { return m.get().flip; },
            [](const PyMate& m, bool on) {
                m.get();
                change(m.assembly, QStringLiteral("Edit Mate"), [&](assembly::AssemblyModel& model) { model.mate(m.id)->flip = on; });
            })
        .def_property(
            "suppressed", [](const PyMate& m) { return m.get().suppressed; },
            [](const PyMate& m, bool on) {
                m.get();
                change(m.assembly, on ? QStringLiteral("Suppress") : QStringLiteral("Unsuppress"),
                       [&](assembly::AssemblyModel& model) { model.mate(m.id)->suppressed = on; });
            })
        .def("delete",
             [](const PyMate& m) {
                 m.get();
                 change(m.assembly, QStringLiteral("Delete"), [&](assembly::AssemblyModel& model) {
                     std::erase_if(model.mates, [&](const assembly::Mate& x) { return x.id == m.id; });
                 });
             })
        .def("__eq__", [](const PyMate& a, const PyMate& b) { return a.id == b.id; })
        .def("__hash__", [](const PyMate& m) { return qHash(m.id); })
        .def("__repr__", [](const PyMate& m) {
            return reprOf("Mate", [&] { return "<Mate " + u8(m.get().name) + ">"; });
        });

    py::class_<PyAssembly, PyDocument>(m, "Assembly", "An assembly document.")
        .def("insert", &insert, "source"_a, "at"_a = py::none(), "fixed"_a = py::none(),
             "Adds a saved part or assembly (a document or a file name). The first one is fixed.")
        .def("mate", &addMate, "type"_a, "first"_a, "second"_a, "value"_a = py::none(), py::kw_only(), "flip"_a = py::none(),
             "aligned"_a = py::none(), "name"_a = "",
             "Joins two faces, edges or planes: \"coincident\", \"parallel\", \"perpendicular\", \"tangent\", \"concentric\", "
             "\"distance\", \"angle\" or \"lock\". The components move the least they can.")
        .def_property_readonly("components",
                               [](const PyAssembly& a) {
                                   std::vector<PyComponent> all;
                                   for (const assembly::Component& c : a.assembly().model().components) {
                                       all.push_back({a, c.id});
                                   }
                                   return all;
                               })
        .def(
            "component",
            [](const PyAssembly& a, const std::string& name) {
                for (const assembly::Component& c : a.assembly().model().components) {
                    if (c.name == q(name)) {
                        return PyComponent{a, c.id};
                    }
                }
                throw py::key_error("there is no component '" + name + "'");
            },
            "name"_a)
        .def_property_readonly("mates",
                               [](const PyAssembly& a) {
                                   std::vector<PyMate> all;
                                   for (const assembly::Mate& mate : a.assembly().model().mates) {
                                       all.push_back({a, mate.id});
                                   }
                                   return all;
                               })
        .def("plane", [](const PyAssembly& a, const std::string& name) { return planeSide(a, QUuid(), name); }, "name"_a,
             "The assembly's \"Front\", \"Top\" or \"Right\" plane, to mate.")
        .def_property_readonly("origin", [](const PyAssembly& a) { return originSide(a, QUuid()); })
        .def_property(
            "properties", [](const PyAssembly& a) { return propertiesOf(a.assembly().model().properties); },
            [](const PyAssembly& a, const py::dict& values) {
                const std::vector<doc::CustomProperty> all = propertiesFrom(values);
                change(a, QStringLiteral("Properties"), [&](assembly::AssemblyModel& model) { model.properties = all; });
            })
        .def(
            "bom",
            [](const PyAssembly& a, bool partsOnly) {
                py::list rows;
                for (const assembly::BomItem& item : assembly::billOfMaterials(
                         a.assembly().model(), partsOnly ? assembly::BomKind::PartsOnly : assembly::BomKind::TopLevel)) {
                    py::dict row;
                    row["number"] = item.number;
                    row["part_number"] = u8(item.partNumber);
                    row["description"] = u8(item.description);
                    row["material"] = u8(item.material);
                    row["mass"] = item.mass > 0.0 ? py::object(py::float_(item.mass)) : py::object(py::none());
                    row["quantity"] = item.quantity;
                    row["path"] = u8(QDir::toNativeSeparators(item.file));
                    rows.append(row);
                }
                return rows;
            },
            "parts_only"_a = false, "The bill of materials: a list of dictionaries (the mass of one in g, None without a material).")
        .def(
            "interferences",
            [](const PyAssembly& a) {
                const assembly::InterferenceResult r =
                    assembly::findInterferences(a.assembly().model(), {}, [](int, int) { return PyErr_CheckSignals() == 0; });
                if (PyErr_Occurred()) {
                    throw py::error_already_set();
                }
                py::list all;
                for (const assembly::Interference& i : r.found) {
                    all.append(py::make_tuple(PyComponent{a, i.first}, PyComponent{a, i.second}, i.volume));
                }
                return all;
            },
            "Where components run into each other: (component, component, mm³), the largest first.")
        .def(
            "mass_properties",
            [](const PyAssembly& a) {
                const assembly::MassSummary s = assembly::massOf(a.assembly().model());
                py::dict d;
                d["volume"] = s.volume;
                d["area"] = s.area;
                d["mass"] = s.weighed() ? py::object(py::float_(s.mass)) : py::object(py::none());
                d["center"] = tupleOf((s.weighed() ? s.centreOfMass : s.centreOfVolume).XYZ());
                return d;
            },
            "{\"volume\": mm³, \"area\": mm², \"mass\": g (None if a part has no material), \"center\": (x, y, z)}")
        .def("export", &exportTo, "path"_a, "quality"_a = "normal",
             "Writes what is visible as .step, .iges, .brep, .stl, .obj, .glb or .3mf; or as .urdf for robot simulators, "
             "with a link for each component, joints from the mates and the meshes in a folder beside it (warnings "
             "say what it could not keep).");
}

} // namespace bl::python
