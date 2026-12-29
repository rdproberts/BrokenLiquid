#include "sketch/Svg.h"

#include "core/ReadNumber.h"
#include "sketch/Geometry.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <numbers>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace bl::sketch {
namespace {

constexpr double kPi = std::numbers::pi;
constexpr double kPixel = 25.4 / 96.0; // mm
constexpr int kMaxCurves = 200000;

// x' = a x + c y + e, y' = b x + d y + f, as SVG writes a matrix.
struct Affine {
    double a = 1.0, b = 0.0, c = 0.0, d = 1.0, e = 0.0, f = 0.0;

    P2 operator()(P2 p) const { return {a * p.x + c * p.y + e, b * p.x + d * p.y + f}; }
    P2 linear(P2 v) const { return {a * v.x + c * v.y, b * v.x + d * v.y}; }
    // This one after `o`.
    Affine operator*(const Affine& o) const {
        return {a * o.a + c * o.b, b * o.a + d * o.b, a * o.c + c * o.d, b * o.c + d * o.d, a * o.e + c * o.f + e, b * o.e + d * o.f + f};
    }
    double det() const { return a * d - b * c; }
    // Turns and scales the same every way (mirrored or not), so circles stay circles.
    bool similar() const {
        const double tol = 1e-9 * std::max({std::abs(a), std::abs(b), std::abs(c), std::abs(d)});
        return (std::abs(a - d) <= tol && std::abs(b + c) <= tol) || (std::abs(a + d) <= tol && std::abs(b - c) <= tol);
    }
};

bool space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
bool digit(char c) { return c >= '0' && c <= '9'; }

std::string_view trimmed(std::string_view s) {
    while (!s.empty() && space(s.front())) {
        s.remove_prefix(1);
    }
    while (!s.empty() && space(s.back())) {
        s.remove_suffix(1);
    }
    return s;
}

// Numbers as SVG writes them: "10-5", ".5.5", "1e-3", separated by spaces or commas, or nothing.
struct Numbers {
    std::string_view s;
    size_t i = 0;

    void skip() {
        while (i < s.size() && (space(s[i]) || s[i] == ',')) {
            ++i;
        }
    }
    bool atEnd() {
        skip();
        return i >= s.size();
    }
    std::optional<double> number() {
        skip();
        size_t j = i;
        if (j < s.size() && (s[j] == '+' || s[j] == '-')) {
            ++j;
        }
        int digits = 0;
        while (j < s.size() && digit(s[j])) {
            ++j;
            ++digits;
        }
        if (j < s.size() && s[j] == '.') {
            ++j;
            while (j < s.size() && digit(s[j])) {
                ++j;
                ++digits;
            }
        }
        if (digits == 0) {
            return std::nullopt;
        }
        if (j < s.size() && (s[j] == 'e' || s[j] == 'E')) {
            size_t k = j + 1;
            if (k < s.size() && (s[k] == '+' || s[k] == '-')) {
                ++k;
            }
            if (k < s.size() && digit(s[k])) {
                while (k < s.size() && digit(s[k])) {
                    ++k;
                }
                j = k;
            }
        }
        std::string_view text = s.substr(i, j - i);
        if (text.front() == '+') {
            text.remove_prefix(1);
        }
        double v = 0.0;
        const auto r = readNumber(text.data(), text.data() + text.size(), v);
        if (r.ec != std::errc() || !std::isfinite(v)) {
            return std::nullopt;
        }
        i = j;
        return v;
    }
    // An arc's flag, which needs nothing after it: "a1 1 0 011 1".
    std::optional<bool> flag() {
        skip();
        if (i < s.size() && (s[i] == '0' || s[i] == '1')) {
            return s[i++] == '1';
        }
        return std::nullopt;
    }
};

std::vector<double> numbersIn(std::string_view s) {
    Numbers n{s};
    std::vector<double> out;
    while (const auto v = n.number()) {
        out.push_back(*v);
    }
    return out;
}

// A length with its unit, in millimetres; none for a percentage or a unit that needs a font.
std::optional<double> millimetres(std::string_view text) {
    Numbers n{trimmed(text)};
    const auto v = n.number();
    if (!v) {
        return std::nullopt;
    }
    const std::string_view unit = trimmed(n.s.substr(n.i));
    if (unit.empty() || unit == "px") {
        return *v * kPixel;
    }
    for (const auto& [name, mm] : {std::pair{"mm", 1.0}, std::pair{"cm", 10.0}, std::pair{"in", 25.4}, std::pair{"pt", 25.4 / 72.0},
                                   std::pair{"pc", 25.4 / 6.0}, std::pair{"q", 0.25}, std::pair{"Q", 0.25}}) {
        if (unit == name) {
            return *v * mm;
        }
    }
    return std::nullopt;
}

// --- XML, as much as drawings need -------------------------------------------------------------------

struct Tag {
    std::string name; // without its namespace prefix
    std::vector<std::pair<std::string, std::string>> attributes;
    bool closing = false; // </name>
    bool empty = false;   // <name/>

