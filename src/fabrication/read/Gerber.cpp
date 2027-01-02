#include "fabrication/read/Parsing.h"

#include <algorithm>
#include <cctype>
#include <limits>
#include <tuple>

namespace bl::fabrication::read {
namespace {

using namespace detail;

// Gerber Layer Format Specification 2026.05, sections 3–5 and the
// deprecated commands appendix. All geometry here is in file order.
struct Tool {
    Length diameter = 0;
    bool round = false, rectangle = false;
    std::shared_ptr<const Area> mask;
    std::vector<Shape> block;
    Attributes attributes;
};

struct State {
    Point at;
    int selected = 0, mode = 1, operation = 2;
    bool single = false, clear = false;
    int mirror = 0;
    double angle = 0, scale = 1;
};

struct Capture {
    size_t first;
    int code; // zero denotes a repeat
    int x = 1, y = 1;
    Point step;
};

void merge(Attributes& out, const Attributes& attrs) {
    for (const auto& [key, fields] : attrs) out[key] = fields;
}

void place(Shape& item, Point at, double rotation = 0, double scale = 1, int mirror = 0) {
    const bool change = rotation || scale != 1 || mirror;
    const auto move = [&](Point p) {
        return checked(at + (change ? transform(p, rotation, scale, mirror) : p));
    };
    const auto edge = [&](Edge& e) {
        e.start = move(e.start);
        e.end = move(e.end);
        if (e.centre) e.centre = move(*e.centre);
        if (mirror == 1 || mirror == 2) e.clockwise = !e.clockwise;
    };
    item.diameter = nm(item.diameter * scale);
    if (item.mask && change)
        item.mask = std::make_shared<Area>(moved(*item.mask, {}, rotation, scale, mirror));
    if (item.kind == Shape::Flash) {
        item.at = move(item.at);
    } else if (item.kind == Shape::Stroke) {
        edge(item.edge);
    } else {
        for (auto& path : item.contours) {
            for (auto& e : path) edge(e);
        }
    }
}

class Reader {
public:
    Plot parse(View input);

private:
    Plot plot;
    State state;
    Format f;
    Attributes apertures, objects;
    std::map<int, Tool> tools;
    std::map<std::string, View> macros;
    std::map<std::tuple<int, int, double, double>, std::shared_ptr<const Area>> masks;
    std::vector<Capture> stack;
    std::optional<Shape> region;
    bool ended = false;
    // The old commands for the whole image: mirrored, scaled, moved, turned and then its axes
    // exchanged, in whatever order the file gives them.
    Point offset;
    double imageAngle = 0, imageScale = 1;
    int imageMirror = 0;
    bool exchanged = false;

