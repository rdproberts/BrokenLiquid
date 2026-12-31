#include "assembly/AssemblyFile.h"

#include "assembly/Bom.h"

#include "bl/Version.h"
#include "doc/Archive.h"
#include "doc/JsonRefs.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QObject>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <set>
#include <stdexcept>

namespace bl::assembly {
namespace {

using nlohmann::json;

std::string str(const QString& s) { return s.toStdString(); }
QString qstr(const json& j, const char* key) {
    return j.contains(key) && j.at(key).is_string() ? QString::fromStdString(j.at(key).get<std::string>()) : QString();
}
std::string idOf(const QUuid& id) { return id.toString(QUuid::WithoutBraces).toStdString(); }
QUuid uuid(const json& j, const char* key) { return QUuid::fromString(qstr(j, key)); }

constexpr std::pair<MateType, const char*> kTypes[] = {
    {MateType::Coincident, "coincident"}, {MateType::Parallel, "parallel"}, {MateType::Perpendicular, "perpendicular"},
    {MateType::Tangent, "tangent"},       {MateType::Concentric, "concentric"}, {MateType::Distance, "distance"},
    {MateType::Angle, "angle"},           {MateType::Lock, "lock"},             {MateType::Gear, "gear"},
    {MateType::RackPinion, "rackPinion"}, {MateType::Screw, "screw"},           {MateType::Hinge, "hinge"},
    {MateType::Slot, "slot"},             {MateType::Cam, "cam"},
};
constexpr std::pair<MateRef::Kind, const char*> kKinds[] = {
    {MateRef::Kind::Face, "face"},     {MateRef::Kind::Edge, "edge"},           {MateRef::Kind::Plane, "plane"},
    {MateRef::Kind::Origin, "origin"}, {MateRef::Kind::Component, "component"},
    {MateRef::Kind::Datum, "datum"},
};

template <typename E, size_t N>
const char* nameIn(const std::pair<E, const char*> (&table)[N], E value) {
    for (const auto& [v, name] : table) {
        if (v == value) {
            return name;
        }
    }
    return table[0].second;
}
template <typename E, size_t N>
std::optional<E> valueIn(const std::pair<E, const char*> (&table)[N], const std::string& name) {
    for (const auto& [v, n] : table) {
        if (name == n) {
            return v;
        }
    }
    return std::nullopt;
}

json placementJson(const Placement& p) {
    const gp_Quaternion& q = p.rotation;
    return {{"position", doc::xyz(p.position)}, {"rotation", json::array({q.X(), q.Y(), q.Z(), q.W()})}};
}
Placement placementFrom(const json& j) {
    Placement p;
    p.position = doc::toXyz(j.at("position"));
    const json& q = j.at("rotation");
    p.rotation = gp_Quaternion(q.at(0).get<double>(), q.at(1).get<double>(), q.at(2).get<double>(), q.at(3).get<double>());
    if (std::abs(p.rotation.SquareNorm() - 1.0) > 1e-12) {
        p.rotation.Normalize(); // written by hand; saved ones read back exactly as they were
    }
    return p;
}

json studyJson(const MotionStudy& s) {
    json j{{"id", idOf(s.id)}, {"name", str(s.name)}, {"seconds", s.seconds}, {"fps", s.fps}};
    for (const auto& id : s.solids) {
        j["solids"].push_back(idOf(id));
    }
    for (const auto& motor : s.motors) {
        j["motors"].push_back({{"mate", idOf(motor.mate)}, {"speed", motor.speed}, {"start", motor.start},
                               {"keys", motor.keys}, {"smooth", motor.smooth}, {"expression", str(motor.expression)}});
    }
    if (s.result) {
        auto& result = j["recording"];
        result["stopped"] = str(s.result->stopped);
        if (!s.result->notes.isEmpty()) {
            result["notes"] = str(s.result->notes);
        }
        if (!s.result->made.isEmpty()) {
            result["made"] = s.result->made.toHex().toStdString();
            for (const Placement& p : s.result->stood) {
                result["stood"].push_back(placementJson(p));
            }
            result["parts"] = s.result->parts;
            if (!s.result->shapes.empty()) {
                result["shapes"] = s.result->shapes;
            }
        }
        for (const auto& id : s.result->components) {
            result["components"].push_back(idOf(id));
        }
        for (const auto& [id, inner] : s.result->inside) {
            result["inside"].push_back({idOf(id), idOf(inner)});
        }
        // How far they turned is kept only where the placements do not tell it: more than about half a turn a frame.
        const auto& frames = s.result->frames;
        bool fast = false;
        for (size_t f = 1; f < frames.size() && !fast; ++f) {
            for (size_t i = 0; i < std::min(frames[f].turned.size(), frames[f - 1].turned.size()); ++i) {
                fast = fast || (frames[f].turned[i] - frames[f - 1].turned[i]).Modulus() > 3.0;
            }
        }
        for (const auto& frame : frames) {
            json poses = json::array();
            for (const auto& pose : frame.poses) {
                poses.push_back(placementJson(pose));
            }
            auto& row = result["frames"].emplace_back(
                json{{"time", frame.time}, {"contact", frame.contact}, {"poses", std::move(poses)}});
            for (const Placement& p : frame.inside) {
                row["inside"].push_back(placementJson(p));
            }
            if (fast) {
                for (const gp_XYZ& t : frame.turned) {
                    row["turned"].push_back({t.X(), t.Y(), t.Z()});
                }
            }
        }
    }
    return j;
}

MotionStudy studyFrom(const json& j) {
    MotionStudy s;
    s.id = uuid(j, "id");
    s.name = qstr(j, "name");
    s.seconds = j.at("seconds").get<double>();
    s.fps = j.at("fps").get<int>();
    for (const auto& id : j.value("solids", json::array())) {
        s.solids.push_back(QUuid::fromString(QString::fromStdString(id.get<std::string>())));
    }
    for (const auto& row : j.value("motors", json::array())) {
        auto& motor = s.motors.emplace_back();
        motor.mate = uuid(row, "mate");
        motor.speed = row.value("speed", 0.);
        motor.start = row.value("start", 0.);
        motor.smooth = row.value("smooth", false);
        motor.expression = qstr(row, "expression");
        row.at("keys").get_to(motor.keys);
    }
    if (j.contains("recording")) {
        auto result = std::make_shared<Recording>();
        const auto& r = j.at("recording");
        result->stopped = qstr(r, "stopped");
        result->notes = qstr(r, "notes");
        result->made = QByteArray::fromHex(QByteArray::fromStdString(r.value("made", std::string())));
        for (const auto& p : r.value("stood", json::array())) {
            result->stood.push_back(placementFrom(p));
        }
        if (r.contains("parts")) {
            r.at("parts").get_to(result->parts);
        }
        if (r.contains("shapes")) {
            r.at("shapes").get_to(result->shapes);
        }
        for (const auto& id : r.value("components", json::array())) {
            result->components.push_back(QUuid::fromString(QString::fromStdString(id.get<std::string>())));
        }
        for (const auto& pair : r.value("inside", json::array())) {
            result->inside.emplace_back(QUuid::fromString(QString::fromStdString(pair.at(0).get<std::string>())),
                                        QUuid::fromString(QString::fromStdString(pair.at(1).get<std::string>())));
        }
        if (r.contains("frames")) {
            for (const auto& item : r.at("frames")) {
                auto& frame = result->frames.emplace_back();
                frame.time = item.at("time").get<double>();
                frame.contact = item.value("contact", false);
                for (const auto& pose : item.at("poses")) {
                    frame.poses.push_back(placementFrom(pose));
                }
                for (const auto& p : item.value("inside", json::array())) {
                    frame.inside.push_back(placementFrom(p));
                }
                for (const auto& t : item.value("turned", json::array())) {
                    frame.turned.emplace_back(t.at(0).get<double>(), t.at(1).get<double>(), t.at(2).get<double>());
                }
                if (frame.poses.size() != result->components.size() || frame.inside.size() != result->inside.size() ||
                    (!frame.turned.empty() && frame.turned.size() != frame.poses.size())) {
                    throw std::runtime_error("A motion frame has the wrong number of placements.");
                }
            }
        }
        s.result = std::move(result);
    }
    return s;
}

json refJson(const MateRef& r) {
    json j{{"kind", nameIn(kKinds, r.kind)}};
    if (!r.component.isNull()) {
        j["component"] = idOf(r.component);
    }
    switch (r.kind) {
    case MateRef::Kind::Face: j["face"] = doc::faceRefJson(r.face); break;
    case MateRef::Kind::Edge: j["edge"] = doc::edgeRefJson(r.edge); break;
    case MateRef::Kind::Plane: j["plane"] = r.plane; break;
    case MateRef::Kind::Datum:
        j["feature"] = idOf(r.datum.feature);
        j["element"] = r.datum.element;
        for (const auto& step : r.inside)
            j["inside"].push_back({{"component", idOf(step.component)}, {"file", idOf(step.file)}});
        break;
    case MateRef::Kind::Origin:
    case MateRef::Kind::Component: break;
    }
    return j;
}
MateRef refFrom(const json& j) {
    MateRef r;
    const std::string kind = j.value("kind", std::string("face"));
    const std::optional<MateRef::Kind> known = valueIn(kKinds, kind);
    if (!known) {
        throw std::runtime_error("unknown mate reference kind " + kind);
    }
    r.kind = *known;
    r.component = uuid(j, "component");
    switch (r.kind) {
    case MateRef::Kind::Face: r.face = doc::faceRefFrom(j.at("face")); break;
    case MateRef::Kind::Edge: r.edge = doc::edgeRefFrom(j.at("edge")); break;
    case MateRef::Kind::Plane: r.plane = std::clamp(j.value("plane", 0), 0, 2); break;
    case MateRef::Kind::Datum:
        r.datum = {uuid(j, "feature"), j.at("element").get<std::string>()};
        for (const auto& step : j.value("inside", json::array()))
            r.inside.push_back({uuid(step, "component"), uuid(step, "file")});
        break;
    case MateRef::Kind::Origin:
    case MateRef::Kind::Component: break;
    }
    return r;
}

// Whether anything holds on to a coordinate system or a point, which programs before schema 2 cannot read.
bool usesDatums(const AssemblyModel& m) {
    const auto datum = [](const MateRef& r) { return r.kind == MateRef::Kind::Datum; };
    return std::ranges::any_of(m.mates, [&](const Mate& mate) { return std::ranges::any_of(mate.refs, datum); }) ||
           std::ranges::any_of(m.patterns, [&](const ComponentPattern& p) { return datum(p.direction); }) ||
           std::ranges::any_of(m.explodedViews, [&](const ExplodedView& v) {
               return std::ranges::any_of(v.steps, [&](const ExplodeStep& s) { return datum(s.direction); });
           });
}

void migrate(json& model, int schema) {
    if (schema < 2) {
        model["supplies"] = json::array();
    }
    if (schema < 3) {
        model["ignoredFits"] = json::array();
    }
}

} // namespace

bool saveAssembly(const AssemblyModel& m, const QString& path, QString* error, const QByteArray& thumbnail) {
    const QDir folder = QFileInfo(path).absoluteDir();
    json model;
    model["fileId"] = idOf(m.fileId);
    if (m.scene != doc::Scene{}) {
        model["scene"] = doc::sceneJson(m.scene);
    }
    model["units"] = {{"system", units::systemName(m.units.system)},
                      {"decimals", m.units.decimals},
                      {"angleDecimals", m.units.angleDecimals}};
    json properties = json::array();
    for (const doc::CustomProperty& p : m.properties) {
        properties.push_back({{"name", str(p.name)}, {"value", str(p.value)}});
    }
    model["properties"] = std::move(properties);
    for (const auto& [pair, meant] : m.ignoredFits) {
        const auto& [a, b] = pair;
        model["ignoredFits"].push_back({{"first", idOf(a.first)}, {"insideFirst", str(a.second)},
                                        {"second", idOf(b.first)}, {"insideSecond", str(b.second)},
                                        {"reason", str(meant.reason)}, {"overlap", meant.overlap}});
    }
    std::set<QUuid> supplyIds;
    for (const auto& s : m.supplies) {
        const QString reason = supplyError(s);
        if (!reason.isEmpty() || !supplyIds.insert(s.id).second) {
            if (error) {
                *error = reason.isEmpty() ? QObject::tr("Two parts list items have the same id.") : reason;
            }
            return false;
        }
        json item{{"id", idOf(s.id)}, {"name", str(s.name)}, {"partNumber", str(s.partNumber)}, {"note", str(s.note)}};
        if (const auto* pieces = std::get_if<int>(&s.amount)) {
            item["pieces"] = *pieces;
        } else {
            item["length"] = std::get<double>(s.amount);
        }
        model["supplies"].push_back(std::move(item));
    }

    json components = json::array();
    for (const Component& c : m.components) {
        if (c.isCopy()) {
            continue; // made again from its pattern
        }
        const QString absolute = QDir::cleanPath(QFileInfo(c.file).absoluteFilePath());
        json j{{"id", idOf(c.id)},
               {"name", str(c.name)},
               {"file", str(folder.relativeFilePath(absolute))},
               {"absolute", str(absolute)},
               {"placement", placementJson(c.placement)}};
        if (!c.configuration.isEmpty()) {
            j["configuration"] = str(c.configuration);
        }
        if (!c.fileId.isNull()) {
            j["fileId"] = idOf(c.fileId);
        }
        if (c.fixed) {
            j["fixed"] = true;
        }
        if (c.hidden) {
            j["hidden"] = true;
        }
        if (c.suppressed) {
            j["suppressed"] = true;
        }
        if (c.transparent) {
            j["transparent"] = true;
        }
        if (c.flexible) {
            j["flexible"] = true;
            for (const auto& [id, at] : c.inside) {
                j["inside"].push_back({{"id", idOf(id)}, {"placement", placementJson(at)}});
            }
        }
        components.push_back(std::move(j));
    }
    model["components"] = std::move(components);

    if (!m.patterns.empty()) {
        json patterns = json::array();
        for (const ComponentPattern& p : m.patterns) {
            json seeds = json::array();
            for (const QUuid& s : p.seeds) {
                seeds.push_back(idOf(s));
            }
            json j{{"id", idOf(p.id)},
                   {"name", str(p.name)},
                   {"kind", p.kind == ComponentPattern::Kind::Circular ? "circular"
                            : p.kind == ComponentPattern::Kind::Mirror ? "mirror"
                                                                       : "linear"},
                   {"seeds", std::move(seeds)},
                   {"direction", refJson(p.direction)},
                   {"count", p.count},
                   {"spacing", p.spacing}};
            if (p.reverse) {
                j["reverse"] = true;
            }
            if (p.suppressed) {
                j["suppressed"] = true;
            }
            for (const ComponentPattern::Skip& s : p.skip) {
                json left{{"copy", s.copy}};
                if (!s.seed.isNull()) {
                    left["of"] = idOf(s.seed);
                }
                j["skip"].push_back(std::move(left));
            }
            for (const ComponentPattern::Look& l : p.looks) {
                j["looks"].push_back({{"copy", l.copy}, {"of", idOf(l.seed)}, {"hidden", l.hidden}});
            }
            patterns.push_back(std::move(j));
        }
        model["patterns"] = std::move(patterns);
    }
    if (!m.explodedViews.empty()) {
        json views = json::array();
        for (const ExplodedView& v : m.explodedViews) {
            json steps = json::array();
            for (const ExplodeStep& s : v.steps) {
                json ids = json::array();
                for (const QUuid& c : s.components) {
                    ids.push_back(idOf(c));
                }
                json j{{"components", std::move(ids)}, {"direction", refJson(s.direction)}, {"distance", s.distance}};
                if (s.reverse) {
                    j["reverse"] = true;
                }
                for (const auto& [c, inner] : s.inside) {
                    j["inside"].push_back({idOf(c), idOf(inner)});
                }
                steps.push_back(std::move(j));
            }
            json j{{"id", idOf(v.id)}, {"name", str(v.name)}, {"steps", std::move(steps)}};
            if (!v.lines) {
                j["lines"] = false;
            }
            views.push_back(std::move(j));
        }
        model["explodedViews"] = std::move(views);
        if (!m.exploded.isNull()) {
            model["exploded"] = idOf(m.exploded);
        }
    }

    for (const auto& study : m.studies) {
        model["motionStudies"].push_back(studyJson(study));
    }
    json mates = json::array();
    for (const Mate& mate : m.mates) {
        json j{{"id", idOf(mate.id)},
               {"name", str(mate.name)},
               {"type", nameIn(kTypes, mate.type)},
               {"refs", json::array({refJson(mate.refs[0]), refJson(mate.refs[1])})},
               {"alignment", mate.alignment == Alignment::Aligned ? "aligned" : "antiAligned"}};
        if (mate.flip) {
            j["flip"] = true;
        }
        if (mate.type == MateType::Distance || mate.type == MateType::Angle || mate.type == MateType::Gear ||
            mate.type == MateType::RackPinion || mate.type == MateType::Screw) {
            j["value"] = mate.value;
        }
        if (mate.type == MateType::Gear) {
            j["value2"] = mate.value2;
        }
        if (mate.limited && hasLimits(mate.type)) {
            j["limits"] = json::array({mate.minimum, mate.maximum});
        }
        if (mate.type == MateType::Lock || mate.type == MateType::Hinge) {
            j["lock"] = placementJson(mate.lock);
            for (const auto& [a, b] : mate.contacts) j["contacts"].push_back(json::array({str(a), str(b)}));
        }
        if (mate.suppressed) {
            j["suppressed"] = true;
        }
        mates.push_back(std::move(j));
    }
    model["mates"] = std::move(mates);
    if (!m.addonData.empty()) {
        if (json addons = json::parse(m.addonData, nullptr, false); !addons.is_discarded()) {
            model["addons"] = std::move(addons);
        }
    }

    if (!doc::allFinite(model, error)) {
        return false;
    }
    const json manifest{{"format", "BrokenLiquid"},
                        {"type", "assembly"},
                        {"schema", !m.ignoredFits.empty() ? kAssemblySchema : m.supplies.empty() && !usesDatums(m) ? 1 : 2},
                        {"app", kVersion},
                        {"build", kBuildId},
                        {"saved", str(QDateTime::currentDateTimeUtc().toString(Qt::ISODate))}};
    doc::ArchiveEntries entries{{QStringLiteral("manifest.json"), QByteArray::fromStdString(manifest.dump(2))},
                                {QStringLiteral("model.json"), QByteArray::fromStdString(model.dump(1))}};
    entries.insert(entries.end(), m.addonFiles.begin(), m.addonFiles.end());
    if (!thumbnail.isEmpty()) {
        entries.emplace_back(QString::fromLatin1(doc::kThumbnailEntry), thumbnail);
    }
    if (!doc::writeArchive(path, entries, error)) {
        return false;
    }
    spdlog::info("saved assembly {} ({} components, {} mates)", path.toStdString(), m.components.size(), m.mates.size());
    return true;
}

LoadedAssembly loadAssembly(const QString& path) {
    LoadedAssembly out;
    const QString fileName = QFileInfo(path).fileName();
    QString damaged;
    const std::optional<std::map<QString, QByteArray>> archive = doc::readArchive(path, &damaged);
    if (!archive) {
        out.error = !damaged.isEmpty() ? damaged : QObject::tr("%1 is not a BrokenLiquid assembly file.").arg(fileName);
        return out;
    }
    const auto entry = [&archive](const QString& name) {
        const auto it = archive->find(name);
        return it == archive->end() ? QByteArray() : it->second;
    };
    try {
        const json manifest = json::parse(entry(QStringLiteral("manifest.json")).toStdString());
        if (manifest.value("format", std::string()) != "BrokenLiquid" ||
            manifest.value("type", std::string()) != "assembly") {
            out.error = QObject::tr("%1 is not a BrokenLiquid assembly file.").arg(fileName);
            return out;
        }
        const int schema = manifest.value("schema", 0);
        if (schema > kAssemblySchema) {
            out.error = QObject::tr("%1 was made with a newer version of BrokenLiquid (%2). Update to open it.")
                            .arg(fileName, QString::fromStdString(manifest.value("app", std::string("?"))));
            return out;
        }
        json model = json::parse(entry(QStringLiteral("model.json")).toStdString());
        migrate(model, schema);

        AssemblyModel& m = out.model;
        if (model.contains("scene")) {
            m.scene = doc::sceneFrom(model.at("scene"));
        }
        if (const QUuid id = uuid(model, "fileId"); !id.isNull()) {
            m.fileId = id;
        }
        if (model.contains("units")) {
            const json& u = model.at("units");
            m.units.system =
                units::systemFromName(u.value("system", std::string("mm"))).value_or(UnitSystem::Millimetre);
            m.units.decimals = u.value("decimals", 2);
            m.units.angleDecimals = u.value("angleDecimals", 2);
        }
        for (const json& j : model.value("properties", json::array())) {
            m.properties.push_back({qstr(j, "name"), qstr(j, "value")});
        }
        std::set<QUuid> supplyIds;
        for (const auto& item : model.at("ignoredFits")) {
            const auto key = fitPair({uuid(item, "first"), qstr(item, "insideFirst")},
                                     {uuid(item, "second"), qstr(item, "insideSecond")});
            const QString reason = qstr(item, "reason").trimmed();
            if (key.first.first.isNull() || key.second.first.isNull() || key.first == key.second ||
                reason.isEmpty() || !m.ignoredFits.emplace(key, FitException{reason, item.at("overlap").get<bool>()}).second) {
                throw std::runtime_error("Invalid ignored pair or missing reason.");
            }
        }
        for (const auto& item : model.value("supplies", json::array())) {
            BomSupply s;
            s.id = uuid(item, "id");
            s.name = qstr(item, "name");
            s.partNumber = qstr(item, "partNumber");
            s.note = qstr(item, "note");
            if (item.contains("pieces") == item.contains("length") || !supplyIds.insert(s.id).second) {
                throw std::runtime_error("Invalid parts list item.");
            }
            if (item.contains("pieces")) {
                const auto& count = item.at("pieces");
                if (!count.is_number_integer() || count < 1 || count > std::numeric_limits<int>::max()) {
                    throw std::runtime_error("Invalid parts list quantity.");
                }
                s.amount = count.get<int>();
            } else {
                s.amount = item.at("length").get<double>();
            }
            if (const QString why = supplyError(s); !why.isEmpty()) {
                throw std::runtime_error(why.toStdString());
            }
            m.supplies.push_back(std::move(s));
        }

        const QDir folder = QFileInfo(path).absoluteDir();
        for (const json& j : model.value("components", json::array())) {
            Component c;
            c.id = uuid(j, "id");
            if (c.id.isNull()) {
                c.id = QUuid::createUuid();
            }
            c.name = qstr(j, "name");
            // The path next to the assembly first (the folder moved together), then where it was.
            const QString relative = QDir::cleanPath(folder.absoluteFilePath(qstr(j, "file")));
            const QString absolute = qstr(j, "absolute");
            const bool elsewhere = !absolute.isEmpty() && !QFileInfo::exists(relative) && QFileInfo::exists(absolute);
            c.file = elsewhere ? absolute : relative;
            if (elsewhere) {
                c.instead = QObject::tr("%1 is not there, so the file it was saved with is used: %2. Put the missing file there "
                                        "and open the assembly again, or save the assembly to go on with this one.")
                                .arg(QDir::toNativeSeparators(relative), QDir::toNativeSeparators(absolute));
            }
            c.fileId = uuid(j, "fileId");
            c.configuration = qstr(j, "configuration");
            c.placement = placementFrom(j.at("placement"));
            c.fixed = j.value("fixed", false);
            c.hidden = j.value("hidden", false);
            c.suppressed = j.value("suppressed", false);
            c.transparent = j.value("transparent", false);
            c.flexible = j.value("flexible", false);
            for (const json& i : j.value("inside", json::array())) {
                c.inside[uuid(i, "id")] = placementFrom(i.at("placement"));
            }
            m.components.push_back(std::move(c));
        }
        for (const json& j : model.value("patterns", json::array())) {
            ComponentPattern p;
            p.id = uuid(j, "id");
            if (p.id.isNull()) {
                p.id = QUuid::createUuid();
            }
            p.name = qstr(j, "name");
            const std::string kind = j.value("kind", std::string("linear"));
            p.kind = kind == "circular" ? ComponentPattern::Kind::Circular
                     : kind == "mirror" ? ComponentPattern::Kind::Mirror
                                        : ComponentPattern::Kind::Linear;
            for (const json& s : j.value("seeds", json::array())) {
                p.seeds.push_back(QUuid::fromString(QString::fromStdString(s.get<std::string>())));
            }
            p.direction = refFrom(j.at("direction"));
            p.count = j.value("count", 2);
            p.spacing = j.value("spacing", 20.0);
            p.reverse = j.value("reverse", false);
            p.suppressed = j.value("suppressed", false);
            for (const json& s : j.value("skip", json::array())) {
                p.skip.push_back({s.at("copy").get<int>(), uuid(s, "of")});
            }
            for (const json& l : j.value("looks", json::array())) {
                p.looks.push_back({l.at("copy").get<int>(), uuid(l, "of"), l.at("hidden").get<bool>()});
            }
            m.patterns.push_back(std::move(p));
        }
        for (const json& j : model.value("explodedViews", json::array())) {
            ExplodedView v;
            v.id = uuid(j, "id");
            if (v.id.isNull()) {
                v.id = QUuid::createUuid();
            }
            v.name = qstr(j, "name");
            v.lines = j.value("lines", true);
            for (const json& s : j.value("steps", json::array())) {
                ExplodeStep step;
                for (const json& c : s.value("components", json::array())) {
                    step.components.push_back(QUuid::fromString(QString::fromStdString(c.get<std::string>())));
                }
                for (const json& pair : s.value("inside", json::array())) {
                    step.inside.emplace_back(QUuid::fromString(QString::fromStdString(pair.at(0).get<std::string>())),
                                             QUuid::fromString(QString::fromStdString(pair.at(1).get<std::string>())));
                }
                step.direction = refFrom(s.at("direction"));
                step.distance = s.value("distance", 50.0);
                step.reverse = s.value("reverse", false);
                v.steps.push_back(std::move(step));
            }
            m.explodedViews.push_back(std::move(v));
        }
        if (model.contains("motionStudies")) {
            for (const auto& study : model.at("motionStudies")) {
                m.studies.push_back(studyFrom(study));
            }
        }
        m.exploded = uuid(model, "exploded");
        if (!m.explodedView(m.exploded)) {
            m.exploded = {};
        }
        for (const json& j : model.value("mates", json::array())) {
            Mate mate;
            mate.id = uuid(j, "id");
            if (mate.id.isNull()) {
                mate.id = QUuid::createUuid();
            }
            mate.name = qstr(j, "name");
            const std::string type = j.value("type", std::string());
            const std::optional<MateType> known = valueIn(kTypes, type);
            if (!known) {
                throw std::runtime_error("unknown mate type " + type);
            }
            mate.type = *known;
            const json& refs = j.at("refs");
            mate.refs = {refFrom(refs.at(0)), refFrom(refs.at(1))};
            mate.alignment = j.value("alignment", std::string("aligned")) == "antiAligned" ? Alignment::AntiAligned
                                                                                            : Alignment::Aligned;
            mate.flip = j.value("flip", false);
            mate.value = j.value("value", 0.0);
            mate.value2 = j.value("value2", 0.0);
            if (const auto limits = j.find("limits"); limits != j.end() && limits->is_array() && limits->size() == 2) {
                mate.limited = true;
                mate.minimum = limits->at(0).get<double>();
                mate.maximum = limits->at(1).get<double>();
            }
            if (j.contains("lock")) {
                mate.lock = placementFrom(j.at("lock"));
                for (const auto& pair : j.value("contacts", json::array())) {
                    mate.contacts.emplace_back(QString::fromStdString(pair.at(0).get<std::string>()),
                                               QString::fromStdString(pair.at(1).get<std::string>()));
                }
            }
            mate.suppressed = j.value("suppressed", false);
            m.mates.push_back(std::move(mate));
        }
        dropLostMotors(m); // files saved before motors went with their mates
        if (model.contains("addons")) {
            m.addonData = model.at("addons").dump();
        }
        for (const auto& [name, bytes] : *archive) {
            if (name.startsWith(QLatin1String("addons/"))) {
                m.addonFiles.emplace_back(name, bytes);
            }
        }
    } catch (const std::exception& e) {
        spdlog::warn("cannot read assembly {}: {}", path.toStdString(), e.what());
        out.error = QObject::tr("%1 could not be read: %2").arg(fileName, doc::readProblem(e));
        out.model = {};
        return out;
    }
    out.ok = true;
    spdlog::info("opened assembly {} ({} components, {} mates)", path.toStdString(), out.model.components.size(),
                 out.model.mates.size());
    return out;
}

} // namespace bl::assembly