    std::optional<std::string_view> get(std::string_view key) const {
        for (const auto& [k, v] : attributes) {
            if (k == key) {
                return std::string_view(v);
            }
        }
        return std::nullopt;
    }
    double number(std::string_view key, double fallback = 0.0) const {
        const auto v = get(key);
        if (!v) {
            return fallback;
        }
        Numbers n{*v};
        return n.number().value_or(fallback);
    }
};

std::string withoutPrefix(std::string_view name) {
    const size_t colon = name.find(':');
    return std::string(colon == std::string_view::npos ? name : name.substr(colon + 1));
}

std::string decoded(std::string_view v) {
    std::string out;
    for (size_t i = 0; i < v.size(); ++i) {
        if (v[i] != '&') {
            out += v[i];
            continue;
        }
        const size_t end = v.find(';', i);
        if (end == std::string_view::npos || end - i > 10) {
            out += v[i];
            continue;
        }
        const std::string_view name = v.substr(i + 1, end - i - 1);
        unsigned code = 0;
        if (name == "amp") {
            code = '&';
        } else if (name == "lt") {
            code = '<';
        } else if (name == "gt") {
            code = '>';
        } else if (name == "quot") {
            code = '"';
        } else if (name == "apos") {
            code = '\'';
        } else if (name.size() > 1 && name[0] == '#') {
            const bool hex = name[1] == 'x' || name[1] == 'X';
            const std::string_view digits = name.substr(hex ? 2 : 1);
            std::from_chars(digits.data(), digits.data() + digits.size(), code, hex ? 16 : 10);
        }
        if (code > 0 && code < 128) {
            out += static_cast<char>(code); // only the ASCII ones matter in numbers and names
            i = end;
        } else {
            out += ' ';
            i = end;
        }
    }
    return out;
}

class Xml {
public:
    explicit Xml(std::string_view text) : m_s(text) {}
    size_t position() const { return m_i; }  // after the tag read last
    size_t tagStart() const { return m_start; } // where that began

