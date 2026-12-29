#include "board/Rules.h"

#include "board/Circuit.h"
#include "board/Layout.h"
#include "electrical/Json.h"

#include <QDate>
#include <QFile>
#include <QSaveFile>

#include <algorithm>
#include <array>
#include <set>
#include <tuple>

namespace bl::board {
namespace {
using namespace electrical::files;
using planar::Length;

constexpr std::array keys{
    "clearance", "track_min", "track_width", "track_max", "pad_clearance", "pad_track", "hole_clearance",
    "via_hole_min", "via_diameter_min", "via_hole", "via_diameter", "via_ring",
    "hole_min", "hole_max", "unplated_min", "ring", "edge", "hole_spacing", "via_spacing",
    "mask_bridge", "silk_width", "silk_to_pad"};
static_assert(keys.size() == static_cast<size_t>(Rule::Count));

bool maximum(Rule r) { return r == Rule::TrackMax || r == Rule::HoleMax; }
bool usual(Rule r) { return r == Rule::TrackWidth || r == Rule::ViaHole || r == Rule::ViaDiameter; }
// The distances between two nets. Everything else is a size of one net's copper, or of the board.
bool between(Rule r) {
    return r == Rule::Clearance || r == Rule::PadClearance || r == Rule::PadTrack || r == Rule::HoleClearance ||
           r == Rule::HoleSpacing || r == Rule::ViaSpacing;
}

bool matches(const QString& name, const QString& pattern) {
    qsizetype i = 0, j = 0, star = -1, at = 0;
    while (i < name.size()) {
        if (j < pattern.size() && pattern[j] == '*') {
            star = j++;
            at = i;
        } else if (j < pattern.size() && (pattern[j] == '?' || pattern[j] == name[i])) {
            ++i;
            ++j;
        } else if (star >= 0) {
            j = star + 1;
            i = ++at;
        } else {
            return false;
        }
    }
    while (j < pattern.size() && pattern[j] == '*') ++j;
    return j == pattern.size();
}

Scope ordered(Scope scope) {
    if (!scope.second.isEmpty() && (scope.first.isEmpty() || scope.second < scope.first)) {
        scope.first.swap(scope.second);
    }
    return scope;
}

std::string where(const Scope& scope) {
    std::string s = scope.first.isEmpty() ? "the board" : text(scope.first);
    if (!scope.second.isEmpty()) s += " and " + text(scope.second);
    if (scope.layer) s += " on " + keyOf(*scope.layer);
    return s;
}

// Only the classes and layers actually mentioned can give distinct results.
template <class Visit> void combinations(const Rules& a, const Rules& b, Visit visit) {
    std::set<QString> names;
    std::set<std::optional<Layer>> layers{std::nullopt};
    for (const auto* rules : {&a, &b}) {
        for (auto it = rules->rows().begin(); it != rules->rows().end(); ++it) {
            if (!it.key().first.isEmpty()) names.insert(it.key().first);
            if (!it.key().second.isEmpty()) names.insert(it.key().second);
            layers.insert(it.key().layer);
        }
    }
    for (auto layer : layers) {
        visit(Scope{{}, {}, layer});
        for (const auto& first : names) {
            visit(Scope{first, {}, layer});
            for (auto other = names.lower_bound(first); other != names.end(); ++other) {
                visit(Scope{first, *other, layer});
            }
        }
    }
}

} // namespace

const char* keyOf(Rule rule) {
    if (static_cast<size_t>(rule) >= keys.size()) refuse("choose an existing rule");
    return keys[static_cast<size_t>(rule)];
}

Rule ruleFrom(std::string_view key) {
    const auto it = std::ranges::find(keys, key);
    if (it == keys.end()) refuse("unknown board rule " + std::string(key));
    return static_cast<Rule>(it - keys.begin());
}

QString NetClasses::of(const Net& net) const {
    if (auto it = assigned.constFind(net.id); it != assigned.cend()) return it.value();
    for (const auto& entry : list) {
        for (const auto& pattern : entry.patterns) {
            if (matches(net.name, pattern)) return entry.name;
        }
    }
    return fallback();
}

bool NetClasses::contains(const QString& name) const {
    return std::ranges::any_of(list, [&](const auto& entry) { return entry.name == name; });
}

void NetClasses::follow(const QHash<QUuid, QUuid>& replaced) {
    if (assigned.empty() || replaced.empty()) return;
    // Keep the surviving net's own choice. In a tie, use stable id order.
    for (const auto& old : assigned.keys()) {
        if (auto it = replaced.constFind(old); it != replaced.cend()) {
            const QString name = assigned.take(old);
            if (!it.value().isNull() && !assigned.contains(it.value())) assigned.insert(it.value(), name);
        }
    }
}

bool Scope::operator<(const Scope& b) const {
    return std::tie(first, second, layer) < std::tie(b.first, b.second, b.layer);
}

std::optional<Limit> Rules::find(Rule rule, Scope scope) const {
    const auto at = [&](const Scope& key) -> std::optional<Limit> {
        const auto row = m_rows.constFind(key);
        if (row == m_rows.cend()) return {};
        const auto it = row.value().constFind(rule);
        if (it == row.value().cend()) return {};
        return Limit{it.value(), key};
    };
    // The layer's own rule, else the one for all layers.
    const auto on = [&](const QString& first, const QString& second) {
        std::optional<Limit> found;
        if (scope.layer) found = at({first, second, scope.layer});
        return found ? found : at({first, second, {}});
    };
    const auto own = [&](const QString& name) {
        std::optional<Limit> found;
        if (!name.isEmpty()) found = on(name, {});
        return found ? found : on({}, {});
    };
    scope = ordered(scope);
    if (scope.second.isEmpty()) return own(scope.first);
    if (auto pair = on(scope.first, scope.second)) return pair;
    const auto one = own(scope.first);
    if (scope.first == scope.second) return one;
    const auto two = own(scope.second);
    if (!one || !two) return one ? one : two;
    return (maximum(rule) ? two->value < one->value : two->value > one->value) ? two : one;
}

RuleLookup::RuleLookup(const Rules& rules, const Circuit& circuit) : m_rules(rules) {
    for (const auto& net : circuit.nets) m_classes.insert(net.id, circuit.classes.of(net));
}

QString RuleLookup::classOf(const QUuid& net) const {
    return m_classes.value(net, NetClasses::fallback());
}

std::optional<Limit> RuleLookup::find(Rule rule, Layer layer, const QUuid& net) const {
    return m_rules.find(rule, {classOf(net), {}, layer});
}

std::optional<Limit> RuleLookup::find(Rule rule, Layer layer, const QUuid& first, const QUuid& second) const {
    return m_rules.find(rule, {classOf(first), classOf(second), layer});
}

void Rules::check(const NetClasses* classes) const {
    for (auto it = m_rows.cbegin(); it != m_rows.cend(); ++it) {
        const Scope& scope = it.key();
        if (classes) {
            for (const auto& name : {scope.first, scope.second}) {
                if (!name.isEmpty() && !classes->contains(name)) refuse("unknown net class " + text(name));
            }
        }
        for (auto field = it.value().cbegin(); field != it.value().cend(); ++field) {
            const auto r = field.key();
            const auto v = field.value();
            if (!scope.second.isEmpty() && !between(r)) {
                refuse(std::string(keyOf(r)) + " is not a distance between two nets: set it for one class, not for " + where(scope));
            }
            if (v < 0 || v > kBoardLimit) refuse(std::string(keyOf(r)) + " must be between 0 and 800 mm");
            if (usual(r) && v < 2) refuse(std::string(keyOf(r)) + " must be at least two nanometres");
            if (!v && (maximum(r) || r == Rule::TrackMin || r == Rule::HoleMin ||
                       r == Rule::ViaHoleMin || r == Rule::ViaDiameterMin || r == Rule::UnplatedMin ||
                       r == Rule::SilkWidth)) {
                refuse(std::string(keyOf(r)) + " must be greater than zero");
            }
        }
    }
    const auto apart = find(Rule::Clearance);
    if (!apart || !apart->value) refuse("give the least distance between the copper of two nets for the whole board");
    combinations(*this, *this, [&](const Scope& scope) {
        if (!scope.second.isEmpty()) return; // a track or a via has one net
        const auto get = [&](Rule r, Length fallback = 0) {
            const auto limit = find(r, scope);
            return limit ? limit->value : fallback;
        };
        const auto fail = [&](const char* why) { refuse(std::string(why) + " for " + where(scope)); };
        const auto width = get(Rule::TrackWidth);
        if (get(Rule::TrackMin) > get(Rule::TrackMax, kBoardLimit)) {
            fail("the smallest track is wider than the largest");
        }
        if (!width || width < get(Rule::TrackMin) || width > get(Rule::TrackMax, kBoardLimit)) {
            fail("choose a usual track width between the smallest and largest");
        }
        const auto drill = get(Rule::ViaHole), pad = get(Rule::ViaDiameter);
        const auto largest = get(Rule::HoleMax, kBoardLimit);
        if (get(Rule::HoleMin) > largest || get(Rule::UnplatedMin) > largest) {
            fail("the smallest hole is larger than the largest");
        }
        if (!drill || drill < std::max(get(Rule::HoleMin), get(Rule::ViaHoleMin)) || drill > largest) {
            fail("choose a via hole within the drill limits");
        }
        if (pad < get(Rule::ViaDiameterMin) || pad <= drill || pad - drill < 2 * get(Rule::ViaRing)) {
            fail("the via pad is too small for the hole and its copper ring");
        }
    });
}

void Rules::set(Scope scope, const RuleRow& values, const QList<Rule>& clear) {
    Rules next = *this;
    scope = ordered(scope);
    auto& row = next.m_rows[scope];
    for (const auto key : clear) row.remove(key);
    row.insert(values);
    if (row.empty()) next.m_rows.remove(scope);
    next.check();
    *this = std::move(next);
}

QList<Difference> compare(const Rules& design, const Rules& factory) {
    QList<Difference> out;
    combinations(design, factory, [&](const Scope& scope) {
        for (size_t i = 0; i < keys.size(); ++i) {
            const auto r = static_cast<Rule>(i);
            if (usual(r) || (!scope.second.isEmpty() && !between(r))) continue;
            const auto a = design.find(r, scope), b = factory.find(r, scope);
            if (!a && !b) continue;
            if (a && b && a->value == b->value) continue;
            // Report each combination of winning rules once. A class rule in the
            // design can cross a layer rule in the offer even without a row for both.
            const Scope left = a ? a->from : Scope{}, right = b ? b->from : Scope{};
            if (scope.layer && !left.layer && !right.layer) continue;
            if (!scope.first.isEmpty() && left.first.isEmpty() && right.first.isEmpty()) continue;
            if (!scope.second.isEmpty() && left.second.isEmpty() && right.second.isEmpty() &&
                (left.first == right.first || left.first.isEmpty() || right.first.isEmpty())) continue;
            const auto number = [](const auto& x) -> std::optional<Length> {
                if (x) return x->value;
                return {};
            };
            const bool stricter = a && (!b || (maximum(r) ? a->value < b->value : a->value > b->value));
            out.push_back({scope, r, number(a), number(b), stricter});
        }
    });
    return out;
}

json toJson(const Rules& rules) {
    json j{{"schema", 1}, {"source", text(rules.source)}, {"date", text(rules.date)}, {"offer", text(rules.offer)}};
    for (auto it = rules.rows().begin(); it != rules.rows().end(); ++it) {
        const auto& [first, second, side] = it.key();
        json row;
        if (!first.isEmpty()) row["class"] = text(first);
        if (!second.isEmpty()) row["other"] = text(second);
        if (side) row["layer"] = keyOf(*side);
        for (auto field = it.value().cbegin(); field != it.value().cend(); ++field) {
            row["values"][keyOf(field.key())] = mm(field.value());
        }
        j["rules"].push_back(std::move(row));
    }
    return j;
}

Rules rulesFrom(const json& j) {
    if (value(j, "schema", 0) != 1) refuse("choose a board rule set with schema 1");
    Rules out;
    out.source = string(j, "source");
    out.date = string(j, "date");
    out.offer = string(j, "offer");
    if (out.source.trimmed().isEmpty() || !QDate::fromString(out.date, Qt::ISODate).isValid()) {
        refuse("give the source and the date of the rules (YYYY-MM-DD)");
    }
    each(j, "rules", [&](const json& row) {
        Scope scope{string(row, "class"), string(row, "other"), {}};
        if (row.contains("layer")) {
            scope.layer = layer(text(string(row, "layer")));
            if (!scope.layer) refuse("choose a board layer such as top-copper");
        }
        if (!scope.second.isEmpty() && scope.first.isEmpty()) refuse("give the first net class too");
        scope = ordered(scope);
        if (out.m_rows.contains(scope)) refuse("two rows give rules for " + where(scope));
        const auto& fields = need(row, "values");
        if (!fields.is_object() || fields.empty()) refuse("give at least one rule per row");
        auto& values = out.m_rows[scope];
        for (auto it = fields.begin(); it != fields.end(); ++it) {
            if (it.value().is_number() && it.value().get<double>() < 0) refuse(it.key() + " cannot be negative");
            values[ruleFrom(it.key())] = length(it.value(), kBoardLimit);
        }
    });
    if (!out.m_rows.contains({})) refuse("give the rules for the whole board");
    // An offer gives limits. Where it leaves the drawing sizes to us, use the
    // normal track and via sizes of section 5.9, as far as the limits allow them.
    auto& base = out.m_rows[Scope{}];
    const auto least = [&](Rule r) { return base.value(r, 0); };
    if (!base.contains(Rule::TrackWidth)) {
        base[Rule::TrackWidth] = std::min(std::max(Track{}.width, least(Rule::TrackMin)), base.value(Rule::TrackMax, kBoardLimit));
    }
    if (!base.contains(Rule::ViaHole)) {
        base[Rule::ViaHole] = std::min(std::max({Via{}.hole, least(Rule::HoleMin), least(Rule::ViaHoleMin)}),
                                       base.value(Rule::HoleMax, kBoardLimit));
    }
    if (!base.contains(Rule::ViaDiameter)) {
        const auto ring = std::max(least(Rule::ViaRing), (Via{}.size - Via{}.hole) / 2);
        base[Rule::ViaDiameter] = std::max({Via{}.size, least(Rule::ViaDiameterMin), base[Rule::ViaHole] + 2 * ring});
    }
    out.check();
    return out;
}

json toJson(const NetClasses& classes) {
    json j;
    for (const auto& c : classes.list) {
        json patterns = json::array();
        for (const auto& pattern : c.patterns) patterns.push_back(text(pattern));
        j["list"].push_back({{"name", text(c.name)}, {"patterns", std::move(patterns)}});
    }
    for (auto it = classes.assigned.begin(); it != classes.assigned.end(); ++it) {
        j["assigned"].push_back({{"net", text(it.key())}, {"class", text(it.value())}});
    }
    return j;
}

NetClasses classesFrom(const json& j) {
    NetClasses classes;
    classes.list.clear();
    each(j, "list", [&](const json& row) {
        const auto name = string(row, "name");
        if (name.trimmed().isEmpty() || classes.contains(name)) refuse("give each net class a name of its own");
        ClassPattern item{name, {}};
        each(row, "patterns", [&](const json& pattern) {
            if (!pattern.is_string() || pattern.get_ref<const std::string&>().empty()) refuse("give a net name pattern");
            item.patterns.append(QString::fromStdString(pattern.get<std::string>()));
        });
        classes.list.append(std::move(item));
    });
    if (!classes.contains(NetClasses::fallback())) refuse("the default signal class is missing");
    each(j, "assigned", [&](const json& row) {
        const auto net = id(row, "net");
        const auto name = string(row, "class");
        if (!classes.contains(name)) refuse("unknown net class " + text(name));
        if (classes.assigned.contains(net)) refuse("a net has two classes");
        classes.assigned.insert(net, name);
    });
    return classes;
}

Rules loadRules(const QString& pathOrName) {
    QString path = pathOrName;
    if (path == QStringLiteral("two-layer") || path == QStringLiteral("four-layer")) {
        path = QStringLiteral(":/electrical/rules/") + path + QStringLiteral(".json");
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) refuse("cannot open " + text(path) + " for reading");
    const auto bytes = file.readAll();
    const auto j = json::parse(bytes.begin(), bytes.end(), nullptr, false);
    if (j.is_discarded()) refuse("the rule file is not readable JSON");
    return rulesFrom(j);
}

void saveRules(const Rules& rules, const QString& path) {
    rules.check();
    const auto bytes = toJson(rules).dump(4) + "\n";
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) ||
        file.write(bytes.data(), static_cast<qint64>(bytes.size())) != static_cast<qint64>(bytes.size()) ||
        !file.commit()) {
        refuse("cannot save the rules to " + text(path));
    }
}

Rules startingRules() {
    static const Rules start = [] {
        Rules rules = loadRules(QStringLiteral("two-layer"));
        // The starting design has more room than the factory limits (section 5.9).
        rules.set({}, {{Rule::Clearance, Track{}.width}, {Rule::TrackMin, Track{}.width}, {Rule::Edge, 300'000}});
        return rules;
    }();
    return start;
}

} // namespace bl::board
