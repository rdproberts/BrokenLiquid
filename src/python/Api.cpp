#include "python/Api.h"
#include "python/WriteCheck.h"

#include "assembly/AssemblyDocument.h"
#include "bl/Version.h"
#include "board/FormDocument.h"
#include "board/SolidDocument.h"
#include "doc/EdgeProjection.h"
#include "drawing/Output.h"
#include "drawing/Package.h"
#include "kernel/Measure.h"
#include "python/Interpreter.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepGProp.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <NCollection_IndexedMap.hxx>
#include <NCollection_List.hxx>
#include <TopExp.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>

#include <QDir>
#include <QFileInfo>
#include <QSaveFile>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <regex>

namespace bl::python {
void defineSymbol(py::module_& m);

void useModule() {} // makes the linker take this file, and the module with it

void fail(const QString& why) { throw Error(why.toStdString()); }

void warn(const QString& what) {
    if (PyErr_WarnEx(PyExc_UserWarning, u8(what).c_str(), 2) < 0) {
        throw py::error_already_set(); // warnings are errors in this run
    }
}

Host& host() {
    Host* h = Interpreter::instance().host();
    if (!h) {
        throw Error("BrokenLiquid is not ready for scripts yet.");
    }
    return *h;
}

// --- Values -------------------------------------------------------------------------------------------

double lengthOf(const py::handle& value, const Units& units) {
    if (py::isinstance<py::str>(value)) {
        const std::string text = value.cast<std::string>();
        if (const std::optional<double> mm = units::parseLength(text, units)) {
            return *mm;
        }
        throw Error("'" + text + "' is not a length.");
    }
    const double mm = value.cast<double>();
    if (!std::isfinite(mm)) {
        throw Error("A length has to be a finite number.");
    }
    return mm;
}

double radiansOf(const py::handle& value) {
    if (py::isinstance<py::str>(value)) {
        const std::string text = value.cast<std::string>();
        if (const std::optional<double> radians = units::parseAngle(text)) {
            return *radians;
        }
        throw Error("'" + text + "' is not an angle.");
    }
    const double degrees = value.cast<double>();
    if (!std::isfinite(degrees)) {
        throw Error("An angle has to be a finite number.");
    }
    return degrees * std::numbers::pi / 180.0;
}

double degreesOf(const py::handle& value) {
    // Straight through for numbers: 90 stays 90.
    return py::isinstance<py::str>(value) ? radiansOf(value) * 180.0 / std::numbers::pi
                                          : finite(value.cast<double>(), "An angle");
}

double finite(double v, const char* what) {
    if (!std::isfinite(v)) {
        throw Error(std::string(what) + " has to be a finite number.");
    }
    return v;
}

gp_Dir directionOf(const py::handle& value) {
    if (py::isinstance<py::str>(value)) {
        const QString text = q(value.cast<std::string>()).trimmed().toUpper();
        const bool minus = text.startsWith(QLatin1Char('-'));
        const QString axis = minus || text.startsWith(QLatin1Char('+')) ? text.mid(1) : text;
        const double s = minus ? -1.0 : 1.0;
        if (axis == QLatin1String("X")) {
            return gp_Dir(s, 0, 0);
        }
        if (axis == QLatin1String("Y")) {
            return gp_Dir(0, s, 0);
        }
        if (axis == QLatin1String("Z")) {
            return gp_Dir(0, 0, s);
        }
        fail(QStringLiteral("'%1' is not a direction: use \"X\", \"-Z\" or three numbers.").arg(text));
    }
    const gp_XYZ v = pointOf(value).XYZ();
    if (v.Modulus() < 1e-12) {
        throw Error("A direction cannot be (0, 0, 0).");
    }
    return gp_Dir(v);
}

gp_Pnt pointOf(const py::handle& value) {
    const auto v = value.cast<std::vector<double>>();
    if (v.size() != 3) {
        throw Error("A point needs three numbers: (x, y, z).");
    }
    for (const double x : v) {
        finite(x, "A coordinate");
    }
    return gp_Pnt(v[0], v[1], v[2]);
}

py::tuple tupleOf(const gp_XYZ& v) { return py::make_tuple(v.X(), v.Y(), v.Z()); }

py::object rowsOf(const gp_Mat& m) {
    return py::make_tuple(tupleOf(m.Row(1)), tupleOf(m.Row(2)), tupleOf(m.Row(3)));
}

QString outputPath(const py::handle& value) {
    const QString file = pathOf(value);
    WriteCheck::confirm(QObject::tr("Write file\n%1").arg(file));
    return file;
}

QString pathOf(const py::handle& value) {
    // A text or a path object; anything else (None, a number) is a slip, not a file name.
    if (!py::isinstance<py::str>(value) && !py::hasattr(value, "__fspath__")) {
        throw py::type_error("a file name is a text or a path, not " + py::repr(value).cast<std::string>());
    }
    const std::string text = py::isinstance<py::str>(value) ? value.cast<std::string>() : py::str(value).cast<std::string>();
    if (text.empty()) {
        throw Error("The file name is empty.");
    }
    return QDir::cleanPath(QFileInfo(q(text)).absoluteFilePath());
}

// --- Handles ------------------------------------------------------------------------------------------

doc::DocumentBase& PyDocument::get() const {
    if (!base) {
        throw Error("The document has been closed.");
    }
    return *base;
}
doc::Document& PyPart::part() const { return static_cast<doc::Document&>(get()); }
assembly::AssemblyDocument& PyAssembly::assembly() const { return static_cast<assembly::AssemblyDocument&>(get()); }
drawing::DrawingDocument& PyDrawing::drawing() const { return static_cast<drawing::DrawingDocument&>(get()); }
board::BoardDocument& PyBoard::board() const { return static_cast<board::BoardDocument&>(get()); }

static std::map<QString, DocumentWrapper>& wrappers() {
    static std::map<QString, DocumentWrapper> all;
    return all;
}

void registerWrapper(const doc::DocumentType& type, DocumentWrapper wrap) {
    wrappers()[type.key] = wrap;
}

py::object wrap(doc::DocumentBase* document) {
    if (!document) {
        return py::none();
    }
    const auto it = wrappers().find(document->type().key);
    return it == wrappers().end() ? py::cast(PyDocument{document}) : it->second(document);
}

py::dict propertiesOf(const std::vector<doc::CustomProperty>& properties) {
    py::dict d;
    for (const doc::CustomProperty& p : properties) {
        d[py::str(u8(p.name))] = u8(p.value);
    }
    return d;
}

std::vector<doc::CustomProperty> propertiesFrom(const py::dict& values) {
    std::vector<doc::CustomProperty> out;
    for (const auto& [name, value] : values) {
        out.push_back({q(py::str(name).cast<std::string>()).trimmed(), q(py::str(value).cast<std::string>())});
        if (out.back().name.isEmpty()) {
            throw Error("A property needs a name.");
        }
    }
    return out;
}

kernel::MeshQuality qualityFrom(const std::string& name) {
    if (name == "coarse") {
        return kernel::MeshQuality::Coarse;
    }
    if (name == "normal") {
        return kernel::MeshQuality::Normal;
    }
    if (name == "fine") {
        return kernel::MeshQuality::Fine;
    }
    throw Error("The quality is \"coarse\", \"normal\" or \"fine\", not '" + name + "'.");
}

kernel::ExportOptions exportOptions(const std::string& quality, const py::object& tolerance, bool mesh) {
    kernel::ExportOptions options;
    options.quality = quality.empty() ? kernel::MeshQuality::Normal : qualityFrom(quality);
    if (!tolerance.is_none()) {
        options.tolerance = tolerance.cast<double>();
        if (!(options.tolerance > 0.0) || !std::isfinite(options.tolerance)) {
            throw Error("The tolerance is how many mm the mesh may be from the shape: more than 0.");
        }
    }
    if (mesh && !quality.empty() && !tolerance.is_none()) {
        throw Error("Give a quality or a tolerance, not both: each says how fine the mesh is.");
    }
    if (!mesh && (!quality.empty() || !tolerance.is_none())) {
        warn(QStringLiteral("Quality and tolerance are for meshes: this format keeps the exact shape."));
    }
    return options;
}

py::dict exported(const QString& file, const kernel::ExportResult& result, bool atOrigin) {
    py::dict out;
    out["path"] = u8(QDir::toNativeSeparators(file));
    out["bodies"] = result.bodies;
    out["shapes"] = result.shapes;
    if (result.triangles > 0) {
        out["triangles"] = result.triangles;
    }
    if (atOrigin) {
        out["moved"] = py::make_tuple(result.moved[0], result.moved[1], result.moved[2]);
    }
    return out;
}

py::dict sharedDict(const QString& file, const exchange::Shared& shared) {
    py::dict out;
    out["path"] = u8(QDir::toNativeSeparators(file));
    out["bodies"] = shared.bodies;
    out["shapes"] = shared.shapes;
    return out;
}

// Says which of an assembly's parts are open with changes: they are not in its file, nor in their own yet.
void warnOfOpenParts(const doc::DocumentBase& d) {
    const auto* a = qobject_cast<const assembly::AssemblyDocument*>(&d);
    if (!a) {
        return;
    }
    QStringList names;
    for (const doc::DocumentBase* other : host().documents()) {
        if (other != &d && other->isModified() && !other->filePath().isEmpty() && a->usesFile(other->filePath())) {
            names << QFileInfo(other->filePath()).fileName();
        }
    }
    if (!names.isEmpty()) {
        warn(QStringLiteral("%1 has changes that are not saved: the assembly's file does not hold them. Save it too.").arg(names.join(QStringLiteral(", "))));
    }
}

void saveDocument(const PyDocument& document, const py::object& path, const py::object& text, bool replace) {
    doc::DocumentBase& d = document.get();
    const auto* kind = documentTypes().find(d.type());
    if (!kind) {
        throw Error("This document type is not registered.");
    }
    if (qobject_cast<const board::FormDocument*>(&d)) {
        throw Error("Save the board to keep its outline and links.");
    }
    if (qobject_cast<const board::SolidDocument*>(&d)) {
        throw Error("This is a circuit board in 3D, not a file of its own. Save the board.");
    }
    const bool asText = !text.is_none() && text.cast<bool>();
    if (asText && !kind->text) {
        throw Error("Only parts, circuit boards and wiring projects can be saved as plain text.");
    }
    const QString extension = kind->suffix();
    QString to = path.is_none() ? d.filePath() : pathOf(path);
    if (to.isEmpty()) {
        throw Error("It has no file yet: give save() a file name.");
    }
    if (!to.endsWith(extension, Qt::CaseInsensitive)) {
        if (path.is_none()) { // opened from a STEP file: that is not overwritten
            throw Error("Give save() a file name that ends in " + u8(extension) + ".");
        }
        to += extension;
    }
    if (!replace && changedOnDisk(d) && QFileInfo(to) == QFileInfo(d.filePath())) {
        fail(QStringLiteral("%1 was changed outside this session since it was opened or saved here, so it was not written over. "
                            "Save this version under another name, or give save() replace=True to write over the other one "
                            "(it is kept as %1.bak).")
                 .arg(QFileInfo(to).fileName()));
    }
    QString error;
    WriteCheck::confirm(QObject::tr("Save document\n%1").arg(to));
    if (!text.is_none()) {
        d.setPlainText(asText);
    }
    if (!host().save(d, to, &error)) {
        fail(error);
    }
    warnOfOpenParts(d);
}

// --- Faces and edges ------------------------------------------------------------------------------------

namespace {

bool alike(double a, double b) { return std::abs(a - b) <= 1e-6 * std::max({1.0, std::abs(a), std::abs(b)}); }

gp_Pnt centreOf(const TopoDS_Face& face) {
    GProp_GProps props;
    BRepGProp::SurfaceProperties(face, props);
    return props.CentreOfMass();
}

QString typeOf(const TopoDS_Shape& shape) { return QString::fromStdString(kernel::describe(shape).geometry).toLower(); }

bool fits(const TopoDS_Shape& shape, const ShapeFilter& filter) {
    if (filter.type.isEmpty() && !filter.normal && !filter.parallel && !filter.radius) {
        return true;
    }
    if (filter.normal) {
        const std::optional<gp_Pln> plane =
            shape.ShapeType() == TopAbs_FACE ? kernel::planeOfFace(shape) : std::optional<gp_Pln>();
        if (!plane || !plane->Axis().Direction().IsEqual(*filter.normal, 1e-6)) {
            return false;
        }
    }
    const kernel::EntityInfo info = kernel::describe(shape);
    if (!filter.type.isEmpty() && QString::fromStdString(info.geometry).toLower() != filter.type) {
        return false;
    }
    if (filter.radius && (!info.radius || !alike(*info.radius, *filter.radius))) {
        return false;
    }
    return !filter.parallel || (info.axis && info.axis->Direction().IsParallel(*filter.parallel, 1e-6) &&
                                (shape.ShapeType() == TopAbs_FACE || info.geometry == "Line"));
}

// Whether the feature with this naming key made the face.
bool faceMadeBy(const kernel::NamedShape& body, const TopoDS_Face& face, const std::string& key) {
    const std::vector<std::string> names = body.namesOf(face);
    return std::any_of(names.begin(), names.end(),
                       [&key](const std::string& n) { return n.compare(0, key.size() + 1, key + "/") == 0; });
}

} // namespace

ShapeFilter filterOf(const py::kwargs& kwargs, const Units& units) {
    ShapeFilter f;
    for (const auto& [key, value] : kwargs) {
        const std::string name = py::str(key).cast<std::string>();
        if (value.is_none()) {
            continue;
        }
        if (name == "type") {
            f.type = q(value.cast<std::string>()).toLower();
        } else if (name == "normal") {
            f.normal = directionOf(value);
        } else if (name == "parallel_to") {
            f.parallel = directionOf(value);
        } else if (name == "radius") {
            f.radius = lengthOf(value, units);
        } else if (name == "diameter") {
            f.radius = 0.5 * lengthOf(value, units);
        } else {
            throw py::type_error("unknown filter '" + name + "' (type, normal, parallel_to, radius, diameter)");
        }
    }
    return f;
}

std::vector<PyFace> facesOf(const PyDocument& document, const QUuid& owner, const kernel::NamedShape& body,
                            const TopLoc_Location& placed, const ShapeFilter& filter) {
    std::vector<PyFace> out;
    const auto shared = std::make_shared<const kernel::NamedShape>(body);
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> all;
    TopExp::MapShapes(body.shape, TopAbs_FACE, all);
    for (int i = 1; i <= all.Extent(); ++i) {
        const TopoDS_Face face = TopoDS::Face(all(i));
        if (!fits(face, filter)) {
            continue;
        }
        if (!filter.madeBy.empty() && !faceMadeBy(body, face, filter.madeBy)) {
            continue;
        }
        out.push_back({document, owner, kernel::referenceTo(body, face), TopoDS::Face(face.Moved(placed)), face, placed, shared});
    }
    return out;
}

std::vector<PyEdge> edgesOf(const PyDocument& document, const QUuid& owner, const kernel::NamedShape& body,
                            const TopLoc_Location& placed, const ShapeFilter& filter) {
    std::vector<PyEdge> out;
    const auto shared = std::make_shared<const kernel::NamedShape>(body);
    NCollection_IndexedDataMap<TopoDS_Shape, NCollection_List<TopoDS_Shape>, TopTools_ShapeMapHasher> all;
    TopExp::MapShapesAndUniqueAncestors(body.shape, TopAbs_EDGE, TopAbs_FACE, all);
    for (int i = 1; i <= all.Extent(); ++i) {
        const TopoDS_Edge edge = TopoDS::Edge(all.FindKey(i));
        const bool rim = all(i).Extent() == 1 && kernel::isSurface(body.shape) &&
                         !BRep_Tool::IsClosed(edge, TopoDS::Face(all(i).First()));
        if (BRep_Tool::Degenerated(edge) || (all(i).Extent() < 2 && !rim) || !fits(edge, filter)) {
            continue; // a sphere's pole, a cylinder's seam: nothing anyone can pick
        }
        if (!filter.madeBy.empty() && std::none_of(all(i).begin(), all(i).end(), [&](const TopoDS_Shape& face) {
                return faceMadeBy(body, TopoDS::Face(face), filter.madeBy);
            })) {
            continue;
        }
        out.push_back({document, owner, TopoDS::Edge(edge.Moved(placed)), edge, shared});
    }
    return out;
}

template <class T>
T nearest(const std::vector<T>& all, const gp_Pnt& at) {
    const TopoDS_Shape point = BRepBuilderAPI_MakeVertex(at).Shape();
    const T* best = nullptr;
    double distance = std::numeric_limits<double>::infinity();
    for (const T& candidate : all) {
        BRepExtrema_DistShapeShape extrema(point, candidate.own);
        if (extrema.IsDone() && extrema.Value() < distance - 1e-9) {
            distance = extrema.Value();
            best = &candidate;
        }
    }
    if (!best) {
        throw Error("There is nothing to pick.");
    }
    return *best;
}
template PyFace nearest<PyFace>(const std::vector<PyFace>&, const gp_Pnt&);
template PyEdge nearest<PyEdge>(const std::vector<PyEdge>&, const gp_Pnt&);

namespace {

void defineShapes(py::module_& m) {
    py::class_<PyFace>(m, "Face", "A face of a body. Give it to sketch(), shell(), hole() ...")
        .def_property_readonly("type", [](const PyFace& f) { return u8(typeOf(f.shape)); },
                               "\"plane\", \"cylinder\", \"cone\", \"sphere\", \"torus\", \"freeform\" ...")
        .def_property_readonly("area", [](const PyFace& f) { return kernel::describe(f.shape).area; }, "mm²")
        .def("export_outline", [](const PyFace& f, const py::object& path) {
            const sketch::Sketch outline = doc::outlineOf(f.shape);
            if (outline.curves().empty()) {
                throw Error("Only a flat face has an outline to export.");
            }
            const QString to = outputPath(path), suffix = QFileInfo(to).suffix().toLower();
            if (suffix != QLatin1String("dxf") && suffix != QLatin1String("svg")) {
                throw Error("Outlines are exported as .dxf or .svg files.");
            }
            const QByteArray data = suffix == QLatin1String("svg") ? drawing::svgOf(outline) : drawing::dxfOf(outline);
            QSaveFile file(to);
            if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
                fail(QStringLiteral("Cannot write %1: %2").arg(to, file.errorString()));
            }
        }, py::arg("path"), "Saves the edges of a flat face, its holes included, as a DXF or SVG file in millimetres for a laser or "
           "router: seen from outside, along its longest straight edge, the lower left corner at 0, 0.")
        .def_property_readonly("center", [](const PyFace& f) { return tupleOf(centreOf(f.shape).XYZ()); },
                               "Its middle: in the part's coordinates; a component's face in the assembly's, where it was when you asked for it.")
        .def_property_readonly(
            "normal",
            [](const PyFace& f) -> py::object {
                const std::optional<gp_Pln> plane = kernel::planeOfFace(f.shape);
                return plane ? py::object(tupleOf(plane->Axis().Direction().XYZ())) : py::object(py::none());
            },
            "The way a flat face looks (out of the body); None for curved faces.")
        .def_property_readonly(
            "radius",
            [](const PyFace& f) -> py::object {
                const std::optional<double> r = kernel::describe(f.shape).radius;
                return r ? py::object(py::float_(*r)) : py::object(py::none());
            },
            "Of cylinders and spheres, mm; None for others.")
        .def_property_readonly(
            "axis",
            [](const PyFace& f) -> py::object {
                const std::optional<gp_Ax1> a = kernel::describe(f.shape).axis;
                return a ? py::object(py::make_tuple(tupleOf(a->Location().XYZ()), tupleOf(a->Direction().XYZ())))
                         : py::object(py::none());
            },
            "(point, direction) of round and flat faces.")
        .def_property_readonly("name", [](const PyFace& f) { return f.ref.name; },
                               "The name that finds it again after a rebuild.")
        .def(
            "edges",
            [](const PyFace& f, const py::kwargs& kwargs) {
                NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> round;
                TopExp::MapShapes(f.own, TopAbs_EDGE, round);
                std::vector<PyEdge> out =
                    edgesOf(f.document, f.owner, *f.body, f.placed, filterOf(kwargs, f.document.get().units()));
                std::erase_if(out, [&round](const PyEdge& e) { return !round.Contains(e.own); });
                return out;
            },
            "The edges round it; the same filters as Part.edges().")
        .def("__eq__", [](const PyFace& a, const PyFace& b) { return a.owner == b.owner && a.own.IsSame(b.own); }, py::is_operator())
        .def("__hash__", [](const PyFace& f) { return TopTools_ShapeMapHasher{}(f.own); })
        .def("__repr__", [](const PyFace& f) {
            return reprOf("Face", [&] { return "<Face " + u8(typeOf(f.shape)) + " " + f.ref.name + ">"; });
        });