    // The next start or end tag; false at the end of the text, or with `error` when it is cut short.
    bool next(Tag& tag, std::string& error) {
        while (true) {
            const size_t open = m_s.find('<', m_i);
            if (open == std::string_view::npos) {
                return false;
            }
            m_i = open;
            const std::string_view rest = m_s.substr(m_i);
            const auto skipTo = [&](std::string_view end) {
                const size_t at = m_s.find(end, m_i);
                if (at == std::string_view::npos) {
                    error = "The SVG file is cut short.";
                    return false;
                }
                m_i = at + end.size();
                return true;
            };
            if (rest.starts_with("<!--")) {
                if (!skipTo("-->")) {
                    return false;
                }
                continue;
            }
            if (rest.starts_with("<![CDATA[")) {
                if (!skipTo("]]>")) {
                    return false;
                }
                continue;
            }
            if (rest.starts_with("<?")) {
                if (!skipTo("?>")) {
                    return false;
                }
                continue;
            }
            if (rest.starts_with("<!")) { // a document type, perhaps with declarations in brackets
                int depth = 0;
                size_t j = m_i + 2;
                for (; j < m_s.size(); ++j) {
                    if (m_s[j] == '[') {
                        ++depth;
                    } else if (m_s[j] == ']') {
                        --depth;
                    } else if (m_s[j] == '>' && depth <= 0) {
                        break;
                    }
                }
                if (j >= m_s.size()) {
                    error = "The SVG file is cut short.";
                    return false;
                }
                m_i = j + 1;
                continue;
            }
            m_start = m_i;
            return tagAt(tag, error);
        }
    }

private:
    bool tagAt(Tag& tag, std::string& error) {
        tag = Tag{};
        size_t j = m_i + 1;
        if (j < m_s.size() && m_s[j] == '/') {
            tag.closing = true;
            ++j;
        }
        const auto nameEnd = [&](size_t from) {
            while (from < m_s.size() && !space(m_s[from]) && m_s[from] != '/' && m_s[from] != '>' && m_s[from] != '=') {
                ++from;
            }
            return from;
        };
        size_t k = nameEnd(j);
        tag.name = withoutPrefix(m_s.substr(j, k - j));
        j = k;
        while (true) {
            while (j < m_s.size() && space(m_s[j])) {
                ++j;
            }
            if (j >= m_s.size()) {
                error = "The SVG file is cut short.";
                return false;
            }
            if (m_s[j] == '>') {
                m_i = j + 1;
                return true;
            }
            if (m_s[j] == '/') {
                tag.empty = true;
                ++j;
                continue;
            }
            k = nameEnd(j);
            if (k == j) { // a stray character
                ++j;
                continue;
            }
            std::string key = withoutPrefix(m_s.substr(j, k - j));
            j = k;
            while (j < m_s.size() && space(m_s[j])) {
                ++j;
            }
            std::string value;
            if (j < m_s.size() && m_s[j] == '=') {
                ++j;
                while (j < m_s.size() && space(m_s[j])) {
                    ++j;
                }
                if (j < m_s.size() && (m_s[j] == '"' || m_s[j] == '\'')) {
                    const size_t close = m_s.find(m_s[j], j + 1);
                    if (close == std::string_view::npos) {
                        error = "The SVG file is cut short.";
                        return false;
                    }
                    value = decoded(m_s.substr(j + 1, close - j - 1));
                    j = close + 1;
                } else {
                    k = nameEnd(j);
                    value = std::string(m_s.substr(j, k - j));
                    j = k;
                }
            }
            tag.attributes.emplace_back(std::move(key), std::move(value));
        }
    }

    std::string_view m_s;
    size_t m_i = 0, m_start = 0;
};

// --- Drawing -------------------------------------------------------------------------------------------

Affine parseTransform(std::string_view text) {
    Affine out;
    size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && (space(text[i]) || text[i] == ',')) {
            ++i;
        }
        size_t j = i;
        while (j < text.size() && std::isalpha(static_cast<unsigned char>(text[j]))) {
            ++j;
        }
        const std::string_view name = text.substr(i, j - i);
        const size_t open = text.find('(', j), close = text.find(')', j);
        if (name.empty() || open == std::string_view::npos || close == std::string_view::npos || close < open) {
            break;
        }
        const std::vector<double> v = numbersIn(text.substr(open + 1, close - open - 1));
        const auto at = [&v](size_t k, double fallback) { return k < v.size() ? v[k] : fallback; };
        Affine t;
        if (name == "matrix" && v.size() == 6) {
            t = {v[0], v[1], v[2], v[3], v[4], v[5]};
        } else if (name == "translate" && !v.empty()) {
            t.e = v[0];
            t.f = at(1, 0.0);
        } else if (name == "scale" && !v.empty()) {
            t.a = v[0];
            t.d = at(1, v[0]);
        } else if (name == "rotate" && !v.empty()) {
            const double r = v[0] * kPi / 180.0, cx = at(1, 0.0), cy = at(2, 0.0);
            const Affine turn{std::cos(r), std::sin(r), -std::sin(r), std::cos(r), 0.0, 0.0};
            t = Affine{1, 0, 0, 1, cx, cy} * turn * Affine{1, 0, 0, 1, -cx, -cy};
        } else if (name == "skewX" && !v.empty()) {
            t.c = std::tan(v[0] * kPi / 180.0);
        } else if (name == "skewY" && !v.empty()) {
            t.b = std::tan(v[0] * kPi / 180.0);
        }
        out = out * t;
        i = close + 1;
    }
    return out;
}

