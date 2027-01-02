#include "fabrication/read/Drill.h"
#include "fabrication/read/Parsing.h"

#include <algorithm>
#include <cctype>

namespace bl::fabrication::read {
namespace {

using namespace detail;

// XNC Format Specification 2021.11, sections 3 and 4. The extra commands
// below cover older drill tapes with implied decimal places and G85 slots.
struct Tool {
    Length diameter;
    std::optional<bool> plated;
    Attributes attributes;
};

std::string compact(View s) {
    std::string result;
    for (unsigned char c : s) {
        if (!std::isspace(c)) result += static_cast<char>(std::toupper(c));
    }
    return result;
}

// `word` with no other letter beside it: "PTH" is not in "DEPTH".
bool says(const std::string& text, View word) {
    const auto letter = [&](size_t i) { return i < text.size() && std::isalpha(static_cast<unsigned char>(text[i])); };
    for (auto i = text.find(word); i != text.npos; i = text.find(word, i + 1)) {
        if (!(i && letter(i - 1)) && !letter(i + word.size())) return true;
    }
    return false;
}

// Whether positions are whole numbers with the decimal places left out. The strict subset writes
// "METRIC" and decimals, and files as old as the machines write "METRIC" and leave them out.
bool impliedPlaces(View input) {
    size_t longest = 0;
    for (auto line : split(input, '\n')) {
        const auto s = compact(line.substr(0, line.find(';')));
        if (!s.starts_with('X') && !s.starts_with('Y') && !s.starts_with("G0")) continue;
        if (s.find('.') != s.npos) return false;
        for (auto rest = View(s); !rest.empty();) {
            const auto number = digits(rest);
            if (!rest.empty()) rest.remove_prefix(1);
            longest = std::max(longest, number.size());
        }
    }
    return longest > 3;
}

struct Drill {
    Format f;
    bool implied = false; // see impliedPlaces
    bool header = false;
    Plot plot;
    Attributes tools, objects;
    std::optional<bool> plated;
    std::map<int, Tool> table;
    int selected = 0;
    int mode = 5;
    Point at;
    bool down = false, ended = false;
    Length radius = 0;

    void comment(View text) {
        const auto prefix = text.find("#@!");
        if (prefix != View::npos) {
            text.remove_prefix(prefix + 3);
            while (text.starts_with(' ')) text.remove_prefix(1);
            expect(text.size() >= 2, "Incomplete drill attribute.");
            auto value = text.substr(2);
            if (text.starts_with("TF")) attribute(plot.file, value);
            else if (text.starts_with("TA")) attribute(tools, value);
            else if (text.starts_with("TO")) attribute(objects, value);
            else if (text.starts_with("TD")) {
                if (value.empty()) {
                    objects.clear();
                    tools.clear();
                } else {
                    tools.erase(std::string(value));
                    objects.erase(std::string(value));
                }
            } else plot.unknown.emplace_back(text);
        }
        const auto s = compact(text);
        const auto format = s.find("FORMAT=");
        if (format != s.npos) {
            auto fields = View(s).substr(format + 7);
            if (fields.starts_with('{')) fields.remove_prefix(1);
            const auto whole = digits(fields);
            if (!whole.empty() && fields.starts_with(':')) {
                fields.remove_prefix(1);
                f.whole = integer(whole);
                f.fraction = integer(digits(fields));
                expect(f.whole > 0 && f.whole <= 6 && f.fraction <= 8, "Unsupported drill precision.");
            }
        }
        std::string upper;
        for (unsigned char c : text) upper += static_cast<char>(std::toupper(c));
        if (says(upper, "NPTH") || says(upper, "NON_PLATED") || says(upper, "NON-PLATED") ||
            says(upper, "NON PLATED") || says(upper, "NONPLATED")) plated = false;
        else if (says(upper, "PLATED") || says(upper, "PTH")) plated = true;
    }

    void old(View name) { // each is named once
        if (std::ranges::find(plot.legacy, name) == plot.legacy.end()) plot.legacy.emplace_back(name);
    }

    void units(View s) {
        const bool imperial = s.starts_with("INCH") || s == "M72";
        f.unit = imperial ? inch : mm;
        const bool plain = s == "METRIC" || s == "INCH";
        if (plain && !implied) return;
        old(plain ? "decimal places left out" : s);
        // LZ on older drill tapes keeps the leading zeroes, unlike Gerber FS.
        f.padRight = s.find(",LZ") != s.npos;
        const auto dot = s.find('.');
        if (dot != s.npos) {
            auto left = s.substr(0, dot);
            left.remove_prefix(left.rfind(',') + 1);
            auto right = s.substr(dot + 1);
            f.whole = int(left.size());
            f.fraction = int(digits(right).size());
            expect(f.whole > 0 && f.whole <= 6 && f.fraction > 0 && f.fraction <= 8, "Invalid drill mask.");
        } else if (!f.whole) {
            f.whole = imperial ? 2 : 3;
            f.fraction = imperial ? 4 : 3;
        }
    }

    void add(Point p, bool slot, std::optional<Point> centre = {}, bool cw = false) {
        expect(table.contains(selected), "Select a drill tool first.");
        expect(plot.shapes.size() < maxShapes, "Too many drill hits.");
        const auto& tool = table.at(selected);
        auto& shape = plot.shapes.emplace_back();
        shape.kind = slot ? Shape::Stroke : Shape::Flash;
        shape.tool = selected;
        shape.diameter = tool.diameter;
        shape.plated = tool.plated;
        shape.attributes = tool.attributes;
        for (const auto& [key, value] : objects) shape.attributes[key] = value;
        shape.at = p;
        shape.edge = {at, p, centre, cw};
        at = p;
    }

