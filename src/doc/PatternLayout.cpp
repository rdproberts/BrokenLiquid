#include "doc/PatternLayout.h"

#include "doc/Rebuild.h"
#include "kernel/Features.h"
#include "sketch/Operations.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepBndLib.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepTools.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GCPnts_AbscissaPoint.hxx>
#include <GCPnts_QuasiUniformDeflection.hxx>
#include <GeomAPI_ProjectPointOnSurf.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Iterator.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Pnt2d.hxx>
#include <gp_Quaternion.hxx>
#include <gp_Vec2d.hxx>

#include <QCoreApplication>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace bl::doc {
namespace {

QString tr(const char* text) { return QCoreApplication::translate("PatternLayout", text); }

bool skipped(const PatternParams& p, int i) {
    return std::find(p.skip.begin(), p.skip.end(), i) != p.skip.end();
}

struct Segment {
    TopoDS_Edge edge;
    double start;
    double length;
};

struct Station {
    gp_Pnt point;
    gp_Vec tangent;
};

// Distances are measured on each edge, not in the curve's parameter space.
// At a corner use the tangent leaving the corner.
Station station(const std::vector<Segment>& path, double distance) {
    const auto it = std::upper_bound(path.begin(), path.end(), distance + 1e-8,
                                     [](double d, const Segment& s) { return d < s.start; });
    const auto& part = *std::prev(it);
    const BRepAdaptor_Curve curve(part.edge);
    const bool backwards = part.edge.Orientation() == TopAbs_REVERSED;
    const double d = backwards ? part.length - (distance - part.start) : distance - part.start;
    double u = curve.FirstParameter();
    if (d >= part.length - 1e-8) {
        u = curve.LastParameter();
    } else if (d > 1e-8) {
        GCPnts_AbscissaPoint at(1e-8, curve, d, u);
        if (!at.IsDone()) {
            throw Standard_Failure("Cannot measure the distance along this edge.");
        }
        u = at.Parameter();
    }
    Station result;
    curve.D1(u, result.point, result.tangent);
    if (backwards) {
        result.tangent.Reverse();
    }
    return result;
}

gp_Ax3 frame(const Station& at, const gp_Dir& normal, const TopoDS_Face& support) {
    gp_Dir up = normal;
    if (!support.IsNull()) {
        const auto surface = BRep_Tool::Surface(support);
        GeomAPI_ProjectPointOnSurf projection(at.point, surface);
        if (projection.NbPoints()) {
            double u, v;
            projection.LowerDistanceParameters(u, v);
            gp_Pnt value;
            gp_Vec du, dv;
            surface->D1(u, v, value, du, dv);
            up = gp_Dir(du.Crossed(dv));
        }
    }
    return gp_Ax3(at.point, up, gp_Dir(at.tangent));
}

using Shapes = std::vector<const kernel::NamedShape*>;

PatternMoves alongCurve(const PatternParams& p, const SketchFeature* sketch, const Shapes& bodies,
                        QString& why, bool& repaired) {
    std::string error;
    TopoDS_Wire wire;
    TopoDS_Face support;
    TopoDS_Edge firstPick;
    gp_Dir normal(0, 0, 1);
    if (sketch) {
        wire = kernel::pathWire(sketch->sketch, sketch->plane, &error);
        normal = sketch->plane.Direction();
    } else {
        std::vector<TopoDS_Edge> edges;
        std::vector<TopoDS_Face> common;
        for (const auto& ref : p.edges) {
            const auto r = kernel::resolveEdge(bodies, ref);
            if (r.status == kernel::RefStatus::Missing) {
                why = tr("A path edge is missing. Pick the edges again.");
                return {};
            }
            repaired |= r.status != kernel::RefStatus::Exact;
            const auto faces = kernel::adjacentFaces(bodies.at(static_cast<size_t>(r.shape))->shape, r.edge);
            if (edges.empty()) {
                common = faces;
            } else {
                std::erase_if(common, [&](const auto& f) {
                    return std::none_of(faces.begin(), faces.end(), [&](const auto& g) { return f.IsSame(g); });
                });
            }
            edges.push_back(r.edge);
        }
        if (edges.empty()) {
            why = tr("Choose a path sketch or a chain of model edges.");
            return {};
        }
        if (!common.empty()) {
            support = common.front();
        }
        firstPick = edges.front();
        wire = kernel::pathWire(edges, &error);
    }
    if (wire.IsNull()) {
        why = tr("Choose one connected path. %1").arg(QString::fromStdString(error));
        return {};
    }
    const bool closed = BRep_Tool::IsClosed(wire);
    std::vector<TopoDS_Edge> ordered;
    for (BRepTools_WireExplorer walk(wire); walk.More(); walk.Next()) {
        ordered.push_back(walk.Current());
    }
    // A wire builder may walk an open chain from either end. Start at the
    // picked end when the user chose the edges in order.
    bool reverse = p.reverse;
    if (!firstPick.IsNull() && ordered.size() > 1) {
        if (closed) {
            const auto start = std::find_if(ordered.begin(), ordered.end(), [&](const auto& edge) {
                return edge.IsSame(firstPick);
            });
            std::rotate(ordered.begin(), start, ordered.end());
        } else if (ordered.back().IsSame(firstPick)) {
            reverse = !reverse;
        }
    }
    if (reverse) {
        std::reverse(ordered.begin(), ordered.end());
        for (auto& edge : ordered) {
            edge.Reverse();
        }
    }
    std::vector<Segment> path;
    double length = 0;
    for (const auto& edge : ordered) {
        const double d = GCPnts_AbscissaPoint::Length(BRepAdaptor_Curve(edge), 1e-8);
        if (d > 1e-8) {
            path.push_back({edge, length, d});
            length += d;
        }
    }
    const double step = p.equal ? length / (closed ? p.count : p.count - 1) : p.spacing;
    const double last = step * (p.count - 1);
    if (path.empty() || !(step > 1e-8) || last > length + 1e-7 || (closed && last >= length - 1e-7)) {
        why = tr("The copies do not fit along the path. Reduce the count or spacing.");
        return {};
    }
    PatternMoves moves;
    const Station first = station(path, 0);
    for (int i = 1; i < p.count; ++i) {
        if (skipped(p, i)) {
            continue;
        }
        const Station at = station(path, i * step);
        gp_Trsf move;
        if (!p.turn) {
            move.SetTranslation(gp_Vec(first.point, at.point));
        } else if (at.tangent.SquareMagnitude() < 1e-20 || first.tangent.SquareMagnitude() < 1e-20) {
            why = tr("The path has no tangent at a copy. Change the spacing or keep the orientation.");
            return {};
        } else if (sketch || !support.IsNull()) {
            move.SetDisplacement(frame(first, normal, support), frame(at, normal, support));
        } else {
            move.SetRotation(gp_Quaternion(first.tangent.Normalized(), at.tangent.Normalized()));
            move.SetTranslationPart(gp_Vec(first.point.Transformed(move), at.point));
        }
        moves.emplace_back(i, move);
    }
    return moves;
}

struct Site {
    double u;
    double v;
};

// Walk out from the seed so a count limit takes the nearest sites first.
std::vector<Site> sites(const PatternParams& p, const Bnd_Box& bounds, QString& why) {
    std::vector<Site> out;
    const double pitch = p.spacing;
    const auto lo = bounds.CornerMin(), hi = bounds.CornerMax();
    // Bound the search before allocating, even for a tiny pitch on a large face.
    constexpr int maxSites = 100000;
    const auto tooMany = [&] {
        why = tr("Too many possible sites. Increase the spacing or choose a smaller region.");
        return std::vector<Site>{};
    };
    if (p.layout == FillLayout::Rings) {
        const double dx = std::max(std::abs(lo.X()), std::abs(hi.X()));
        const double dy = std::max(std::abs(lo.Y()), std::abs(hi.Y()));
        const double rings = std::floor(std::hypot(dx, dy) / pitch);
        if (!(std::numbers::pi * rings * (rings + 1) <= maxSites)) {
            return tooMany();
        }
        for (int i = 1; i <= rings; ++i) {
            const int count = static_cast<int>(std::round(2 * std::numbers::pi * i));
            for (int j = 0; j < count; ++j) {
                const double a = 2 * std::numbers::pi * j / count;
                out.push_back({i * pitch * std::cos(a), i * pitch * std::sin(a)});
            }
        }
    } else {
        const bool stagger = p.layout == FillLayout::Staggered;
        const double dy = stagger ? pitch * std::sqrt(0.75) : pitch;
        const double columns = std::ceil((hi.X() - lo.X()) / pitch) + 1;
        const double rows = std::ceil((hi.Y() - lo.Y()) / dy) + 1;
        if (!(columns * rows <= maxSites)) {
            return tooMany();
        }
        for (int row = 0; row < rows; ++row) {
            const double j = std::ceil(lo.Y() / dy) + row;
            const double shift = stagger && std::fmod(j, 2) != 0 ? 0.5 : 0;
            for (int column = 0; column < columns; ++column) {
                const double i = std::ceil(lo.X() / pitch - shift) + column + shift;
                if ((i != 0 || j != 0) && i * pitch <= hi.X() && j * dy <= hi.Y()) {
                    out.push_back({i * pitch, j * dy});
                }
            }
        }
        std::stable_sort(out.begin(), out.end(), [](Site a, Site b) {
            return a.u * a.u + a.v * a.v < b.u * b.u + b.v * b.v;
        });
    }
    return out;
}

// The flat face without the holes the seeds themselves made in it: a boss stands in one, a cut is one.
TopoDS_Face withoutFootprint(const TopoDS_Face& face, const Shapes& bodies, const std::vector<QUuid>& seeds) {
    const kernel::NamedShape* body = nullptr;
    for (const kernel::NamedShape* shape : bodies) {
        for (TopExp_Explorer it(shape->shape, TopAbs_FACE); it.More() && !body; it.Next()) {
            body = it.Current().IsSame(face) ? shape : nullptr;
        }
    }
    if (!body) {
        return face;
    }
    std::vector<std::string> keys;
    for (const QUuid& id : seeds) {
        keys.push_back(namingKey(id) + "/");
    }
    const auto ofSeed = [&](const TopoDS_Shape& wire) {
        for (TopExp_Explorer it(wire, TopAbs_EDGE); it.More(); it.Next()) {
            for (const TopoDS_Face& side : kernel::adjacentFaces(body->shape, TopoDS::Edge(it.Current()))) {
                const std::vector<std::string> names = body->namesOf(side);
                if (!side.IsSame(face) && std::none_of(names.begin(), names.end(), [&](const std::string& name) {
                        return std::any_of(keys.begin(), keys.end(), [&](const std::string& key) { return name.starts_with(key); });
                    })) {
                    return false;
                }
            }
        }
        return true;
    };
    const TopoDS_Wire outer = BRepTools::OuterWire(face);
    TopoDS_Face plain = TopoDS::Face(face.EmptyCopied().Oriented(TopAbs_FORWARD));
    BRep_Builder builder;
    for (TopoDS_Iterator it(face.Oriented(TopAbs_FORWARD)); it.More(); it.Next()) {
        if (it.Value().IsSame(outer) || !ofSeed(it.Value())) {
            builder.Add(plain, it.Value());
        }
    }
    plain.Orientation(face.Orientation());
    return plain;
}

PatternMoves fillRegion(const PatternParams& p, const SketchFeature* sketch, const Shapes& bodies,
                        const PartModel& model, const BuildState& state, QString& why, bool& repaired) {
    if (p.features.empty()) {
        why = tr("Choose the features to repeat inside the boundary.");
        return {};
    }
    if (!(p.spacing > 1e-7 && p.margin >= 0 && std::isfinite(p.spacing) && std::isfinite(p.angle))) {
        why = tr("Enter a positive spacing and a margin of zero or more.");
        return {};
    }
    gp_Ax3 plane;
    std::vector<TopoDS_Face> faces;
    if (sketch) {
        plane = sketch->plane;
        const auto contours = sketch::findRegions(sketch->sketch);
        if (contours.openEnds.empty()) {
            faces = kernel::buildProfile(sketch->sketch, plane, contours, kernel::defaultRegions(contours)).faces;
        }
    } else if (p.face) {
        const auto r = kernel::resolve(bodies, *p.face);
        if (const auto flat = kernel::planeOfFace(r.face)) {
            repaired |= r.status != kernel::RefStatus::Exact;
            plane = kernel::sketchAxesOnFace(*flat);
            faces.push_back(withoutFootprint(r.face, bodies, p.features));
        }
    }
    if (faces.empty()) {
        why = tr("Choose a flat face or a closed sketch for the fill.");
        return {};
    }
    // Check the actual footprint, including holes in the boundary. Sweeping the
    // edges both ways lets the same clearance test work for a cut or a boss.
    BRep_Builder builder;
    TopoDS_Compound walls;
    builder.MakeCompound(walls);
    const gp_Vec normal(plane.Direction());
    const gp_Vec reach = normal * (4 * kernel::kModelLimit);
    gp_Trsf back;
    back.SetTranslation(-reach);
    for (const auto& face : faces) {
        for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
            const auto edge = it.Current().Moved(TopLoc_Location(back));
            builder.Add(walls, BRepPrimAPI_MakePrism(edge, reach * 2).Shape());
        }
    }
    BRepExtrema_DistShapeShape distance;
    distance.LoadS1(walls);
    std::vector<TopoDS_Shape> solids;
    for (auto id : p.features) {
        const auto* f = model.feature(id);
        bool cut = false, merge = false;
        if (!f) {
            why = tr("A feature to fill with has been deleted.");
            return {};
        }
        if (f->type == FeatureType::Fillet || f->type == FeatureType::Chamfer) {
            continue; // goes on the copies of what it rounds: they take the room
        }
        const auto tool = featureTool(model, *f, state, &cut, &merge, &why);
        if (tool.isNull()) {
            return {};
        }
        for (TopExp_Explorer it(tool.shape, TopAbs_SOLID); it.More(); it.Next()) {
            solids.push_back(it.Current());
        }
    }
    const auto project = [&](const gp_Pnt& point) {
        return point.Translated(normal * gp_Vec(point, plane.Location()).Dot(normal));
    };
    const auto inside = [&](const gp_Pnt& point) {
        return std::any_of(faces.begin(), faces.end(), [&](const auto& face) {
            return BRepClass_FaceClassifier(face, point, 1e-7).State() != TopAbs_OUT;
        });
    };
    std::vector<gp_Pnt> samples;
    for (const auto& solid : solids) {
        TopExp_Explorer vertices(solid, TopAbs_VERTEX);
        if (!vertices.More()) {
            why = tr("Choose a solid feature to fill with.");
            return {};
        }
        samples.push_back(project(BRep_Tool::Pnt(TopoDS::Vertex(vertices.Current()))));
    }
    // Most sites of a large fill lie well inside the region. The boundary as
    // short chords and each solid's footprint radius about its sample clear
    // those cheaply; only sites near the boundary need the exact distance.
    const gp_Vec px(plane.XDirection()), py(plane.YDirection());
    const auto flat = [&](const gp_Pnt& point) {
        const gp_Vec d(plane.Location(), point);
        return gp_Pnt2d(d.Dot(px), d.Dot(py));
    };
    Bnd_Box extent;
    for (const auto& face : faces) {
        BRepBndLib::Add(face, extent);
    }
    const double deflection = std::max(1e-4, 1e-3 * std::sqrt(extent.SquareExtent()));
    std::vector<std::pair<gp_Pnt2d, gp_Pnt2d>> chords;
    bool chordsOk = true;
    for (const auto& face : faces) {
        for (TopExp_Explorer it(face, TopAbs_EDGE); it.More() && chordsOk; it.Next()) {
            const BRepAdaptor_Curve curve(TopoDS::Edge(it.Current()));
            GCPnts_QuasiUniformDeflection points(curve, deflection);
            chordsOk = points.IsDone() && points.NbPoints() > 1;
            for (int k = 1; chordsOk && k < points.NbPoints(); ++k) {
                chords.emplace_back(flat(points.Value(k)), flat(points.Value(k + 1)));
            }
        }
    }
    const auto clearance = [&](const gp_Pnt2d& at) {
        double best = std::numeric_limits<double>::infinity();
        for (const auto& [a, b] : chords) {
            const gp_Vec2d ab(a, b), aq(a, at);
            const double t = std::clamp(ab.SquareMagnitude() > 0 ? aq.Dot(ab) / ab.SquareMagnitude() : 0.0, 0.0, 1.0);
            best = std::min(best, at.Distance(a.Translated(ab * t)));
        }
        return best;
    };
    std::vector<double> footprint;
    for (size_t i = 0; i < solids.size(); ++i) {
        Bnd_Box box;
        BRepBndLib::Add(solids[i], box);
        const auto lo = box.CornerMin(), hi = box.CornerMax();
        const auto centre = flat(samples[i]);
        double radius = 0;
        for (int k = 0; k < 8; ++k) {
            const gp_Pnt corner(k & 1 ? hi.X() : lo.X(), k & 2 ? hi.Y() : lo.Y(), k & 4 ? hi.Z() : lo.Z());
            radius = std::max(radius, centre.Distance(flat(corner)));
        }
        footprint.push_back(radius);
    }
    const auto fits = [&](const gp_Trsf& move) {
        for (size_t i = 0; i < solids.size(); ++i) {
            const gp_Pnt at = samples[i].Transformed(move);
            if (!inside(at)) {
                return false;
            }
            if (chordsOk && clearance(flat(at)) - deflection - footprint[i] >= p.margin + 1e-6) {
                continue;
            }
            distance.LoadS2(solids[i].Moved(TopLoc_Location(move)));
            distance.Perform();
            if (!distance.IsDone() || distance.Value() < std::max(1e-7, p.margin - 1e-7)) {
                return false;
            }
        }
        return true;
    };
    if (samples.empty()) {
        why = tr("Choose a solid feature to fill with.");
        return {};
    }
    const double a = p.angle * std::numbers::pi / 180;
    const gp_Vec x(plane.XDirection()), y(plane.YDirection());
    const gp_Vec u = x * std::cos(a) + y * std::sin(a);
    const gp_Vec v = y * std::cos(a) - x * std::sin(a);
    // Every copy must move the sample into the region. Express its bounds in
    // grid coordinates so even a long thin strip needs only a few rows.
    gp_Trsf local;
    local.SetTransformation(gp_Ax3(samples.front(), u.Crossed(v), u));
    Bnd_Box bounds;
    for (const auto& face : faces) {
        BRepBndLib::AddOptimal(face.Moved(TopLoc_Location(local)), bounds, false, false);
    }
    PatternMoves moves;
    int n = 0;
    for (const auto site : sites(p, bounds, why)) {
        gp_Trsf move;
        move.SetTranslation(u * site.u + v * site.v);
        if (!fits(move)) {
            continue;
        }
        if (++n >= 1000) {
            why = tr("A fill can have at most 1000 instances. Increase the spacing.");
            return {};
        }
        if (!skipped(p, n)) {
            moves.emplace_back(n, move);
        }
        if (p.limitFill && n + 1 >= p.count) {
            break;
        }
    }
    return moves;
}

} // namespace

