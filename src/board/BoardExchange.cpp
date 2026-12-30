#include "board/BoardExchange.h"

#include "board/IdfFields.h"
#include "board/read/Idf.h"
#include "drawing/Output.h"
#include "sketch/Operations.h"

#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>

#include <QDir>
#include <QFileInfo>
#include <QSaveFile>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bl::board {
namespace {
using doc::BoardShape;
using Area = BoardShape::Area;
using Loop = BoardShape::Loop;
using planar::fromMm;
using planar::toMm;
using planar::Point;
using sketch::P2;
using std::string;
constexpr double pi = std::numbers::pi;

[[noreturn]] void refuse(const QString& reason) { throw std::runtime_error(reason.toStdString()); }

P2 mm(Point p) { return {toMm(p.x), toMm(p.y)}; }
Point nm(P2 p) { return {fromMm(p.x), fromMm(p.y)}; }

// The turn between the two chords through the middle is half the sweep.
double sweep(const BoardShape::Edge& e) {
    if (!e.via) return 0;
    const auto a = mm(*e.via - e.start), b = mm(e.end - *e.via);
    return 2 * std::atan2(a.x * b.y - a.y * b.x, a.x * b.x + a.y * b.y);
}

idf::Loop toLoop(const Loop& loop, int label = 0) {
    if (loop.empty()) refuse(QObject::tr("Give each outline a closed boundary."));
    idf::Loop result{label, {{loop.front().start, 0}}};
    for (const auto& e : loop) result.vertices.push_back({e.end, sweep(e) * 180 / pi});
    if ((idf::fields::turned(result) < 0) != (label != 0)) {
        result.vertices.resize(1);
        for (auto it = loop.rbegin(); it != loop.rend(); ++it)
            result.vertices.push_back({it->start, -sweep(*it) * 180 / pi});
    }
    return result;
}

Loop fromLoop(const idf::Loop& loop, bool flip, int& index) {
    const auto& v = loop.vertices;
    Loop out;
    const auto at = [flip](Point p) { return Point{p.x, flip ? -p.y : p.y}; };
    const auto name = [&] { return std::to_string(++index); };
    if (v.size() == 2) {
        const auto c = v[0].point, d = v[1].point - c;
        const Point r{-d.y, d.x};
        out.push_back({name(), at(c + d), at(c - d), at(c + r)});
        out.push_back({name(), at(c - d), at(c + d), at(c - r)});
    } else {
        for (size_t i = 1; i < v.size(); ++i) {
            const auto a = v[i - 1].point, b = v[i].point;
            auto& e = out.emplace_back(BoardShape::Edge{name(), at(a), at(b)});
            if (v[i].sweep != 0) {
                const auto chord = mm(b - a);
                const auto depth = std::tan(v[i].sweep * pi / 720);
                e.via = at(nm(mm(a) + (chord + P2{chord.y, -chord.x} * depth) * 0.5));
            }
        }
    }
    return out;
}

Loop package(const BoardShape::Placement& p) {
    if (!p.profile.empty()) return p.profile;
    const Point a{p.high.x, p.low.y}, b{p.low.x, p.high.y};
    return {{"1", p.low, a}, {"2", a, p.high}, {"3", p.high, b}, {"4", b, p.low}};
}

void bounds(BoardShape::Placement& p) {
    Bnd_Box box;
    BRepBndLib::AddOptimal(doc::boardPrism(p.profile, p.height - p.offset), box, false, false);
    p.low = nm({box.CornerMin().X(), box.CornerMin().Y()});
    p.high = nm({box.CornerMax().X(), box.CornerMax().Y()});
}
} // namespace

bool isIdf(const QString& path) {
    const auto suffix = QFileInfo(path).suffix().toLower();
    return suffix == "emn" || suffix == "bdf";
}

QString pairedLibrary(const QString& path) {
    const QFileInfo file(path);
    const auto suffix = file.suffix().toLower() == "bdf" ? ".ldf" : ".emp";
    return file.absoluteDir().filePath(file.completeBaseName() + suffix);
}