    Point position(View& s, Point base) const {
        auto p = f.relative ? Point{} : base;
        bool any = false;
        while (s.starts_with('X') || s.starts_with('Y')) {
            const bool x = s.front() == 'X';
            s.remove_prefix(1);
            (x ? p.x : p.y) = f.value(decimal(s));
            any = true;
        }
        expect(any, "Missing drill position.");
        return checked(f.relative ? base + p : p);
    }

    void route(Point p, View tail) {
        if (!down) {
            at = p;
            return;
        }
        if (mode == 1) return add(p, true);
        expect(mode == 2 || mode == 3, "Expected a route command.");
        const bool cw = mode == 2;
        if (tail.starts_with('I') || tail.starts_with('J')) {
            Point ij;
            while (!tail.empty()) {
                const auto axis = tail.front();
                tail.remove_prefix(1);
                expect(axis == 'I' || axis == 'J', "Invalid drill arc offset.");
                (axis == 'I' ? ij.x : ij.y) = f.value(decimal(tail));
            }
            expect(ij != Point{}, "Invalid drill arc centre.");
            return add(p, true, checked(at + ij), cw);
        }
        if (tail.starts_with('A')) radius = f.value(tail.substr(1));
        const auto d = p - at;
        const double chord = std::hypot(double(d.x), double(d.y));
        expect(chord > 0 && chord <= 2 * radius, "Invalid drill arc radius.");
        const auto height = std::sqrt(std::max(0.0, double(radius) * radius - chord * chord / 4));
        const auto k = (cw ? -height : height) / chord;
        const Point centre{nm((p.x + at.x) * 0.5 - d.y * k), nm((p.y + at.y) * 0.5 + d.x * k)};
        add(p, true, centre, cw);
    }

    void line(View s) {
        if (s.empty()) return;
        if (s == "M48" || s == "%" || s == "M95") {
            header = s == "M48";
            return;
        }
        expect(!ended, "Data after the end of the drill file.");
        if (s == "M30" || s == "M00") {
            ended = true;
            return;
        }
        if (s.starts_with("INCH") || s.starts_with("METRIC") || s == "M71" || s == "M72") return units(s);
        if (s == "ICI,ON" || s == "ICI,OFF" || s == "G90" || s == "G91") {
            f.relative = s == "ICI,ON" || s == "G91";
            old(s);
            return;
        }
        // For the machine and its operator: which edition of the commands, tool checks, stops, messages.
        for (const View start : {"FMAT,2", "VER,", "DETECT,", "ATC,", "TCST,", "M06", "M09", "M47"}) {
            if (s.starts_with(start)) return old(start);
        }
        if (s == "M15" || s == "M16" || s == "M17") {
            down = s == "M15";
            return;
        }
        if (s.starts_with('T')) {
            s.remove_prefix(1);
            const auto id = integer(digits(s));
            const auto c = s.find('C');
            if (c == s.npos) {
                expect(!id || table.contains(id), "Undefined drill tool.");
                selected = id;
            } else {
                s.remove_prefix(c + 1);
                const auto size = nm(real(decimal(s)) * f.unit);
                expect(id && size > 0, "Invalid drill tool.");
                table[id] = {size, plated, tools};
                if (!header) selected = id; // a tape without a header changes to the tool it names
            }
            return;
        }
        if (s.starts_with('R')) {
            old("R");
            s.remove_prefix(1);
            const int n = integer(digits(s));
            expect(n > 0 && size_t(n) <= maxShapes - plot.shapes.size(), "Invalid repeat count.");
            const auto d = position(s, {});
            for (int i = 0; i < n; ++i) add(checked(at + d), false);
            return;
        }
        if (const auto slot = s.find("G85"); slot != View::npos) {
            auto start = s.substr(0, slot);
            if (!start.empty()) at = position(start, at);
            s.remove_prefix(slot + 3);
            const auto p = position(s, at);
            expect(start.empty() && s.empty(), "Invalid drill slot.");
            old("G85");
            return add(p, true);
        }
        if (s.starts_with('G')) {
            const auto command = s;
            s.remove_prefix(1);
            const int code = integer(digits(s));
            if (code == 0 || code == 1 || code == 2 || code == 3 || code == 5) mode = code;
            else if (code == 81) { // drilling, before G05 took its place
                mode = 5;
                old("G81");
            } else {
                plot.unknown.emplace_back(command);
                return;
            }
            if (s.empty()) return;
        }
        if (s.starts_with('X') || s.starts_with('Y')) {
            const auto p = position(s, at);
            if (mode == 5) add(p, false);
            else if (mode == 0) at = p;
            else route(p, s);
            if (!s.empty() && mode != 2 && mode != 3) plot.unknown.emplace_back(s);
        } else plot.unknown.emplace_back(s);
    }
};

} // namespace

Plot drill(std::string_view input) {
    Drill state;
    if (input.starts_with("\xEF\xBB\xBF")) input.remove_prefix(3);
    state.implied = impliedPlaces(input);
    for (auto line : split(input, '\n')) {
        if (line.ends_with('\r')) line.remove_suffix(1);
        const auto comment = line.find(';');
        if (comment != View::npos) state.comment(line.substr(comment + 1));
        state.line(compact(line.substr(0, comment)));
    }
    expect(state.ended && !state.down, "Incomplete drill file.");
    state.plot.step = state.f.unit == inch ? 2540 : 1000; // ten-thousandths of an inch, micrometres
    return std::move(state.plot);
}

} // namespace bl::fabrication::read
