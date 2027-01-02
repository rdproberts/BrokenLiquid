#include "doc/ElectricalData.h"

#include <QFileInfo>
#include <nlohmann/json.hpp>

namespace bl::doc {

using nlohmann::json;

json electricalJson(const ElectricalData& data) {
    json j = json::object();
    const auto put = [&](const char* key, const QString& value) {
        if (!value.isEmpty())
            j[key] = value.toStdString();
    };
    const auto list = [&](const char* key, const QStringList& values) {
        for (const auto& value : values)
            j[key].push_back(value.toStdString());
    };
    put("maker", data.maker);
    put("number", data.number);
    put("description", data.description);
    put("kind", data.spec.kind);
    put("series", data.spec.series);
    put("mating_number", data.spec.matingNumber);
    if (!data.point.isNull())
        put("point", data.point.toString(QUuid::WithoutBraces));
    list("wire_sizes", data.spec.wireSizes);
    list("terminals", data.spec.terminals);
    list("accessories", data.spec.accessories);
    if (data.spec.wiresPerPin > 0)
        j["wires_per_pin"] = data.spec.wiresPerPin;
    return j;
}

ElectricalData electricalFrom(const json& j) {
    ElectricalData data;
    const auto get = [&](const char* key) {
        return QString::fromStdString(j.value(key, std::string())).trimmed();
    };
    const auto list = [&](const char* key) {
        QStringList values;
        for (const auto& v : j.value(key, std::vector<std::string>{})) {
            const auto value = QString::fromStdString(v).trimmed();
            if (!value.isEmpty() && !values.contains(value))
                values << value;
        }
        return values;
    };
    data.maker = get("maker");
    data.number = get("number");
    data.description = get("description");
    auto& s = data.spec;
    s.kind = get("kind").toLower();
    if (!s.kind.isEmpty() && s.kind != "plug" && s.kind != "socket" && s.kind != "terminal" &&
        s.kind != "cable")
        throw std::runtime_error("Choose plug, socket, terminal or cable.");
    s.series = get("series");
    s.matingNumber = get("mating_number");
    s.wireSizes = list("wire_sizes");
    s.terminals = list("terminals");
    s.accessories = list("accessories");
    s.wiresPerPin = j.value("wires_per_pin", 0);
    if (s.wiresPerPin < 0 || s.wiresPerPin > 99)
        throw std::runtime_error("Give how many wires one terminal takes, from 1 to 99.");
    if (!get("point").isEmpty()) {
        data.point = QUuid::fromString(get("point"));
        if (data.point.isNull())
            throw std::runtime_error("Choose a connection point on this part.");
    }
    return data;
}

bool keptBeside(const ElectricalData& data, const QString& source) {
    return !data.beside.isEmpty() && !source.isEmpty() &&
           (data.beside == source || QFileInfo(data.beside) == QFileInfo(source));
}
} // namespace bl::doc
