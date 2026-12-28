#include "board/Idf.h"
#include "board/IdfFields.h"
#include "core/SafeFile.h"

#include <charconv>
#include <chrono>
#include <cmath>
#include <fstream>
#include <numbers>
#include <set>

namespace bl::board::idf {
namespace fields {

void check(const Header& header) {
    const auto& date = header.date;
    const auto bad = "Expected an IDF date in yyyy/mm/dd.hh:mm:ss format.";
    require(date.size() == 19, bad);
    constexpr std::string_view pattern = "YYYY/MM/DD.hh:mm:ss";
    for (size_t i = 0; i < date.size(); ++i) {
        const auto c = pattern[i];
        require(c == '/' || c == '.' || c == ':' ? date[i] == c : date[i] >= '0' && date[i] <= '9', bad);
    }
    const auto number = [&](size_t i) { return std::stoi(date.substr(i, 2)); };
    const auto day = std::chrono::year(std::stoi(date.substr(0, 4))) / number(5) / number(8);
    require(day.ok() && number(11) < 24 && number(14) < 60 && number(17) < 60, bad);
}

double turned(const Loop& loop) {
    const auto& v = loop.vertices;
    // Twice the chord polygon area plus signed circular segments. Compute
    // relative to the first vertex so a small distant outline retains its sign.
    double area = 0;
    for (size_t i = 1; i < v.size(); ++i) {
        const auto a = v[i - 1].point - v.front().point, b = v[i].point - v.front().point;
        area += double(a.x) * b.y - double(a.y) * b.x;
        if (v[i].sweep != 0) {
            const double t = v[i].sweep * std::numbers::pi / 180;
            const auto d = b - a;
            const double chord2 = double(d.x) * d.x + double(d.y) * d.y;
            const double s = std::sin(t / 2);
            area += chord2 * (std::abs(t) < 1e-4 ? t / 6 : (t - std::sin(t)) / (4 * s * s));
        }
    }
    return area;
}

void check(const Loop& loop) {
    const auto& v = loop.vertices;
    require(loop.label >= 0 && v.size() >= 2 && v.front().sweep == 0, "Invalid IDF loop start.");
    for (const auto& vertex : v) {
        const auto p = vertex.point;
        require(p.x >= -limit && p.x <= limit && p.y >= -limit && p.y <= limit,
                "IDF coordinate out of range.");
    }
    if (v.size() == 2 && v.back().sweep == 360) {
        require(v.front().point != v.back().point, "An IDF circle needs a radius.");
        return;
    }
    require(v.size() >= 3 && v.front().point == v.back().point, "The IDF outline is open.");
    for (size_t i = 1; i < v.size(); ++i) {
        require(v[i].point != v[i - 1].point && std::abs(v[i].sweep) < 360, "Invalid IDF edge or arc angle.");
    }
    const double area = turned(loop);
    require(loop.label ? area < 0 : area > 0, "Check the winding and area of the IDF loop.");
}

void check(const Area& a) {
    const bool other = a.kind == Kind::Other;
    const bool route = a.kind == Kind::RouteOutline || a.kind == Kind::RouteKeepout;
    const bool height = other || a.kind == Kind::PlaceKeepout;
    require(!a.loops.empty() && (other || (a.loops.size() == 1 && a.loops[0].label <= 1)),
            "Invalid number of IDF area loops.");
    require(route || a.side <= Side::Both, "Invalid side for an IDF area.");
    if (other) require(a.side != Side::Both, "Choose one side for another outline.");
    if (a.kind == Kind::ViaKeepout) require(a.side == Side::Both, "A via keep-out crosses the board.");
    require((other || a.kind == Kind::PlaceRegion) == !a.name.empty(), "Check the IDF area name.");
    require(a.kind == Kind::PlaceOutline || a.height.has_value() == height, "Check the IDF area height.");
    if (a.height) require(*a.height >= 0, "IDF area height cannot be negative.");
}

} // namespace fields
namespace {

using namespace fields;

std::string quoted(const std::string& s) {
    require(s.find_first_of("\"\r\n") == std::string::npos && s.find('\0') == std::string::npos,
            "IDF text cannot contain quotes, zero bytes or line breaks.");
    return "\"" + s + "\"";
}

std::string angle(double value) {
    require(std::isfinite(value), "Invalid IDF angle.");
    char text[384];
    const auto result = std::to_chars(text, text + sizeof(text), value == 0 ? 0 : value, std::chars_format::fixed);
    require(result.ec == std::errc{}, "IDF angle is out of range.");
    return {text, result.ptr};
}

struct Writer {
    std::string out;
    Unit unit = Unit::Mm;

    void header(const Header& h, const std::string& type) {
        check(h);
        out = ".HEADER\n" + type + " 3.0 " + quoted(h.source) + " " + h.date + " " +
              std::to_string(h.revision) + "\n";
    }

    // Six decimal places resolve 1 nm in mm and better than 1 nm in THOU.
    std::string length(Length value) const {
        require(value >= -limit && value <= limit, "IDF length out of range.");
        const auto divisor = scale(unit), n = std::abs(value);
        const auto fraction = ((n % divisor) * 1'000'000 + divisor / 2) / divisor;
        return (value < 0 ? "-" : "") + std::to_string(n / divisor) + "." +
               std::to_string(1'000'000 + fraction).substr(1);
    }

    std::string xy(Point p) const { return length(p.x) + " " + length(p.y); }

