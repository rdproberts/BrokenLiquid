#include "board/read/PartsDetail.h"

#include <algorithm>

namespace bl::board::read {
namespace detail {
// Geometry and pin conventions from the public S-Expression Format and Symbol Library File Format.
std::vector<drawing::P2> linePoints(const E& e, bool flip) {
    std::vector<drawing::P2> pts;
    for (const auto& p : need(e, "pts").children) {
        if (is(p, "xy"))
            pts.push_back(paper(point(p, flip)));
        else
            throw Error(p.where, "Expected a point on the line.");
    }
    if (pts.size() < 2)
        throw Error(e.where, "A line needs two points.");
    if (e.value == "bezier" || e.value.ends_with("_curve")) {
        if (pts.size() != 4)
            throw Error(e.where, "A cubic curve needs four points.");
        std::vector<drawing::P2> path;
        for (int i = 0; i <= 64; ++i) {
            double t = i / 64., s = 1 - t;
            path.push_back(pts[0] * (s * s * s) + pts[1] * (3 * s * s * t) + pts[2] * (3 * s * t * t) +
                           pts[3] * (t * t * t));
        }
        return path;
    }
    return pts;
}

namespace {
using namespace electrical;
using drawing::Curve2;

double height(const E& e) {
    if (auto* effects = get(e, "effects"))
        if (auto* f = get(*effects, "font"))
            if (auto* size = get(*f, "size"))
                return number(*size, 1);
    return kPinText;
}

Pin pin(const E& e, QStringList& notes) {
    auto type = word(e).replace('_', '-');
    if (type == "power-in")
        type = "power-input";
    if (type == "power-out")
        type = "power-output";
    if (type == "no-connect" || type == "free")
        type = "not-connected";
    auto kind = pinKind(type.toStdString());
    if (!kind)
        notes << QObject::tr("Unknown pin type %1.").arg(type);
    auto name = text(e, "name");
    const auto& at = need(e, "at");
    Pin p{word(need(e, "number")), name == "~" ? QString() : name, kind.value_or(PinKind::Unspecified),
          point(at, false)};
    p.length = mm(need(e, "length"));
    auto a = has(at, 2) ? number(at, 2) : 0;
    if (std::fmod(a, 90) != 0)
        throw Error(at.where, "Pins must face along an axis.");
    constexpr Side sides[]{Side::Left, Side::Bottom, Side::Right, Side::Top};
    p.side = sides[(int(a / 90) % 4 + 4) % 4];
    auto shape = word(e, 1);
    if (shape == "inverted")
        p.shape = PinShape::Inverted;
    else if (shape == "clock")
        p.shape = PinShape::Clock;
    else if (shape == "inverted_clock")
        p.shape = PinShape::InvertedClock;
    else if (shape != "line")
        notes << QObject::tr("Pin style %1 drawn as a line.").arg(shape);
    if (hidden(e))
        notes << QObject::tr("Hidden pins made visible.");
    if (get(e, "alternate"))
        notes << QObject::tr("Alternate pin functions omitted.");
    return p;
}

std::optional<SymbolShape> graphic(const E& e, QStringList& notes) {
    bool dashed = false;
    if (auto* stroke = get(e, "stroke"))
        dashed = text(*stroke, "type").contains("dash");
    if (is(e, "arc"))
        return SymbolShape{arc(e, false), dashed};
    if (is(e, "circle")) {
        auto c = paper(point(need(e, "center"), false));
        double r = number(need(e, "radius"));
        if (r <= 0)
            throw Error(e.where, "Check the circle radius.");
        if (filled(e))
            notes << QObject::tr("Circle fill omitted.");
        return SymbolShape{Curve2::circle(c, r), dashed};
    }
    if (is(e, "text")) {
        const auto& at = need(e, "at");
        return SymbolShape{drawing::Label{paper(point(at, false)), word(e), height(e),
                                          has(at, 2) ? number(at, 2) * rad : 0, drawing::TextAlign::Centre}};
    }
    std::vector<drawing::P2> pts;
    if (is(e, "rectangle")) {
        auto a = paper(point(need(e, "start"), false)), b = paper(point(need(e, "end"), false));
        pts = {a, {a.x, b.y}, b, {b.x, a.y}, a};
    } else if (is(e, "polyline") || is(e, "bezier")) {
        pts = linePoints(e, false);
        if (is(e, "bezier"))
            notes << QObject::tr("Cubic curves drawn as short lines.");
    } else {
        if (is(e, "text_box") || is(e, "image"))
            notes << QObject::tr("Omitted %1.").arg(QString::fromStdString(e.value));
        return {};
    }
    if (filled(e) && pts.size() >= 3)
        return SymbolShape{std::move(pts)};
    return SymbolShape{Curve2::polyline(std::move(pts)), dashed};
}

struct Group {
    const E* source;
    int unit = 0, style = 0;
};

// Bound the expanded work too. A large common unit or base symbol can occur many times.
void charge(const E& item, size_t& budget) {
    if (!budget)
        throw Error(item.where, "Too much inherited symbol data. Open a smaller library.");
    --budget;
    for (const auto& child : item.children)
        charge(child, budget);
}

Candidate convert(const E& e, const QMap<QString, const E*>& definitions, size_t& budget) {
    QList<const E*> chain;
    for (auto* next = &e; next;) {
        if (chain.contains(next) || chain.size() >= 64)
            throw Error(e.where, "Check the chain of inherited symbols.");
        chain.prepend(next);
        const auto* parent = get(*next, "extends");
        next = parent ? definitions.value(word(*parent)) : nullptr;
        if (parent && !next)
            throw Error(parent->where, "Missing parent symbol.");
    }
    Candidate out;
    auto& notes = out.imported.omitted;
    auto& part = out.imported.whole.part;
    auto s = std::make_shared<Symbol>();
    s->name = s->title = part.symbol = part.name = word(e).trimmed();
    s->prefix = "U";
    bool names = true, numbers = true;
    QMap<QString, const E*> fields;
    QList<Group> groups;
    int count = 1;
    for (auto* base : chain) {
        if (get(*base, "power"))
            s->supply = true;
        if (auto* p = get(*base, "pin_names"))
            names = !hidden(*p);
        if (auto* p = get(*base, "pin_numbers"))
            numbers = !hidden(*p);
        groups.append(Group{base});
        for (const auto& item : base->children) {
            if (is(item, "property"))
                fields[word(item)] = &item;
            if (is(item, "license") || is(item, "source") || is(item, "licence") || is(item, "copyright"))
                part.fields.append({QString::fromStdString(item.value), word(item)});
            if (!is(item, "symbol"))
                continue;
            auto id = word(item);
            bool valid = false;
            auto index = id.section('_', -2, -2).toInt(&valid);
            if (!valid || index < 0 || index > 256)
                throw Error(item.where, "Check the symbol unit number.");
            auto style = id.section('_', -1).toInt(&valid);
            if (!valid || style < 0)
                throw Error(item.where, "Check the drawing style.");
            if (style > 2) {
                notes << QObject::tr("Drawing styles after the second omitted.");
                continue;
            }
            groups.append({&item, index, style});
            count = std::max(count, index);
        }
    }
    SymbolUnit common;
    common.pinNames = names;
    common.pinNumbers = numbers;
    for (auto it = fields.cbegin(); it != fields.cend(); ++it) {
        const auto& item = **it;
        auto name = it.key(), value = word(item, 1);
        if (name == "Reference") {
            s->prefix = value.remove('?');
            name = "reference";
        } else if (name == "Value") {
            part.value = value;
            name = "value";
        } else if (name == "Footprint")
            out.footprint = value;
        else if (name == "Datasheet")
            part.dataSheet = value;
        else if (name == "Description" || name.endsWith("_description"))
            part.description = value;
        else if (name.endsWith("_keywords"))
            s->words = part.words = value.split(' ', Qt::SkipEmptyParts);
        else if (!name.endsWith("_fp_filters") && !name.endsWith("_locked")) // settings of an editor
            part.fields.append({name, value});
        if (auto* at = get(item, "at");
            at && !hidden(item) && !(get(item, "effects") && hidden(*get(item, "effects"))))
            common.fields.append({name, paper(point(*at, false)), drawing::TextAlign::Centre, height(item)});
    }
    for (int i = 1; i <= count; ++i) {
        auto unit = common;
        unit.name = count > 1 ? unitLetters(i - 1) : s->title;
        QMap<QString, int> styles;
        bool alternate = false;
        for (const auto& g : groups) {
            if (g.unit && g.unit != i)
                continue;
            if (auto* label = get(*g.source, "unit_name"))
                unit.name = word(*label);
            for (const auto& item : g.source->children) {
                if (is(item, "symbol"))
                    continue;
                charge(item, budget);
                if (is(item, "pin")) {
                    auto p = pin(item, notes);
                    if (styles.contains(p.number) && styles.value(p.number) != g.style) {
                        if (!unit.pins.contains(p))
                            notes << QObject::tr("Pin %1 differs between styles. Check its position.")
                                         .arg(p.number);
                        continue;
                    }
                    styles[p.number] = g.style;
                    unit.pins.append(p);
                } else if (auto shape = graphic(item, notes)) {
                    if (g.style != 2)
                        unit.iec.push_back(*shape);
                    if (g.style != 1)
                        unit.ansi.push_back(*shape);
                    alternate |= g.style == 2;
                }
            }
        }
        if (!alternate)
            unit.ansi.clear();
        s->units.append(std::move(unit));
    }
    out.imported.whole.symbol = s;
    return out;
}
} // namespace

QList<Candidate> symbols(const E& root) {
    QMap<QString, const E*> definitions;
    auto add = [&](const E& e) {
        auto name = word(e);
        if (definitions.contains(name))
            throw Error(e.where, "Two symbols have the same name.");
        definitions.insert(name, &e);
    };
    if (is(root, "symbol"))
        add(root);
    else
        for (const auto& e : root.children)
            if (is(e, "symbol"))
                add(e);
    size_t budget = 2'000'000;
    QList<Candidate> result;
    for (auto* e : std::as_const(definitions))
        result.append(convert(*e, definitions, budget));
    return result;
}
} // namespace detail

QStringList symbolNames(std::string_view input) {
    auto root = parse(input);
    if (detail::is(root, "symbol"))
        return {detail::word(root)};
    if (!root.value.ends_with("_symbol_lib"))
        throw Error(root.where, "Expected a symbol library.");
    QStringList names;
    for (const auto& e : root.children)
        if (detail::is(e, "symbol"))
            names << detail::word(e);
    return names;
}
} // namespace bl::board::read
