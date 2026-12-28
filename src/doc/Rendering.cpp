#include "doc/Rendering.h"

#include "core/Paths.h"
#include "doc/JsonRefs.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QSaveFile>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace bl::doc {
namespace {

using nlohmann::json;

bool sameTarget(const Finish& f, const QUuid& id, const kernel::FaceRef& face) {
    return f.body == id && (f.face == face || (!face.name.empty() && f.face.name == face.name));
}

bool between(double v, double low, double high) { return v >= low && v <= high; }

bool finite(const Triple& t) {
    return std::all_of(t.begin(), t.end(), [](double v) { return std::isfinite(v); });
}

gp_XYZ xyzOf(const Triple& t) { return {t[0], t[1], t[2]}; }

QString fileName(const QString& path) {
    return path.isEmpty() ? QString::fromStdWString((paths::configDir() / "appearances.json").wstring()) : path;
}

void check(const QString& why) {
    if (!why.isEmpty()) {
        throw std::invalid_argument(why.toStdString());
    }
}

json readLibrary(const QString& file) {
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly)) {
        return json::object();
    }
    return json::parse(f.readAll().toStdString());
}

} // namespace

const Appearance* Scene::appearance(const QUuid& body, const kernel::FaceRef& face) const {
    for (const auto& f : finishes) {
        if (sameTarget(f, body, face)) {
            return &f.look;
        }
    }
    return nullptr;
}

void Scene::paint(const QUuid& body, const kernel::FaceRef& face, const std::optional<Appearance>& look) {
    std::erase_if(finishes, [&](const Finish& f) { return sameTarget(f, body, face); });
    if (look) {
        finishes.push_back({body, face, *look});
    }
}

const Camera* Scene::activeCamera() const {
    for (const auto& c : cameras) {
        if (c.name == camera) {
            return &c;
        }
    }
    return nullptr;
}

QString validate(const Appearance& a) {
    if (!a.color.isValid() || !between(a.metalness, 0, 1) || !between(a.roughness, 0, 1) ||
        !between(a.transparency, 0, 1)) {
        return QObject::tr("Choose a colour and set metalness, roughness and transparency between 0 and 1.");
    }
    if (!between(a.refraction, 1, 3) || !between(a.emission, 0, 10000)) {
        return QObject::tr("Use a refractive index from 1 to 3 and emission from 0 to 10000.");
    }
    return {};
}

QString validate(const Scene& s) {
    if (s.environment != "engineering" && s.environment != "studio" && s.environment != "outdoor" &&
        s.environment != "dark") {
        return QObject::tr("Choose engineering, studio, outdoor or dark lighting.");
    }
    for (const auto& f : s.finishes) {
        if (auto why = validate(f.look); !why.isEmpty()) {
            return why;
        }
    }
    for (const auto& l : s.lights) {
        if (l.type != "directional" && l.type != "point" && l.type != "spot") {
            return QObject::tr("Choose a directional, point or spot light.");
        }
        if (!l.color.isValid() || !finite(l.position) || !finite(l.direction) ||
            !between(l.intensity, 0.001, 1000000) || !between(l.angle, 1, 179) ||
            (l.type != "point" && xyzOf(l.direction).Modulus() < 1e-8)) {
            return QObject::tr("Check the light's colour, position, direction, intensity and cone angle.");
        }
    }
    QSet<QString> names;
    for (const auto& c : s.cameras) {
        if (c.name.trimmed().isEmpty() || names.contains(c.name)) {
            return QObject::tr("Give each camera a different name.");
        }
        names.insert(c.name);
        const auto dir = xyzOf(c.target) - xyzOf(c.eye);
        if (!finite(c.eye) || !finite(c.target) || !finite(c.up) ||
            dir.Crossed(xyzOf(c.up)).Modulus() < 1e-8 || !between(c.scale, 1e-6, 1e12) ||
            !between(c.fov, 1, 179)) {
            return QObject::tr("Choose distinct eye and target points, an independent up vector and a positive scale.");
        }
    }
    if (!s.camera.isEmpty() && !s.activeCamera()) {
        return QObject::tr("Choose a saved camera or clear the camera name.");
    }
    return {};
}

QString validate(const ImageSettings& s) {
    if (s.width < 1 || s.width > 16384 || s.height < 1 || s.height > 16384 ||
        s.width * s.height > 64000000) {
        return QObject::tr("Use 1 to 16384 pixels per side and at most 64 million pixels.");
    }
    if (s.samples < 1 || s.samples > 4096) {
        return QObject::tr("Choose between 1 and 4096 samples.");
    }
    return {};
}

json appearanceJson(const Appearance& a) {
    return {{"color", a.color.name().toStdString()}, {"metalness", a.metalness}, {"roughness", a.roughness},
            {"refraction", a.refraction}, {"transparency", a.transparency}, {"emission", a.emission}};
}