    void loop(const Loop& loop) {
        check(loop);
        for (const auto& v : loop.vertices) {
            out += std::to_string(loop.label) + " " + xy(v.point) + " " + angle(v.sweep) + "\n";
        }
    }

    void contours(const std::vector<Loop>& loops) {
        require(!loops.empty(), "Missing IDF outline.");
        for (size_t i = 0; i < loops.size(); ++i) {
            require(loops[i].label == static_cast<int>(i), "Number IDF cut-outs in order.");
            loop(loops[i]);
        }
    }

    void area(const Area& a) {
        check(a);
        const auto name = word(a.kind, areas);
        out += "." + name + " " + word(a.owner, owners) + "\n";
        if (a.kind == Kind::Other) {
            out += quoted(a.name) + " " + length(*a.height) + " " + word(a.side, sides) + "\n";
            contours(a.loops);
        } else {
            if (a.kind != Kind::ViaKeepout) {
                out += word(a.side, sides);
                if (a.height) out += " " + length(*a.height);
                if (!a.name.empty()) out += " " + quoted(a.name);
                out += "\n";
            }
            loop(a.loops.front());
        }
        out += ".END_" + name + "\n";
    }
};

} // namespace

std::string writeBoard(const Board& b) {
    Writer w;
    w.header(b.header, "BOARD_FILE");
    w.unit = b.unit;
    auto& out = w.out;
    out += quoted(b.name) + " " + word(b.unit, units) + "\n.END_HEADER\n";
    require(b.thickness > 0, "Expected a positive IDF board thickness.");
    out += ".BOARD_OUTLINE " + word(b.owner, owners) + "\n" + w.length(b.thickness) + "\n";
    w.contours(b.outline);
    out += ".END_BOARD_OUTLINE\n";
    for (const auto& area : b.areas) w.area(area);
    if (!b.holes.empty()) {
        out += ".DRILLED_HOLES\n";
        for (const auto& h : b.holes) {
            require(h.diameter > 0 && !h.kind.empty(), "Check the IDF drill diameter and type.");
            out += w.length(h.diameter) + " " + w.xy(h.at) + (h.plated ? " PTH " : " NPTH ") +
                   quoted(h.reference) + " " + quoted(h.kind) + " " + word(h.owner, owners) + "\n";
        }
        out += ".END_DRILLED_HOLES\n";
    }
    if (!b.notes.empty()) {
        out += ".NOTES\n";
        for (const auto& n : b.notes) {
            out += w.xy(n.at) + " " + w.length(n.height) + " " + w.length(n.width) + " " + quoted(n.text) + "\n";
        }
        out += ".END_NOTES\n";
    }
    out += ".PLACEMENT\n";
    for (const auto& p : b.placements) {
        require(p.offset >= 0 && p.side <= Side::Bottom, "Check IDF placement side and offset.");
        out += quoted(p.package) + " " + quoted(p.part) + " " + quoted(p.reference) + "\n" +
               w.xy(p.at) + " " + w.length(p.offset) + " " + angle(p.angle) + " " + word(p.side, sides) +
               " " + word(p.status, statuses) + "\n";
    }
    return out + ".END_PLACEMENT\n";
}

std::string writeLibrary(const Library& lib) {
    Writer w;
    w.header(lib.header, "LIBRARY_FILE");
    auto& out = w.out;
    out += ".END_HEADER\n";
    for (const auto& c : lib.components) {
        const std::string type = c.electrical ? "ELECTRICAL" : "MECHANICAL";
        require(c.outline.label <= 1, "Check the IDF component loop number.");
        require(c.electrical || c.properties.empty(), "Only electrical IDF parts can have properties.");
        w.unit = c.unit;
        out += "." + type + "\n" + quoted(c.package) + " " + quoted(c.part) + " " + word(c.unit, units) +
               " " + w.length(c.height) + "\n";
        w.loop(c.outline);
        for (const auto& [name, value] : c.properties) out += "PROP " + quoted(name) + " " + quoted(value) + "\n";
        out += ".END_" + type + "\n";
    }
    return out;
}

Files write(const Design& d) {
    std::set<std::pair<std::string, std::string>> keys;
    for (const auto& c : d.library.components) {
        require(keys.emplace(c.package, c.part).second, "A component is repeated in the IDF library.");
    }
    for (const auto& p : d.board.placements) {
        require(keys.contains({p.package, p.part}), "A placed component is missing from the IDF library.");
    }
    return {writeBoard(d.board), writeLibrary(d.library)};
}

void save(const Design& design, const std::filesystem::path& board, const std::filesystem::path& library) {
    const auto files = write(design);
    require(board.has_filename() && library.has_filename() && board != library &&
                board.parent_path() == library.parent_path(),
            "Choose two different IDF files in the same folder.");
    const auto put = [](const std::filesystem::path& path, const std::string& data) {
        std::ofstream stream(path, std::ios::binary);
        stream.write(data.data(), static_cast<std::streamsize>(data.size()));
        stream.close();
        return stream.good();
    };
    const auto stage = [&](const std::filesystem::path& path) {
        const auto second = path.parent_path() / library.filename();
        return put(path, files.board) && !std::filesystem::exists(second) && put(second, files.library);
    };
    std::string error;
    if (!safefile::writeBeside(board, stage, error))
        throw std::runtime_error(error.empty() ? "Cannot write the IDF files." : error);
}

} // namespace bl::board::idf
