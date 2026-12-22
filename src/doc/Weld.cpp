#include "doc/Weld.h"

#include "doc/Rebuild.h"
#include "kernel/Features.h"
#include "kernel/ShapeInfo.h"

#include <QObject>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace bl::doc {
namespace {
using kernel::Stock;
using kernel::StockSection;

StockSection custom(const sketch::Sketch& sketch, const QString& file) {
    auto contours = sketch::findRegions(sketch);
    auto profile = kernel::buildProfile(sketch, gp_Ax3(), contours, kernel::defaultRegions(contours));
    if (profile.faces.size() != 1) {
        throw std::runtime_error("Draw one closed section with closed loops for any openings.");
    }
    const auto box = kernel::computeStats(profile.faces.front()).bbox;
    StockSection s;
    s.name = QFileInfo(file).completeBaseName().toStdString();
    s.shape = "sketch";
    s.sketch = sketch.toJson().dump();
    s.width = box[3] - box[0];
    s.height = box[4] - box[1];
    return s;
}

BuiltBody& member(BuildState& state, const QUuid& id) {
    for (auto& b : state.bodies) {
        if (b.id == id && b.stock) {
            return b;
        }
    }
    throw std::runtime_error("Select a structural member.");
}

// Does the section look the same when its line runs the other way?
bool sameBothWays(const WeldParams& p) {
    const auto& shape = p.section.shape;
    const double angle = std::abs(std::remainder(p.angle, 90.0)), half = std::abs(std::remainder(p.angle, 180.0));
    if (shape == "round" || shape == "pipe") {
        return p.x == 0 && p.y == 0;
    }
    return shape != "angle" && shape != "channel" && shape != "sketch" && angle < 1e-9 && p.x == 0 &&
           (half < 1e-9 || p.y == 0);
}

void turn(Stock& stock, const gp_Dir& normal, double angle) {
    const auto start = stock.frame.Location();
    gp_Vec direction = gp_Vec(stock.frame.Direction()).Reversed();
    if (stock.sweep) {
        direction = gp_Vec(stock.frame.Direction()).Rotated(stock.bend, stock.sweep).Reversed();
        stock.bend.Reverse();
    }
    stock.frame = gp_Ax3(stock.end, gp_Dir(direction), gp_Dir(gp_Vec(normal).Crossed(direction)));
    stock.frame.Rotate(stock.frame.Axis(), angle * std::numbers::pi / 180);
    stock.end = start;
    stock.ends[0] = gp_Pln(stock.frame.Location(), stock.frame.Direction().Reversed());
    stock.ends[1] = gp_Pln(stock.end, stock.frame.Direction());
    stock.turned = true;
}

void addPath(std::vector<Stock>& members, const WeldParams& p, const SketchFeature& sk, const QUuid& feature) {
    const size_t first = members.size();
    const auto& plane = sk.plane;
    const auto normal = plane.Direction();
    const auto at = [&](sketch::Id id) {
        const auto* pt = sk.sketch.point(id);
        return plane.Location().Translated(pt->x * gp_Vec(plane.XDirection()) + pt->y * gp_Vec(plane.YDirection()));
    };
    for (const auto& curve : sk.sketch.curves()) {
        if (curve.construction) {
            continue;
        }
        if (curve.type != sketch::CurveType::Line && curve.type != sketch::CurveType::Arc) {
            throw std::runtime_error("Use lines and arcs for the member paths. Make other curves construction geometry.");
        }
        auto& stock = members.emplace_back();
        stock.key = namingKey(feature) + "/" + namingKey(sk.id) + "/" + std::to_string(curve.id);
        stock.section = p.section;
        stock.x = p.x;
        stock.y = p.y;
        const auto start = at(curve.p1);
        stock.end = at(curve.p2);
        gp_Vec direction(start, stock.end);
        if (direction.Magnitude() < 1e-6) {
            throw std::runtime_error("The member path is too short.");
        }
        if (curve.type == sketch::CurveType::Arc) {
            const auto centre = at(curve.center);
            stock.bend = gp_Ax1(centre, normal);
            const gp_Vec radius(centre, start);
            direction = gp_Vec(normal).Crossed(radius);
            stock.sweep = radius.AngleWithRef(gp_Vec(centre, stock.end), gp_Vec(normal));
            if (stock.sweep <= 0) {
                stock.sweep += 2 * std::numbers::pi;
            }
            stock.length = stock.sweep * radius.Magnitude();
        }
        stock.frame = gp_Ax3(start, gp_Dir(direction), gp_Dir(gp_Vec(normal).Crossed(direction)));
        stock.frame.Rotate(stock.frame.Axis(), p.angle * std::numbers::pi / 180);
        stock.ends[0] = gp_Pln(start, stock.frame.Direction().Reversed());
        stock.ends[1] = gp_Pln(stock.end, stock.frame.Direction());
    }
    if (sameBothWays(p)) {
        return;
    }
    // Which side of the line the section lies on follows from the way the line runs. Members that meet have to
    // run on from one another, whichever way each was drawn.
    std::vector<size_t> next;
    std::vector<bool> placed(members.size() - first);
    for (size_t i = first; i < members.size(); ++i) {
        if (placed[i - first]) {
            continue;
        }
        placed[i - first] = true;
        next = {i};
        while (!next.empty()) {
            const size_t at = next.back();
            next.pop_back();
            for (size_t j = first; j < members.size(); ++j) {
                if (placed[j - first]) {
                    continue;
                }
                const auto &a = members[at], &b = members[j];
                const auto meets = [](const gp_Pnt& u, const gp_Pnt& v) { return u.Distance(v) < 1e-6; };
                const bool on = meets(a.end, b.frame.Location()) || meets(a.frame.Location(), b.end);
                if (!on && !meets(a.end, b.end) && !meets(a.frame.Location(), b.frame.Location())) {
                    continue;
                }
                if (!on) {
                    turn(members[j], normal, p.angle);
                }
                placed[j - first] = true;
                next.push_back(j);
            }
        }
    }
}
} // namespace