Appearance appearanceFrom(const json& j) {
    Appearance a;
    a.color = QColor(QString::fromStdString(j.value("color", "#b8c2ce")));
    a.metalness = j.value("metalness", a.metalness);
    a.roughness = j.value("roughness", a.roughness);
    a.transparency = j.value("transparency", a.transparency);
    a.refraction = j.value("refraction", a.refraction);
    a.emission = j.value("emission", a.emission);
    check(validate(a));
    return a;
}

json sceneJson(const Scene& s) {
    json j{{"environment", s.environment.toStdString()}, {"ground", s.ground}, {"camera", s.camera.toStdString()},
           {"lights", json::array()}, {"cameras", json::array()}};
    for (const auto& f : s.finishes) {
        auto item = appearanceJson(f.look);
        if (!f.body.isNull()) {
            item["body"] = f.body.toString(QUuid::WithoutBraces).toStdString();
        }
        if (!f.face.isNull()) {
            item["face"] = faceRefJson(f.face);
        }
        j["finishes"].push_back(item);
    }
    for (const auto& l : s.lights) {
        j["lights"].push_back({{"type", l.type.toStdString()}, {"color", l.color.name().toStdString()},
                               {"position", l.position}, {"direction", l.direction},
                               {"intensity", l.intensity}, {"angle", l.angle}});
    }
    for (const auto& c : s.cameras) {
        j["cameras"].push_back({{"name", c.name.toStdString()}, {"eye", c.eye}, {"target", c.target},
                                {"up", c.up}, {"scale", c.scale}, {"fov", c.fov}, {"perspective", c.perspective}});
    }
    return j;
}

Scene sceneFrom(const json& j) {
    Scene s;
    s.environment = QString::fromStdString(j.value("environment", "engineering"));
    s.ground = j.value("ground", false);
    s.camera = QString::fromStdString(j.value("camera", ""));
    for (const auto& item : j.value("finishes", json::array())) {
        auto& f = s.finishes.emplace_back();
        f.body = QUuid::fromString(QString::fromStdString(item.value("body", "")));
        if (item.contains("face")) {
            f.face = faceRefFrom(item.at("face"));
        }
        f.look = appearanceFrom(item);
    }
    for (const auto& item : j.value("lights", json::array())) {
        auto& l = s.lights.emplace_back();
        l.type = QString::fromStdString(item.value("type", "directional"));
        l.color = QColor(QString::fromStdString(item.value("color", "#ffffff")));
        l.position = item.value("position", l.position);
        l.direction = item.value("direction", l.direction);
        l.intensity = item.value("intensity", l.intensity);
        l.angle = item.value("angle", l.angle);
    }
    for (const auto& item : j.value("cameras", json::array())) {
        auto& c = s.cameras.emplace_back();
        c.name = QString::fromStdString(item.at("name").get<std::string>());
        c.eye = item.value("eye", c.eye);
        c.target = item.value("target", c.target);
        c.up = item.value("up", c.up);
        c.scale = item.value("scale", c.scale);
        c.fov = item.value("fov", c.fov);
        c.perspective = item.value("perspective", false);
    }
    check(validate(s));
    return s;
}

Appearances appearanceLibrary(const QString& path) {
    Appearances out;
    for (const auto& file : {QStringLiteral(":/appearances.json"), fileName(path)}) {
        try {
            const auto entries = readLibrary(file);
            for (const auto& [name, item] : entries.items()) {
                out[QString::fromStdString(name)] = appearanceFrom(item);
            }
        } catch (const std::exception&) {
            // A damaged user file must not prevent the built-in presets loading.
        }
    }
    return out;
}

std::array<Appearance, kernel::kPackageMaterials> packageAppearances() {
    const Appearances all = appearanceLibrary();
    std::array<Appearance, kernel::kPackageMaterials> out;
    std::size_t i = 0;
    for (const char* name : {"Rubber", "Maple", "Polished steel", "Aluminium"}) { // mould, ceramic, metal, marks
        out[i++] = all.value(QLatin1String(name));
    }
    return out;
}

std::array<kernel::Rgb, kernel::kPackageMaterials> packageColors() {
    std::array<kernel::Rgb, kernel::kPackageMaterials> out;
    std::ranges::transform(packageAppearances(), out.begin(), [](const Appearance& a) { return kernel::Rgb{a.color.redF(), a.color.greenF(), a.color.blueF()}; });
    return out;
}

QString saveAppearance(const QString& name, const Appearance& a, const QString& path) {
    if (name.trimmed().isEmpty()) {
        return QObject::tr("Give the appearance a name.");
    }
    if (const auto why = validate(a); !why.isEmpty()) {
        return why;
    }
    const QString file = fileName(path);
    QDir().mkpath(QFileInfo(file).absolutePath());
    QSaveFile out(file);
    try {
        auto items = readLibrary(file);
        items[name.toStdString()] = appearanceJson(a);
        const auto bytes = QByteArray::fromStdString(items.dump(2));
        if (!out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size() || !out.commit()) {
            return out.errorString();
        }
    } catch (const std::exception&) {
        return QObject::tr("The appearance file cannot be read. Check %1.").arg(file);
    }
    return {};
}

} // namespace bl::doc