void readIdf(BoardShape& board, const idf::Files& files, Progress progress) {
    const auto data = idf::read(files);
    const auto& source = data.board;
    const auto& options = board.link->options;
    const bool flip = options.bottomUp;
    board.thickness = source.thickness;
    int index = 0;
    for (const auto& loop : source.outline) {
        auto edges = fromLoop(loop, flip, index);
        if (loop.label == 0) board.outline = std::move(edges);
        else board.cutouts.push_back(std::move(edges));
    }
    const auto at = [flip](Point p) { return Point{p.x, flip ? -p.y : p.y}; };
    std::set<string> names{"top", "bottom"};
    for (const auto& h : source.holes) {
        const auto owner = h.kind == "VIA" ? string("via") :
                           h.reference == "BOARD" || h.reference == "NOREFDES" ? string() : h.reference;
        const auto id = distinctName(names, owner.empty() ? "H" + std::to_string(board.holes.size() + 1)
                                                        : owner + ".hole");
        board.holes.push_back({id, at(h.at), h.diameter, h.plated, id, id, owner});
    }
    for (const auto& a : source.areas) {
        Area area;
        if (a.kind == idf::Kind::RouteKeepout) area.kind = Area::Kind::Copper;
        else if (a.kind == idf::Kind::ViaKeepout) area.kind = Area::Kind::Holes;
        else if (a.kind == idf::Kind::PlaceKeepout) {
            if (a.height.value_or(0) > 0) area.height = a.height;
        } else continue;
        area.both = a.side != idf::Side::Top && a.side != idf::Side::Bottom;
        area.bottom = !area.both && ((a.side == idf::Side::Bottom) != flip);
        area.boundary = fromLoop(a.loops.at(0), flip, index);
        board.areas.push_back(std::move(area));
    }
    if (!options.withParts) return;
    std::map<std::pair<string, string>, BoardShape::Placement> packages;
    const int count = int(source.placements.size());
    int done = 0;
    if (progress) progress(0, count);
    for (const auto& part : source.placements) {
        if (progress) progress(++done, count);
        if (part.status == idf::Status::Unplaced) continue;
        auto& base = packages[{part.package, part.part}];
        if (base.profile.empty()) {
            const auto& lib = data.library.components;
            auto c = std::ranges::find_if(lib, [&](const auto& item) {
                return part.package == item.package && part.part == item.part;
            });
            if (c == lib.end() || c->height <= 0) {
                refuse(QObject::tr("Give %1 an outline and positive height in its IDF library.")
                           .arg(QString::fromStdString(part.reference)));
            }
            int edge = 0;
            base.profile = fromLoop(c->outline, false, edge);
            base.height = c->height;
            base.kind = c->package;
            base.value = c->part;
            base.body = "package." + std::to_string(packages.size());
            bounds(base);
        }
        auto p = base;
        p.offset = part.offset;
        p.height += part.offset;
        if (p.height < options.minimumHeight) continue;
        p.at = at(part.at);
        p.bottom = (part.side == idf::Side::Bottom) != flip;
        p.angle = flip ? -part.angle : part.angle;
        p.reference = part.reference == "NOREFDES" ? part.package : part.reference;
        p.key = p.sourceId = distinctName(names, p.reference);
        board.placements.push_back(std::move(p));
    }
}

idf::Design toIdf(const BoardShape& board, idf::Unit unit) {
    idf::Design result;
    auto& b = result.board;
    b.name = "Board";
    b.unit = unit;
    b.thickness = board.thickness;
    b.outline.push_back(toLoop(board.outline));
    for (const auto& cut : board.cutouts) b.outline.push_back(toLoop(cut, int(b.outline.size())));
    for (const auto& h : board.holes) {
        const bool via = h.owner == "via";
        b.holes.push_back({h.diameter, h.at, h.plated, h.owner.empty() || via ? "BOARD" : h.owner,
                           via ? "VIA" : h.owner.empty() ? "MTG" : "PIN"});
    }
    for (const auto& a : board.areas) {
        auto& item = b.areas.emplace_back();
        item.side = a.both ? idf::Side::Both : a.bottom ? idf::Side::Bottom : idf::Side::Top;
        if (a.kind == Area::Kind::Copper) {
            item.kind = idf::Kind::RouteKeepout;
            if (a.both) item.side = idf::Side::All;
        } else if (a.kind == Area::Kind::Holes) {
            item.kind = idf::Kind::ViaKeepout;
            item.side = idf::Side::Both;
        } else {
            item.kind = idf::Kind::PlaceKeepout;
            item.height = a.height.value_or(0);
        }
        item.loops.push_back(toLoop(a.boundary));
    }
    for (const auto& p : board.placements) {
        auto& lib = result.library.components;
        const auto outline = toLoop(package(p));
        const string kind = p.kind.empty() ? p.identity() : p.kind;
        const string value = p.value.empty() ? kind : p.value;
        string key = kind;
        for (int i = 2;; ++i) {
            auto found = std::ranges::find_if(lib, [&](const auto& c) { return c.package == key && c.part == value; });
            if (found == lib.end()) {
                lib.push_back({true, key, value, unit, p.height - p.offset, outline});
                break;
            }
            if (found->outline == outline && found->height == p.height - p.offset) break;
            key = kind + "." + std::to_string(i);
        }
        b.placements.push_back({key, value, p.reference, p.at, p.offset, p.angle,
                                p.bottom ? idf::Side::Bottom : idf::Side::Top});
    }
    return result;
}

