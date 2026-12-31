#include "drawing/AutoDrawing.h"
#include "drawing/HoleTable.h"

#include "assembly/Bom.h"
#include "doc/Rebuild.h"
#include "doc/Weld.h"
#include "drawing/Annotations.h"
#include "drawing/Arrange.h"
#include "drawing/AutoDimension.h"
#include "drawing/Display.h"
#include "drawing/DrawingRebuild.h"
#include "drawing/PartStudy.h"

#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepLProp_SLProps.hxx>
#include <Bnd_Box.hxx>
#include <IntCurvesFace_ShapeIntersector.hxx>
#include <NCollection_IndexedMap.hxx>
#include <TopExp.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>

#include <QObject>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <functional>
#include <set>

namespace bl::drawing {
namespace {

using ShapeSet = NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher>;

// --- The front view -------------------------------------------------------------------------------------------

struct Front {
    Orientation orientation = Orientation::Front;
    int turns = 0;
};

Orientation facing(int axis, bool positive) {
    switch (axis) {
    case 0: return positive ? Orientation::Right : Orientation::Left;
    case 1: return positive ? Orientation::Top : Orientation::Bottom;
    default: return positive ? Orientation::Front : Orientation::Back;
    }
}

double hiddenLength(const Projection& p) {
    double sum = 0.0;
    for (const ViewLine& l : p.lines) {
        sum += l.hidden() ? l.curve.length() : 0.0;
    }
    return sum;
}

Front chooseFront(const doc::PartModel& part, const PartStudy& study) {
    const std::array<double, 3> size{study.high[0] - study.low[0], study.high[1] - study.low[1], study.high[2] - study.low[2]};
    const double largest = std::max({size[0] * size[1], size[1] * size[2], size[2] * size[0], 1e-12});
    // Round about one axis (shafts): seen from the side, lying down.
    std::array<double, 3> turned{};
    for (const Round& r : study.rounds) {
        if (r.k >= 0 && r.full() && !r.hole) {
            const double across = std::max(size[(r.k + 1) % 3], size[(r.k + 2) % 3]);
            if (2.0 * r.radius > 0.95 * across) {
                turned[r.k] = std::max(turned[r.k], size[r.k] / std::max(2.0 * r.radius, 1e-9));
            }
        }
    }
    std::array<int, 3> circles{};
    for (const Round& r : study.rounds) {
        if (r.k >= 0 && !r.blend) {
            ++circles[r.k];
        }
    }
    const double most = std::max({circles[0], circles[1], circles[2], 1});
    // The outline the part was first drawn as says most about it.
    int profile = -1;
    for (const doc::Feature& f : part.features) {
        if (f.suppressed || f.type != doc::FeatureType::Extrude) {
            continue;
        }
        if (const doc::SketchFeature* s = part.sketch(f.extrude.sketch)) {
            const gp_Dir n = s->plane.Direction();
            profile = std::abs(n.X()) > 1.0 - 1e-9 ? 0 : std::abs(n.Y()) > 1.0 - 1e-9 ? 1 : std::abs(n.Z()) > 1.0 - 1e-9 ? 2 : -1;
        }
        break;
    }
    int best = 2;
    double score = -1e300;
    for (const int k : {2, 1, 0}) {
        const int u = (k + 1) % 3, v = (k + 2) % 3;
        double s = size[u] * size[v] / largest + 0.5 * circles[k] / most;
        const double places = study.places[0].size() + study.places[1].size() + study.places[2].size();
        s += 0.4 * (study.places[u].size() + study.places[v].size()) / std::max(places, 1.0);
        s += k == 2 ? 0.1 : 0.0;
        s += k == profile ? 0.4 : 0.0;
        for (const int j : {u, v}) {
            s += turned[j] > 0.8 ? 2.0 : 0.0; // sees the shaft from the side
        }
        if (s > score + 1e-9) {
            score = s;
            best = k;
        }
    }
    Front front;
    // The side with less behind it.
    const std::vector<kernel::NamedShape> bodies = visibleBodies(part);
    ProjectionOptions options;
    const double plus = hiddenLength(project(bodies, axesOf(facing(best, true)), options));
    const double minus = hiddenLength(project(bodies, axesOf(facing(best, false)), options));
    front.orientation = facing(best, plus <= minus * 1.02 + 1e-6);
    const ViewAxes axes = axesOf(front.orientation);
    for (int k = 0; k < 3; ++k) { // lying down
        const gp_Dir d(k == 0 ? 1.0 : 0.0, k == 1 ? 1.0 : 0.0, k == 2 ? 1.0 : 0.0);
        if (k != best && turned[k] > 0.8 && std::abs(axes.project(d).y) > 0.5) {
            front.turns = 1;
        }
    }
    return front;
}

// --- A section --------------------------------------------------------------------------------------------------

// Whether a free-form face can be seen from outside, straight on. Other views show those by outlines that
// cannot be told to be theirs.
bool facesOut(const TopoDS_Shape& body, const TopoDS_Face& face) {
    const BRepAdaptor_Surface s(face);
    if (s.GetType() == GeomAbs_Plane || s.GetType() == GeomAbs_Cylinder || s.GetType() == GeomAbs_Cone ||
        s.GetType() == GeomAbs_Sphere || s.GetType() == GeomAbs_Torus) {
        return false;
    }
    BRepLProp_SLProps props(s, 0.5 * (s.FirstUParameter() + s.LastUParameter()), 0.5 * (s.FirstVParameter() + s.LastVParameter()), 1, 1e-7);
    if (!props.IsNormalDefined()) {
        return true;
    }
    const gp_Dir out = face.Orientation() == TopAbs_REVERSED ? props.Normal().Reversed() : props.Normal();
    IntCurvesFace_ShapeIntersector rays;
    rays.Load(body, 1e-6);
    rays.Perform(gp_Lin(props.Value(), out), 1e-3, 1e6);
    return rays.IsDone() && rays.NbPnt() == 0;
}

struct Cut {
    P2 from, to;
    Side side = Side::Right; // of the front view, as laid out
};

// Where to cut the front view so that what no view shows can be seen; nullopt if there is nothing.
std::optional<Cut> chooseCut(const Sheet& sheet, const View& front, const PartStudy& study, bool firstAngle) {
    // Faces with no visible edge in any view.
    ShapeSet seen;
    for (const View& v : sheet.views) {
        if (v.orientation == Orientation::Isometric || !v.projection) {
            continue;
        }
        for (const ViewLine& l : v.projection->lines) {
            if (!l.hidden()) {
                if (!l.edge.IsNull()) {
                    seen.Add(l.edge);
                }
                if (!l.face.IsNull()) {
                    seen.Add(l.face);
                }
            }
        }
    }
    const std::optional<SquareView> square = squareView(front);
    if (!square) {
        return std::nullopt;
    }
    // Holes of Hole features are told by their callouts.
    std::vector<std::string> holes;
    for (const doc::Feature& f : study.part->features) {
        if (f.type == doc::FeatureType::Hole && !f.suppressed) {
            holes.push_back(doc::namingKey(f.id) + "/");
        }
    }
    struct Inside {
        std::array<double, 3> low, high;
        double weight = 1.0;
    };
    std::vector<Inside> inside;
    for (const kernel::NamedShape& body : front.projection->bodies) {
        ShapeSet told;
        for (const auto& [face, name] : body.faces) {
            for (const std::string& key : holes) {
                if (name.find(key) != std::string::npos) {
                    told.Add(face);
                }
            }
        }
        ShapeSet faces;
        TopExp::MapShapes(body.shape, TopAbs_FACE, faces);
        for (int i = 1; i <= faces.Extent(); ++i) {
            ShapeSet edges;
            TopExp::MapShapes(faces(i), TopAbs_EDGE, edges);
            bool visible = seen.Contains(faces(i)) || told.Contains(faces(i));
            for (int e = 1; e <= edges.Extent() && !visible; ++e) {
                visible = seen.Contains(edges(e));
            }
            if (visible || facesOut(body.shape, TopoDS::Face(faces(i)))) {
                continue;
            }
            Bnd_Box box;
            BRepBndLib::Add(faces(i), box, false);
            if (!box.IsVoid()) {
                Inside in;
                box.Get(in.low[0], in.low[1], in.low[2], in.high[0], in.high[1], in.high[2]);
                inside.push_back(in);
            }
        }
    }
    // Bores whose ends show but whose steps and depth do not are worth a look, too.
    for (const Round& r : study.rounds) {
        if (r.k >= 0 && r.hole && r.full() && r.feature < 0 && !r.swept && r.k != square->axis[2]) {
            Inside in;
            for (int k = 0; k < 3; ++k) {
                in.low[k] = k == r.k ? r.from : r.at[k] - r.radius;
                in.high[k] = k == r.k ? r.to : r.at[k] + r.radius;
            }
            in.weight = 0.5;
            inside.push_back(in);
        }
    }
    double total = 0.0;
    for (const Inside& in : inside) {
        total += in.weight;
    }
    if (total < 1.0) {
        return std::nullopt;
    }
    Cut best;
    double score = 0.0;
    const Box2& box = front.projection->box;
    for (int d = 0; d < 2; ++d) { // 0: an upright line, at some X
        const int k = square->axis[d];
        std::set<double> places;
        for (const Inside& in : inside) {
            places.insert(0.5 * (in.low[k] + in.high[k]));
        }
        for (const Round& r : study.rounds) {
            if (r.k >= 0 && r.k != k && !r.blend) {
                places.insert(r.at[k]);
            }
        }
        for (const double at : places) {
            double s = 0.0;
            for (const Inside& in : inside) {
                s += in.low[k] < at - study.tolerance && in.high[k] > at + study.tolerance ? in.weight : 0.0;
            }
            for (const Round& r : study.rounds) { // through the middle of holes
                s += r.k >= 0 && r.k != k && r.hole && r.full() && std::abs(r.at[k] - at) <= study.tolerance ? 0.3 : 0.0;
            }
            s -= 0.05 * std::abs(at - 0.5 * (study.low[k] + study.high[k])) / study.size;
            // Cuts along a thin part show little.
            if (s > score + 1e-9) {
                score = s;
                const double on = square->sign[d] * at;
                if (d == 0) {
                    best.side = Side::Right;
                    // Looked at from the side the side view is projected from.
                    best.from = {on, firstAngle ? box.y0 : box.y1};
                    best.to = {on, firstAngle ? box.y1 : box.y0};
                } else {
                    best.side = firstAngle ? Side::Below : Side::Above;
                    best.from = {box.x0, on};
                    best.to = {box.x1, on};
                }
            }
        }
    }
    return score > 0.0 ? std::optional(best) : std::nullopt;
}

// --- Layout --------------------------------------------------------------------------------------------------------

constexpr double kGap = 8.0;

Box2 usable(const DrawingModel& model, const Sheet& sheet) {
    const SheetFormat f = formatOf(model, sheet);
    if (!f.area.isEmpty()) {
        return f.area.grown(-4.0);
    }
    Box2 b;
    b.add(P2{8, 8});
    b.add(P2{sheet.width() - 8.0, sheet.height() - 8.0});
    return b;
}

struct Layout {
    QUuid front, across, beside, iso; // across: above or below the front view; null: there is none
    std::vector<QUuid> kept;          // notes and the like that were on the sheet before: the views leave them room
    bool below = true;                // where `across` goes
};

// Puts the views where they fit with what is round them (and `accept` likes it); false if they do not at this scale.
bool place(DrawingModel& model, Sheet& sheet, const Layout& l, const std::function<bool()>& accept = {}) {
    const Box2 area = usable(model, sheet);
    std::vector<Box2> taken{formatOf(model, sheet).title};
    for (const Annotation& n : sheet.annotations) {
        if (n.type == AnnotationType::Table || std::ranges::find(l.kept, n.id) != l.kept.end()) {
            taken.emplace_back();
            for (const Item& item : itemsOf(model, sheet, n)) {
                taken.back().add(item.box());
            }
        }
    }
    const auto relative = [&](const QUuid& id) {
        const View* v = sheet.view(id);
        return v ? takenBy(model, sheet, *v).moved(v->at * -1.0) : Box2{};
    };
    const Box2 f = relative(l.front), a = relative(l.across), b = relative(l.beside);
    const double left = std::max(-f.x0, a.isEmpty() ? 0.0 : -a.x0), right = std::max(f.x1, a.isEmpty() ? f.x1 : a.x1);
    const double up = std::max(f.y1, b.isEmpty() ? f.y1 : b.y1), down = std::max(-f.y0, b.isEmpty() ? -f.y0 : -b.y0);
    const double w = left + right + (b.isEmpty() ? 0.0 : kGap + b.width()), h = up + down + (a.isEmpty() ? 0.0 : kGap + a.height());
    const double spareX = area.width() - w, spareY = area.height() - h;
    if (spareX < 0.0 || spareY < 0.0) {
        return false;
    }
    const int columns = b.isEmpty() ? 2 : 3, rows = a.isEmpty() ? 2 : 3;
    // In the middle, or pushed to an edge as far as the title block makes it.
    std::vector<std::array<double, 3>> tries; // and, where something else must fit too, closer together
    for (const double apart : {1.0, 0.3}) {
        for (const double sx : {0.5, 0.25, 0.0}) {
            for (const double sy : {0.5, 0.35, 0.2, 0.0, 1.0}) {
                if (apart == 1.0 || accept) {
                    tries.push_back({apart, sx, sy});
                }
            }
        }
    }
    for (const auto& [apart, sx, sy] : tries) {
        const double betweenX = apart * std::min(spareX / columns, 45.0), betweenY = apart * std::min(spareY / rows, 35.0);
        const double usedX = w + (b.isEmpty() ? 0.0 : betweenX), usedY = h + (a.isEmpty() ? 0.0 : betweenY);
        const double x0 = area.x0 + std::max(0.0, area.width() - usedX) * sx;
        const double top = area.y1 - std::max(0.0, area.height() - usedY) * sy;
        const P2 front{x0 + left, l.below || a.isEmpty() ? top - up : top - a.height() - kGap - betweenY - up};
        const P2 across{front.x, l.below ? front.y - down - kGap - betweenY - a.y1 : front.y + up + kGap + betweenY - a.y0};
        const P2 beside{front.x + right + kGap + betweenX - b.x0, front.y};
        const auto clear = [&](const Box2& box, P2 at) {
            return box.isEmpty() || (area.grown(0.5).contains(box.moved(at)) &&
                                     std::none_of(taken.begin(), taken.end(), [&](const Box2& t) {
                                         return !t.isEmpty() && t.grown(3.0).overlaps(box.moved(at));
                                     }));
        };
        if (!clear(f, front) || !clear(a, across) || !clear(b, beside)) {
            continue;
        }
        sheet.view(l.front)->at = front;
        if (View* v = sheet.view(l.across)) {
            v->at = across;
        }
        if (View* v = sheet.view(l.beside)) {
            v->at = beside;
        }
        if (!accept || accept()) {
            return true;
        }
    }
    return false;
}

// The isometric view into the largest free corner, with `margin` round it; false if there is no room for one of
// at least `least` times the sheet's scale.
bool placeIsometric(const DrawingModel& model, Sheet& sheet, const QUuid& id, double margin, double least) {
    View* iso = sheet.view(id);
    if (!iso || !iso->projection || iso->projection->box.isEmpty()) {
        return true;
    }
    const View kept = *iso;
    const Box2 box = iso->projection->box;
    std::erase_if(sheet.views, [&id](const View& v) { return v.id == id; });
    const Box2 area = usable(model, sheet);
    bool done = false;
    View placed = kept;
    for (const double s : preferredScales(model.standard)) {
        if (s > sheet.scale * 1.0001 || s < sheet.scale * least) {
            continue;
        }
        // With room below for its scale when that is its own.
        const bool own = std::abs(s - sheet.scale) > 1e-9 * s;
        const double text = styleFor(model.standard).text;
        const double below = own ? kCaptionGap + 1.5 * text : 0.0;
        const double width = std::max(box.width() * s, own ? textWidth(QObject::tr("SCALE %1").arg(scaleText(s)), text) : 0.0);
        const std::optional<P2> at = freePlace(model, sheet, width + 10.0 + 2.0 * margin, box.height() * s + below + 8.0 + 2.0 * margin,
                                               {area.x1 - 0.5 * width, area.y0 + 0.5 * area.height()});
        if (at) {
            placed.scale = own ? std::optional(s) : std::nullopt;
            placed.drawnScale = s;
            placed.at = *at + P2{0.0, 0.5 * below} - box.middle() * s;
            done = true;
            break;
        }
    }
    sheet.views.push_back(placed);
    return done;
}

// Two views that show the same. `x`, `y`: where the first one's axes are in the second (about the middles).
bool sameDrawing(const Projection& a, const Projection& b, P2 x, P2 y) {
    if (a.lines.size() != b.lines.size()) {
        return false;
    }
    const auto turn = [&](P2 p) {
        const P2 q = p - a.box.middle();
        return b.box.middle() + x * q.x + y * q.y;
    };
    const double tol = 1e-4 * std::max({1.0, a.box.width(), a.box.height()});
    std::vector<bool> used(b.lines.size(), false);
    for (const ViewLine& l : a.lines) {
        bool found = false;
        for (size_t i = 0; i < b.lines.size() && !found; ++i) {
            const ViewLine& o = b.lines[i];
            if (used[i] || o.curve.type != l.curve.type || o.hidden() != l.hidden()) {
                continue;
            }
            const P2 from = turn(l.curve.a), to = turn(l.curve.b);
            const bool same = sketch::length(from - o.curve.a) < tol && sketch::length(to - o.curve.b) < tol;
            const bool turned = sketch::length(from - o.curve.b) < tol && sketch::length(to - o.curve.a) < tol;
            if ((same || turned) && sketch::length(turn(l.curve.at(0.5)) - o.curve.at(0.5)) < tol) {
                used[i] = found = true;
            }
        }
        if (!found) {
            return false;
        }
    }
    return true;
}

std::vector<double> scalesFor(const DrawingModel& model, const Sheet& sheet, const View& front) {
    // From the largest at which the front view alone would fill the sheet.
    const Box2 area = usable(model, sheet);
    const Box2& box = front.projection->box;
    const double limit = std::min(area.width() / std::max(box.width(), 1e-6), area.height() / std::max(box.height(), 1e-6));
    std::vector<double> out;
    for (const double s : preferredScales(model.standard)) {
        if (s <= limit) {
            out.push_back(s);
        }
    }
    if (out.empty()) {
        out.push_back(preferredScales(model.standard).back());
    }
    return out;
}

// The size over all of an assembly, where straight edges mark it.
void addOverall(Sheet& sheet, const View& view, bool horizontal, bool vertical, std::vector<QUuid>& added) {
    const Projection& p = *view.projection;
    const double tol = 1e-5 * std::max({1.0, p.box.width(), p.box.height()});
    for (const int d : {0, 1}) {
        if (d == 0 ? !horizontal : !vertical) {
            continue;
        }
        int ends[2] = {-1, -1};
        for (int i = 0; i < static_cast<int>(p.lines.size()); ++i) {
            const ViewLine& l = p.lines[i];
            if (l.edge.IsNull() || l.hidden() || l.curve.type != Curve2::Type::Line) {
                continue;
            }
            const double a = d == 0 ? l.curve.a.x : l.curve.a.y, b = d == 0 ? l.curve.b.x : l.curve.b.y;
            const double lo = d == 0 ? p.box.x0 : p.box.y0, hi = d == 0 ? p.box.x1 : p.box.y1;
            if (std::abs(a - b) < tol) {
                ends[0] = std::abs(a - lo) < tol ? i : ends[0];
                ends[1] = std::abs(a - hi) < tol ? i : ends[1];
            }
        }
        if (ends[0] >= 0 && ends[1] >= 0) {
            Annotation n;
            n.type = AnnotationType::Dimension;
            n.dimension = d == 0 ? DimensionType::Horizontal : DimensionType::Vertical;
            n.view = view.id;
            n.anchors = {edgeAnchor(view, p.lines[ends[0]].body, p.lines[ends[0]].edge),
                         edgeAnchor(view, p.lines[ends[1]].body, p.lines[ends[1]].edge)};
            added.push_back(n.id);
            sheet.annotations.push_back(std::move(n));
        }
    }
}

View modelView(const QString& file, Orientation o) {
    View v;
    v.kind = ViewKind::Model;
    v.file = file;
    v.orientation = o;
    v.hiddenLines = o != Orientation::Isometric;
    v.tangentLines = o == Orientation::Isometric;
    return v;
}

View projected(const QUuid& parent, Side side) {
    View v;
    v.kind = ViewKind::Projected;
    v.parent = parent;
    v.side = side;
    v.tangentLines = false;
    return v;
}

void setSheetScale(DrawingModel& model, Sheet& sheet, double scale) {
    sheet.scale = scale;
    refresh(model); // scales and alignment; nothing is projected again
}

} // namespace

std::optional<P2> freePlace(const DrawingModel& model, const Sheet& sheet, double width, double height, P2 wanted) {
    const Box2 area = usable(model, sheet);
    std::vector<Box2> taken{formatOf(model, sheet).title.grown(2.0)};
    for (const View& v : sheet.views) {
        taken.push_back(takenBy(model, sheet, v).grown(3.0));
    }
    for (const Annotation& n : sheet.annotations) {
        if (n.view.isNull() || n.type == AnnotationType::Table) {
            Box2 box;
            for (const Item& item : itemsOf(model, sheet, n)) {
                box.add(item.box());
            }
            taken.push_back(box.grown(3.0));
        }
    }
    std::optional<P2> best;
    double nearest = 1e300;
    const auto consider = [&](double x, double y) {
        Box2 box;
        box.add(P2{x - 0.5 * width, y - 0.5 * height});
        box.add(P2{x + 0.5 * width, y + 0.5 * height});
        const double d = sketch::length(P2{x, y} - wanted);
        if (d < nearest && area.grown(0.01).contains(box) &&
            std::none_of(taken.begin(), taken.end(), [&box](const Box2& t) { return t.overlaps(box, -0.01); })) {
            nearest = d;
            best = P2{x, y};
        }
    };
    for (double y = area.y0 + 0.5 * height; y <= area.y1 - 0.5 * height + 1e-6; y += 4.0) {
        for (double x = area.x1 - 0.5 * width; x >= area.x0 + 0.5 * width - 1e-6; x -= 4.0) {
            consider(x, y);
        }
    }
    consider(area.x1 - 0.5 * width, area.y1 - 0.5 * height); // the far corner, whatever the grid
    return best;
}

namespace {

Box2 sizeOf(const DrawingModel& model, const Sheet& sheet, const Annotation& table) {
    const std::vector<QStringList> rows = tableRows(model, sheet, table);
    Box2 b;
    b.add(P2{0.0, 0.0});
    double width = 0.0;
    for (const double c : tableColumns(rows, table, 2.5)) {
        width += c;
    }
    b.add(P2{width, tableRowHeight(2.5) * static_cast<double>(rows.size())});
    return b;
}

// Where a bill of materials' upper left corner goes: on top of the title block, else in the upper right corner.
P2 cornerFor(const DrawingModel& model, const Sheet& sheet, const Annotation& table) {
    const Box2 size = sizeOf(model, sheet, table);
    const SheetFormat format = formatOf(model, sheet);
    const bool below = !format.title.isEmpty() && format.title.y1 + size.height() <= format.area.y1;
    return {format.area.x1 - size.width(), below ? format.title.y1 + size.height() : format.area.y1};
}

} // namespace

namespace {

// In its corner, else wherever there is room.
QUuid placeTable(DrawingModel& model, Sheet& sheet, Annotation table) {
    const Box2 size = sizeOf(model, sheet, table);
    const P2 half{0.5 * size.width(), -0.5 * size.height()};
    table.place = cornerFor(model, sheet, table);
    const Box2 there = size.moved(table.place - P2{0.0, size.height()});
    if (std::any_of(sheet.views.begin(), sheet.views.end(),
                    [&](const View& v) { return takenBy(model, sheet, v).overlaps(there); })) {
        if (const std::optional<P2> middle = freePlace(model, sheet, size.width(), size.height(), table.place + half)) {
            table.place = *middle - half;
        }
    }
    sheet.annotations.push_back(std::move(table));
    return sheet.annotations.back().id;
}

} // namespace

QUuid addBom(DrawingModel& model, Sheet& sheet, const QUuid& id, assembly::BomKind kind) {
    const View* view = sheet.view(id);
    if (!view || (!view->assembly && (!view->part || doc::cutList(*view->part).empty()))) {
        return {};
    }
    Annotation table;
    table.type = AnnotationType::Table;
    table.view = id;
    table.bom = true;
    table.bomKind = kind;
    return placeTable(model, sheet, std::move(table));
}

QUuid addHoleTable(DrawingModel& model, Sheet& sheet, const QUuid& id) {
    const View* view = sheet.view(id);
    if (!view) {
        return {};
    }
    Annotation table;
    table.type = AnnotationType::Table;
    table.view = id;
    table.bom = false;
    table.holes = true;
    followHoles(model, *view, table);
    if (!table.holeList || table.holeList->tags.empty()) {
        return {};
    }
    return placeTable(model, sheet, std::move(table));
}

std::vector<QUuid> autoBalloons(DrawingModel& model, Sheet& sheet, const QUuid& id) {
    std::vector<QUuid> added;
    const View* view = sheet.view(id);
    if (!view || !view->assembly || !view->projection) {
        return added;
    }
    const assembly::BomKind kind = bomKindOn(model, sheet, *view);
    std::set<int> done;
    for (const Annotation& n : sheet.annotations) {
        if (n.type == AnnotationType::Balloon && n.view == id) {
            done.insert(itemNumber(model, sheet, *view, n.component, &n.anchors[0]));
        }
    }
    const Projection& p = *view->projection;
    std::vector<std::vector<QUuid>> paths;
    std::vector<const kernel::Stock*> stocks(p.bodies.size());
    for (int b = 0; b < static_cast<int>(p.bodies.size()); ++b) {
        paths.push_back(componentPathOf(*view, b));
        if (!p.bodies[b].faces.empty()) {
            stocks[b] = stockAt(*view, paths.back(), p.bodies[b].faces.front().second);
        }
    }
    for (const assembly::BomItem& item : assembly::billOfMaterials(*view->assembly, kind, false)) {
        if (done.contains(item.number)) {
            continue;
        }
        // The line furthest out: the leader then stays short and crosses little.
        int best = -1;
        double farthest = -1.0;
        for (int i = 0; i < static_cast<int>(p.lines.size()); ++i) {
            const ViewLine& l = p.lines[i];
            if (l.hidden() || (l.edge.IsNull() && l.face.IsNull()) || l.body < 0 || l.kind == LineKind::Tangent ||
                !isItemAt(item, paths[l.body], stocks[l.body])) {
                continue;
            }
            const double d = sketch::length(l.curve.at(0.5) - p.box.middle()) + 0.2 * l.curve.length();
            if (d > farthest) {
                farthest = d;
                best = i;
            }
        }
        if (best < 0) {
            continue; // out of sight in this view
        }
        Annotation n;
        n.type = AnnotationType::Balloon;
        n.view = id;
        n.anchors[0] = anchorFor(*view, best).value_or(Anchor{});
        n.component = paths[p.lines[best].body].front();
        added.push_back(n.id);
        sheet.annotations.push_back(std::move(n));
    }
    resolveAnnotations(model, sheet);
    arrangeBalloons(model, sheet, id, added);
    return added;
}

bool threeViews(DrawingModel& model, Sheet& sheet, const QString& file, assembly::PartCache& cache, QString* error) {
    AutoDrawingOptions options;
    options.paper = sheet.paper;
    options.front = Orientation::Front;
    options.section = options.isometric = options.dimensions = options.notes = false;
    return autoDrawing(model, sheet, file, cache, options, error);
}

bool autoDrawing(DrawingModel& model, Sheet& sheet, const QString& file, assembly::PartCache& cache,
                 const AutoDrawingOptions& options, QString* error) {
    const auto started = std::chrono::steady_clock::now();
    const assembly::PartCache::Entry entry = cache.get(file);
    const auto fail = [error](const QString& why) {
        if (error) {
            *error = why;
        }
        return false;
    };
    if (!entry.part) {
        return fail(entry.error);
    }
    if (visibleBodies(*entry.part).empty()) {
        return fail(QObject::tr("The model has no visible bodies to draw."));
    }
    const bool assembly = entry.assembly != nullptr;
    const PartStudy study = assembly ? PartStudy{} : PartStudy::of(*entry.part);
    const auto& features = entry.part->features;
    const bool board = !assembly && !features.empty() && std::ranges::all_of(features, [](const doc::Feature& f) { return f.board != nullptr; });
    const bool crowded = assembly || board; // too much behind one another to read hidden lines

    Front front;
    if (options.front) {
        front.orientation = *options.front;
    } else if (!assembly && !board) { // of a board always its top, as in the layout
        front = chooseFront(*entry.part, study);
    }
    Layout layout;
    layout.below = model.firstAngle;
    for (const Annotation& n : sheet.annotations) {
        layout.kept.push_back(n.id);
    }
    View base = modelView(file, front.orientation);
    base.turns = front.turns;
    base.tangentLines = false;
    if (crowded) {
        base.hiddenLines = false;
    }
    layout.front = addView(model, sheet, std::move(base));
    View across = projected(layout.front, model.firstAngle ? Side::Below : Side::Above);
    View beside = projected(layout.front, Side::Right);
    across.hiddenLines = beside.hiddenLines = !crowded;
    layout.across = addView(model, sheet, std::move(across));
    layout.beside = addView(model, sheet, std::move(beside));
    if (options.isometric) {
        layout.iso = addView(model, sheet, modelView(file, Orientation::Isometric));
    }
    rebuild(model, cache);
    struct Cutting {
        QUuid id;
        P2 from, to;
    } cutting;
    const auto drop = [&](QUuid& id) {
        removeItems(model, {id});
        id = {};
    };
    if (options.section && !crowded) {
        if (const std::optional<Cut> cut = chooseCut(sheet, *sheet.view(layout.front), study, model.firstAngle)) {
            View section;
            section.kind = ViewKind::Section;
            section.parent = layout.front;
            section.from = cut->from;
            section.to = cut->to;
            section.label = nextLabel(model);
            cutting = {section.id, section.from, section.to};
            section.hiddenLines = section.tangentLines = false;
            // In the place of the view it lines up with.
            QUuid& replaced = cut->side == Side::Right ? layout.beside : layout.across;
            drop(replaced);
            replaced = addView(model, sheet, std::move(section));
            refresh(model);
        }
    }
    // A shaft looks the same from above, a disc's edge from all round: one view is enough.
    const auto repeats = [&sheet](const QUuid& id, const QUuid& other) {
        const View *v = sheet.view(id), *o = sheet.view(other);
        if (!v || !o || v->kind != ViewKind::Projected || !v->projection || !o->projection) {
            return false;
        }
        const P2 axes[4] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
        for (int i = 0; i < 4; ++i) {
            if (sameDrawing(*v->projection, *o->projection, axes[i], axes[(i + 1) % 4]) ||
                sameDrawing(*v->projection, *o->projection, axes[i], axes[(i + 3) % 4])) {
                return true;
            }
        }
        return false;
    };
    if (!assembly && options.dimensions) {
        for (QUuid* id : {&layout.across, &layout.beside}) {
            bool along[3] = {}; // what the other views show: a cube needs two although they look the same
            for (const QUuid& other : {layout.front, id == &layout.across ? layout.beside : layout.across}) {
                const View* v = sheet.view(other);
                if (const std::optional<SquareView> square = v ? squareView(*v) : std::nullopt) {
                    along[square->axis[0]] = along[square->axis[1]] = true;
                }
            }
            if (along[0] && along[1] && along[2] &&
                (repeats(*id, layout.front) || (id == &layout.beside && repeats(*id, layout.across)))) {
                drop(*id);
            }
        }
    }
    std::vector<QUuid> added;
    QUuid holes;
    // Many different holes: a table of them, instead of leaders and chains across each other. In a circuit board that would list
    // those for the leads of its parts too, hundreds of them.
    if (options.dimensions && !assembly && std::ranges::none_of(study.rounds, &Round::lead)) {
        for (const QUuid& id : {layout.front, layout.across, layout.beside}) {
            const View* v = sheet.view(id);
            if (holes.isNull() && v && wantsHoleTable(*v, holesIn(model, *v, study))) {
                holes = addHoleTable(model, sheet, id);
            }
        }
    }
    if (options.dimensions) {
        if (assembly) {
            addOverall(sheet, *sheet.view(layout.front), true, true, added);
            if (const View* v = sheet.view(layout.across)) {
                addOverall(sheet, *v, false, true, added);
            }
            resolveAnnotations(model, sheet);
        } else {
            AutoDimensionOptions dimensioning;
            dimensioning.notes = options.notes;
            dimensioning.arrange = false;
            added = autoDimension(model, sheet, dimensioning);
        }
    }

    // The largest scale at which all of it fits, on the smallest sheet that still shows it well.
    std::vector<Paper> papers;
    if (options.paper) {
        papers = {*options.paper};
    } else if (sheet.format || !layout.kept.empty()) {
        papers = {sheet.paper}; // its border and what is written on it already are placed for that size
    } else if (model.standard == DraftingStandard::Iso) {
        papers = {Paper::A4, Paper::A3, Paper::A2};
    } else {
        papers = {Paper::AnsiA, Paper::AnsiB, Paper::AnsiC};
    }
    const bool balloons = assembly && options.dimensions;
    const QUuid table = balloons ? addBom(model, sheet, layout.front) : holes;
    struct Try {
        Paper paper;
        double scale;
        double trouble;
        Sheet sheet;
    };
    std::optional<Try> best;
    const auto attempt = [&](Paper paper) {
        sheet.paper = paper;
        int tries = 0;
        // A larger sheet to show it full size, not to fill it.
        const double limit = best && best->trouble < 250.0 ? 1.0 + 1e-9 : 1e9;
        for (const double scale : scalesFor(model, sheet, *sheet.view(layout.front))) {
            if (scale > limit) {
                continue;
            }
            if (View* section = sheet.view(cutting.id)) { // a try before this one made its line longer
                section->from = cutting.from;
                section->to = cutting.to;
            }
            setSheetScale(model, sheet, scale);
            if (Annotation* t = sheet.annotation(table)) { // in its corner; the views keep clear of it
                t->place = cornerFor(model, sheet, *t);
            }
            for (const QUuid& id : {layout.front, layout.across, layout.beside}) {
                arrangeLinear(model, sheet, id, added);
            }
            // An assembly's isometric view says what is where: its parts must be told apart.
            const auto roomToTell = [&] { return placeIsometric(model, sheet, layout.iso, 18.0, 0.45); };
            const bool telling = balloons && !layout.iso.isNull();
            if (!(telling && place(model, sheet, layout, roomToTell)) && !place(model, sheet, layout)) {
                continue;
            }
            refresh(model);
            if (!layout.iso.isNull() && !(telling ? roomToTell() : placeIsometric(model, sheet, layout.iso, 0.0, 0.15)) &&
                scale > preferredScales(model.standard).back()) {
                continue;
            }
            refresh(model);
            const double trouble = arrangeLeaders(model, sheet, added);
            const bool clear = trouble < 250.0 && best && best->trouble < 250.0;
            if (!best || trouble < best->trouble - 100.0 || (clear && scale > best->scale * 1.001)) {
                best = Try{paper, scale, trouble, sheet};
            }
            if (trouble < 250.0 || ++tries >= 3) { // nothing covers anything, or it does not get better
                return;
            }
        }
    };
    const auto attemptAll = [&] {
        for (const Paper paper : papers) {
            attempt(paper);
            // Parts are shown full size or larger where a common sheet allows it.
            const bool good = best && best->trouble < 250.0 && best->scale >= (paper == Paper::A4 || paper == Paper::AnsiA ? 1.0 : 0.2);
            if (good) {
                break;
            }
        }
    };
    attemptAll();
    if (!best && !layout.kept.empty()) { // no room beside what was there
        layout.kept.clear();
        attemptAll();
    }
    if (best) {
        const QUuid id = sheet.id;
        sheet = best->sheet;
        sheet.id = id;
        refresh(model);
    } else { // nothing fits: the smallest scale, in the middle
        sheet.paper = papers.back();
        setSheetScale(model, sheet, preferredScales(model.standard).back());
        sheet.view(layout.front)->at = usable(model, sheet).middle();
        refresh(model);
    }
    if (balloons) {
        autoBalloons(model, sheet, layout.iso.isNull() ? layout.front : layout.iso);
    }
    spdlog::info("auto drawing: {} ({} views, {} annotations, scale {}) in {} ms", file.toStdString(), sheet.views.size(),
                 sheet.annotations.size(), scaleText(sheet.scale).toStdString(),
                 std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count());
    return true;
}

} // namespace bl::drawing