class Reader {
public:
    explicit Reader(Sketch& sketch) : m_sketch(sketch) {}

    SvgImport run(std::string_view svg) {
        m_svg = svg;
        Xml xml(svg);
        Tag tag;
        if (!xml.next(tag, m_result.error) || tag.closing || tag.name != "svg") {
            if (m_result.error.empty()) {
                m_result.error = "This is not an SVG drawing.";
            }
            return m_result;
        }
        const Affine root = rootTransform(tag);
        if (!tag.empty) {
            walk(xml, root);
        }
        if (m_result.error.empty() && m_tags > kMaxTags) {
            m_result.error = "The SVG file places its elements inside each other too many times to be read.";
        }
        if (m_result.error.empty() && m_result.curves() == 0) {
            m_result.error = "The SVG file has no outlines to use. Text has to be turned into paths first.";
        }
        if (m_result.error.empty()) {
            // A thousandth of the drawing's unit, but nothing that can be seen.
            joinEnds(m_sketch, m_ends, std::min(1e-3 * m_unit, 0.0254));
        }
        return m_result;
    }

private:
    static constexpr int kMaxTags = 2'000'000; // copies of copies counted each time
    static constexpr int kMaxDepth = 24;       // copies inside copies

    bool full() const { return m_result.curves() >= kMaxCurves || m_tags > kMaxTags; }

    // Draws the elements that follow in `xml`, inside one placed at `outer`, to the end of the text.
    void walk(Xml& xml, const Affine& outer, int depth = 0) {
        struct Level {
            Affine t;
            bool skip = false;
        };
        std::vector<Level> stack;
        Tag tag;
        while (!full() && xml.next(tag, m_result.error)) {
            if (tag.closing) {
                if (!stack.empty()) {
                    stack.pop_back();
                }
                continue;
            }
            ++m_tags;
            Level level = stack.empty() ? Level{outer} : stack.back();
            if (!level.skip) {
                if (hidden(tag)) {
                    level.skip = true;
                } else if (leftOut(tag.name)) {
                    level.skip = true;
                    if (tag.name == "text" || tag.name == "foreignObject") {
                        m_result.leftOut.add("text");
                    } else if (tag.name == "image") {
                        m_result.leftOut.add("picture");
                    }
                } else {
                    if (const auto t = tag.get("transform")) {
                        level.t = level.t * parseTransform(*t);
                    }
                    if (tag.name == "svg") { // a drawing inside the drawing, where it is placed
                        level.t = level.t * Affine{1, 0, 0, 1, tag.number("x"), tag.number("y")};
                    }
                    if (tag.name == "use") {
                        copy(tag, level.t, depth);
                    } else {
                        draw(tag, level.t);
                    }
                }
            }
            if (!tag.empty) {
                stack.push_back(level);
            }
        }
    }

    // <use>: the element it names once more, moved by its x and y.
    void copy(const Tag& use, Affine t, int depth) {
        std::string_view name = trimmed(use.get("href").value_or(""));
        if (!name.starts_with('#') || depth >= kMaxDepth) {
            m_result.leftOut.add("copy of what is not in the file");
            return;
        }
        const auto found = elements().find(std::string(name.substr(1)));
        if (found == elements().end()) {
            m_result.leftOut.add("copy of what is not in the file");
            return;
        }
        t = t * Affine{1, 0, 0, 1, use.number("x"), use.number("y")};
        const std::string_view text = m_svg.substr(found->second.first, found->second.second - found->second.first);
        Xml xml(text);
        Tag tag;
        if (!xml.next(tag, m_result.error)) {
            return;
        }
        if (tag.name != "symbol" && tag.name != "svg") {
            Xml whole(text);
            walk(whole, t, depth + 1);
            return;
        }
        // A symbol's own box is fitted into the size asked for (or the drawing's), in the middle.
        const std::vector<double> box = tag.get("viewBox") ? numbersIn(*tag.get("viewBox")) : std::vector<double>{};
        if (box.size() == 4 && box[2] > 0.0 && box[3] > 0.0) {
            const auto size = [&](const char* key, double whole) {
                const std::string_view v = trimmed(use.get(key).value_or(tag.get(key).value_or("100%")));
                Numbers n{v};
                const double x = n.number().value_or(100.0);
                return v.ends_with('%') ? whole * x / 100.0 : x;
            };
            const double w = size("width", m_width), h = size("height", m_height);
            const auto keep = tag.get("preserveAspectRatio");
            double sx = w / box[2], sy = h / box[3];
            if (!(keep && trimmed(*keep).starts_with("none"))) {
                sx = sy = std::min(sx, sy);
            }
            if (!(sx > 0.0 && sy > 0.0)) {
                return; // no size: not drawn
            }
            t = t * Affine{sx, 0, 0, sy, (w - sx * box[2]) / 2.0 - sx * box[0], (h - sy * box[3]) / 2.0 - sy * box[1]};
        }
        if (!tag.empty) {
            walk(xml, t, depth + 1);
        }
    }

