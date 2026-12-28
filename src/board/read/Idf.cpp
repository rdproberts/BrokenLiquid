#include "board/read/Idf.h"
#include "board/IdfFields.h"

#include <charconv>
#include <cmath>
#include <fstream>
#include <set>

namespace bl::board::idf {
namespace {

using namespace fields;
using Row = std::vector<std::string>;

std::string upper(std::string word) {
    for (auto& c : word) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    return word;
}

template <class T> T number(std::string_view text) {
    if (text.starts_with('+')) text.remove_prefix(1);
    T value{};
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    require(result.ec == std::errc{} && result.ptr == text.data() + text.size() && std::isfinite(value),
            "Expected a finite IDF number.");
    return value;
}

template <class T, size_t N> T keyword(const std::string& value, const std::array<const char*, N>& list) {
    const auto key = upper(value);
    for (size_t i = 0; i < N; ++i) {
        if (key == list[i]) return static_cast<T>(i);
    }
    throw std::invalid_argument("Unknown IDF keyword '" + value + "'.");
}

void tidy(Loop& loop) {
    auto& v = loop.vertices;
    if (v.size() == 2 && v.back().sweep == -360) v.back().sweep = 360;
    if (v.size() < 3) return;
    constexpr Length rounding = 1000; // a micrometre, as for outlines of board files
    const auto gap = v.back().point - v.front().point;
    if (std::abs(gap.x) <= rounding && std::abs(gap.y) <= rounding) v.back().point = v.front().point;
    for (size_t i = 1; i < v.size();) {
        if (v[i].point == v[i - 1].point && v[i].sweep == 0 && v.size() > 3) v.erase(v.begin() + i);
        else ++i;
    }
    if (v.front().point != v.back().point || (turned(loop) > 0) == (loop.label == 0)) return;
    // The other way round: each edge keeps its place, so its angle moves to its other end.
    Loop back{loop.label, {{v.back().point, v.front().sweep}}};
    for (size_t i = v.size() - 1; i > 0; --i) back.vertices.push_back({v[i - 1].point, -v[i].sweep});
    loop = std::move(back);
}

struct Records {
    std::string_view input;
    size_t line = 0;
    bool old = false;
    Row row;
    Unit unit = Unit::Mm;

    bool next() {
        row.clear();
        while (row.empty() && !input.empty()) {
            ++line;
            const auto newline = input.find('\n');
            auto text = input.substr(0, newline);
            input.remove_prefix(newline == input.npos ? input.size() : newline + 1);
            if (text.ends_with('\r')) text.remove_suffix(1);
            if (text.starts_with('#')) continue;
            require(text.find('\0') == text.npos, "Unexpected zero byte.");
            while (!text.empty()) {
                if (text.front() == ' ' || text.front() == '\t') {
                    text.remove_prefix(1);
                } else if (text.front() == '"') {
                    text.remove_prefix(1);
                    const auto end = text.find('"');
                    require(end != text.npos, "Missing closing quote.");
                    row.emplace_back(text.substr(0, end));
                    text.remove_prefix(end + 1);
                    require(text.empty() || text.front() == ' ' || text.front() == '\t', "Expected a space.");
                } else {
                    const auto end = text.find_first_of(" \t");
                    row.emplace_back(text.substr(0, end));
                    require(row.back().find('"') == std::string::npos, "Unexpected quote.");
                    text.remove_prefix(end == text.npos ? text.size() : end);
                }
            }
        }
        return !row.empty();
    }

    void count(size_t n) const {
        require(row.size() == n, "Wrong number of fields in the IDF record.");
    }

    void take(size_t n = 0) {
        require(next(), "Unexpected end of IDF file.");
        if (n) count(n);
    }

    bool end(const std::string& name) const {
        if (upper(row[0]) != ".END_" + name) return false;
        count(1);
        return true;
    }