void exportIdf(const BoardShape& board, const QString& path, bool thou) {
    if (!isIdf(path)) refuse(QObject::tr("Use .emn or .bdf for the IDF board file."));
    const auto library = pairedLibrary(path);
    if (board.link) {
        for (const auto& file : {path, library}) {
            const QFileInfo target(file);
            if (target == QFileInfo(QString::fromStdString(board.link->path)) ||
                target == QFileInfo(QString::fromStdString(board.link->options.idfLibrary)))
                refuse(QObject::tr("Choose a different name to keep the linked board and library unchanged."));
        }
    }
    idf::save(toIdf(board, thou ? idf::Unit::Thou : idf::Unit::Mm), QFileInfo(path).absoluteFilePath().toStdWString(),
              library.toStdWString());
}

static sketch::Region outlineRegion(const sketch::Sketch& sketch) {
    const auto contours = sketch::findRegions(sketch);
    const auto& regions = contours.regions;
    if (regions.empty() || !contours.openEnds.empty())
        refuse(QObject::tr("Close the outline and join any open ends."));
    const auto& region = *std::ranges::max_element(regions, {}, [](const auto& r) { return r.outer.area; });
    if (region.holes.size() + 1 != regions.size())
        refuse(QObject::tr("Draw one outer outline with separate holes and cut-outs inside it."));
    return region;
}

BoardShape outlineOfSketch(const sketch::Sketch& sketch) {
    const auto region = outlineRegion(sketch);
    int id = 0;
    const auto walk = [&](const sketch::Loop& ring) {
        Loop loop;
        for (const auto& piece : ring.pieces) {
            const auto& curve = *sketch.curve(piece.curve);
            const auto type = curve.type;
            if (type != sketch::CurveType::Line && type != sketch::CurveType::Circle && type != sketch::CurveType::Arc)
                refuse(QObject::tr("Use lines, arcs and circles for the board outline."));
            const auto at = [&](double t) {
                return nm(sketch::pointAt(sketch, curve, piece.t0 + (piece.t1 - piece.t0) * t));
            };
            const bool circle = nm(piece.start) == nm(piece.end);
            const auto edge = [&](Point a, Point b, double parameter) {
                BoardShape::Edge e{std::to_string(++id), a, b};
                if (type != sketch::CurveType::Line) e.via = at(parameter);
                loop.push_back(e);
            };
            if (circle) {
                edge(nm(piece.start), at(.5), .25);
                edge(at(.5), nm(piece.end), .75);
            } else edge(nm(piece.start), nm(piece.end), .5);
        }
        return loop;
    };
    BoardShape out;
    out.outline = walk(region.outer);
    for (const auto& hole : region.holes) {
        const auto& c = *sketch.curve(hole.pieces.front().curve);
        if (hole.pieces.size() == 1 && c.type == sketch::CurveType::Circle) {
            out.holes.push_back({"H" + std::to_string(out.holes.size() + 1),
                                 nm(sketch::pointOf(sketch, c.center)), fromMm(c.radius * 2)});
        } else out.cutouts.push_back(walk(hole));
    }
    return out;
}

namespace {
void resolveAreas(const doc::PartModel& part, BoardShape& board) {
    for (auto& area : board.areas) {
        if (area.sketch.isNull()) continue;
        const auto* source = part.sketch(area.sketch);
        if (!source) refuse(QObject::tr("An area sketch is missing. Replace the area or remove it."));
        const auto& plane = source->plane;
        if (std::abs(plane.Direction().Z()) < 1 - 1e-9)
            refuse(QObject::tr("Sketch the area on the board or on a plane parallel to it."));
        auto outline = outlineOfSketch(source->sketch);
        if (!outline.cutouts.empty() || !outline.holes.empty())
            refuse(QObject::tr("Draw one closed boundary for each keep-out or height limit."));
        area.boundary = std::move(outline.outline);
        const auto project = [&](Point& point) {
            const auto p = plane.Location().XYZ() + plane.XDirection().XYZ() * toMm(point.x) +
                           plane.YDirection().XYZ() * toMm(point.y);
            point = nm({p.X(), p.Y()});
        };
        for (auto& edge : area.boundary) {
            project(edge.start);
            project(edge.end);
            if (edge.via) project(*edge.via);
        }
    }
}

const BoardShape& featureBoard(const doc::PartModel& part, const QUuid& feature) {
    const auto* f = part.feature(feature);
    if (!f || !f->board) refuse(QObject::tr("Choose a Board feature."));
    return *f->board;
}
} // namespace