    // Where each element with a name begins and ends in the text.
    const std::unordered_map<std::string, std::pair<size_t, size_t>>& elements() {
        if (m_indexed) {
            return m_elements;
        }
        m_indexed = true;
        std::vector<std::pair<std::string, size_t>> open;
        Xml xml(m_svg);
        Tag tag;
        std::string ignored;
        while (xml.next(tag, ignored)) {
            if (tag.closing) {
                if (!open.empty()) {
                    if (!open.back().first.empty()) {
                        m_elements.try_emplace(open.back().first, open.back().second, xml.position());
                    }
                    open.pop_back();
                }
                continue;
            }
            const std::string id(tag.get("id").value_or(""));
            if (!tag.empty) {
                open.emplace_back(id, xml.tagStart());
            } else if (!id.empty()) {
                m_elements.try_emplace(id, xml.tagStart(), xml.position());
            }
        }
        return m_elements;
    }

    static bool hidden(const Tag& tag) {
        if (tag.get("display") == std::optional<std::string_view>("none")) {
            return true;
        }
        if (const auto style = tag.get("style")) {
            std::string compact;
            for (const char c : *style) {
                if (!space(c)) {
                    compact += c;
                }
            }
            return compact.find("display:none") != std::string::npos;
        }
        return false;
    }

    static bool leftOut(const std::string& name) {
        static const char* const names[] = {"defs",   "symbol", "clipPath", "mask",   "marker",        "pattern",
                                            "linearGradient", "radialGradient", "filter", "style", "script",
                                            "metadata", "title", "desc", "text", "image", "foreignObject"};
        return std::any_of(std::begin(names), std::end(names), [&](const char* n) { return name == n; });
    }

    // Drawing units to millimetres, y turned up.
    Affine rootTransform(const Tag& tag) {
        const std::optional<double> width = tag.get("width") ? millimetres(*tag.get("width")) : std::nullopt;
        const std::optional<double> height = tag.get("height") ? millimetres(*tag.get("height")) : std::nullopt;
        const std::vector<double> box = tag.get("viewBox") ? numbersIn(*tag.get("viewBox")) : std::vector<double>{};
        double sx = kPixel, sy = kPixel;
        if (box.size() == 4 && box[2] > 0.0 && box[3] > 0.0) {
            double w = width.value_or(0.0), h = height.value_or(0.0);
            if (width && !height) {
                h = w * box[3] / box[2];
            } else if (height && !width) {
                w = h * box[2] / box[3];
            } else if (!width && !height) {
                w = box[2] * kPixel;
                h = box[3] * kPixel;
            }
            sx = w / box[2];
            sy = h / box[3];
            const auto keep = tag.get("preserveAspectRatio");
            if (!(keep && trimmed(*keep).starts_with("none"))) {
                sx = sy = std::min(sx, sy);
            }
        }
        if (!(sx > 0.0 && sy > 0.0 && std::isfinite(sx) && std::isfinite(sy))) {
            sx = sy = kPixel;
        }
        m_unit = std::min(sx, sy);
        m_width = box.size() == 4 && box[2] > 0.0 ? box[2] : width.value_or(100.0 * kPixel) / kPixel;
        m_height = box.size() == 4 && box[3] > 0.0 ? box[3] : height.value_or(100.0 * kPixel) / kPixel;
        return {sx, 0.0, 0.0, -sy, 0.0, 0.0};
    }

