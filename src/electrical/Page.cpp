#include "electrical/Page.h"

#include "drawing/DrawingFile.h"
#include "electrical/Json.h"

#include <algorithm>
#include <array>
#include <numeric>

namespace bl::electrical {
namespace {

// The things of a page as numbers, joined step by step.
class Pieces {
public:
    int add() {
        m_up.push_back(static_cast<int>(m_up.size()));
        return m_up.back();
    }
    int of(int i) {
        while (m_up[i] != i) {
            i = m_up[i] = m_up[m_up[i]];
        }
        return i;
    }
    void join(int a, int b) { m_up[std::max(of(a), of(b))] = std::min(of(a), of(b)); }

private:
    std::vector<int> m_up;
};

struct Spot {
    Point at;
    int thing = 0;
};
struct Stretch { // of a level or upright line: from `low` to `high` on the row or column `at`
    std::int64_t at = 0, low = 0, high = 0;
    int thing = 0;
};
struct Slanted {
    Point from, to;
    int thing = 0;
};

bool onLine(const Slanted& l, Point p) {
    if (p.x < std::min(l.from.x, l.to.x) || p.x > std::max(l.from.x, l.to.x) || p.y < std::min(l.from.y, l.to.y) ||
        p.y > std::max(l.from.y, l.to.y)) {
        return false;
    }
    const Point along = l.to - l.from, there = p - l.from; // each below 3e9, so the products fit
    return along.x * there.y == along.y * there.x;
}

// All lines of one kind, and everything that stands on them.
struct Net {
    std::vector<Stretch> rows, columns;
    std::vector<Slanted> slanted;
    std::vector<Spot> spots;

    void add(const Line& line, int thing) {
        const auto [x, X] = std::minmax(line.from.x, line.to.x);
        const auto [y, Y] = std::minmax(line.from.y, line.to.y);
        if (y == Y) {
            rows.push_back({y, x, X, thing});
        } else if (x == X) {
            columns.push_back({x, y, Y, thing});
        } else {
            slanted.push_back({line.from, line.to, thing});
        }
        spots.push_back({line.from, thing});
        spots.push_back({line.to, thing});
    }

    void join(Pieces& pieces) {
        std::ranges::sort(spots, {}, &Spot::at);
        const auto before = [](const Stretch& a, const Stretch& b) {
            return std::tie(a.at, a.low) < std::tie(b.at, b.low);
        };
        std::ranges::sort(rows, before);
        std::ranges::sort(columns, before);
        for (std::size_t i = 0; i < spots.size(); ++i) {
            const int thing = spots[i].thing;
            if (i > 0 && spots[i - 1].at == spots[i].at) {
                pieces.join(spots[i - 1].thing, thing);
            } else {
                forLines(spots[i].at, [&](int line) { pieces.join(line, thing); });
            }
        }
    }