    void extended(View s);
    void command(View s);
    void define(View s);
    void close(bool repeat);
    void draw(Point p, Point ij);
    void flash(Point p);
    void placeImage();
    void old(std::string name) { // each is named once
        if (std::ranges::find(plot.legacy, name) == plot.legacy.end()) plot.legacy.push_back(std::move(name));
    }
    Edge arc(Point p, Point ij) const;
    void add(Shape s) {
        expect(plot.shapes.size() < maxShapes, "Too many objects.");
        plot.shapes.push_back(std::move(s));
    }
};

void Reader::define(View s) {
    expect(f.unit && s.starts_with('D'), "Aperture needs units and a D code.");
    s.remove_prefix(1);
    const int id = integer(digits(s));
    expect(id >= 10 && !tools.contains(id), "Invalid or duplicate aperture.");
    auto& tool = tools[id];
    tool.attributes = apertures;
    const auto comma = s.find(',');
    const auto name = std::string(s.substr(0, comma));
    std::vector<double> args;
    if (comma != View::npos) {
        for (auto value : split(s.substr(comma + 1), 'X')) args.push_back(real(value));
    }
    const auto size = [&](size_t i) {
        expect(i < args.size(), "Missing aperture dimension.");
        return nm(f.unit * args[i]);
    };
    Area shape;
    size_t hole = args.size();
    if (name == "C") {
        tool.diameter = size(0);
        expect(tool.diameter >= 0, "Invalid aperture diameter.");
        hole = 1;
        tool.round = args.size() == 1;
        if (tool.diameter) shape = Area::circle({}, (tool.diameter + 1) / 2);
    } else if (name == "R" || name == "O") {
        const auto w = size(0), h = size(1);
        expect(w > 0 && h > 0, "Invalid pad size.");
        const Point lo{-w / 2, -h / 2};
        shape = Area::rectangle(lo, lo + Point{w, h}, name == "R" ? 0 : std::min(w, h) / 2);
        hole = 2;
        tool.rectangle = name == "R" && args.size() == 2;
    } else if (name == "P") {
        expect(args.size() >= 2 && args[1] >= 3 && args[1] <= 12 && std::floor(args[1]) == args[1],
               "Invalid regular polygon sides.");
        shape = polygon(int(args[1]), {}, size(0), args.size() >= 3 ? args[2] : 0);
        hole = 3;
    } else {
        expect(macros.contains(name), "Undefined aperture template.");
        shape = macro(macros.at(name), args, f.unit, plot);
    }
    if (args.size() > hole) {
        expect(size(hole) > 0 && args.size() <= hole + 2, "Invalid aperture hole.");
        if (args.size() == hole + 2) {
            shape = shape.subtract(box({}, size(hole), size(hole + 1)));
            old("rectangular hole");
        } else {
            shape = shape.subtract(Area::circle({}, (size(hole) + 1) / 2));
        }
    }
    tool.mask = std::make_shared<Area>(std::move(shape));
}

void Reader::close(bool repeat) {
    expect(!stack.empty() && (stack.back().code == 0) == repeat && !region, "Mismatched block ending.");
    const auto group = stack.back();
    stack.pop_back();
    const auto last = plot.shapes.size();
    if (!repeat) {
        expect(!tools.contains(group.code) && last > group.first, "Empty or repeated aperture block.");
        auto& tool = tools[group.code];
        tool.attributes = apertures;
        for (size_t i = group.first; i < last; ++i) tool.block.push_back(std::move(plot.shapes[i]));
        plot.shapes.resize(group.first);
        return; // what was set inside the block stays set
    }
    const auto copies = size_t(group.x) * group.y;
    expect(last - group.first <= (maxShapes - group.first) / copies, "Repeat exceeds object limit.");
    // Complete each column before advancing to the next. An erase in a
    // later copy can remove copper under it in an earlier copy.
    for (int x = 0; x < group.x; ++x) {
        for (int y = 0; y < group.y; ++y) {
            if (!x && !y) continue;
            for (size_t i = group.first; i < last; ++i) {
                auto item = plot.shapes[i];
                place(item, {x * group.step.x, y * group.step.y});
                add(std::move(item));
            }
        }
    }
}

void Reader::flash(Point p) {
    expect(!region && tools.contains(state.selected), "Flash without a defined aperture.");
    auto& t = tools.at(state.selected);
    if (!t.block.empty()) {
        for (auto item : t.block) {
            item.fromBlock = true;
            place(item, p, state.angle, state.scale, state.mirror);
            item.clear ^= state.clear;
            merge(item.attributes, t.attributes);
            merge(item.attributes, objects);
            add(std::move(item));
        }
        return;
    }
    Shape item;
    item.at = p;
    item.tool = state.selected;
    item.clear = state.clear;
    item.attributes = t.attributes;
    merge(item.attributes, objects);
    item.diameter = nm(t.diameter * state.scale);
    auto& mask = masks[{item.tool, state.mirror, state.angle, state.scale}];
    if (!mask) {
        if (state.mirror || state.angle || state.scale != 1) {
            mask = std::make_shared<Area>(moved(*t.mask, {}, state.angle, state.scale, state.mirror));
        } else mask = t.mask;
    }
    item.mask = mask;
    add(std::move(item));
}

Edge Reader::arc(Point p, Point ij) const {
    const Point start = state.at;
    const bool cw = state.mode == 2;
    const double radius = std::hypot(double(ij.x), double(ij.y));
    // Between quadrants this is no turn at all, and otherwise a full one.
    if (state.single && p == start) return {start, p};
    expect(radius > 0, "Missing arc centre.");
    // The ends are never exactly as far from the centre as each other: every coordinate is rounded,
    // by this file and by the program before it.
    const double allowed = std::max({1000.0, 2 * f.unit * std::pow(10.0, -f.fraction), radius / 100});
    double best = std::numeric_limits<double>::infinity();
    Point centre;
    for (int x : {1, -1}) {
        for (int y : {1, -1}) {
            if (!state.single && (x < 0 || y < 0)) continue;
            const auto c = start + Point{x * ij.x, y * ij.y};
            const auto u = start - c, v = p - c;
            const double cross = double(u.x) * v.y - double(u.y) * v.x;
            const double dot = double(u.x) * v.x + double(u.y) * v.y;
            if (state.single && ((cw ? -cross : cross) <= 0 || dot < -radius * allowed)) continue;
            const auto error = std::abs(std::hypot(double(v.x), double(v.y)) - radius);
            if (error < best) {
                best = error;
                centre = c;
            }
        }
    }
    expect(best <= allowed, "Inconsistent arc radii.");
    return {start, p, checked(centre), cw};
}

void Reader::draw(Point p, Point ij) {
    const Edge edge = state.mode == 1 ? Edge{state.at, p} : arc(p, ij);
    if (region) {
        if (region->contours.empty()) { // older files start where the last command ended
            old("region without a start");
            region->contours.emplace_back();
        }
        region->contours.back().push_back(edge);
        return;
    }
    Shape item;
    item.kind = Shape::Stroke;
    item.edge = edge;
    item.tool = state.selected;
    item.clear = state.clear;
    if (state.selected) {
        const auto& t = tools.at(state.selected);
        expect(t.round || t.rectangle, "A stroke needs a solid circle or legacy rectangle.");
        if (t.rectangle) {
            old("rectangular stroke");
            item.mask = std::make_shared<Area>(moved(*t.mask, {}, state.angle, state.scale, state.mirror));
        }
        item.attributes = t.attributes;
        item.diameter = nm(t.diameter * state.scale);
    } else {
        old("centreline without aperture");
    }
    merge(item.attributes, objects);
    add(std::move(item));
}

void Reader::extended(View s) {
    expect(s.size() >= 2, "Incomplete extended command.");
    const auto op = s.substr(0, 2);
    s.remove_prefix(2);
    if (op == "FS") {
        const auto i = s.find('X');
        expect(i != View::npos && i + 6 == s.size() && s[i + 3] == 'Y' && s.substr(i + 1, 2) == s.substr(i + 4),
               "Invalid or mismatched axis formats.");
        f.whole = integer(s.substr(i + 1, 1));
        f.fraction = integer(s.substr(i + 2, 1));
        expect(f.whole > 0 && f.whole <= 6 && f.fraction <= 6, "Invalid axis precision.");
        f.padRight = s.starts_with('T');
        f.relative = s.substr(0, i).find('I') != View::npos;
        if (f.fraction < 6 || f.padRight || f.relative) old("FS" + std::string(s));
    } else if (op == "MO") {
        expect(s == "IN" || s == "MM", "Unknown Gerber units.");
        f.unit = s == "MM" ? mm : inch;
    } else if (op == "AD") define(s);
    else if (op == "LP") {
        expect(s == "C" || s == "D", "Invalid layer polarity.");
        state.clear = s == "C";
    } else if (op == "LM") {
        expect(s == "N" || s == "X" || s == "Y" || s == "XY", "Invalid mirror mode.");
        state.mirror = (s.find('X') != View::npos ? 1 : 0) | (s.find('Y') != View::npos ? 2 : 0);
    } else if (op == "LR") state.angle = real(s);
    else if (op == "LS") {
        state.scale = real(s);
        expect(state.scale > 0, "Expected a positive aperture scale.");
    } else if (op == "TF") attribute(plot.file, s);
    else if (op == "TA") attribute(apertures, s);
    else if (op == "TO") attribute(objects, s);
    else if (op == "TD") {
        if (s.empty()) {
            apertures.clear();
            objects.clear();
        } else {
            apertures.erase(std::string(s));
            objects.erase(std::string(s));
        }
    } else if (op == "AB") {
        if (s.empty()) return close(false);
        expect(s.starts_with('D') && stack.size() < 32 && !region, "Invalid aperture block.");
        const auto number = integer(s.substr(1));
        expect(number >= 10, "Invalid block aperture number.");
        stack.push_back({plot.shapes.size(), number});
        state.at = {};
    } else if (op == "SR") {
        if (!stack.empty() && !stack.back().code) close(true);
        if (s.empty()) return;
        expect(!region && stack.size() < 32 && f.unit, "Invalid step and repeat.");
        Capture group{plot.shapes.size(), 0};
        while (!s.empty()) {
            const auto axis = s.front();
            s.remove_prefix(1);
            if (axis == 'X') group.x = integer(digits(s));
            else if (axis == 'Y') group.y = integer(digits(s));
            else if (axis == 'I') group.step.x = nm(real(decimal(s)) * f.unit);
            else if (axis == 'J') group.step.y = nm(real(decimal(s)) * f.unit);
            else throw std::runtime_error("Unknown repeat axis.");
        }
        expect(group.x && group.y && size_t(group.x) * group.y <= maxShapes, "Invalid repeat count.");
        stack.push_back(group);
    } else if (op == "IN" || op == "LN" || op == "IP" || op == "IR" || op == "AS" || op == "MI" ||
               op == "OF" || op == "SF") {
        old(std::string(op));
        if (op == "IP") plot.file[".FilePolarity"] = {s == "NEG" ? "Negative" : "Positive"};
        if (op == "IR") imageAngle = real(s);
        if (op == "AS") exchanged = s == "AYBX";
        if (op == "MI" || op == "OF" || op == "SF") {
            std::optional<double> scale;
            while (!s.empty()) {
                const bool x = s.front() == 'A';
                expect(x || s.front() == 'B', "Invalid image axis.");
                s.remove_prefix(1);
                const auto v = real(decimal(s));
                if (op == "MI" && v) imageMirror ^= x ? 1 : 2;
                if (op == "OF") (x ? offset.x : offset.y) = nm(v * f.unit);
                if (op == "SF") {
                    expect(v > 0 && (!scale || *scale == v), "Only uniform image scaling is supported.");
                    scale = imageScale = v;
                }
            }
        }
    } else plot.unknown.emplace_back(std::string(op) + std::string(s));
}

void Reader::command(View s) {
    const auto original = s;
    if (s.starts_with("G04") || s.starts_with("G4")) {
        const auto at = s.find("#@!");
        if (at != View::npos) {
            s.remove_prefix(at + 3);
            while (s.starts_with(' ')) s.remove_prefix(1);
            extended(s);
        }
        return;
    }
    Point p = f.relative ? Point{} : state.at, ij{};
    bool hasPoint = false, explicitOp = false;
    while (!s.empty()) {
        const auto code = s.front();
        s.remove_prefix(1);
        if (code == ' ') continue;
        if (code == 'G') {
            const auto g = integer(digits(s));
            if (g == 4) return; // a comment behind a line number
            if (g >= 1 && g <= 3) state.mode = g;
            else if (g == 36) {
                expect(!region, "Nested regions are not valid.");
                region.emplace();
                region->kind = Shape::Region;
                region->clear = state.clear;
                region->attributes = apertures;
                merge(region->attributes, objects);
            } else if (g == 37) {
                expect(region.has_value(), "Missing region.");
                std::erase_if(region->contours, [](const auto& path) { return path.empty(); });
                for (auto& path : region->contours) {
                    const auto first = path.front().start, last = path.back().end;
                    if (first == last) continue;
                    old("open region");
                    path.push_back({last, first});
                }
                if (!region->contours.empty()) add(std::move(*region));
                region.reset();
            } else if (g == 75) state.single = false;
            else if (g == 74 || g == 70 || g == 71 || g == 90 || g == 91 || g == 54 || g == 55) {
                old("G" + std::to_string(g));
                if (g == 74) state.single = true;
                if (g == 70 || g == 71) f.unit = g == 70 ? inch : mm;
                if (g == 90 || g == 91) f.relative = g == 91;
            } else plot.unknown.push_back("G" + std::to_string(g));
        } else if (code == 'D') {
            const auto d = integer(digits(s));
            if (d >= 10) {
                expect(tools.contains(d), "Selected an undefined aperture.");
                state.selected = d;
            } else {
                expect(d >= 1 && d <= 3, "Invalid D operation.");
                explicitOp = true;
                state.operation = d;
            }
        } else if (code == 'M') {
            const auto m = integer(digits(s));
            if (m == 0 || m == 2) {
                if (!stack.empty() && stack.back().code == 0) close(true);
                ended = true;
            }
            if (m <= 1) old(std::string(original));
            else if (m != 2) plot.unknown.emplace_back(original);
        } else if (code == 'N') {
            integer(digits(s));
            old("N");
        } else if (code == 'X' || code == 'Y' || code == 'I' || code == 'J') {
            hasPoint = true;
            expect(f.whole, "Missing coordinate format.");
            const auto v = f.value(decimal(s));
            if (code == 'X') p.x = v;
            if (code == 'Y') p.y = v;
            if (code == 'I') ij.x = v;
            if (code == 'J') ij.y = v;
        } else {
            plot.unknown.emplace_back(original);
            return;
        }
    }
    if (!hasPoint && !(explicitOp && state.operation == 3)) return;
    if (!explicitOp) old("modal D");
    if (f.relative) p = checked(p + state.at);
    if (state.operation == 3) flash(p);
    if (state.operation == 1) draw(p, ij);
    if (state.operation == 2 && region) region->contours.emplace_back();
    state.at = p;
}

Plot Reader::parse(View input) {
    if (input.starts_with("\xEF\xBB\xBF")) input.remove_prefix(3);
    std::string data(input);
    std::erase_if(data, [](char c) { return c == '\r' || c == '\n'; });
    View s(data);
    while (!s.empty()) {
        if (s.front() == ' ' || s.front() == '\t') {
            s.remove_prefix(1);
            continue;
        }
        expect(!ended, "Text after the end of the Gerber file.");
        const bool special = s.starts_with('%');
        if (special) s.remove_prefix(1);
        const auto stop = s.find(special ? '%' : '*');
        expect(stop != View::npos, "Unterminated Gerber command.");
        auto section = s.substr(0, stop);
        s.remove_prefix(stop + 1);
        if (!special) command(section);
        else {
            expect(section.ends_with('*'), "Missing extended command delimiter.");
            if (section.starts_with("AM")) {
                const auto end = section.find('*');
                expect(end > 2 && end + 1 < section.size(), "Incomplete aperture macro.");
                macros[std::string(section.substr(2, end - 2))] = section.substr(end + 1);
            } else {
                section.remove_suffix(1);
                for (auto op : split(section, '*')) extended(op);
            }
        }
    }
    expect(ended && stack.empty() && !region, "Unfinished Gerber file, region or block.");
    placeImage();
    plot.step = std::max<Length>(1, std::llround(f.unit * std::pow(10.0, -f.fraction)));
    return std::move(plot);
}

void Reader::placeImage() {
    if (offset == Point{} && imageScale == 1 && !imageAngle && !imageMirror && !exchanged) return;
    Point at = transform(offset, imageAngle, 1, 0);
    if (exchanged) { // the same as mirrored top to bottom, then turned by a quarter
        std::swap(at.x, at.y);
        imageMirror ^= 2;
        imageAngle = 90 - imageAngle;
    }
    for (auto& item : plot.shapes) place(item, at, imageAngle, imageScale, imageMirror);
}

} // namespace

Plot gerber(std::string_view input) { return Reader{}.parse(input); }

} // namespace bl::fabrication::read