std::vector<StockSection> sections() {
    QFile file(QStringLiteral(":/stock-sections.json"));
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const auto catalogue = nlohmann::json::parse(file.readAll().toStdString());
    std::vector<StockSection> result;
    for (const auto& item : catalogue) {
        const auto unit = item.at("unit") == "in" ? 25.4 : 1.;
        auto& s = result.emplace_back();
        s.name = item.at("name").get<std::string>();
        s.shape = item.at("shape").get<std::string>();
        s.width = item.at("width").get<double>() * unit;
        s.height = item.at("height").get<double>() * unit;
        s.wall = item.value("wall", 0.) * unit;
        s.flange = item.value("flange", 0.) * unit;
    }
    return result;
}

StockSection readSection(const QString& path) {
    QFile file(path);
    sketch::Sketch sketch;
    if (!file.open(QIODevice::ReadOnly) ||
        !sketch::Sketch::fromJson(nlohmann::json::parse(file.readAll().toStdString(), nullptr, false), sketch)) {
        throw std::runtime_error("Choose a saved section sketch.");
    }
    return custom(sketch, path);
}

void saveSection(const SketchFeature& sk, const QString& path) {
    QSaveFile file(path);
    const auto bytes = QByteArray::fromStdString(custom(sk.sketch, path).sketch);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        throw std::runtime_error("Cannot save this profile. Choose a writable folder.");
    }
}

