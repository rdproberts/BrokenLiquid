#pragma once

#include "kernel/Naming.h"
#include "kernel/PackageBody.h"

#include <QColor>
#include <QMap>
#include <QUuid>
#include <nlohmann/json_fwd.hpp>

#include <array>
#include <optional>
#include <vector>

namespace bl::doc {

struct Appearance {
    QColor color{QStringLiteral("#b8c2ce")};
    double metalness = 0, roughness = 0.45, transparency = 0, refraction = 1.5, emission = 0;
    bool operator==(const Appearance&) const = default;
};

struct Finish {
    QUuid body; // null for the whole part
    kernel::FaceRef face; // null for the whole body
    Appearance look;
    bool operator==(const Finish&) const = default;
};

using Triple = std::array<double, 3>;
struct Light {
    QString type = QStringLiteral("directional");
    QColor color{Qt::white};
    Triple position{-100, 200, 100}, direction{1, -2, -1}; // Y is up; from the upper left of the usual view
    double intensity = 1, angle = 45; // full cone in degrees
    bool operator==(const Light&) const = default;
};

struct Camera {
    QString name;
    Triple eye{100, 100, 100}, target{0, 0, 0}, up{0, 1, 0};
    double scale = 100, fov = 45;
    bool perspective = false;
    bool operator==(const Camera&) const = default;
};

struct Scene {
    QString environment = QStringLiteral("engineering");
    bool ground = false;
    std::vector<Finish> finishes;
    std::vector<Light> lights;
    std::vector<Camera> cameras;
    QString camera;
    bool operator==(const Scene&) const = default;

    const Appearance* appearance(const QUuid& body = {}, const kernel::FaceRef& face = {}) const;
    void paint(const QUuid& body, const kernel::FaceRef& face, const std::optional<Appearance>& look);
    const Camera* activeCamera() const;
};

// What an image shows that has not the shape of the window: all that the window does and more beside it, the whole
// model from the same side, or as much as goes in with the height kept.
enum class ImageFit { View, Model, Crop };

struct ImageSettings {
    int width = 1920, height = 1080, samples = 64;
    bool transparent = false;
    ImageFit fit = ImageFit::View;
};

QString validate(const Appearance& a);
QString validate(const Scene& scene);
QString validate(const ImageSettings& settings);
nlohmann::json appearanceJson(const Appearance& a);
Appearance appearanceFrom(const nlohmann::json& j);
nlohmann::json sceneJson(const Scene& scene);
Scene sceneFrom(const nlohmann::json& j);
using Appearances = QMap<QString, Appearance>;
Appearances appearanceLibrary(const QString& path = {});
// Of what the bodies of electronic parts are made, by kernel::PackageMaterial, and the colours of these.
std::array<Appearance, kernel::kPackageMaterials> packageAppearances();
std::array<kernel::Rgb, kernel::kPackageMaterials> packageColors();
QString saveAppearance(const QString& name, const Appearance& a, const QString& path = {});

} // namespace bl::doc
