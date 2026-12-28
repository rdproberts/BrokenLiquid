#pragma once

// Reading and writing the small JSON files of circuits, symbols and footprints. What cannot be read throws
// std::runtime_error with the reason in plain words.

#include "planar/Point.h"

#include <QString>
#include <QUuid>
#include <nlohmann/json.hpp>

#include <cmath>
#include <stdexcept>
#include <string>

namespace bl::electrical::files {

using nlohmann::json;

[[noreturn]] inline void refuse(const std::string& why) { throw std::runtime_error(why); }

inline std::string text(const QString& s) { return s.toStdString(); }
inline std::string text(const QUuid& id) { return id.toString(QUuid::WithoutBraces).toStdString(); }

inline const json& need(const json& j, const char* key) {
    if (!j.is_object() || !j.contains(key)) {
        refuse(std::string("\"") + key + "\" is missing");
    }
    return j.at(key);
}

template <class T> T value(const json& j, const char* key, T otherwise) {
    if (!j.contains(key)) {
        return otherwise;
    }
    try {
        return j.at(key).get<T>();
    } catch (const json::exception&) {
        refuse(std::string("\"") + key + "\" is not what it should be");
    }
}

inline QString string(const json& j, const char* key) {
    return QString::fromStdString(value<std::string>(j, key, {}));
}

inline QUuid idFrom(const json& j) {
    const auto id = j.is_string() ? QUuid::fromString(QString::fromStdString(j.get<std::string>())) : QUuid();
    if (id.isNull()) {
        refuse("an id cannot be read");
    }
    return id;
}
inline QUuid id(const json& j, const char* key) { return idFrom(need(j, key)); }

// Lengths are millimetres in files. A nanometre is the sixth decimal, which a double keeps.
inline json mm(std::int64_t length) {
    if (length % planar::kPerMm == 0) {
        return length / planar::kPerMm;
    }
    return planar::toMm(length);
}
inline std::int64_t length(const json& j, std::int64_t limit) {
    const double mm = j.is_number() ? j.get<double>() : NAN;
    if (!(std::abs(mm) <= planar::toMm(limit))) {
        refuse("a length is not a number, or too large");
    }
    return planar::fromMm(mm);
}
inline json mm(planar::Point p) { return json::array({mm(p.x), mm(p.y)}); }
inline planar::Point point(const json& j, std::int64_t limit) {
    if (!j.is_array() || j.size() != 2) {
        refuse("a place is not two numbers");
    }
    return {length(j[0], limit), length(j[1], limit)};
}

// Calls read(item) for each item of the list, if there is one.
template <class F> void each(const json& j, const char* key, F&& read) {
    if (!j.contains(key)) {
        return;
    }
    if (!j.at(key).is_array()) {
        refuse(std::string("\"") + key + "\" is not a list");
    }
    for (const json& item : j.at(key)) {
        read(item);
    }
}

} // namespace bl::electrical::files