void buildWeld(const PartModel& model, Feature& f, const std::vector<const SketchFeature*>& paths,
               BuildState& state) {
    const auto& p = f.weld;
    (void)model;
    if (!(p.gap >= 0)) {
        throw std::runtime_error("Enter a gap of zero or more.");
    }
    if (p.kind == WeldKind::Member) {
        std::vector<Stock> members;
        for (const auto* sk : paths) {
            addPath(members, p, *sk, f.id);
        }
        if (members.empty()) {
            throw std::runtime_error("Choose a sketch with lines or arcs for the member paths.");
        }
        const auto catalogue = sections();
        for (auto& m : members) {
            auto& s = m.section;
            if (s.shape == "round" || s.shape == "pipe") {
                s.height = s.width;
            }
            for (const auto& item : catalogue) {
                if (item.name == s.name && item != s) {
                    s.name += QStringLiteral(" [%1 × %2, %3, %4 mm]")
                                  .arg(s.width).arg(s.height).arg(s.wall).arg(s.flange).toStdString();
                    break;
                }
            }
        }
        kernel::joinStock(members, p.joint, p.gap);
        for (auto& stock : members) {
            const auto id = QUuid::createUuidV5(f.id, QByteArray::fromStdString(stock.key));
            BuiltBody b{id, f.id, kernel::makeStock(stock)};
            b.pieceName = QStringLiteral("%1-%2").arg(f.name).arg(&stock - members.data() + 1);
            b.stock = std::make_shared<Stock>(std::move(stock));
            state.bodies.push_back(std::move(b));
        }
        return;
    }

    auto& body = member(state, p.member);
    const int end = p.start != body.stock->turned ? 0 : 1;
    if (p.kind == WeldKind::Trim) {
        // Trimming makes the stock again from its section. Refuse where that would discard other work on it.
        if (body.stock->key.empty()) {
            throw std::runtime_error("This member is a copy. Trim the one it was copied from.");
        }
        if (!body.stock->made.IsSame(body.shape.shape)) {
            throw std::runtime_error("Trim the member before machining it.");
        }
        auto stock = *body.stock;
        if (stock.sweep || p.member == p.other) {
            throw std::runtime_error("Trim a straight member to another member or a flat face.");
        }
        gp_Pln plane;
        if (p.face) {
            std::vector<const kernel::NamedShape*> shapes;
            for (const auto& b : state.bodies) {
                shapes.push_back(&b.shape);
            }
            const auto ref = kernel::resolve(shapes, *p.face);
            const auto flat = ref.face.IsNull() ? std::nullopt : kernel::planeOfFace(ref.face);
            if (!flat) {
                throw std::runtime_error("Pick a flat face for the end of the member.");
            }
            plane = *flat;
            if (ref.status != kernel::RefStatus::Exact) {
                f.state = FeatureState::Warning;
                f.message = QObject::tr("Check the repaired trim face.");
            }
        } else {
            plane = kernel::trimPlane(stock, end, *member(state, p.other).stock);
        }
        gp_Dir n = plane.Axis().Direction();
        if ((n.Dot(stock.frame.Direction()) < 0) != (end == 0)) {
            n.Reverse();
        }
        stock.ends[end] = gp_Pln(plane.Location().Translated(-p.gap * gp_Vec(n)), n);
        stock.more[end].clear();
        body.shape = kernel::makeStock(stock);
        body.stock = std::make_shared<Stock>(std::move(stock));
    } else {
        const auto key = namingKey(f.id);
        auto tool = p.kind == WeldKind::Cap
                        ? kernel::endCap(*body.stock, end, p.thickness, p.inset, p.chamfer, key)
                        : kernel::gusset(*body.stock, *member(state, p.other).stock, p.size, p.thickness,
                                          p.position, p.chamfer, key);
        state.bodies.push_back({QUuid::createUuidV5(f.id, QStringLiteral("plate")), f.id, std::move(tool), f.name});
    }
}

std::vector<CutRow> cutList(const PartModel& model) {
    std::vector<CutRow> rows;
    std::vector<const StockSection*> kinds; // of the rows
    for (const auto& b : model.bodies) {
        if (!b.stock) {
            continue;
        }
        const auto& stock = *b.stock;
        const auto name = QString::fromStdString(stock.section.name);
        const auto [a, z] = std::minmax(stock.angles[0], stock.angles[1]);
        auto row = std::find_if(rows.begin(), rows.end(), [&](const auto& r) {
            const auto& kind = *kinds[&r - rows.data()];
            return kind == stock.section && std::abs(r.length - stock.length) < 1e-5 &&
                   std::abs(r.angle1 - a) < 1e-5 && std::abs(r.angle2 - z) < 1e-5;
        });
        if (row != rows.end()) {
            ++row->count;
        } else {
            rows.push_back({name, stock.length, a, z, 1});
            kinds.push_back(&stock.section);
        }
    }
    // Different sections that go by one name have their sizes added.
    std::vector<size_t> alike;
    for (size_t i = 0; i < rows.size(); ++i) {
        for (size_t j = 0; j < rows.size(); ++j) {
            if (kinds[i]->name == kinds[j]->name && !(*kinds[i] == *kinds[j])) {
                alike.push_back(i);
                break;
            }
        }
    }
    for (const size_t i : alike) {
        rows[i].profile += QStringLiteral(" [%1 × %2 mm]").arg(kinds[i]->width, 0, 'g', 6).arg(kinds[i]->height, 0, 'g', 6);
    }
    return rows;
}

} // namespace bl::doc
