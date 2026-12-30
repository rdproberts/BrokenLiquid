#include "board/GerberView.h"

#include "board/ScenePicture.h"

#include <QFileInfo>
#include <QSaveFile>
#include <QXmlStreamWriter>

#include <algorithm>
#include <cmath>
#include <map>

namespace bl::board {
namespace {
using planar::Area;
using planar::toMm;
using Exposure = fabrication::read::Shape;

[[noreturn]] void refuse(const QString& text) { throw std::runtime_error(text.toStdString()); }

int order(const QString& role) {
    if (role == "Unchanged") return 2000;
    if (role.contains("Plated") || role.startsWith("Drill")) return -2;
    if (role.startsWith("Profile")) return -1;
    int rank = 0;
    if (role.startsWith("Paste")) rank = 1;
    else if (role.startsWith("Soldermask")) rank = 2;
    else if (role.startsWith("Copper")) rank = 3;
    if (role.contains(",Bot")) return 1000 - rank;
    if (role.contains(",Top")) return rank;
    if (role.startsWith("Copper,L")) return 4 + role.section(',', 1, 1).mid(1).toInt();
    return 500;
}

QColor colour(const QString& role) {
    if (role == "Added") return QColor("#38da92");
    if (role == "Removed") return QColor("#fc6575");
    if (role == "Unchanged") return QColor("#8d97a5");
    if (order(role) < 0) return role == "Profile" ? QColor("#ffcc55") : QColor("#f8fbff");
    if (role.startsWith("Legend")) return QColor("#fff5d1");
    if (role.startsWith("Paste")) return QColor("#b1b8d9");
    if (role.startsWith("Soldermask")) return QColor("#28b869");
    if (role.contains(",Bot")) return QColor("#4e9dfa");
    if (role.contains(",Top")) return QColor("#f17b4f");
    return QColor::fromHsv(int(qHash(role, 0) % 360), 143, 225);
}

void sortLayers(GerberView& view) {
    std::stable_sort(view.look.layers.begin(), view.look.layers.end(), [&](const auto& a, const auto& b) {
        return order(view.files[a.layer].role) < order(view.files[b.layer].role);
    });
}

QString tag(const Exposure& shape, const char* key, size_t index = 0) {
    const auto it = shape.attributes.find(key);
    if (it == shape.attributes.end() || index >= it->second.size()) return {};
    return QString::fromStdString(it->second[index]);
}

Point middle(Bounds b) { return {(b.low.x + b.high.x) / 2, (b.low.y + b.high.y) / 2}; }

QString shapeName(const Exposure& s, bool drill) {
    if (s.kind == Exposure::Region) return QObject::tr("Region");
    if (s.kind == Exposure::Stroke) {
        if (drill) return QObject::tr("Slot");
        return s.edge.centre ? QObject::tr("Arc") : QObject::tr("Track");
    }
    if (drill) return QObject::tr("Hole");
    if (s.mask && s.mask->rings().size() == 1 && s.mask->rings()[0].size() == 4)
        return QObject::tr("Rectangular pad");
    return s.diameter ? QObject::tr("Round pad") : QObject::tr("Flash");
}

void add(GerberView& view, int layer, const Area& area, const Exposure* source) {
    if (area.empty()) return;
    const auto& file = view.files[layer];
    GerberItem item;
    item.layer = layer;
    item.bounds = area.bounds();
    item.centre = middle(item.bounds);
    item.shape = file.role;
    QUuid group;
    if (source) {
        item.shape = shapeName(*source, file.drill);
        if (source->kind == Exposure::Flash) item.centre = source->at;
        if (source->kind == Exposure::Stroke && source->edge.centre) item.centre = *source->edge.centre;
        item.net = tag(*source, ".N");
        item.part = tag(*source, ".P");
        if (item.part.isEmpty()) item.part = tag(*source, ".C");
        item.pin = tag(*source, ".P", 1);
        if (!item.net.isEmpty()) {
            auto& id = view.nets[item.net];
            if (id.isNull()) id = QUuid::createUuid();
            group = id;
        }
    }
    const auto id = QUuid::createUuid();
    item.number = view.scene.add({id, group, layer, Filled{area.rings()}});
    view.items.insert(id, item);
}

QString decimal(double x) { return QString::number(x, 'g', 12); }
} // namespace

QString GerberItem::description() const {
    const auto size = bounds.high - bounds.low;
    auto text = QObject::tr("%1   %2 × %3 mm").arg(shape, decimal(toMm(size.x)), decimal(toMm(size.y)));
    if (!net.isEmpty()) text += QObject::tr("   Net %1").arg(net);
    if (!part.isEmpty()) text += QObject::tr("   Part %1").arg(part);
    if (!pin.isEmpty()) text += QObject::tr("   Pin %1").arg(pin);
    return text;
}

void GerberView::build() {
    scene.clear();
    look.layers.clear();
    items.clear();
    nets.clear();
    for (int index = 0; index < int(files.size()); ++index) {
        const auto& file = files[index];
        look.layers.push_back({index, colour(file.role), file.role.startsWith("Soldermask") || file.role == "Unchanged" ? .38 : .86});
        const auto& shapes = file.plot.shapes;
        if (shapes.empty()) add(*this, index, file.image, nullptr);
        // A clear command only removes earlier exposures. Keep each visible
        // piece with its original attributes, even under a later flash.
        Area cleared;
        std::vector<Area> cuts;
        for (auto s = shapes.rbegin(); s != shapes.rend(); ++s) {
            auto area = s->polygons();
            if (s->clear) {
                cuts.push_back(std::move(area));
                continue;
            }
            if (!cuts.empty()) {
                cuts.push_back(std::move(cleared));
                cleared = Area::join(cuts);
                cuts.clear();
            }
            if (!cleared.empty()) area = area.subtract(cleared);
            add(*this, index, area, &*s);
        }
    }
    sortLayers(*this);
}

void GerberView::assign(int layer, const QString& role) {
    if (layer < 0 || layer >= int(files.size()) || role.trimmed().isEmpty())
        refuse(QObject::tr("Choose a layer and its function."));
    files[layer].role = role.trimmed();
    files[layer].identifiedBy = QObject::tr("By hand");
    for (auto& entry : look.layers) if (entry.layer == layer) entry.colour = colour(files[layer].role);
    sortLayers(*this);
}

void GerberView::light(const QString& net) {
    if (!net.isEmpty() && !nets.contains(net)) refuse(QObject::tr("Choose a net from the files."));
    scene.mark(Lit, net.isEmpty() ? QSet<QUuid>{} : QSet<QUuid>{nets.value(net)});
}

QList<QUuid> GerberView::hits(Point at, Length reach) const {
    QList<QUuid> result;
    for (auto n : scene.at(at, reach, look.frontToBack())) result << scene.shape(n).id;
    return result;
}

Point GerberView::snap(const QUuid& id, Point at, bool centre) const {
    const auto it = items.constFind(id);
    if (it == items.cend()) refuse(QObject::tr("Pick a visible shape."));
    if (centre) return it->centre;
    const auto& figure = std::get<Filled>(scene.shape(it->number).figure);
    double best = std::numeric_limits<double>::infinity();
    Point found{};
    for (const auto& ring : figure.rings) {
        auto a = ring.back();
        for (const auto b : ring) {
            const auto v = b - a, d = at - a;
            const double length2 = double(v.x) * v.x + double(v.y) * v.y;
            const double t = length2 ? std::clamp((double(v.x) * d.x + double(v.y) * d.y) / length2, 0., 1.) : 0.;
            const auto distance = std::hypot(d.x - t * v.x, d.y - t * v.y);
            if (distance < best) {
                best = distance;
                found = {a.x + std::llround(t * v.x), a.y + std::llround(t * v.y)};
            }
            a = b;
        }
    }
    return found;
}

QString GerberView::summary() const {
    QStringList lines;
    for (const auto& l : look.layers) {
        const auto& f = files[l.layer];
        lines << QObject::tr("%1   %2   %3 shapes   %4 mm²").arg(f.name, f.role)
                     .arg(f.plot.shapes.empty() ? int(!f.image.empty()) : int(f.plot.shapes.size()))
                     .arg(decimal(f.image.area() / 1e12));
    }
    return (lines + warnings).join('\n');
}

std::shared_ptr<GerberView> compareGerber(const GerberView& before, const GerberView& after) {
    auto result = std::make_shared<GerberView>();
    result->sources = before.sources + after.sources;
    result->warnings = before.warnings + after.warnings;
    std::map<QString, std::pair<Area, Area>> layers;
    const auto collect = [&](const GerberView& view, bool old) {
        for (const auto& file : view.files) {
            QString key = file.role.section(',', 0, 0);
            if (file.role.contains(",Top")) key += ",Top";
            else if (file.role.contains(",Bot")) key += ",Bot";
            else if (key == "Copper") key += "," + file.role.section(',', 1, 1);
            else if (key == "Other") key = file.name;
            if (before.files.size() == 1 && after.files.size() == 1) key = QObject::tr("Comparison");
            auto& pair = layers[key];
            auto& image = old ? pair.first : pair.second;
            image = image.joined(file.image);
        }
    };
    collect(before, true);
    collect(after, false);
    for (const auto& [key, pair] : layers) {
        const auto keep = [&](const char* role, Area area) {
            if (!area.empty()) result->files.push_back({key, role, {}, {}, std::move(area)});
        };
        keep("Added", pair.second.subtract(pair.first));
        keep("Removed", pair.first.subtract(pair.second));
        keep("Unchanged", pair.first.intersect(pair.second));
    }
    result->build();
    return result;
}

bool GerberView::differs() const {
    return std::ranges::any_of(files, [](const Artwork& f) { return f.role == "Added" || f.role == "Removed"; });
}

void GerberView::picture(const QString& path, double pixelsPerMm) const {
    const auto box = scene.bounds();
    if (box.empty()) refuse(QObject::tr("There are no visible shapes to export."));
    const auto extent = box.high - box.low;
    const double w = toMm(extent.x), h = toMm(extent.y);
    const auto suffix = QFileInfo(path).suffix().toLower();
    if (suffix != "png" && suffix != "svg") refuse(QObject::tr("Choose a PNG or SVG file."));
    const QFileInfo outputInfo(path);
    if (outputInfo.exists()) {
        for (const auto& source : sources)
            if (outputInfo == QFileInfo(source)) refuse(QObject::tr("Save the picture under a new name."));
    }
    QSaveFile output(path);
    if (!output.open(QIODevice::WriteOnly)) refuse(output.errorString());
    if (suffix == "png") {
        const auto scale = std::round(pixelsPerMm * 1000) / 1000;
        if (!std::isfinite(scale) || scale <= 0 || scale > 10000 || w * scale > 32000 || h * scale > 32000 ||
            w * h * scale * scale > 40'000'000)
            refuse(QObject::tr("Choose fewer pixels per millimetre or save as SVG."));
        const auto c = middle(box);
        auto image = pictureOf(scene, look, {{toMm(c.x), toMm(c.y)}, scale, look.fromBelow},
                               {int(std::ceil(w * scale)), int(std::ceil(h * scale))});
        image.setDotsPerMeterX(int(std::round(scale * 1000)));
        image.setDotsPerMeterY(image.dotsPerMeterX());
        if (!image.save(&output, "PNG")) refuse(QObject::tr("Cannot write the PNG picture."));
    } else {
        QXmlStreamWriter svg(&output);
        svg.writeStartDocument();
        svg.writeStartElement("svg");
        svg.writeDefaultNamespace("http://www.w3.org/2000/svg");
        svg.writeAttribute("width", decimal(w) + "mm");
        svg.writeAttribute("height", decimal(h) + "mm");
        svg.writeAttribute("viewBox", QString("0 0 %1 %2").arg(decimal(w), decimal(h)));
        svg.writeEmptyElement("rect");
        svg.writeAttribute("width", "100%");
        svg.writeAttribute("height", "100%");
        svg.writeAttribute("fill", look.background.name());
        const auto paints = scene.backToFront(look);
        std::map<int, std::vector<int>> sorted;
        for (auto n : scene.meeting(box)) sorted[scene.shape(n).layer].push_back(n);
        for (const auto& layer : paints) {
            for (bool marked : {false, true}) {
                svg.writeStartElement("g");
                svg.writeAttribute("opacity", decimal(marked ? 1 : layer.opacity));
                for (auto n : sorted[layer.layer]) {
                    const auto marks = scene.marksOf(n);
                    if (bool(marks) != marked) continue;
                    QString d;
                    for (const auto& ring : std::get<Filled>(scene.shape(n).figure).rings) {
                        d += 'M';
                        for (auto p : ring) {
                            const auto x = look.fromBelow ? box.high.x - p.x : p.x - box.low.x;
                            d += decimal(toMm(x)) + ' ' + decimal(toMm(box.high.y - p.y)) + ' ';
                        }
                        d += 'Z';
                    }
                    svg.writeEmptyElement("path");
                    svg.writeAttribute("fill-rule", "evenodd");
                    svg.writeAttribute("fill", look.marked(layer.colour, marks).name());
                    svg.writeAttribute("d", d);
                }
                svg.writeEndElement();
            }
        }
        svg.writeEndDocument();
        if (svg.hasError()) refuse(QObject::tr("Cannot write the SVG picture."));
    }
    if (!output.commit()) refuse(output.errorString());
}
} // namespace bl::board