std::optional<PatternMoves> layoutPattern(const PatternParams& p, const BuildState& state,
                                          const PartModel& model, QString* why, bool* repaired) {
    if (p.type != PatternType::Curve && p.type != PatternType::Fill) {
        return patternMoves(p, state, why);
    }
    const auto fail = [&](const QString& message) {
        if (why) {
            *why = message;
        }
        return std::nullopt;
    };
    if ((p.type == PatternType::Curve || p.limitFill) && (p.count < 2 || p.count > 1000)) {
        return fail(tr("Choose 2 to 1000 instances, including the original."));
    }
    if (std::any_of(p.skip.begin(), p.skip.end(), [](int i) { return i < 1 || i >= 1000; })) {
        return fail(tr("Give copy numbers from 1 to 999 to skip."));
    }
    Shapes shapes;
    for (const auto& b : state.bodies) {
        shapes.push_back(&b.shape);
    }
    const auto* sketch = model.sketch(p.sketch);
    QString error;
    bool guessed = false;
    try {
        const auto moves = p.type == PatternType::Curve ? alongCurve(p, sketch, shapes, error, guessed)
                            : fillRegion(p, sketch, shapes, model, state, error, guessed);
        if (moves.empty()) {
            return fail(error.isEmpty() ? tr("No copies fit. Check the spacing, margin and skipped instances.") : error);
        }
        if (repaired) {
            *repaired = guessed;
        }
        return moves;
    } catch (const Standard_Failure&) {
        return fail(tr("The pattern could not be placed. Check the curves and the boundary."));
    }
}

} // namespace bl::doc