    const auto endOf = [](bool last) {
        return [last](const PyEdge& e) {
            const BRepAdaptor_Curve c(e.shape);
            return tupleOf(c.Value(last ? c.LastParameter() : c.FirstParameter()).XYZ());
        };
    };
    py::class_<PyEdge>(m, "Edge", "An edge of a body. Give it to fillet(), chamfer(), a pattern ...")
        .def_property_readonly("type", [](const PyEdge& e) { return u8(typeOf(e.shape)); },
                               "\"line\", \"circle\", \"arc\", \"ellipse\", \"spline\" ...")
        .def_property_readonly("length", [](const PyEdge& e) { return kernel::describe(e.shape).length; }, "mm")
        .def_property_readonly("start", endOf(false))
        .def_property_readonly("end", endOf(true))
        .def_property_readonly("middle",
                               [](const PyEdge& e) {
                                   const BRepAdaptor_Curve c(e.shape);
                                   return tupleOf(c.Value(0.5 * (c.FirstParameter() + c.LastParameter())).XYZ());
                               })
        .def_property_readonly(
            "radius",
            [](const PyEdge& e) -> py::object {
                const std::optional<double> r = kernel::describe(e.shape).radius;
                return r ? py::object(py::float_(*r)) : py::object(py::none());
            },
            "Of circles and arcs, mm; None for others.")
        .def_property_readonly(
            "center",
            [](const PyEdge& e) -> py::object {
                const std::optional<gp_Pnt> c = kernel::describe(e.shape).center;
                return c ? py::object(tupleOf(c->XYZ())) : py::object(py::none());
            },
            "Of circles and arcs; None for others.")
        .def_property_readonly("name", [](const PyEdge& e) { return e.ref().name(); },
                               "The name that finds it again after a rebuild.")
        .def("__eq__", [](const PyEdge& a, const PyEdge& b) { return a.owner == b.owner && a.own.IsSame(b.own); }, py::is_operator())
        .def("__hash__", [](const PyEdge& e) { return TopTools_ShapeMapHasher{}(e.own); })
        .def("__repr__", [](const PyEdge& e) {
            return reprOf("Edge", [&] { return "<Edge " + u8(typeOf(e.shape)) + " " + e.ref().name() + ">"; });
        });
}

std::optional<Units> unitsFrom(const py::object& name) {
    if (name.is_none()) {
        return std::nullopt;
    }
    const std::string text = name.cast<std::string>();
    Units u;
    if (const std::optional<UnitSystem> system = units::systemFromName(text)) {
        u.system = *system;
        u.decimals = *system == UnitSystem::Inch || *system == UnitSystem::Metre ? 3 : 2;
        return u;
    }
    throw Error("Units are \"mm\", \"cm\", \"m\" or \"in\", not '" + text + "'.");
}

py::object created(doc::DocumentType type, const std::optional<Units>& units) {
    QString error;
    doc::DocumentBase* d = host().create(type, units, &error);
    if (!d) {
        fail(error);
    }
    return wrap(d);
}

py::list filesUsed(const PyDocument& d) {
    py::list all;
    for (const drawing::UsedFile& f : drawing::usedFiles(d.get())) {
        const doc::DocumentBase* open = nullptr;
        for (const doc::DocumentBase* other : host().documents()) {
            if (!other->filePath().isEmpty() && assembly::samePath(other->filePath(), f.path)) {
                open = other;
            }
        }
        py::dict row;
        row["path"] = u8(QDir::toNativeSeparators(f.path));
        py::list users;
        for (const QString& user : f.usedBy) {
            users.append(u8(user));
        }
        row["used_by"] = users;
        row["times"] = f.times;
        row["missing"] = f.missing;
        row["outside"] = f.outside;
        row["instead"] = u8(f.instead);
        row["unsaved"] = open && open->isModified();
        row["shown"] = open && open->isModified() && host().cache().isLive(f.path) ? "edited" : "saved";
        all.append(row);
    }
    return all;
}

// pybind11's "Unable to cast Python instance of type <class 'NoneType'> to C++ type 'class
// bl::python::PyFace'" as a script writer would say it: "A face is needed here, not None."
std::string castProblem(const std::string& what) {
    static const std::regex pattern(R"(of type <class '([\w.]+)'> to C\+\+ type '([^']*)')");
    std::smatch m;
    if (!std::regex_search(what, m, pattern)) {
        return what;
    }
    const std::string given = m[1].str();
    const std::string wanted = m[2].str();
    static const std::pair<const char*, const char*> kinds[] = {
        {"PyFace", "a face"},
        {"PyEdge", "an edge"},
        {"PyEntity", "a sketch point, line, circle or arc"},
        {"PyDimension", "a dimension"},
        {"PySketch", "a sketch"},
        {"PyFeature", "a feature"},
        {"PyBody", "a body"},
        {"PyComponent", "a component"},
        {"PyMate", "a mate"},
        {"PyView", "a drawing view"},
        {"PySheet", "a sheet"},
        {"PyDocument", "a document"},
        {"array<double,2>", "two numbers"},
        {"array<double,3>", "three numbers"},
        {"vector<double", "a list of numbers"},
        {"vector", "a list"},
        {"basic_string", "text"},
        {"QString", "text"},
        {"bool", "True or False"},
        {"double", "a number"},
        {"float", "a number"},
        {"int", "a whole number"},
        {"long", "a whole number"},
    };
    std::string expected = "something else";
    for (const auto& [type, kind] : kinds) {
        if (wanted.find(type) != std::string::npos) {
            expected = kind;
            break;
        }
    }
    std::string got = given == "NoneType" ? "None"
                      : given == "str"    ? "text"
                      : given == "float" || given == "int" ? "a number"
                                                           : given.substr(given.rfind('.') + 1);
    if (got != "None" && got != "text" && got != "a number") {
        got = (std::string("AEIOU").find(got[0]) == std::string::npos ? "a " : "an ") + got;
    }
    expected[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(expected[0])));
    return expected + " is needed here, not " + got + ".";
}

} // namespace
} // namespace bl::python

