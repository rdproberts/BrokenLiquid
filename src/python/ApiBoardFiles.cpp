#include "python/ApiBoardPage.h"

#include "board/CopperFill.h"
#include "board/FileCheck.h"
#include "board/Taken.h"

namespace bl::python {
namespace {

using namespace py::literals;
using board::FileFinding;

struct PyFileFinding {
    FileFinding it;
    std::optional<std::string> part;
};

QStringList pathsFrom(const py::object& files) {
    QStringList out;
    if (py::isinstance<py::list>(files) || py::isinstance<py::tuple>(files)) {
        for (const py::handle file : files) {
            out << pathOf(py::reinterpret_borrow<py::object>(file));
        }
    } else {
        out << pathOf(files);
    }
    return out;
}

std::vector<PyFileFinding> checkFiles(const PyBoard& b, const py::object& files) {
    const QStringList paths = pathsFrom(files);
    if (const QString why = b.board().copper().whyNotReady(); !why.isEmpty()) {
        fail(why);
    }
    const board::Design& design = b.board().design();
    board::FileReport report;
    try {
        const auto read = board::boardFilesIn(paths);
        report = board::FileCheck(design, {.made = board::madeOf(read)}).of(read);
    } catch (const std::exception& e) {
        throw Error(e.what());
    }
    std::vector<PyFileFinding> out;
    for (FileFinding& f : report.findings) {
        const board::Placement* p = design.layout.placements.find(f.item);
        out.push_back({std::move(f), p ? std::optional(u8(board::referenceOf(design, *p))) : std::nullopt});
    }
    return out;
}

} // namespace

void defineBoardFiles(py::module_& m, py::class_<PyBoard, PyDocument>& cls) {
    py::class_<PyFileFinding>(m, "FileFinding", "Something that files for a factory show differently from the board.")
        .def_property_readonly("kind", [](const PyFileFinding& f) { return std::string(board::keyOf(f.it.fault)); },
                               "unreadable, no-file, second-file, other-layer, misnamed, lies (mirrored, turned or moved as a whole), joined, cut, copper, "
                               "net-name, hole, edge, mask, paste, print, placement or parts-list.")
        .def_property_readonly("weight", [](const PyFileFinding& f) { return std::string(board::keyOf(f.it.weight)); }, "\"error\", or \"warning\" when it is about print only.")
        .def_property_readonly("file", [](const PyFileFinding& f) { return u8(f.it.file); }, "The name of the file. Empty: it is about none, or about several.")
        .def_property_readonly("layer", [](const PyFileFinding& f) { return f.it.layer ? std::optional(board::keyOf(*f.it.layer)) : std::nullopt; }, "Such as \"top-copper\", or None.")
        .def_property_readonly("text", [](const PyFileFinding& f) { return u8(f.it.text); })
        .def_property_readonly("help", [](const PyFileFinding& f) { return u8(f.it.help); }, "What to do about it.")
        .def_property_readonly("at", [](const PyFileFinding& f) -> std::optional<std::pair<double, double>> {
            return f.it.at ? std::optional(std::pair(planar::toMm(f.it.at->x), planar::toMm(f.it.at->y))) : std::nullopt;
        }, "Where on the board, (x, y) in mm, or None.")
        .def_property_readonly("width", [](const PyFileFinding& f) { return planar::toMm(f.it.width); }, "In mm, how wide the difference is at its widest. 0: it is none of an area.")
        .def_readonly("part", &PyFileFinding::part, "The reference of the part it is about, or None.")
        .def("__repr__", [](const PyFileFinding& f) { return "<FileFinding " + std::string(board::keyOf(f.it.fault)) + ": " + u8(f.it.text) + ">"; });

    cls.def("check_files", &checkFiles, "files"_a,
            "Whether files for a factory show this board: a list of FileFinding, empty when they do. files: a folder, a ZIP file, a file, or "
            "a list of them, with the Gerber and drill files and, when they are there, the placement file and the parts list as CSV. It compares the copper of "
            "every layer, which pads are joined, the holes, the edge, the solder mask, the paste and the print. It does not say that the "
            "board will work, or that a factory can make it.");
}

} // namespace bl::python