    // Once joined: something that is at this place, or -1.
    int at(Point place) const {
        const auto it = std::ranges::lower_bound(spots, place, {}, &Spot::at);
        int found = it != spots.end() && it->at == place ? it->thing : -1;
        if (found < 0) {
            forLines(place, [&](int line) { found = line; });
        }
        return found;
    }

private:
    template <class F> void forLines(Point place, F&& use) const {
        const auto along = [&](const std::vector<Stretch>& lines, std::int64_t at, std::int64_t where) {
            for (auto it = std::ranges::lower_bound(lines, at, {}, &Stretch::at);
                 it != lines.end() && it->at == at && it->low <= where; ++it) {
                if (where <= it->high) {
                    use(it->thing);
                }
            }
        };
        along(rows, place.y, place.x);
        along(columns, place.x, place.y);
        for (const Slanted& line : slanted) {
            if (onLine(line, place)) {
                use(line.thing);
            }
        }
    }
};

template <class T, class F> nlohmann::json listOf(const QList<T>& items, F&& write) {
    auto out = nlohmann::json::array();
    for (const T& item : items) {
        out.push_back(write(item));
    }
    return out;
}

} // namespace

Point Pose::apply(Point p) const {
    if (mirrored) {
        p.x = -p.x;
    }
    switch (turns & 3) {
    case 1: p = {-p.y, p.x}; break;
    case 2: p = {-p.x, -p.y}; break;
    case 3: p = {p.y, -p.x}; break;
    default: break;
    }
    return at + p;
}

Point Pose::back(Point p) const {
    p = Pose{{}, 4 - (turns & 3), false}.apply(p - at);
    if (mirrored) {
        p.x = -p.x;
    }
    return p;
}

Pose Pose::apply(const Pose& pose) const {
    return {apply(pose.at), (turns + (mirrored ? 4 - (pose.turns & 3) : pose.turns)) & 3, mirrored != pose.mirrored};
}

Pose about(Point middle, int turns, bool mirrored) {
    return {middle - Pose{{}, turns & 3, mirrored}.apply(middle), turns & 3, mirrored};
}

QStringList signalsOf(const QString& name) {
    QStringList all;
    for (const QString& part : name.split(QLatin1Char(','))) {
        const QString one = part.trimmed();
        const auto open = one.indexOf(QLatin1Char('[')), dots = one.indexOf(QLatin1String(".."), open + 1),
                   close = one.indexOf(QLatin1Char(']'), dots + 2);
        bool isFirst = false, isLast = false;
        int first = 0, last = 0;
        if (open >= 0 && dots > open && close > dots) {
            first = one.mid(open + 1, dots - open - 1).toInt(&isFirst);
            last = one.mid(dots + 2, close - dots - 2).toInt(&isLast);
        }
        if (isFirst && isLast && first >= 0 && last >= 0 && std::abs(last - first) < kMostSignals) {
            const QString before = one.left(open), after = one.mid(close + 1);
            for (int i = first; all.size() < kMostSignals; i += first < last ? 1 : -1) {
                all << before + QString::number(i) + after;
                if (i == last) {
                    break;
                }
            }
        } else if (!one.isEmpty()) {
            all << one;
        }
    }
    return all.mid(0, kMostSignals);
}

bool isBus(const QString& name) {
    return (name.contains(QLatin1Char('[')) || name.contains(QLatin1Char(','))) && signalsOf(name) != QStringList{name.trimmed()};
}

Joints jointsOf(const Page& page, const PinsOf& pinsOf) {
    Pieces pieces;
    Net wires, buses;
    Joints out;
    std::vector<char> onBus, counts; // by thing
    const auto stand = [&](Point at, bool bus, bool counted = true) {
        const int thing = pieces.add();
        (bus ? buses : wires).spots.push_back({at, thing});
        onBus.push_back(bus);
        counts.push_back(counted);
        return thing;
    };
    for (const Line& line : page.lines) {
        const int thing = pieces.add();
        (line.bus ? buses : wires).add(line, thing);
        onBus.push_back(line.bus);
        counts.push_back(true);
        out.lines.push_back(thing);
    }
    for (const PlacedSymbol& symbol : page.symbols) {
        auto& own = out.pins.emplace_back();
        for (const Pin& pin : pinsOf(symbol)) {
            own.push_back(stand(symbol.pose.apply(pin.at), false, false));
        }
    }
    for (const Label& label : page.labels) {
        out.labels.push_back(stand(label.at, isBus(label.text)));
    }
    for (const Supply& supply : page.supplies) {
        out.supplies.push_back(stand(supply.pose.at, false));
    }
    for (const BlockUse& use : page.uses) {
        auto& own = out.blockPins.emplace_back();
        for (const BlockPin& pin : use.pins) {
            own.push_back(stand(use.at + pin.at, isBus(pin.name)));
        }
    }
    for (const Junction& junction : page.junctions) {
        stand(junction.at, false, false);
        stand(junction.at, true, false);
    }
    wires.join(pieces);
    buses.join(pieces);
    for (const OpenMark& mark : page.openMarks) { // says something about what is there, and joins nothing
        const int there = wires.at(mark.at), thing = pieces.add();
        onBus.push_back(false);
        counts.push_back(false);
        if (there >= 0) {
            pieces.join(there, thing);
        }
        out.openMarks.push_back(thing);
    }

    // From the number of its first thing to the piece's own, in the order they are met.
    std::vector<int> number(onBus.size(), -1);
    const auto name = [&](int& thing) {
        const int root = pieces.of(thing);
        auto& sizes = onBus[root] ? out.buses : out.wires;
        if (number[root] < 0) {
            number[root] = static_cast<int>(sizes.size());
            sizes.push_back(0);
        }
        sizes[number[root]] += counts[thing];
        thing = number[root];
    };
    std::ranges::for_each(out.lines, name);
    for (auto& own : out.pins) {
        std::ranges::for_each(own, name);
    }
    std::ranges::for_each(out.labels, name);
    std::ranges::for_each(out.supplies, name);
    std::ranges::for_each(out.openMarks, name);
    for (auto& own : out.blockPins) {
        std::ranges::for_each(own, name);
    }
    return out;
}

// --- files ---------------------------------------------------------------------------------------------

namespace {
using namespace files;

void writePose(json& j, const Pose& pose) {
    j["at"] = mm(pose.at);
    if (pose.turns) {
        j["turns"] = pose.turns;
    }
    if (pose.mirrored) {
        j["mirrored"] = true;
    }
}
int turnsFrom(const json& j) {
    const int turns = value(j, "turns", 0);
    if (turns < 0 || turns > 3) {
        refuse("a turn is not 0 to 3 quarters");
    }
    return turns;
}
Pose poseFrom(const json& j) {
    return {point(need(j, "at"), kPageLimit), turnsFrom(j), value(j, "mirrored", false)};
}

constexpr std::array<std::pair<Side, const char*>, 4> kSides{
    {{Side::Left, "left"}, {Side::Right, "right"}, {Side::Top, "top"}, {Side::Bottom, "bottom"}}};

const char* nameOf(Side side) { return std::ranges::find(kSides, side, &std::pair<Side, const char*>::first)->second; }
Side sideFrom(const json& j) {
    const auto word = value<std::string>(j, "side", "right");
    const auto it = std::ranges::find_if(kSides, [&](const auto& s) { return word == s.second; });
    return it == kSides.end() ? Side::Right : it->first;
}

drawing::Paper paperFrom(const json& j) {
    const auto word = value<std::string>(j, "paper", "A3");
    for (const drawing::PaperSize& size : drawing::paperSizes()) {
        if (word == size.name) {
            return size.paper;
        }
    }
    refuse("\"" + word + "\" is no size of paper");
}

} // namespace

json toJson(const Page& page) {
    json j{{"id", text(page.id)}, {"name", text(page.name)}};
    if (!page.block.isNull()) {
        j["block"] = text(page.block);
    }
    j["paper"] = drawing::sizeOf(page.paper).name;
    if (page.portrait) {
        j["portrait"] = true;
    }
    if (page.format.it) {
        j["format"] = drawing::toJson(*page.format.it);
    }
    const auto put = [&](const char* key, json list) {
        if (!list.empty()) {
            j[key] = std::move(list);
        }
    };
    put("symbols", listOf(page.symbols, [](const PlacedSymbol& s) {
            json o{{"id", text(s.id)}, {"part", text(s.part)}};
            if (s.unit != 1) {
                o["unit"] = s.unit;
            }
            writePose(o, s.pose);
            for (const MovedText& t : s.texts) {
                o["texts"].push_back({{"field", text(t.field)}, {"at", mm(t.at)}, {"side", nameOf(t.side)}});
            }
            return o;
        }));
    put("lines", listOf(page.lines, [](const Line& l) {
            json o{{"id", text(l.id)}, {"from", mm(l.from)}, {"to", mm(l.to)}};
            if (l.bus) {
                o["bus"] = true;
            }
            return o;
        }));
    put("junctions",
        listOf(page.junctions, [](const Junction& n) { return json{{"id", text(n.id)}, {"at", mm(n.at)}}; }));
    put("labels", listOf(page.labels, [](const Label& l) {
            json o{{"id", text(l.id)}, {"at", mm(l.at)}, {"text", text(l.text)}};
            if (l.turns) {
                o["turns"] = l.turns;
            }
            if (l.port) {
                o["port"] = keyOf(l.kind);
            }
            return o;
        }));
    put("supplies", listOf(page.supplies, [](const Supply& s) {
            json o{{"id", text(s.id)}, {"name", text(s.name)}, {"symbol", text(s.symbol)}};
            writePose(o, s.pose);
            return o;
        }));
    put("openMarks",
        listOf(page.openMarks, [](const OpenMark& m) { return json{{"id", text(m.id)}, {"at", mm(m.at)}}; }));
    put("uses", listOf(page.uses, [](const BlockUse& u) {
            json o{{"id", text(u.id)}, {"block", text(u.block)}, {"name", text(u.name)}, {"at", mm(u.at)}, {"size", mm(u.size)}};
            o["pins"] = listOf(u.pins, [](const BlockPin& p) { return json{{"name", text(p.name)}, {"at", mm(p.at)}}; });
            return o;
        }));
    put("tables", listOf(page.tables, [](const PageTable& t) { return json{{"id", text(t.id)}, {"at", mm(t.at)}}; }));
    return j;
}

Page pageFrom(const json& j) {
    Page page;
    page.id = id(j, "id");
    page.name = string(j, "name");
    if (j.contains("block")) {
        page.block = id(j, "block");
    }
    page.paper = paperFrom(j);
    page.portrait = value(j, "portrait", false);
    if (j.contains("format")) {
        page.format.it = std::make_shared<const drawing::SheetFormat>(drawing::formatFrom(j.at("format")));
    }
    each(j, "symbols", [&](const json& o) {
        page.symbols.append({id(o, "id"), id(o, "part"), value(o, "unit", 1), poseFrom(o)});
        each(o, "texts", [&](const json& t) {
            page.symbols.back().texts.append({string(t, "field"), point(need(t, "at"), kPageLimit), sideFrom(t)});
        });
        if (page.symbols.constLast().unit < 1) {
            refuse("a unit of a part is below 1");
        }
    });
    each(j, "lines", [&](const json& o) {
        page.lines.append({id(o, "id"), point(need(o, "from"), kPageLimit), point(need(o, "to"), kPageLimit), value(o, "bus", false)});
    });
    each(j, "junctions", [&](const json& o) { page.junctions.append({id(o, "id"), point(need(o, "at"), kPageLimit)}); });
    each(j, "labels", [&](const json& o) {
        Label label{id(o, "id"), point(need(o, "at"), kPageLimit), string(o, "text"), turnsFrom(o), o.contains("port")};
        if (label.port) {
            const auto word = value<std::string>(o, "port", {});
            const auto kind = pinKind(word);
            if (!kind) {
                refuse("\"" + word + "\" is no kind of pin");
            }
            label.kind = *kind;
        }
        page.labels.append(std::move(label));
    });
    each(j, "supplies",
         [&](const json& o) { page.supplies.append({id(o, "id"), string(o, "name"), string(o, "symbol"), poseFrom(o)}); });
    each(j, "openMarks", [&](const json& o) { page.openMarks.append({id(o, "id"), point(need(o, "at"), kPageLimit)}); });
    each(j, "uses", [&](const json& o) {
        BlockUse use{id(o, "id"), id(o, "block"), string(o, "name"), point(need(o, "at"), kPageLimit),
                     point(need(o, "size"), kPageLimit), {}};
        each(o, "pins", [&](const json& p) { use.pins.append({string(p, "name"), point(need(p, "at"), kPageLimit)}); });
        page.uses.append(std::move(use));
    });
    each(j, "tables", [&](const json& o) { page.tables.append({id(o, "id"), point(need(o, "at"), kPageLimit)}); });
    return page;
}

} // namespace bl::electrical