    Owner owner() const {
        if (old && row.size() == 1) return Owner::Unowned;
        count(2);
        return keyword<Owner>(row[1], owners);
    }

    Header header(const std::string& type) {
        take(1);
        require(upper(row[0]) == ".HEADER", "Expected an IDF header.");
        take(5);
        require(upper(row[0]) == type, "Expected an IDF " + type + ".");
        old = row[1] == "2.0";
        require(old || row[1] == "3.0", "Expected IDF 3.0 or 2.0.");
        Header h{row[2], row[3], number<int>(row[4])};
        // The example board in section 5 uses mm/dd/yy. Use a 1970 to
        // 2069 window only for those older two-digit dates.
        if (h.date.size() == 17 && h.date[2] == '/' && h.date[5] == '/') {
            const auto year = h.date.substr(6, 2);
            h.date = (year >= "70" ? "19" : "20") + year + "/" + h.date.substr(0, 5) + h.date.substr(8);
        }
        try {
            check(h);
        } catch (const std::invalid_argument&) {
            h.date = Header{}.date; // nothing on the board depends on it
        }
        return h;
    }

    Length length(size_t i) const {
        const auto n = number<double>(row[i]) * scale(unit);
        require(std::abs(n) <= limit, "IDF length out of range.");
        return std::llround(n);
    }

    Point point(size_t i) const { return {length(i), length(i + 1)}; }

    std::vector<Loop> contours(const std::string& name, bool multiple, Component* component = nullptr) {
        std::vector<Loop> loops;
        for (;;) {
            take();
            if (end(name)) break;
            if (component && component->electrical && upper(row[0]) == "PROP") {
                count(3);
                require(!loops.empty(), "Properties must follow the outline.");
                component->properties.emplace_back(row[1], row[2]);
                continue;
            }
            require(!component || component->properties.empty(), "Outline cannot follow properties.");
            count(4);
            const int label = number<int>(row[0]);
            if (loops.empty() || loops.back().label != label) {
                require(multiple ? label == static_cast<int>(loops.size()) : loops.empty() && label <= 1,
                        "Unexpected IDF loop number.");
                loops.push_back({label, {}});
            }
            loops.back().vertices.push_back({point(1), number<double>(row[3])});
        }
        require(!loops.empty(), "Missing IDF outline.");
        for (auto& loop : loops) {
            tidy(loop);
            check(loop);
        }
        return loops;
    }

    Area area(const std::string& name) {
        Area a;
        a.kind = keyword<Kind>(name, areas);
        a.owner = owner();
        if (a.kind == Kind::Other) {
            take(3);
            a.name = row[0];
            a.height = length(1);
            a.side = keyword<Side>(row[2], sides);
        } else if (a.kind != Kind::ViaKeepout && !(old && a.kind == Kind::PlaceOutline)) {
            take();
            a.side = keyword<Side>(row[0], sides);
            if (a.kind == Kind::PlaceRegion) {
                count(2);
                a.name = row[1];
            } else if (a.kind == Kind::PlaceKeepout || (a.kind == Kind::PlaceOutline && row.size() > 1)) {
                count(2);
                a.height = length(1);
            } else count(1);
        }
        a.loops = contours(name, a.kind == Kind::Other);
        check(a);
        return a;
    }

