#pragma once

// The `brokenliquid` Python module (PLAN.md 6.11): shared pieces of the files that define it. Include
// this before any Qt header: Python uses `slots` as a name.

#include <pybind11/embed.h>
#include <pybind11/stl.h>

#include "assembly/AssemblyDocument.h"
#include "doc/Document.h"
#include "board/BoardDocument.h"
#include "drawing/DrawingDocument.h"
#include "exchange/Share.h"
#include "kernel/Export.h"
#include "python/Host.h"

#include <TopLoc_Location.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <gp_Dir.hxx>
#include <gp_Mat.hxx>
#include <gp_Pnt.hxx>

#include <QPointer>
#include <QString>
#include <QUuid>

#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

namespace bl::python {

namespace py = pybind11;

// brokenliquid.Error
struct Error : std::runtime_error {
    using std::runtime_error::runtime_error;
};
[[noreturn]] void fail(const QString& why);
void warn(const QString& what); // as a UserWarning; throws where the script makes errors of them

inline QString q(const std::string& s) { return QString::fromStdString(s); }

// What __repr__ gives, which must not fail: of something deleted, or in a closed document, it says so
// ("<Component: The component has been deleted.>").
template <class Describe>
std::string reprOf(const char* kind, const Describe& describe) {
    try {
        return describe();
    } catch (const std::exception& e) {
        return std::string("<") + kind + ": " + e.what() + ">";
    }
}
inline std::string u8(const QString& s) { return s.toStdString(); }

// What scripts work in: the app's window or a headless run. Set while the module is usable.
Host& host();

// --- Values -------------------------------------------------------------------------------------------
// Numbers are millimetres and degrees, whatever the document shows; text can have units ("0.5in").

double lengthOf(const py::handle& value, const Units& units);
double degreesOf(const py::handle& value);
double radiansOf(const py::handle& value);
double finite(double value, const char* what); // the value, or an error saying what has to be a finite number
// "X", "+Y", "-Z" or three numbers.
gp_Dir directionOf(const py::handle& value);
gp_Pnt pointOf(const py::handle& value);
py::tuple tupleOf(const gp_XYZ& v);
py::object rowsOf(const gp_Mat& m); // ((a, b, c), (d, e, f), (g, h, i))
QString pathOf(const py::handle& value); // a str or a pathlib.Path, made absolute
QString outputPath(const py::handle& value);

// --- Handles ------------------------------------------------------------------------------------------
// What Python holds: the document and the id of a thing in it, looked up at every use.

struct PyDocument {
    QPointer<doc::DocumentBase> base;

    doc::DocumentBase& get() const;
    bool operator==(const PyDocument& o) const { return base == o.base; }
};

struct PyPart : PyDocument {
    doc::Document& part() const;
};

struct PyAssembly : PyDocument {
    assembly::AssemblyDocument& assembly() const;
};

struct PyDrawing : PyDocument {
    drawing::DrawingDocument& drawing() const;
};
struct PyBoard : PyDocument {
    board::BoardDocument& board() const;
};
py::tuple mm(planar::Point p); // (x, y), of a place on a page or a board

struct PySketch {
    PyPart part;
    QUuid id;

    const doc::SketchFeature& get() const;
    // Changes the sketch and solves it, as one undo step; nothing changes if `change` throws or the
    // sketch cannot be solved.
    void edit(const QString& label, const std::function<void(sketch::Sketch&)>& change) const;
};

// A point or curve of a sketch.
struct PyEntity {
    PySketch sketch;
    ::bl::sketch::Id id = 0;
};

struct PyFeature {
    PyPart part;
    QUuid id;

    const doc::Feature& get() const;
};

struct PyBody {
    PyPart part;
    QUuid id;