    void draw(const Tag& tag, const Affine& t) {
        const std::string& n = tag.name;
        if (n == "path") {
            if (const auto d = tag.get("d")) {
                path(*d, t);
            }
        } else if (n == "line") {
            line({tag.number("x1"), tag.number("y1")}, {tag.number("x2"), tag.number("y2")}, t);
        } else if (n == "polyline" || n == "polygon") {
            const std::vector<double> v = tag.get("points") ? numbersIn(*tag.get("points")) : std::vector<double>{};
            std::vector<P2> pts;
            for (size_t i = 0; i + 1 < v.size(); i += 2) {
                pts.push_back({v[i], v[i + 1]});
            }
            for (size_t i = 1; i < pts.size(); ++i) {
                line(pts[i - 1], pts[i], t);
            }
            if (n == "polygon" && pts.size() > 2) {
                line(pts.back(), pts.front(), t);
            }
        } else if (n == "circle") {
            const double r = tag.number("r");
            round({tag.number("cx"), tag.number("cy")}, r, r, t);
        } else if (n == "ellipse") {
            round({tag.number("cx"), tag.number("cy")}, tag.number("rx"), tag.number("ry"), t);
        } else if (n == "rect") {
            rect(tag, t);
        }
    }

    void rect(const Tag& tag, const Affine& t) {
        const double x = tag.number("x"), y = tag.number("y"), w = tag.number("width"), h = tag.number("height");
        if (!(w > 0.0 && h > 0.0)) {
            return;
        }
        const auto rx0 = tag.get("rx") ? std::optional<double>(tag.number("rx")) : std::nullopt;
        const auto ry0 = tag.get("ry") ? std::optional<double>(tag.number("ry")) : std::nullopt;
        double rx = std::clamp(rx0.value_or(ry0.value_or(0.0)), 0.0, w / 2.0);
        double ry = std::clamp(ry0.value_or(rx0.value_or(0.0)), 0.0, h / 2.0);
        if (rx <= 0.0 || ry <= 0.0) {
            rx = ry = 0.0;
        }
        const P2 c[] = {{x + rx, y}, {x + w - rx, y}, {x + w, y + ry}, {x + w, y + h - ry},
                        {x + w - rx, y + h}, {x + rx, y + h}, {x, y + h - ry}, {x, y + ry}};
        for (int i = 0; i < 8; i += 2) {
            line(c[i], c[i + 1], t);
            if (rx > 0.0) {
                arc(c[i + 1], rx, ry, 0.0, false, true, c[(i + 2) % 8], t);
            }
        }
    }

    void ends(Id curve) {
        if (const Curve* k = m_sketch.curve(curve); k && hasEnds(*k)) {
            m_ends.push_back(k->p1);
            m_ends.push_back(k->p2);
        }
    }

    static bool same(P2 a, P2 b) { return length(a - b) <= 1e-12 * (1.0 + length(a)); }

    void line(P2 a, P2 b, const Affine& t) {
        const P2 p = t(a), q = t(b);
        if (same(p, q) || full()) {
            return;
        }
        ends(m_sketch.addLine(p.x, p.y, q.x, q.y));
        ++m_result.lines;
    }

    // A Bezier curve of degree poles - 1; a line when it is one.
    void bezier(const std::vector<P2>& poles, const Affine& t) {
        std::vector<P2> p;
        for (const P2 q : poles) {
            p.push_back(t(q));
        }
        const P2 a = p.front(), b = p.back();
        const double span = length(b - a);
        bool straight = span > 0.0;
        for (size_t i = 1; straight && i + 1 < p.size(); ++i) {
            const P2 u = (b - a) * (1.0 / span);
            const double along = dot(p[i] - a, u);
            straight = std::abs(cross(u, p[i] - a)) <= 1e-9 * span && along >= -1e-9 * span && along <= span * (1.0 + 1e-9);
        }
        if (straight) {
            line(poles.front(), poles.back(), t);
            return;
        }
        if (std::all_of(p.begin(), p.end(), [&](P2 q) { return same(q, a); }) || full()) {
            return;
        }
        const Id id = m_sketch.addSpline(p, false, static_cast<int>(p.size()) - 1);
        if (!id) {
            m_result.leftOut.add("damaged curve");
            return;
        }
        ends(id);
        ++m_result.splines;
    }

