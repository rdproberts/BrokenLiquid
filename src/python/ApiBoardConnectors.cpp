#include "python/ApiBoardPage.h"
#include "python/ApiBoardShape.h"

#include "board/Connectors.h"
#include "board/SolidBoard.h"
#include "board/SolidDocument.h"
#include "doc/BoardConnectors.h"

#include <algorithm>
#include <set>

namespace bl::python {
namespace {

using namespace py::literals;
using doc::BoardShape;
using doc::BoardWay;

constexpr std::array kSideNames{"+X", "+Y", "-X", "-Y"};

const BoardShape& solidShape(const PyBoard& b) {
    auto& solid = b.board().solid();
    solid.follow();
    const auto& features = solid.model().features;
    if (features.empty() || !features.front().board) {
        throw Error("There is no board yet.");
    }
    return *features.front().board;
}

py::list connectorsOf(const BoardShape& board) {
    py::list rows;
    for (const auto& part : board.placements) {
        const auto way = doc::wayOf(board, part);
        if (!way) {
            continue;
        }
        py::list pins;
        std::set<std::string> numbers;
        for (const auto& pin : part.pins) {
            if (numbers.insert(pin.number).second) {
                pins.append(py::dict("number"_a = pin.number, "name"_a = pin.name, "signal"_a = u8(doc::signalOf(pin))));
            }
        }
        rows.append(py::dict("reference"_a = part.reference, "kind"_a = part.kind, "bottom"_a = part.bottom,
                             "out"_a = *way == BoardWay::Up ? "up" : kSideNames.at(static_cast<std::size_t>(doc::sideOf(part, *way))), "pins"_a = pins));
    }
    return rows;
}

const BoardShape::Placement& placed(const BoardShape& board, const std::string& reference) {
    const auto part = std::ranges::find(board.placements, reference, &BoardShape::Placement::reference);
    if (part == board.placements.end()) {
        fail(QStringLiteral("There is no part called %1 on the board.").arg(q(reference)));
    }
    return *part;
}

// None: as it is worked out. A direction is one of the board and is kept as one of the part.
std::optional<BoardWay> wayFrom(const BoardShape::Placement& part, const py::object& out) {
    if (out.is_none()) return {};
    if (py::isinstance<py::bool_>(out)) return out.cast<bool>() ? BoardWay::Yes : BoardWay::No;
    const auto said = out.cast<std::string>();
    if (said == "up") return BoardWay::Up;
    const auto side = std::ranges::find(kSideNames, said, [](const char* name) { return std::string(name); });
    if (side == kSideNames.end()) {
        throw Error("Give \"up\", \"+X\", \"-X\", \"+Y\" or \"-Y\", True or False for whether it is a connector, or None.");
    }
    return doc::wayTo(part, static_cast<int>(side - kSideNames.begin()));
}

constexpr auto kOutHelp = "out: \"up\" away from the board, or \"+X\", \"-X\", \"+Y\", \"-Y\" as seen from above; True or False for whether it is a "
                          "connector at all; None to go by its reference, its footprint and its body again.";

} // namespace

void defineBoardConnectors(py::class_<PyBoard, PyDocument>& board) {
    board.def_property_readonly("connectors", [](const PyBoard& b) { return connectorsOf(solidShape(b)); },
                                "The connectors on the board: dictionaries of reference, kind, bottom, out (the way wires leave, \"up\" or a side such as "
                                "\"+X\") and pins with number, name and signal. They are connection points of the board in an assembly.")
        .def("set_connector", [](const PyBoard& b, const std::string& reference, const py::object& out) {
            const auto& part = placed(solidShape(b), reference);
            const auto way = wayFrom(part, out);
            const QString key = q(part.identity());
            b.board().transact(QStringLiteral("Connector %1").arg(q(reference)), [&](board::Design& design) {
                if (!way) return design.connectors.remove(key) > 0;
                const bool other = design.connectors.value(key, BoardWay::Up) != *way || !design.connectors.contains(key);
                design.connectors.insert(key, *way);
                return other;
            });
        }, "reference"_a, "out"_a, kOutHelp);
}

void defineBoardConnectors(py::class_<PyFeature>& feature) {
    feature.def_property_readonly("board_connectors", [](const PyFeature& f) {
            const auto& board = f.get().board;
            return board ? connectorsOf(*board) : py::list();
        }, "The connectors of a board from a file, as Board.connectors has them for a board design.")
        .def("set_board_connector", [](const PyFeature& f, const std::string& reference, const py::object& out) {
            if (!f.get().board) throw Error("This is no board.");
            auto next = std::make_shared<BoardShape>(*f.get().board);
            const auto& part = placed(*next, reference);
            if (const auto way = wayFrom(part, out)) next->connectors[part.identity()] = *way;
            else next->connectors.erase(part.identity());
            f.part.part().transact(QObject::tr("Connector %1").arg(q(reference)), [&](doc::PartModel& model) {
                model.feature(f.id)->board = next;
                return true;
            });
        }, "reference"_a, "out"_a, kOutHelp);
}

} // namespace bl::python
