#include "electrical/Project.h"
#include "electrical/Reports.h"
#include "doc/RouteFile.h"

#include "electrical/Json.h"

#include <algorithm>
#include <limits>

namespace bl::electrical {
namespace {

using namespace files;
constexpr int schema = 1;

int integer(const json& j) {
    if (!j.is_number_integer() || j < 0 || j > std::numeric_limits<int>::max()) refuse("Expected a non-negative whole number.");
    return j.get<int>();
}

double number(const json& j) {
    if (!j.is_number() || !std::isfinite(j.get<double>())) refuse("Expected a finite number.");
    return j.get<double>();
}

QUuid optionalId(const json& j, const char* key) {
    const auto& field = need(j, key);
    return field.is_null() ? QUuid{} : idFrom(field);
}

json reference(const QUuid& uuid) { return uuid.isNull() ? json(nullptr) : json(text(uuid)); }

json link(const FileLink& f) {
    if (f.id.isNull()) return nullptr;
    return {{"id", text(f.id)}, {"path", text(f.path)}};
}

FileLink file(const json& j) {
    if (j.is_null()) return {};
    return {id(j, "id"), string(j, "path")};
}

template <class Container, class F>
json list(const Container& rows, F write) {
    json result = json::array();
    for (const auto& row : rows) result.push_back(write(row));
    return result;
}

json ids(const QList<QUuid>& items) { return list(items, [](const QUuid& i) { return text(i); }); }

QList<QUuid> idsFrom(const json& j, const char* key) {
    QList<QUuid> out;
    each(j, key, [&](const json& i) { out.push_back(idFrom(i)); });
    return out;
}

json counters(const QMap<QString, int>& map) {
    auto out = json::object();
    for (auto i = map.cbegin(); i != map.cend(); ++i) out[text(i.key())] = i.value();
    return out;
}

QMap<QString, int> counts(const json& j) {
    if (!j.is_object()) refuse("The numbering counters are missing.");
    QMap<QString, int> out;
    for (const auto& [prefix, n] : j.items()) out[QString::fromStdString(prefix)] = integer(n);
    return out;
}

json sizeOf(WireSize size) {
    return {{"unit", size.unit == WireSize::Unit::Awg ? "awg" : "mm2"}, {"value", size.value}};
}

WireSize readSize(const json& j) {
    const auto unit = string(j, "unit");
    if (unit != "awg" && unit != "mm2") refuse("Unknown wire size unit.");
    return {unit == "awg" ? WireSize::Unit::Awg : WireSize::Unit::Mm2, number(need(j, "value"))};
}

std::optional<WireColour> colour(const json& j, const char* key) {
    if (!j.contains(key)) return {};
    const auto c = wireColour(string(j, key));
    if (!c) refuse("Unknown wire colour.");
    return c;
}

// Preserve the original unit and all optional data, including individual
// cores whose details differ from the other cores in the same cable.
json sheet(const SheetData& t) {
    json j{{"name", text(t.name)}, {"source", text(t.source)}};
    if (t.diameter) j["diameter"] = *t.diameter;
    if (t.mass) j["mass"] = *t.mass;
    if (t.voltage) j["voltage"] = *t.voltage;
    if (t.coldest) j["coldest"] = *t.coldest;
    if (t.hottest) j["hottest"] = *t.hottest;
    const auto put = [&](const char* key, const std::optional<Bend>& bend) {
        if (bend) j[key] = {{"value", bend->value}, {"diameters", bend->diameters}};
    };
    put("fixed", t.fixedBend);
    put("moving", t.movingBend);
    return j;
}

void readSheet(SheetData& t, const json& j) {
    t.name = string(j, "name");
    t.source = string(j, "source");
    if (j.contains("diameter")) t.diameter = number(j.at("diameter"));
    if (j.contains("mass")) t.mass = number(j.at("mass"));
    if (j.contains("voltage")) t.voltage = number(j.at("voltage"));
    if (j.contains("coldest")) t.coldest = number(j.at("coldest"));
    if (j.contains("hottest")) t.hottest = number(j.at("hottest"));
    const auto bend = [](const json& item) {
        return Bend{number(need(item, "value")), value(item, "diameters", false)};
    };
    if (j.contains("fixed")) t.fixedBend = bend(j.at("fixed"));
    if (j.contains("moving")) t.movingBend = bend(j.at("moving"));
}

json wireType(const WireType& t) {
    auto j = sheet(t);
    j["size"] = sizeOf(t.size);
    if (t.colour) j["colour"] = text(codeOf(*t.colour));
    if (t.resistance) j["resistance"] = *t.resistance;
    return j;
}

WireType readWire(const json& j) {
    WireType t;
    readSheet(t, j);
    t.size = readSize(need(j, "size"));
    t.colour = colour(j, "colour");
    if (j.contains("resistance")) t.resistance = number(j.at("resistance"));
    return t;
}

json cableType(const CableType& t) {
    auto j = sheet(t);
    j["shield"] = int(t.shield);
    j["twistShield"] = int(t.twistShield);
    if (t.drain) j["drain"] = sizeOf(*t.drain);
    if (t.jacket) j["jacket"] = text(codeOf(*t.jacket));
    j["cores"] = list(t.cores, [](const Core& c) {
        return json{{"wire", wireType(c.wire)}, {"number", text(c.number)}, {"twist", c.twist}};
    });
    return j;
}

CableType readCable(const json& j) {
    CableType t;
    readSheet(t, j);
    const auto shield = [&](const char* key) {
        const int n = integer(need(j, key));
        if (n > int(Shield::FoilAndBraid)) refuse("Unknown cable shield.");
        return Shield(n);
    };
    t.shield = shield("shield");
    t.twistShield = shield("twistShield");
    if (j.contains("drain")) t.drain = readSize(j.at("drain"));
    t.jacket = colour(j, "jacket");
    each(j, "cores", [&](const json& c) {
        t.cores.push_back(Core{readWire(need(c, "wire")), string(c, "number"), integer(need(c, "twist"))});
    });
    return t;
}

} // namespace

nlohmann::json toJson(const Project& p) {
    checkProject(p);
    json j{{"schema", schema}, {"id", text(p.id)}, {"assembly", link(p.assembly)},
           {"tagCounters", counters(p.tagCounters)}, {"numberCounters", counters(p.numberCounters)}};
    j["units"] = {{"system", units::systemName(p.units.system)}, {"decimals", p.units.decimals},
                  {"angleDecimals", p.units.angleDecimals}};
    if (p.cuts != route::CutOptions{}) j["cuts"] = doc::cutJson(p.cuts);
    if (p.diagram) {
        auto& layout = j["diagram"] = json::array();
        for (const auto& [key, place] : p.diagram->asKeyValueRange()) {
            layout.push_back({{"id", text(key)}, {"page", place.page}, {"column", place.column},
                              {"row", place.row}, {"box", reference(place.box)}, {"fresh", place.fresh}});
        }
    }
    for (const auto& [name, spec] : p.reports.asKeyValueRange()) {
        const auto words = [](const auto& values) {
            return list(values, [](const QString& s) { return text(s); });
        };
        j["reports"].push_back({{"name", text(name)}, {"source", text(spec.source)}, {"columns", words(spec.columns)},
                                {"order", words(spec.order)}, {"groups", words(spec.groups)}, {"sums", words(spec.sums)},
                                {"filter", text(spec.filter)}, {"pageRows", spec.pageRows}});
    }
    if (json rules = toJson(p.rules); !rules.empty()) j["check"] = std::move(rules);
    j["symbols"] = list(p.symbols, [](const Symbol& s) { return toJson(s); });
    j["wireTypes"] = list(p.types.wires, wireType);
    j["cableTypes"] = list(p.types.cables, cableType);
    j["locations"] = list(p.locations, [](const Location& l) { return json{{"id", text(l.id)}, {"name", text(l.name)}}; });
    j["devices"] = list(p.devices, [](const Device& d) {
        auto pins = list(d.pins, [](const DevicePin& pin) {
            return json{{"id", text(pin.id)}, {"number", text(pin.number)}, {"name", text(pin.name)},
                        {"signal", text(pin.signal)}, {"kind", keyOf(pin.kind)}, {"source", text(pin.source)}};
        });
        return json{{"id", text(d.id)}, {"tag", text(d.tag)}, {"partNumber", text(d.partNumber)},
                    {"location", reference(d.location)}, {"component", ids(d.component)},
                    {"pins", std::move(pins)}, {"symbol", text(d.symbol)}, {"board", link(d.board)}};
    });
    j["wires"] = list(p.wires, [](const Wire& w) {
        json row{{"id", text(w.id)}, {"number", text(w.number)}, {"from", reference(w.from)}, {"to", reference(w.to)},
                 {"type", text(w.type)}, {"locked", w.locked}, {"note", text(w.note)}};
        if (w.colour) row["colour"] = text(codeOf(*w.colour));
        if (w.size) row["size"] = sizeOf(*w.size);
        if (!w.core.isEmpty()) row["core"] = text(w.core);
        return row;
    });
    j["cables"] = list(p.cables, [](const Cable& c) {
        return json{{"id", text(c.id)}, {"tag", text(c.tag)}, {"type", text(c.type)}, {"cores", ids(c.cores)}};
    });
    j["splices"] = list(p.splices, [](const Splice& s) {
        return json{{"id", text(s.id)}, {"tag", text(s.tag)}, {"location", reference(s.location)}};
    });
    j["harnesses"] = list(p.harnesses, [](const Harness& h) {
        return json{{"id", text(h.id)}, {"name", text(h.name)}, {"wires", ids(h.wires)}, {"part", link(h.part)}};
    });
    j["labels"] = list(p.labels, [](const SignalName& l) {
        return json{{"anchor", text(l.anchor)}, {"name", text(l.name)}};
    });
    return j;
}

Project projectFrom(const nlohmann::json& j) {
    if (integer(need(j, "schema")) != schema) refuse("This wiring project uses an unknown schema.");
    Project p;
    if (j.contains("cuts")) p.cuts = doc::readCut(j.at("cuts"));
    if (j.contains("check")) p.rules = wiringRulesFrom(j.at("check"));
    if (j.contains("diagram")) {
        p.diagram.emplace();
        each(j, "diagram", [&](const json& r) {
            const auto key = id(r, "id");
            DiagramPlace at{integer(need(r, "page")), integer(need(r, "column")), integer(need(r, "row")),
                            optionalId(r, "box"), value(r, "fresh", false)};
            if (p.diagram->contains(key) || at.column > 1 || at.row >= 36 || at.page > 9999)
                refuse("Invalid wiring diagram position.");
            p.diagram->insert(key, at);
        });
    }
    each(j, "reports", [&](const json& r) {
        saveReport(p, string(r, "name"), {string(r, "source"), strings(r, "columns"), strings(r, "order"),
                                         strings(r, "groups"), strings(r, "sums"), string(r, "filter"),
                                         value(r, "pageRows", 30)});
    });
    if (j.contains("units")) {
        const auto& u = j.at("units");
        p.units.system = units::systemFromName(value<std::string>(u, "system", "mm")).value_or(UnitSystem::Millimetre);
        p.units.decimals = std::clamp(value(u, "decimals", 2), 0, 8);
        p.units.angleDecimals = std::clamp(value(u, "angleDecimals", 2), 0, 6);
    }
    p.id = id(j, "id");
    p.assembly = file(need(j, "assembly"));
    p.tagCounters = counts(need(j, "tagCounters"));
    p.numberCounters = counts(need(j, "numberCounters"));
    each(j, "symbols", [&](const json& s) { p.symbols.push_back(symbolFrom(s)); });
    each(j, "wireTypes", [&](const json& t) { p.types.wires.push_back(readWire(t)); });
    each(j, "cableTypes", [&](const json& t) { p.types.cables.push_back(readCable(t)); });
    each(j, "locations", [&](const json& l) { p.locations.push_back(Location{id(l, "id"), string(l, "name")}); });
    each(j, "devices", [&](const json& row) {
        Device d;
        d.id = id(row, "id");
        d.tag = string(row, "tag");
        d.partNumber = string(row, "partNumber");
        d.location = optionalId(row, "location");
        d.component = idsFrom(row, "component");
        d.symbol = string(row, "symbol");
        d.board = file(need(row, "board"));
        each(row, "pins", [&](const json& pin) {
            const auto kind = pinKind(text(string(pin, "kind")));
            if (!kind) refuse("Unknown device pin kind.");
            d.pins.push_back(DevicePin{id(pin, "id"), string(pin, "number"), string(pin, "name"),
                                       string(pin, "signal"), *kind, string(pin, "source")});
        });
        p.devices.push_back(std::move(d));
    });
    each(j, "wires", [&](const json& w) {
        p.wires.push_back(Wire{id(w, "id"), string(w, "number"), optionalId(w, "from"), optionalId(w, "to"),
                               string(w, "type"), colour(w, "colour"), value(w, "locked", false), string(w, "note")});
        if (w.contains("size")) p.wires.back().size = readSize(w.at("size"));
        p.wires.back().core = string(w, "core");
    });
    each(j, "cables", [&](const json& c) {
        p.cables.push_back(Cable{id(c, "id"), string(c, "tag"), string(c, "type"), idsFrom(c, "cores")});
    });
    each(j, "splices", [&](const json& s) {
        p.splices.push_back(Splice{id(s, "id"), string(s, "tag"), optionalId(s, "location")});
    });
    each(j, "harnesses", [&](const json& h) {
        p.harnesses.push_back(Harness{id(h, "id"), string(h, "name"), idsFrom(h, "wires"), file(need(h, "part"))});
    });
    each(j, "labels", [&](const json& l) { p.labels.push_back(SignalName{id(l, "anchor"), string(l, "name")}); });
    checkProject(p);
    return p;
}

} // namespace bl::electrical