    // The axes of the ellipse a circle of radii rx, ry turned by phi becomes under t: the end of its
    // longer half axis (from the centre) and the length of the other.
    static std::pair<P2, double> axesOf(double rx, double ry, double phi, const Affine& t) {
        const P2 u = t.linear({rx * std::cos(phi), rx * std::sin(phi)});
        const P2 v = t.linear({-ry * std::sin(phi), ry * std::cos(phi)});
        const double p = u.x * u.x + v.x * v.x, q = u.x * u.y + v.x * v.y, r = u.y * u.y + v.y * v.y;
        const double mid = 0.5 * (p + r), half = std::hypot(0.5 * (p - r), q);
        const double theta = 0.5 * std::atan2(2.0 * q, p - r);
        return {P2{std::cos(theta), std::sin(theta)} * std::sqrt(mid + half), std::sqrt(std::max(0.0, mid - half))};
    }

    void round(P2 c, double rx, double ry, const Affine& t) {
        if (!(rx > 0.0 && ry > 0.0) || full()) {
            return;
        }
        const P2 center = t(c);
        if (t.similar() && std::abs(rx - ry) <= 1e-9 * rx) {
            if (m_sketch.addCircle(center.x, center.y, rx * std::sqrt(std::abs(t.det())))) {
                ++m_result.arcs;
            }
            return;
        }
        const auto [axis, other] = axesOf(rx, ry, 0.0, t);
        if (other <= 0.0) {
            return;
        }
        if (m_sketch.addEllipse(center, center + axis, other)) {
            ++m_result.ellipses;
        }
    }

    // An SVG arc from `from` to `to` (its centre worked out as the SVG specification does).
    void arc(P2 from, double rx, double ry, double degrees, bool large, bool sweep, P2 to, const Affine& t) {
        if (same(from, to)) {
            return;
        }
        rx = std::abs(rx);
        ry = std::abs(ry);
        if (rx <= 0.0 || ry <= 0.0) {
            line(from, to, t);
            return;
        }
        const double phi = degrees * kPi / 180.0, cs = std::cos(phi), sn = std::sin(phi);
        const double dx = 0.5 * (from.x - to.x), dy = 0.5 * (from.y - to.y);
        const double x1 = cs * dx + sn * dy, y1 = -sn * dx + cs * dy;
        const double grow = x1 * x1 / (rx * rx) + y1 * y1 / (ry * ry);
        if (grow > 1.0) {
            rx *= std::sqrt(grow);
            ry *= std::sqrt(grow);
        }
        const double num = rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1;
        const double den = rx * rx * y1 * y1 + ry * ry * x1 * x1;
        const double k = (large != sweep ? 1.0 : -1.0) * std::sqrt(std::max(0.0, num / den));
        const double cx1 = k * rx * y1 / ry, cy1 = -k * ry * x1 / rx;
        const P2 c{cs * cx1 - sn * cy1 + 0.5 * (from.x + to.x), sn * cx1 + cs * cy1 + 0.5 * (from.y + to.y)};
        if (full()) {
            return;
        }
        // Sweep: the angle grows, counter-clockwise in the drawing's own axes, which t may mirror.
        const bool ccw = sweep == (t.det() > 0.0);
        const P2 center = t(c);
        P2 start = t(from), end = t(to);
        if (!ccw) {
            std::swap(start, end);
        }
        Id id = 0;
        if (t.similar() && std::abs(rx - ry) <= 1e-9 * rx) {
            id = m_sketch.addArc(center.x, center.y, start.x, start.y, end.x, end.y);
            if (id) {
                ++m_result.arcs;
            }
        } else {
            const auto [axis, other] = axesOf(rx, ry, phi, t);
            if (other > 0.0) {
                id = m_sketch.addEllipse(center, center + axis, other, &start, &end);
            }
            if (id) {
                ++m_result.ellipses;
            }
        }
        if (id) {
            ends(id);
        } else {
            line(from, to, t);
        }
    }