PYBIND11_EMBEDDED_MODULE(brokenliquid, m) {
    using namespace bl::python;
    m.doc() = "BrokenLiquid from Python: parts, assemblies and drawings. Numbers are millimetres and degrees; "
              "text can have units, like \"0.5in\".";
    m.attr("__version__") = bl::kVersion;
    m.attr("version") = bl::kVersion;
    // blcli run --param name=value: numbers as int or float, the rest as text. Empty otherwise.
    m.attr("params") = py::dict();


    py::register_exception<Error>(m, "Error").doc() = "Something BrokenLiquid could not do; the text says why.";
    // A value of the wrong kind is a TypeError that says what was needed.
    py::register_exception_translator([](std::exception_ptr thrown) {
        try {
            if (thrown) {
                std::rethrow_exception(thrown);
            }
        } catch (const py::cast_error& e) {
            PyErr_SetString(PyExc_TypeError, castProblem(e.what()).c_str());
        }
    });

    py::class_<PyDocument> document(m, "Document", "An open part, assembly, drawing, circuit board or wiring project.");
    defineRendering(m, document);
    document
        .def_property_readonly("title", [](const PyDocument& d) { return u8(d.get().title()); })
        .def_property_readonly(
            "path",
            [](const PyDocument& d) -> py::object {
                const QString path = d.get().filePath();
                return path.isEmpty() ? py::object(py::none()) : py::object(py::str(u8(QDir::toNativeSeparators(path))));
            },
            "Its file; None before the first save.")
        .def_property_readonly("units", [](const PyDocument& d) { return std::string(bl::units::systemName(d.get().units().system)); },
                               "The length unit it shows: \"mm\", \"cm\", \"m\" or \"in\".")
        .def_property_readonly("_type_name", [](const PyDocument& d) {
            const auto* kind = documentTypes().find(d.get().type());
            return u8(kind ? kind->name : d.get().type().key);
        })
        .def_property_readonly("modified", [](const PyDocument& d) { return d.get().isModified(); })
        .def_property_readonly("changed_on_disk", [](const PyDocument& d) { return changedOnDisk(d.get()); },
                               "Whether its file was written by something else since it was opened or saved here. save() then needs "
                               "another name, or replace=True.")
        .def_property_readonly("open", [](const PyDocument& d) { return !d.base.isNull(); })
        .def("save", &saveDocument, py::arg("path") = py::none(), py::kw_only(), py::arg("text") = py::none(),
             py::arg("replace") = false,
             "Saves it, to `path` from now on if that is given. A part, circuit board or wiring project with text=True is written as plain text "
             "for version control (under the same kind of name); text=False goes back to the packed form. When the file was "
             "changed by something else since it was opened here (changed_on_disk), it is written over only with "
             "replace=True.")
        .def("close", [](const PyDocument& d) {
            warnOfOpenParts(d.get());
            host().close(d.get());
        }, "Closes it. What was not saved is lost.")
        .def("activate", [](const PyDocument& d) { host().activate(d.get()); },
             "Brings it to the front: active() gives it, and the window or an assistant's picture shows it.")
        .def("files", &filesUsed,
             "The part and assembly files an assembly or a drawing is made of, those of its sub-assemblies too: a list of "
             "{\"path\", \"used_by\", \"times\", \"missing\", \"outside\": not in its own folder or below, \"instead\": why another "
             "file is used than the one it names, \"unsaved\": open here with changes that are not saved, \"shown\": \"saved\" or "
             "\"edited\", which of the two it shows}.")
        .def(
            "package",
            [](const PyDocument& d, const py::object& target) {
                QString error;
                QStringList open;
                for (const bl::doc::DocumentBase* other : host().documents()) {
                    const auto used = bl::drawing::usedFiles(d.get());
                    if (other->isModified() && !other->filePath().isEmpty() &&
                        (other == &d.get() || std::ranges::any_of(used, [other](const auto& u) { return QFileInfo(u.path) == QFileInfo(other->filePath()); }))) {
                        open << QFileInfo(other->filePath()).fileName();
                    }
                }
                if (!open.isEmpty()) {
                    warn(QStringLiteral("%1 has changes that are not saved: the copy has the saved file.").arg(open.join(QStringLiteral(", "))));
                }
                const QString made = bl::drawing::package(d.get(), outputPath(target), &error);
                if (made.isEmpty()) {
                    fail(error);
                }
                return u8(QDir::toNativeSeparators(made));
            },
            py::arg("target"),
            "Copies its saved file with every file it uses to a new folder, or into a .zip file: they use each other there and "
            "need nothing else. Files from outside its folder go to \"Other Files\". Returns the path of the copy. A missing "
            "file is an error.")
        .def("rebuild", [](const PyDocument& d) { d.get().regenerate(); }, "Builds everything again from scratch.")
        .def("undo", [](const PyDocument& d) { d.get().undo(); })
        .def("redo", [](const PyDocument& d) { d.get().redo(); })
        .def("__eq__", [](const PyDocument& a, const PyDocument& b) { return a == b; }, py::is_operator())
        .def("__hash__", [](const PyDocument& d) { return std::hash<const void*>{}(d.base.data()); })
        .def("__repr__", [](const PyDocument& d) {
            if (!d.base) {
                return std::string("<closed document>");
            }
            const auto* kind = documentTypes().find(d.base->type());
            return "<" + u8(kind ? kind->name : d.base->type().key) + " " + u8(d.base->title()) + ">";
        });

    defineShapes(m);
    defineSketch(m);
    definePart(m);
    defineAssembly(m);
    defineDrawing(m);
    defineBoard(m);
    defineElectrical(m);
    defineSymbol(m);
    registerWrapper(bl::doc::DocumentType::Part, [](bl::doc::DocumentBase* d) { return py::cast(PyPart{{d}}); });
    registerWrapper(bl::doc::DocumentType::Assembly, [](bl::doc::DocumentBase* d) { return py::cast(PyAssembly{{d}}); });
    registerWrapper(bl::doc::DocumentType::Drawing, [](bl::doc::DocumentBase* d) { return py::cast(PyDrawing{{d}}); });
    registerWrapper(bl::board::kBoardType, [](bl::doc::DocumentBase* d) { return py::cast(PyBoard{{d}}); });

    m.def("new_part", [](const py::object& units) { return created(bl::doc::DocumentType::Part, unitsFrom(units)); },
          py::arg("units") = py::none(), "A new part. `units`: \"mm\", \"cm\", \"m\" or \"in\" (what it shows; scripts always use mm).");
    m.def("new_board", [](const py::object& units) { return created(bl::board::kBoardType, unitsFrom(units)); },
          py::arg("units") = py::none(), "A new circuit board (a preview: its file format may still change).");
    m.def("new_assembly", [](const py::object& units) { return created(bl::doc::DocumentType::Assembly, unitsFrom(units)); },
          py::arg("units") = py::none(), "A new assembly.");
    m.def(
        "open",
        [](const py::object& path) {
            QString error;
            const QString file = pathOf(path);
            if (!QFileInfo::exists(file)) {
                PyErr_SetString(PyExc_FileNotFoundError, u8(file).c_str());
                throw py::error_already_set();
            }
            bl::doc::DocumentBase* d = host().open(file, &error);
            if (!d) {
                fail(error);
            }
            if (!error.isEmpty()) { // it is open, but not all of it
                warn(QFileInfo(file).fileName() + QStringLiteral(": ") + error);
            }
            return wrap(d);
        },
        py::arg("path"), "Opens a .blpart, .blasm, .bldraw, .blpcb, .blelec, STEP, IGES, BREP, STL, OBJ or 3MF file; a DXF file as a part with "
        "the drawing in Sketch1 on the Front plane. A STEP assembly comes in as one part with a body for each component; "
        "see import_assembly().");
    m.def("active", [] { return wrap(host().active()); }, "The document in front; None if there is none.");
    m.def(
        "documents",
        [] {
            py::list all;
            for (bl::doc::DocumentBase* d : host().documents()) {
                all.append(wrap(d));
            }
            return all;
        },
        "Every open document.");

    m.def("has_window", [] { return host().hasWindow(); }, "False in a headless run.");
    m.def(
        "selection",
        [] {
            py::list out;
            bl::doc::DocumentBase* const d = host().active();
            for (const Host::Picked& p : host().selection()) {
                const PyDocument document{d};
                TopLoc_Location placed;
                std::vector<const bl::kernel::NamedShape*> bodies;
                if (auto* part = qobject_cast<bl::doc::Document*>(d)) {
                    if (const bl::doc::Body* b = part->model().body(p.owner)) {
                        bodies.push_back(&b->named);
                    }
                } else if (auto* a = qobject_cast<bl::assembly::AssemblyDocument*>(d)) {
                    if (const bl::assembly::Component* c = a->model().component(p.owner); c && c->part) {
                        placed = TopLoc_Location(c->placement.trsf());
                        for (const bl::doc::Body& b : c->part->bodies) {
                            bodies.push_back(&b.named);
                        }
                    }
                }
                for (const bl::kernel::NamedShape* body : bodies) {
                    for (const PyFace& f : facesOf(document, p.owner, *body, placed, {})) {
                        if (f.own.IsSame(p.shape)) {
                            out.append(py::cast(f));
                        }
                    }
                    for (const PyEdge& e : edgesOf(document, p.owner, *body, placed, {})) {
                        if (e.own.IsSame(p.shape)) {
                            out.append(py::cast(e));
                        }
                    }
                }
            }
            return out;
        },
        "The faces and edges picked in the active document.");
    m.def(
        "run_command",
        [](const std::string& id) {
            if (!host().runCommand(q(id))) {
                throw Error("The command '" + id + "' does not exist or cannot run now.");
            }
        },
        py::arg("id"), "Runs a command of the window, such as \"view.fit\"; commands() lists them.");
    m.def(
        "commands",
        [] {
            py::list out;
            for (const QString& id : host().commands()) {
                out.append(u8(id));
            }
            return out;
        },
        "The ids run_command() takes.");
    m.def("status", [](const std::string& text) { host().showStatus(q(text)); }, py::arg("text"),
          "Shows a text in the status bar.");
}