BoardShape resolvedBoard(const doc::PartModel& part, const QUuid& feature) {
    auto copy = featureBoard(part, feature);
    resolveAreas(part, copy);
    return copy;
}

void editAreas(doc::Document& part, const QUuid& feature, std::vector<Area> areas, bool show) {
    auto copy = std::make_shared<BoardShape>(featureBoard(part.model(), feature));
    BoardShape check;
    for (auto& area : areas) {
        if (area.sketch.isNull()) continue;
        if (area.height && (*area.height <= 0 || area.kind != Area::Kind::Parts))
            refuse(QObject::tr("Give a positive height for a part height limit only."));
        area.boundary.clear();
        if (area.kind == Area::Kind::Holes) area.both = true;
        if (area.both) area.bottom = false;
        check.areas.push_back(area);
    }
    resolveAreas(part.model(), check);
    copy->areas = std::move(areas);
    copy->showAreas = show;
    part.transact(QObject::tr("Board Keep-outs"), [&](doc::PartModel& model) {
        model.feature(feature)->board = copy;
        return true;
    });
}

static std::vector<drawing::DxfLayer> outlineLayers(const OutlineOptions& options) {
    std::vector<drawing::DxfLayer> layers;
    std::set<QString> names;
    for (const auto& layer : options.layers) {
        const auto name = layer.trimmed();
        if (name.isEmpty() || name.size() > 255 || name == "0" || !names.insert(name.toUpper()).second ||
            std::ranges::any_of(name, [](QChar c) { return !c.isPrint() || QStringLiteral("<>/\\\":;?*|=,`").contains(c); }))
            refuse(QObject::tr("Use four different layer names without special characters."));
        layers.push_back({name.toUtf8()});
    }
    if (layers.size() != 4) refuse(QObject::tr("Give four layer names."));
    return layers;
}

QByteArray outlineDxf(sketch::Sketch sketch, const OutlineOptions& options) {
    auto layers = outlineLayers(options);
    const auto region = outlineRegion(sketch);
    std::set<sketch::Id> written;
    const auto add = [&](const sketch::Loop& loop, size_t index) {
        for (const auto& piece : loop.pieces) {
            if (written.insert(piece.curve).second) layers[index].sketchCurves.push_back(piece.curve);
        }
    };
    add(region.outer, 0);
    for (const auto& hole : region.holes) {
        const auto* curve = sketch.curve(hole.pieces.front().curve);
        add(hole, hole.pieces.size() == 1 && curve->type == sketch::CurveType::Circle ? 2 : 1);
    }
    for (auto& point : sketch.points()) {
        point.x -= toMm(options.origin.x);
        point.y -= toMm(options.origin.y);
    }
    return drawing::layeredDxf(layers, &sketch);
}

QByteArray outlineDxf(const BoardShape& board, const OutlineOptions& options) {
    using drawing::Curve2;
    auto layers = outlineLayers(options);
    const auto point = [&](Point p) { return mm(p - options.origin); };
    const auto write = [&](const Loop& loop, int index) {
        auto& curves = layers[index].curves;
        for (const auto& e : loop) {
            const auto a = point(e.start), b = point(e.end);
            if (e.via) {
                const auto angle = sweep(e);
                if (std::abs(angle) < 1e-12) refuse(QObject::tr("Check the board arc."));
                const auto c = (a + b + P2{a.y - b.y, b.x - a.x} * (1 / std::tan(angle / 2))) * .5;
                const auto v = (angle > 0 ? a : b) - c;
                curves.push_back(Curve2::arc(c, sketch::length(v), std::atan2(v.y, v.x), std::abs(angle)));
            } else curves.push_back(Curve2::line(a, b));
        }
    };
    write(board.outline, 0);
    for (const auto& loop : board.cutouts) write(loop, 1);
    for (const auto& h : board.holes) layers[2].curves.push_back(Curve2::circle(point(h.at), toMm(h.diameter) / 2));
    for (const auto& a : board.areas) write(a.boundary, 3);
    return drawing::layeredDxf(layers);
}

void saveOutline(const QByteArray& data, const QString& path) {
    if (!path.endsWith(".dxf", Qt::CaseInsensitive)) refuse(QObject::tr("Choose a DXF file."));
    QSaveFile file(path);
    if (data.isEmpty() || !file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
        refuse(QObject::tr("Cannot write %1. %2").arg(path, file.errorString()));
}
} // namespace bl::board