    void path(std::string_view d, const Affine& t) {
        Numbers in{d};
        P2 at{0.0, 0.0}, start{0.0, 0.0}, control{0.0, 0.0};
        char command = 0, last = 0; // the command in force, and the one before (for S and T)
        while (!in.atEnd() && !full()) {
            const char c = in.s[in.i];
            if (std::isalpha(static_cast<unsigned char>(c))) {
                command = c;
                ++in.i;
            } else if (command == 0) {
                return; // numbers before any command: the path is in error from here
            }
            const bool rel = std::islower(static_cast<unsigned char>(command)) != 0;
            const char op = static_cast<char>(std::toupper(static_cast<unsigned char>(command)));
            const auto point = [&]() -> std::optional<P2> {
                const auto x = in.number();
                const auto y = x ? in.number() : std::nullopt;
                if (!y) {
                    return std::nullopt;
                }
                return rel ? at + P2{*x, *y} : P2{*x, *y};
            };
            switch (op) {
            case 'Z':
                if (!same(at, start)) {
                    line(at, start, t);
                }
                at = start;
                command = 0; // a command must follow
                last = 'Z';
                // the next character is a command or the end
                if (!in.atEnd() && !std::isalpha(static_cast<unsigned char>(in.s[in.i]))) {
                    return;
                }
                continue;
            case 'M': {
                const auto p = point();
                if (!p) {
                    return;
                }
                at = start = *p;
                command = rel ? 'l' : 'L'; // pairs after a move are lines
                break;
            }
            case 'L': {
                const auto p = point();
                if (!p) {
                    return;
                }
                line(at, *p, t);
                at = *p;
                break;
            }
            case 'H':
            case 'V': {
                const auto v = in.number();
                if (!v) {
                    return;
                }
                P2 p = at;
                (op == 'H' ? p.x : p.y) = rel ? (op == 'H' ? at.x : at.y) + *v : *v;
                line(at, p, t);
                at = p;
                break;
            }
            case 'C':
            case 'S': {
                std::optional<P2> c1;
                if (op == 'C') {
                    c1 = point();
                } else {
                    c1 = (last == 'C' || last == 'S') ? at * 2.0 - control : at;
                }
                const auto c2 = c1 ? point() : std::nullopt;
                const auto p = c2 ? point() : std::nullopt;
                if (!p) {
                    return;
                }
                bezier({at, *c1, *c2, *p}, t);
                control = *c2;
                at = *p;
                break;
            }
            case 'Q':
            case 'T': {
                std::optional<P2> c1;
                if (op == 'Q') {
                    c1 = point();
                } else {
                    c1 = (last == 'Q' || last == 'T') ? at * 2.0 - control : at;
                }
                const auto p = c1 ? point() : std::nullopt;
                if (!p) {
                    return;
                }
                bezier({at, *c1, *p}, t);
                control = *c1;
                at = *p;
                break;
            }
            case 'A': {
                const auto rx = in.number();
                const auto ry = rx ? in.number() : std::nullopt;
                const auto turn = ry ? in.number() : std::nullopt;
                const auto large = turn ? in.flag() : std::nullopt;
                const auto sweep = large ? in.flag() : std::nullopt;
                const auto p = sweep ? point() : std::nullopt;
                if (!p) {
                    return;
                }
                arc(at, *rx, *ry, *turn, *large, *sweep, *p, t);
                at = *p;
                break;
            }
            default: return; // not a path command
            }
            last = op;
        }
    }

    Sketch& m_sketch;
    SvgImport m_result;
    std::vector<Id> m_ends;
    double m_unit = kPixel;
    double m_width = 100.0, m_height = 100.0; // of the drawing, in its units
    std::string_view m_svg;
    std::unordered_map<std::string, std::pair<size_t, size_t>> m_elements; // by id
    bool m_indexed = false;
    int m_tags = 0;
};

} // namespace

SvgImport addSvg(Sketch& sketch, std::string_view svg) {
    Sketch work = sketch;
    SvgImport result = Reader(work).run(svg);
    if (result.error.empty()) {
        sketch = std::move(work);
    }
    return result;
}

} // namespace bl::sketch