    const doc::Body& get() const;
};

// A face or edge as it was when asked for: its geometry from then, its name to find it again.
struct PyFace {
    PyDocument document;
    QUuid owner; // the body, or the component of an assembly
    kernel::FaceRef ref;
    TopoDS_Face shape; // in the document's coordinates
    TopoDS_Face own;   // as the body has it (in a component's part)
    TopLoc_Location placed;
    std::shared_ptr<const kernel::NamedShape> body; // the body it belongs to (for its edges)
};

struct PyEdge {
    PyDocument document;
    QUuid owner;
    TopoDS_Edge shape;
    TopoDS_Edge own;
    std::shared_ptr<const kernel::NamedShape> body;

    // Worked out when it is needed: that takes a while in a body with thousands of edges.
    kernel::EdgeRef ref() const { return kernel::edgeReferenceTo(*body, own); }
};

// What a filter asks for; unset members ask for nothing.
struct ShapeFilter {
    QString type;                   // "plane", "cylinder" ... "line", "circle", "arc" ...
    std::optional<gp_Dir> normal;   // flat faces: this way out
    std::optional<gp_Dir> parallel; // edges along it, faces with an axis along it
    std::optional<double> radius;
    std::string madeBy;             // a feature's naming key
};
ShapeFilter filterOf(const py::kwargs& kwargs, const Units& units);

// `placed`: where a component puts its part; nothing for the bodies of a part document. Filters and
// places are in the body's own coordinates: those do not change while mates move the component.
std::vector<PyFace> facesOf(const PyDocument& document, const QUuid& owner, const kernel::NamedShape& body,
                            const TopLoc_Location& placed, const ShapeFilter& filter);
std::vector<PyEdge> edgesOf(const PyDocument& document, const QUuid& owner, const kernel::NamedShape& body,
                            const TopLoc_Location& placed, const ShapeFilter& filter);
// The one nearest to `at`.
template <class T>
T nearest(const std::vector<T>& all, const gp_Pnt& at);

// The right kind of Python object for a document.
using DocumentWrapper = py::object (*)(doc::DocumentBase*);
void registerWrapper(const doc::DocumentType& type, DocumentWrapper wrap);
py::object wrap(doc::DocumentBase* document);

// Properties of a document as a dictionary.
drawing::DraftingStandard standardFrom(const std::string& name); // "ISO" or "ANSI"
drawing::Paper paperFrom(const std::string& name);       // "A3", "ANSI B"
py::dict propertiesOf(const std::vector<doc::CustomProperty>& properties);
std::vector<doc::CustomProperty> propertiesFrom(const py::dict& values);

void saveDocument(const PyDocument& document, const py::object& path, const py::object& text = py::none(), bool replace = false);

kernel::MeshQuality qualityFrom(const std::string& name); // "coarse", "normal", "fine"
// How to export: `quality` ("" for the usual) and `tolerance` (mm, or None); warns when the format is no mesh.
kernel::ExportOptions exportOptions(const std::string& quality, const py::object& tolerance, bool mesh);
// What export() and share() return.
py::dict exported(const QString& file, const kernel::ExportResult& result, bool atOrigin);
py::dict sharedDict(const QString& file, const exchange::Shared& shared);

// The parts of the module.
void definePart(py::module_& m);
void defineRendering(py::module_& m, py::class_<PyDocument>& document);
void defineAppearances(py::class_<PyPart, PyDocument>& part);
void defineManufacturing(py::module_& m, py::class_<PyPart, PyDocument>& part);
void sendToSlicer(const PyDocument& document, const std::string& handler);
void defineSketch(py::module_& m);
void defineAssembly(py::module_& m);
void defineDrawing(py::module_& m);
void defineBoard(py::module_& m);
void defineElectrical(py::module_& m);
void defineLayout(py::module_& m, py::class_<PyBoard, PyDocument>& board);
void defineBoardForm(py::module_& m, py::class_<PyBoard, PyDocument>& board);
void defineCopper(py::module_& m, py::class_<PyBoard, PyDocument>& board);
void defineLibrary(py::module_& m);
electrical::Symbol symbolGiven(const py::handle& dict); // like a symbol file. Raises Error with the reason

} // namespace bl::python