    Board board() {
        Board b;
        b.header = header("BOARD_FILE");
        take(2);
        b.name = row[0];
        unit = b.unit = keyword<Unit>(row[1], units);
        take(1);
        require(end("HEADER"), "Expected the end of the IDF header.");
        take();
        require(upper(row[0]) == ".BOARD_OUTLINE", "Expected the IDF board outline.");
        b.owner = owner();
        take(1);
        b.thickness = length(0);
        require(b.thickness > 0, "Expected a positive board thickness.");
        b.outline = contours("BOARD_OUTLINE", true);
        for (bool placed = false;;) {
            if (placed && !next()) return b;
            if (!placed) take();
            require(row[0].starts_with('.'), "Expected an IDF section.");
            const auto name = upper(row[0].substr(1));
            if (name == "PLACEMENT") {
                count(1);
                placed = true;
                for (;;) {
                    take();
                    if (end(name)) break;
                    count(3);
                    Placement p{row[0], row[1], row[2]};
                    take(old ? 5 : 6);
                    p.at = point(0);
                    if (!old) p.offset = length(2);
                    p.angle = number<double>(row[row.size() - 3]);
                    p.side = keyword<Side>(row[row.size() - 2], sides);
                    p.status = keyword<Status>(row.back(), statuses);
                    require(p.side <= Side::Bottom && p.offset >= 0, "Check IDF placement side and offset.");
                    b.placements.push_back(std::move(p));
                }
            } else if (name == "DRILLED_HOLES") {
                count(1);
                for (;;) {
                    take();
                    if (end(name)) break;
                    count(old ? 5 : 7);
                    const auto plating = upper(row[3]);
                    require(plating == "PTH" || plating == "NPTH", "Expected PTH or NPTH.");
                    require(length(0) > 0, "Expected a positive drill diameter.");
                    b.holes.push_back({length(0), point(1), plating == "PTH", row[4], old ? "OTHER" : row[5],
                                       old ? Owner::Unowned : keyword<Owner>(row[6], owners)});
                }
            } else if (name == "NOTES") {
                count(1);
                for (;;) {
                    take();
                    if (end(name)) break;
                    count(5);
                    b.notes.push_back({point(0), length(2), length(3), row[4]});
                }
            } else {
                b.areas.push_back(area(name));
            }
        }
    }

    Library library() {
        Library lib;
        lib.header = header("LIBRARY_FILE");
        take(1);
        require(end("HEADER"), "Expected the end of the IDF library header.");
        std::set<std::pair<std::string, std::string>> seen;
        while (next()) {
            count(1);
            const auto token = upper(row.front());
            require(token == ".ELECTRICAL" || token == ".MECHANICAL", "Expected an IDF component.");
            Component c;
            c.electrical = token == ".ELECTRICAL";
            take(4);
            c.package = row[0];
            c.part = row[1];
            require(seen.emplace(c.package, c.part).second, "Duplicate IDF component.");
            unit = c.unit = keyword<Unit>(row[2], units);
            c.height = length(3);
            c.outline = contours(token.substr(1), false, &c).front();
            lib.components.push_back(std::move(c));
        }
        return lib;
    }
};

template <class Read> auto parse(std::string_view input, const char* file, Read read) {
    if (input.starts_with("\xEF\xBB\xBF")) input.remove_prefix(3);
    Records records{input};
    try {
        return (records.*read)();
    } catch (const std::invalid_argument& error) {
        const auto prefix = records.old ? "Cannot read this IDF 2.0 variant. " : "";
        throw std::invalid_argument(std::string(file) + " line " + std::to_string(records.line) + ". " +
                                    prefix + error.what());
    }
}

std::string contents(const std::filesystem::path& file) {
    std::ifstream stream(file, std::ios::binary | std::ios::ate);
    require(stream.good(), "Cannot open the IDF file.");
    const std::streamoff size = stream.tellg();
    require(size >= 0 && size <= 128 * 1024 * 1024, "Invalid IDF file size.");
    std::string data(static_cast<size_t>(size), '\0');
    require(bool(stream.seekg(0).read(data.data(), size)), "Cannot read the IDF file.");
    return data;
}

} // namespace

Board readBoard(std::string_view text) { return parse(text, "Board", &Records::board); }
Library readLibrary(std::string_view text) { return parse(text, "Library", &Records::library); }
Design read(const Files& files) { return {readBoard(files.board), readLibrary(files.library)}; }

Design open(const std::filesystem::path& board, const std::filesystem::path& library) {
    return read({contents(board), contents(library)});
}

} // namespace bl::board::idf
