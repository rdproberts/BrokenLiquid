#include "drawing/Annotations.h"
#include "drawing/HarnessView.h"
#include "drawing/HarnessArrange.h"
#include "drawing/HoleTable.h"

#include "doc/HoleTables.h"
#include "doc/Rebuild.h"
#include "doc/Weld.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepGProp.hxx>
#include <BRep_Tool.hxx>
#include <GCPnts_AbscissaPoint.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <gp_Circ.hxx>
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>

#include <QFileInfo>
#include <QObject>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bl::drawing {
namespace {

constexpr double kPi = std::numbers::pi;

P2 unit(double angle) { return {std::cos(angle), std::sin(angle)}; }
double angleOf(P2 d) { return std::atan2(d.y, d.x); }
P2 mid(P2 a, P2 b) { return (a + b) * 0.5; }

std::vector<const kernel::NamedShape*> bodiesOf(const View& view) {
    std::vector<const kernel::NamedShape*> out;
    if (view.projection) {
        for (const kernel::NamedShape& b : view.projection->bodies) {
            out.push_back(&b);
        }
    }
    return out;
}

void setPoint(AnchorGeometry& g, const View& view, const gp_Pnt& p) {
    g.point3 = p;
    g.point = view.axes.project(p);
}

void describeEdge(AnchorGeometry& g, const View& view, const TopoDS_Edge& edge, const Anchor& anchor) {
    const BRepAdaptor_Curve c(edge);
    const gp_Pnt first = c.Value(c.FirstParameter()), last = c.Value(c.LastParameter());
    switch (anchor.at) {
    case Anchor::At::Start:
    case Anchor::At::End: {
        const gp_Pnt hint(anchor.hint[0], anchor.hint[1], anchor.hint[2]);
        setPoint(g, view, hint.Distance(first) <= hint.Distance(last) ? first : last);
        return;
    }
    case Anchor::At::Middle: setPoint(g, view, c.Value(0.5 * (c.FirstParameter() + c.LastParameter()))); return;
    case Anchor::At::Centre:
        if (c.GetType() == GeomAbs_Circle) {
            setPoint(g, view, c.Circle().Location());
            g.center = *g.point;
            g.radius = c.Circle().Radius();
            return;
        }
        g.status = kernel::RefStatus::Missing;
        return;
    case Anchor::At::Whole: break;
    }
    if (c.GetType() == GeomAbs_Line) {
        g.length = first.Distance(last);
    }
    const Box2 box = view.projection->box;
    const double deflection = 2.5e-5 * std::max(1.0, std::max(box.width(), box.height()));
    g.curve = projectEdge(edge, view.axes, deflection);
    if (!g.curve) {
        setPoint(g, view, first); // seen end on
    }
    if (c.GetType() == GeomAbs_Circle) {
        const gp_Circ circle = c.Circle();
        g.round = true;
        g.radius = circle.Radius();
        g.center = view.axes.project(circle.Location());
        g.point3 = circle.Location();
        const P2 axis = view.axes.project(circle.Axis().Direction());
        if (sketch::length(axis) > 1e-6) {
            g.across = true;
            g.axis = sketch::normalized(axis);
        }
    }
}

void describeFace(AnchorGeometry& g, const View& view, const TopoDS_Face& face) {
    const BRepAdaptor_Surface s(face);
    if (s.GetType() == GeomAbs_Cone) { // its outline, on one side
        const gp_Cone cone = s.Cone();
        const P2 along = view.axes.project(cone.Axis().Direction());
        if (sketch::length(along) < 1.0 - 1e-6) {
            g.status = kernel::RefStatus::Missing;
            return;
        }
        P2 side = sketch::perpendicular(along);
        if (side.y < -1e-9 || (std::abs(side.y) <= 1e-9 && side.x < 0.0)) {
            side = side * -1.0;
        }
        const P2 base = view.axes.project(cone.Location());
        const auto at = [&](double v) {
            return base + along * (v * std::cos(cone.SemiAngle())) +
                   side * std::abs(cone.RefRadius() + v * std::sin(cone.SemiAngle()));
        };
        g.curve = Curve2::line(at(s.FirstVParameter()), at(s.LastVParameter()));
        g.axis = along;
        return;
    }
    if (s.GetType() != GeomAbs_Cylinder) {
        g.status = kernel::RefStatus::Missing;
        return;
    }
    const gp_Cylinder cylinder = s.Cylinder();
    g.round = true;
    g.radius = cylinder.Radius();
    const gp_Ax1 axis = cylinder.Axis();
    const gp_Pnt a = axis.Location().Translated(gp_Vec(axis.Direction()) * s.FirstVParameter());
    const gp_Pnt b = axis.Location().Translated(gp_Vec(axis.Direction()) * s.LastVParameter());
    g.center = view.axes.project(a);
    g.point3 = a;
    const P2 along = view.axes.project(axis.Direction());
    if (sketch::length(along) > 1e-6) {
        g.across = true;
        g.axis = sketch::normalized(along);
        g.curve = Curve2::line(g.center, view.axes.project(b));
    } else {
        g.curve = Curve2::circle(g.center, g.radius);
    }
}

template <typename Of>
void addSeen(AnchorGeometry& g, const View& view, Of of) {
    for (const ViewLine& l : view.projection->lines) {
        if (!l.hidden() && of(l)) {
            g.seen.push_back(l.curve);
        }
    }
}

void describeSketch(AnchorGeometry& g, const View& view, const Anchor& anchor) {
    const doc::SketchFeature* s = view.part ? view.part->sketch(anchor.sketch) : nullptr;
    if (!s) {
        return;
    }
    const auto lift = [s](P2 p) {
        return gp_Pnt(s->plane.Location().XYZ() + s->plane.XDirection().XYZ() * p.x + s->plane.YDirection().XYZ() * p.y);
    };
    if (anchor.kind == Anchor::Kind::SketchPoint) {
        if (s->sketch.point(anchor.entity)) {
            g.status = kernel::RefStatus::Exact;
            setPoint(g, view, lift(sketch::pointOf(s->sketch, anchor.entity)));
        }
        return;
    }
    const sketch::Curve* c = s->sketch.curve(anchor.entity);
    if (!c) {
        return;
    }
    g.status = kernel::RefStatus::Exact;
    if (c->type == sketch::CurveType::Line) {
        const gp_Pnt a = lift(sketch::pointOf(s->sketch, c->p1)), b = lift(sketch::pointOf(s->sketch, c->p2));
        const P2 p = view.axes.project(a), q = view.axes.project(b);
        g.length = a.Distance(b);
        if (sketch::length(q - p) > 1e-7) {
            g.curve = Curve2::line(p, q);
        } else {
            setPoint(g, view, a);
        }
        return;
    }
    if (sketch::isFreeform(*c)) { // no size of its own to show: its middle, as a point
        setPoint(g, view, lift(sketch::midpointOf(s->sketch, *c)));
        return;
    }
    const gp_Pnt center = lift(sketch::centerOf(s->sketch, *c));
    g.round = true;
    g.radius = sketch::radiusOf(s->sketch, *c);
    g.center = view.axes.project(center);
    g.point3 = center;
    const P2 axis = view.axes.project(s->plane.Direction());
    if (sketch::length(axis) > 1e-6) {
        g.across = true;
        g.axis = sketch::normalized(axis);
        const P2 side = sketch::perpendicular(g.axis) * g.radius;
        g.curve = Curve2::line(g.center - side, g.center + side);
    } else if (c->type == sketch::CurveType::Arc) {
        const P2 p = view.axes.project(lift(sketch::pointOf(s->sketch, c->p1)));
        const P2 q = view.axes.project(lift(sketch::pointOf(s->sketch, c->p2)));
        const bool same = s->plane.Direction().Dot(view.axes.normal) > 0.0; // else it runs the other way round
        g.curve = Curve2::arc(g.center, g.radius, angleOf((same ? p : q) - g.center), sketch::arcSweep(s->sketch, *c));
    } else {
        g.curve = Curve2::circle(g.center, g.radius);
    }
}

} // namespace

// --- Anchors ---------------------------------------------------------------------------------------------

P2 AnchorGeometry::nearest(P2 from) const {
    if (point) {
        return *point;
    }
    if (round && !across) {
        return center;
    }
    if (curve) {
        return sketch::length(curve->a - from) <= sketch::length(curve->b - from) ? curve->a : curve->b;
    }
    return center;
}

AnchorGeometry geometryOf(const View& view, const Anchor& anchor) {
    AnchorGeometry g;
    if (!view.projection) {
        return g;
    }
    try {
        switch (anchor.kind) {
        case Anchor::Kind::None: break;
        case Anchor::Kind::Harness:
            if (view.picture) {
                if (anchor.harnessLine.starts_with("centre/")) {
                    auto it = view.picture->nodes.find(anchor.harnessLine.substr(7));
                    if (it == view.picture->nodes.end()) break;
                    g.status = kernel::RefStatus::Exact;
                    g.point = it->second.at;
                    break;
                }
                const auto& names = view.picture->lines;
                auto it = std::ranges::find(names, anchor.harnessLine, &HarnessPicture::Line::name);
                if (it == names.end()) break;
                const auto& c = view.projection->lines[it - names.begin()].curve;
                g.status = kernel::RefStatus::Exact;
                g.curve = c;
                g.seen.push_back(c);
                g.length = it->length > 0 ? it->length : sketch::length(c.b - c.a);
                if (anchor.at == Anchor::At::Start) g.point = c.a;
                if (anchor.at == Anchor::At::End) g.point = c.b;
                if (anchor.at == Anchor::At::Middle) g.point = (c.a + c.b) * .5;
            }
            break;
        case Anchor::Kind::Edge: {
            const kernel::ResolvedEdge r = kernel::resolveEdge(bodiesOf(view), anchor.edge);
            g.status = r.status;
            if (g.found()) {
                describeEdge(g, view, r.edge, anchor);
                addSeen(g, view, [&r](const ViewLine& l) { return !l.edge.IsNull() && l.edge.IsSame(r.edge); });
            }
            break;
        }
        case Anchor::Kind::Face: {
            const kernel::Resolved r = kernel::resolve(bodiesOf(view), anchor.face);
            g.status = r.status;
            if (g.found()) {
                describeFace(g, view, r.face);
                addSeen(g, view, [&r](const ViewLine& l) { return !l.face.IsNull() && l.face.IsSame(r.face); });
            }
            break;
        }
        case Anchor::Kind::SketchPoint:
        case Anchor::Kind::SketchCurve: describeSketch(g, view, anchor); break;
        }
    } catch (const Standard_Failure&) {
        g.status = kernel::RefStatus::Missing;
    }
    return g;
}

Anchor edgeAnchor(const View& view, int body, const TopoDS_Edge& edge, Anchor::At at) {
    Anchor a;
    a.kind = Anchor::Kind::Edge;
    a.edge = kernel::edgeReferenceTo(view.projection->bodies[body], edge);
    a.at = at;
    return a;
}

std::optional<Anchor> anchorFor(const View& view, int line, std::optional<P2> near, double reach) {
    if (!view.projection || line < 0 || line >= static_cast<int>(view.projection->lines.size())) {
        return std::nullopt;
    }
    const ViewLine& l = view.projection->lines[line];
    if (view.picture) {
        Anchor a;
        a.kind = Anchor::Kind::Harness;
        a.harnessLine = view.picture->lines.at(line).name;
        if (near && sketch::length(l.curve.a - *near) <= reach) a.at = Anchor::At::Start;
        else if (near && sketch::length(l.curve.b - *near) <= reach) a.at = Anchor::At::End;
        return a;
    }
    if (!l.face.IsNull()) {
        Anchor a;
        a.kind = Anchor::Kind::Face;
        a.face = kernel::referenceTo(view.projection->bodies[l.body], l.face);
        return a;
    }
    if (l.edge.IsNull()) {
        return std::nullopt;
    }
    Anchor a = edgeAnchor(view, l.body, l.edge);
    if (near) {
        const BRepAdaptor_Curve c(l.edge);
        const gp_Pnt ends[2] = {c.Value(c.FirstParameter()), c.Value(c.LastParameter())};
        if (ends[0].Distance(ends[1]) > 1e-7) {
            for (int i = 0; i < 2; ++i) {
                if (sketch::length(view.axes.project(ends[i]) - *near) <= reach) {
                    a.at = i == 0 ? Anchor::At::Start : Anchor::At::End;
                    a.hint = {ends[i].X(), ends[i].Y(), ends[i].Z()};
                    break;
                }
            }
        }
    }
    return a;
}

namespace {

struct Found {
    const View* view = nullptr;
    const AnchorGeometry* a = nullptr; // null: nothing there
    const AnchorGeometry* b = nullptr;
};

Found foundOf(const Sheet& sheet, const Annotation& n) {
    Found f;
    f.view = sheet.view(n.view);
    const auto usable = [](const std::shared_ptr<const AnchorGeometry>& g) { return g && g->found() ? g.get() : nullptr; };
    f.a = usable(n.geometry[0]);
    f.b = usable(n.geometry[1]);
    return f;
}

bool isLine(const AnchorGeometry& g) { return !g.point && !g.round && g.curve && g.curve->type == Curve2::Type::Line; }
P2 directionOf(const AnchorGeometry& g) { return sketch::normalized(g.curve->b - g.curve->a); }

// The two points a linear dimension runs between, its direction, and the length it states (view
// coordinates, model mm). `text`: where its text is, which decides between an edge's ends.
struct Span {
    P2 a, b, along;
    double value = 0.0;
};

std::optional<Span> spanOf(const View& view, const Annotation& n, const AnchorGeometry& a, const AnchorGeometry* b, P2 text) {
    Span s;
    const auto pick = [&](const AnchorGeometry& g, P2 along) -> P2 {
        // Edges at right angles to the dimension: the end nearer to it; others: the nearer end too.
        if (g.point || (g.round && !g.across) || !g.curve) {
            return g.nearest(text);
        }
        if (g.round) {
            return segmentDistance(text, g.curve->a, g.curve->b) >= 0.0 ? g.nearest(text) : g.center;
        }
        const P2 across = sketch::perpendicular(along);
        const double side = sketch::dot(text - g.curve->a, across) >= 0.0 ? 1.0 : -1.0;
        return side * sketch::dot(g.curve->a, across) >= side * sketch::dot(g.curve->b, across) ? g.curve->a : g.curve->b;
    };
    if (!b) { // an edge's own length
        if (!a.curve || a.round) {
            return std::nullopt;
        }
        s.a = a.curve->a;
        s.b = a.curve->b;
    }
    switch (n.dimension) {
    case DimensionType::Horizontal:
    case DimensionType::OrdinateX: s.along = {1, 0}; break;
    case DimensionType::Vertical:
    case DimensionType::OrdinateY: s.along = {0, 1}; break;
    case DimensionType::Aligned:
        if (!b) {
            s.along = sketch::normalized(s.b - s.a);
        } else if (isLine(a)) { // at right angles to an edge
            s.along = sketch::perpendicular(directionOf(a));
        } else if (isLine(*b)) {
            s.along = sketch::perpendicular(directionOf(*b));
        } else {
            const P2 d = b->nearest(text) - a.nearest(text);
            if (sketch::length(d) < 1e-9) {
                return std::nullopt;
            }
            s.along = sketch::normalized(d);
        }
        break;
    default: return std::nullopt;
    }
    if (b) {
        s.a = pick(a, s.along);
        s.b = pick(*b, s.along);
    }
    s.value = std::abs(sketch::dot(s.b - s.a, s.along));
    if (n.dimension == DimensionType::Aligned) {
        // Seen at an angle (an isometric view), the true length.
        if (view.picture && b && n.anchors[0].harnessLine.starts_with("centre/") &&
            n.anchors[1].harnessLine.starts_with("centre/")) {
            auto length = harnessDistance(*view.picture, n.anchors[0].harnessLine.substr(7), n.anchors[1].harnessLine.substr(7));
            if (!length) return std::nullopt;
            s.value = *length;
        } else if (!b && a.length > 0.0) {
            s.value = a.length;
        } else if (b && a.point3 && b->point3 && !isLine(a) && !isLine(*b)) {
            s.value = a.point3->Distance(*b->point3);
            const double seen = sketch::length(s.b - s.a);
            const auto straight = [](double x) { return std::abs(x) < 1e-6 || std::abs(x) > 1.0 - 1e-6; };
            const gp_Dir& d = view.axes.normal;
            if (straight(d.X()) && straight(d.Y()) && straight(d.Z())) {
                s.value = seen;
            }
        }
    }
    return s;
}

// A sloped line as a chamfer: how far it goes along the axis (a cone's, else the sheet's X) and the
// angle it makes with it.
std::optional<std::pair<double, double>> chamferOf(const AnchorGeometry& g) {
    if (!isLine(g)) {
        return std::nullopt;
    }
    const P2 d = g.curve->b - g.curve->a;
    const P2 axis = sketch::length(g.axis) > 0.5 ? g.axis : P2{1.0, 0.0};
    const double along = std::abs(sketch::dot(d, axis)), across = std::abs(sketch::cross(axis, d));
    if (along < 1e-9 || across < 1e-9) {
        return std::nullopt;
    }
    return std::pair{along, std::atan2(across, along)};
}

// The radius of a Radius or Diameter dimension, in the model.
double roundRadius(const AnchorGeometry& a, const AnchorGeometry* b) {
    if (!b) {
        return a.radius;
    }
    return a.round && !a.across && b->round && !b->across ? sketch::length(b->center - a.center) : 0.0;
}

struct Corner { // an angle dimension
    P2 vertex;
    double from = 0.0, sweep = 0.0; // counter-clockwise
    P2 ends[2];                     // where its sides start, for extension lines
};

std::optional<Corner> cornerOf(const AnchorGeometry& a, const AnchorGeometry& b, P2 text) {
    if (!isLine(a) || !isLine(b)) {
        return std::nullopt;
    }
    const P2 u = directionOf(a), v = directionOf(b);
    const double d = sketch::cross(u, v);
    if (std::abs(d) < 1e-6) {
        return std::nullopt;
    }
    Corner c;
    c.vertex = a.curve->a + u * (sketch::cross(b.curve->a - a.curve->a, v) / d);
    // Of the four corners two lines make, the one the text is in.
    const P2 t = text - c.vertex;
    const double s = sketch::cross(t, v) / d, w = sketch::cross(u, t) / d; // t = s u + w v
    const P2 p = u * (s >= 0.0 ? 1.0 : -1.0), q = v * (w >= 0.0 ? 1.0 : -1.0);
    const bool ccw = sketch::cross(p, q) > 0.0;
    c.from = angleOf(ccw ? p : q);
    c.sweep = std::acos(std::clamp(sketch::dot(p, q), -1.0, 1.0));
    const auto far = [&c](const AnchorGeometry& g, P2 along) {
        return sketch::dot(g.curve->a - c.vertex, along) >= sketch::dot(g.curve->b - c.vertex, along) ? g.curve->a : g.curve->b;
    };
    c.ends[0] = ccw ? far(a, p) : far(b, q);
    c.ends[1] = ccw ? far(b, q) : far(a, p);
    return c;
}

// Where the text is, in the view's coordinates.
P2 textPlace(const Sheet& sheet, const View& view, const Annotation& n) {
    return view.fromSheet(originOf(sheet, n) + n.place);
}

} // namespace

P2 originOf(const Sheet& sheet, const Annotation& n) {
    const Found f = foundOf(sheet, n);
    if (!f.view) {
        return {0, 0};
    }
    const auto middle = [&f](const AnchorGeometry& g) {
        const P2 p = g.point               ? *g.point
                     : g.round && !g.across ? g.center
                     : g.curve              ? g.curve->at(0.5)
                                            : g.center;
        return f.view->toSheet(p);
    };
    if (!f.a) {
        return f.view->at;
    }
    return f.b ? mid(middle(*f.a), middle(*f.b)) : middle(*f.a);
}

void resolveAnnotations(const DrawingModel& model, Sheet& sheet) {
    for (Annotation& n : sheet.annotations) {
        n.state = AnnotationState::Ok;
        n.message.clear(); // `value` stays as last measured when nothing can be measured any more
        const View* view = sheet.view(n.view);
        const bool anchored = n.anchors[0].kind != Anchor::Kind::None;
        if (n.type == AnnotationType::Note && n.text.contains(QLatin1Char('{'))) {
            static const QRegularExpression value(QStringLiteral(R"(\{[^{}]+\.[^{}]+\})"));
            for (QRegularExpressionMatchIterator it = value.globalMatch(n.text); it.hasNext();) {
                const QString field = it.next().captured();
                if (withFields(field, model, sheet, {}) == QLatin1String("?")) {
                    n.state = AnnotationState::Warning;
                    n.message = QObject::tr("The model has no value %1.").arg(field);
                }
            }
        }
        if (n.holes && view) {
            followHoles(model, *view, n);
            if (n.holeList && n.holeList->tags.empty()) {
                n.state = AnnotationState::Warning;
                n.message = QObject::tr("The view shows no round holes from above. Choose another one.");
            }
        }
        if (!view || !anchored) {
            n.geometry = {};
            n.foundIn.reset();
            if (!n.view.isNull() && !view) {
                n.state = AnnotationState::Dangling;
                n.message = QObject::tr("Its view is gone.");
            }
            continue;
        }
        if (view->part && (n.foundIn != view->projection || n.found != n.anchors || !n.geometry[0])) {
            for (int i = 0; i < 2; ++i) {
                n.geometry[i] = n.anchors[i].kind == Anchor::Kind::None
                                    ? nullptr
                                    : std::make_shared<AnchorGeometry>(geometryOf(*view, n.anchors[i]));
            }
            n.found = n.anchors;
            n.foundIn = view->projection;
        }
        for (int i = 0; i < 2; ++i) {
            if (n.anchors[i].kind == Anchor::Kind::None) {
                continue;
            }
            if (!n.geometry[i] || !n.geometry[i]->found()) {
                n.state = AnnotationState::Dangling;
                n.message = QObject::tr("What it was attached to is gone.");
            } else if (n.geometry[i]->status == kernel::RefStatus::Repaired && n.state == AnnotationState::Ok) {
                n.state = AnnotationState::Warning;
                n.message = QObject::tr("It was attached again to geometry that looks the same. Check it.");
            }
        }
        if (n.type == AnnotationType::HoleCallout && view->part && n.state != AnnotationState::Dangling) {
            n.said = holeText(model, *view, n.anchors[0], n.count);
        }
        if (n.type != AnnotationType::Dimension || n.state == AnnotationState::Dangling) {
            continue;
        }
        const Found f = foundOf(sheet, n);
        const P2 text = textPlace(sheet, *view, n);
        bool fits = false;
        switch (n.dimension) {
        case DimensionType::Radius:
        case DimensionType::Diameter:
            if (const double radius = roundRadius(*f.a, f.b); radius > 1e-9) {
                n.value = radius * (n.dimension == DimensionType::Radius ? 1.0 : 2.0);
                fits = true;
            }
            break;
        case DimensionType::Chamfer:
            if (const auto chamfer = chamferOf(*f.a)) {
                n.value = chamfer->first;
                fits = true;
            }
            break;
        case DimensionType::Angle:
            if (f.b) {
                if (const std::optional<Corner> c = cornerOf(*f.a, *f.b, text)) {
                    n.value = c->sweep;
                    fits = true;
                }
            }
            break;
        default:
            if (const std::optional<Span> s = spanOf(*view, n, *f.a, f.b, text)) {
                n.value = s->value;
                fits = true;
            }
        }
        if (!fits) {
            n.state = AnnotationState::Dangling;
            n.message = QObject::tr("What it is attached to has no such dimension any more.");
        }
    }
}

std::optional<DimensionType> dimensionFor(const View& view, const Anchor& a, const Anchor* b, P2 text) {
    const AnchorGeometry ga = geometryOf(view, a);
    if (!ga.found()) {
        return std::nullopt;
    }
    if (!b) {
        if (ga.round) {
            const bool arc = !ga.across && ga.curve && !ga.curve->isCircle();
            return arc && ga.curve->sweep < kPi + 1e-6 ? DimensionType::Radius : DimensionType::Diameter;
        }
        if (!isLine(ga)) {
            return std::nullopt;
        }
    }
    const AnchorGeometry gb = b ? geometryOf(view, *b) : AnchorGeometry{};
    if (b && !gb.found()) {
        return std::nullopt;
    }
    if (b && isLine(ga) && isLine(gb)) {
        if (std::abs(sketch::cross(directionOf(ga), directionOf(gb))) > 1e-6) {
            return DimensionType::Angle;
        }
        return DimensionType::Aligned;
    }
    if (b && (isLine(ga) || isLine(gb))) {
        return DimensionType::Aligned; // square to the edge
    }
    // Two points: along the way they lie apart, unless the text is put to one side of them.
    const P2 p = b ? ga.nearest(text) : ga.curve->a, q = b ? gb.nearest(text) : ga.curve->b;
    const P2 d = q - p;
    if (std::abs(d.x) < 1e-6) {
        return DimensionType::Vertical;
    }
    if (std::abs(d.y) < 1e-6) {
        return DimensionType::Horizontal;
    }
    Box2 box;
    box.add(p);
    box.add(q);
    const bool withinX = text.x >= box.x0 && text.x <= box.x1, withinY = text.y >= box.y0 && text.y <= box.y1;
    if (withinX && !withinY) {
        return DimensionType::Horizontal;
    }
    if (withinY && !withinX) {
        return DimensionType::Vertical;
    }
    return DimensionType::Aligned;
}

// --- Texts ---------------------------------------------------------------------------------------------

namespace {

QString trimmedZeros(QString s) {
    if (s.contains(QLatin1Char('.'))) {
        while (s.endsWith(QLatin1Char('0'))) {
            s.chop(1);
        }
        if (s.endsWith(QLatin1Char('.'))) {
            s.chop(1);
        }
    }
    return s == QLatin1String("-0") ? QStringLiteral("0") : s;
}

// A dimension's text: the main line, and tolerances stacked behind it.
struct Words {
    QString main, upper, lower;
};

QString signedText(double v, const std::function<QString(double)>& text) {
    if (std::abs(v) < 1e-12) {
        return QStringLiteral("0");
    }
    return (v > 0.0 ? QLatin1Char('+') : QLatin1Char('-')) + text(std::abs(v));
}

Words wordsOf(const DrawingModel& model, const Annotation& n) {
    const bool angle = n.dimension == DimensionType::Angle;
    const std::function<QString(double)> text = [&](double v) {
        return angle ? angleText(v, model, n.decimals) : lengthText(v, model, n.decimals);
    };
    const auto given = [&](double v) { return angle ? v * kPi / 180.0 : v; }; // tolerances of angles are in degrees
    Words w;
    QString symbol;
    if (n.dimension == DimensionType::Radius) {
        symbol = QStringLiteral("R");
    } else if (n.dimension == DimensionType::Diameter) {
        symbol = QStringLiteral("Ø");
    }
    if (n.count > 1) {
        symbol = QStringLiteral("%1× ").arg(n.count) + symbol;
    }
    QString value = n.state == AnnotationState::Dangling && n.value <= 0.0 ? QStringLiteral("?") : text(n.value);
    if (n.dimension == DimensionType::Chamfer && n.geometry[0]) {
        if (const auto chamfer = chamferOf(*n.geometry[0])) {
            value += QStringLiteral(" × ") + angleText(chamfer->second, model);
        }
    }
    const Tolerance& t = n.tolerance;
    switch (t.kind) {
    case Tolerance::Kind::None: break;
    case Tolerance::Kind::Reference:
        value = QLatin1Char('(') + symbol + value + QLatin1Char(')');
        symbol.clear();
        break;
    case Tolerance::Kind::Symmetric: value += QStringLiteral(" ±") + text(given(t.upper)); break;
    case Tolerance::Kind::Deviation:
        w.upper = signedText(given(t.upper), text);
        w.lower = signedText(given(t.lower), text);
        break;
    case Tolerance::Kind::Limits:
        w.upper = text(n.value + given(t.upper));
        w.lower = text(n.value + given(t.lower));
        value.clear();
        break;
    }
    w.main = n.prefix + symbol + value;
    if (!n.text.isEmpty()) {
        w.main = QString(n.text).replace(QStringLiteral("<DIM>"), symbol + value);
        if (!n.text.contains(QStringLiteral("<DIM>"))) {
            w.upper.clear();
            w.lower.clear();
        }
    }
    w.main += n.suffix;
    return w;
}

} // namespace

QString lengthText(double mm, const DrawingModel& model, int decimals) {
    const double v = mm / units::lengthFactor(model.units.system);
    const bool inch = model.units.system == UnitSystem::Inch;
    const int places = decimals >= 0 ? decimals : inch ? 3 : model.units.decimals;
    QString s = QString::number(std::abs(v) < 0.5 * std::pow(10.0, -places) ? 0.0 : v, 'f', places);
    if (inch) { // ".500": no zero before the point, and as many decimals as the tolerance asks for
        if (s.startsWith(QLatin1String("0."))) {
            s.remove(0, 1);
        }
        return s;
    }
    return decimals >= 0 ? s : trimmedZeros(s);
}

QString angleText(double radians, const DrawingModel& model, int decimals) {
    const int places = decimals >= 0 ? decimals : std::min(model.units.angleDecimals, 2);
    const QString s = QString::number(radians * 180.0 / kPi, 'f', places);
    return (decimals >= 0 ? s : trimmedZeros(s)) + QStringLiteral("°");
}

QString textOf(const DrawingModel& model, const Sheet& sheet, const Annotation& n) {
    switch (n.type) {
    case AnnotationType::Dimension: {
        const Words w = wordsOf(model, n);
        return w.upper.isEmpty() ? w.main : w.main + QLatin1Char(' ') + w.upper + QLatin1Char('/') + w.lower;
    }
    case AnnotationType::Note: return withFields(n.text, model, sheet, {});
    case AnnotationType::HoleCallout: {
        const View* view = sheet.view(n.view);
        QString hole = view && view->part ? holeText(model, *view, n.anchors[0], n.count) : QString();
        if (hole.isEmpty() && (!view || !view->part || n.state == AnnotationState::Dangling)) {
            hole = n.said;
        }
        if (hole.isEmpty() && n.geometry[0] && n.geometry[0]->radius > 0.0) {
            hole = (n.count > 1 ? QStringLiteral("%1× ").arg(n.count) : QString()) + QStringLiteral("Ø") +
                   lengthText(2.0 * n.geometry[0]->radius, model, n.decimals);
        }
        return n.prefix + (n.text.isEmpty() ? hole : QString(n.text).replace(QStringLiteral("<DIM>"), hole)) + n.suffix;
    }
    case AnnotationType::Balloon: {
        if (!n.text.isEmpty()) {
            return n.text;
        }
        const View* view = sheet.view(n.view);
        QString length;
        const int number = view ? itemNumber(model, sheet, *view, n.component, &n.anchors[0], &length) : 0;
        if (!length.isEmpty()) {
            return QString::number(number) + QLatin1Char('\n') + length;
        }
        return number > 0 ? QString::number(number) : QStringLiteral("?");
    }
    default: return n.text;
    }
}

namespace {

// The names of the faces an anchor is on, as the model knows them.
std::vector<std::string> namesOf(const Anchor& anchor) {
    if (anchor.kind == Anchor::Kind::Edge) {
        return {anchor.edge.face1, anchor.edge.face2};
    }
    if (anchor.kind == Anchor::Kind::Face) {
        return {anchor.face.name};
    }
    return {};
}

} // namespace

static const doc::Feature* makerOf(const View& view, const Anchor& anchor, doc::FeatureType type) {
    if (!view.part) {
        return nullptr;
    }
    const std::vector<std::string> names = namesOf(anchor);
    for (const doc::Feature& f : view.part->features) {
        if (f.type != type) {
            continue;
        }
        // "<hole>/<point>/Wall", or "<pattern>/<n>/<hole>/..." for copies. A face the hole only cuts
        // through does not carry its name.
        const std::string key = doc::namingKey(f.id) + "/";
        for (const std::string& name : names) {
            const size_t at = name.find(key);
            if (at != std::string::npos && (at == 0 || name[at - 1] == '/')) {
                return &f;
            }
        }
    }
    return nullptr;
}

const doc::Feature* holeOf(const View& view, const Anchor& anchor) { return makerOf(view, anchor, doc::FeatureType::Hole); }
const doc::Feature* threadOf(const View& view, const Anchor& anchor) { return makerOf(view, anchor, doc::FeatureType::Thread); }

QString holeText(const DrawingModel& model, const View& view, const Anchor& anchor, int count) {
    const doc::HoleStandard units = model.units.system == UnitSystem::Inch ? doc::HoleStandard::Inch : doc::HoleStandard::Metric;
    if (const doc::Feature* hole = holeOf(view, anchor)) {
        return doc::holeCallout(hole->hole, count, units);
    }
    const doc::Feature* thread = threadOf(view, anchor);
    return thread ? (count > 1 ? QStringLiteral("%1× ").arg(count) : QString()) + doc::threadCallout(thread->thread, units)
                  : QString();
}

// The components a face is of, as the assembly names it: "<component>|<component inside it>|...|<face>".
static std::vector<QUuid> pathOf(const std::string& name) {
    std::vector<QUuid> path;
    for (size_t from = 0, bar = 0; (bar = name.find('|', from)) != std::string::npos; from = bar + 1) {
        const QUuid id = QUuid::fromString(QString::fromStdString(name.substr(from, bar - from)));
        if (id.isNull()) {
            break;
        }
        path.push_back(id);
    }
    return path;
}

std::vector<QUuid> componentPathOf(const View& view, int body) {
    if (!view.assembly || !view.projection || body < 0 || body >= static_cast<int>(view.projection->bodies.size())) {
        return {};
    }
    for (const auto& [face, name] : view.projection->bodies[body].faces) {
        if (std::vector<QUuid> path = pathOf(name); !path.empty()) {
            return path;
        }
    }
    return {};
}

QUuid componentOf(const View& view, int body) {
    const std::vector<QUuid> path = componentPathOf(view, body);
    return path.empty() ? QUuid() : path.front();
}

const kernel::Stock* stockAt(const View& view, const std::vector<QUuid>& path, const std::string& face) {
    const auto* model = view.assembly.get();
    const assembly::Component* component = nullptr;
    size_t start = 0;
    for (const auto& id : path) {
        component = model ? model->component(id) : nullptr;
        const auto bar = face.find('|', start);
        if (!component || bar == std::string::npos) {
            return nullptr;
        }
        start = bar + 1;
        model = component->assembly.get();
    }
    if (component && component->part) {
        const auto name = face.substr(start);
        for (const auto& body : component->part->bodies) {
            if (body.stock && std::ranges::any_of(body.named.faces, [&](const auto& f) { return f.second == name; })) {
                return body.stock.get();
            }
        }
    }
    return nullptr;
}

bool isItemAt(const assembly::BomItem& item, const std::vector<QUuid>& path, const kernel::Stock* stock) {
    if (item.stock ? !stock || item.stock->section != stock->section : item.rest && stock) {
        return false;
    }
    return std::any_of(item.paths.begin(), item.paths.end(), [&path](const std::vector<QUuid>& p) {
        return p.size() <= path.size() && std::equal(p.begin(), p.end(), path.begin());
    });
}

P2 balloonLengthAt(P2 centre, double radius, P2 tip, double height) {
    return centre + P2{0.0, tip.y < centre.y ? radius + 0.4 * height : -(radius + 1.4 * height)};
}

assembly::BomKind bomKindOn(const DrawingModel& model, const Sheet& sheet, const View& view) {
    const auto tableOn = [&view](const Sheet& s) -> const Annotation* {
        for (const Annotation& n : s.annotations) {
            const View* shown = n.type == AnnotationType::Table && n.bom ? s.view(n.view) : nullptr;
            if (shown && shown->file == view.file) {
                return &n;
            }
        }
        return nullptr;
    };
    if (const Annotation* own = tableOn(sheet)) {
        return own->bomKind;
    }
    for (const Sheet& s : model.sheets) {
        if (const Annotation* other = tableOn(s)) {
            return other->bomKind;
        }
    }
    return assembly::BomKind::TopLevel;
}

int itemNumber(const DrawingModel& model, const Sheet& sheet, const View& view, const QUuid& component,
               const Anchor* on, QString* length) {
    if (length) {
        length->clear();
    }
    if (!view.assembly) {
        return 0;
    }
    std::vector<QUuid> path{component};
    const kernel::Stock* stock = nullptr;
    if (on) {
        for (const std::string& name : namesOf(*on)) {
            if (std::vector<QUuid> named = pathOf(name); !named.empty() && named.front() == component) {
                path = std::move(named);
                stock = stockAt(view, path, name);
                break;
            }
        }
    }
    const std::vector<assembly::BomItem> items = assembly::billOfMaterials(*view.assembly, bomKindOn(model, sheet, view), false);
    const auto number = [&](const assembly::BomItem& item) {
        if (length && item.byLength()) {
            *length = item.quantityText(model.units);
        }
        return item.number;
    };
    for (const auto& item : items) {
        if (isItemAt(item, path, stock)) {
            return number(item);
        }
    }
    for (const auto& item : items) {
        if (std::find(item.components.begin(), item.components.end(), component) != item.components.end()) {
            return number(item);
        }
    }
    return 0;
}

// --- Tables ----------------------------------------------------------------------------------------------

std::vector<QStringList> tableRows(const DrawingModel& model, const Sheet& sheet, const Annotation& table) {
    if (!table.bom) {
        return table.cells;
    }
    std::vector<QStringList> rows{
        {QObject::tr("ITEM"), QObject::tr("PART NUMBER"), QObject::tr("DESCRIPTION"), QObject::tr("MATERIAL"), QObject::tr("QTY")}};
    const View* view = sheet.view(table.view);
    if (view && !view->assembly && view->part) {
        rows = {{QObject::tr("PROFILE"), QObject::tr("LENGTH (mm)"), QObject::tr("END 1 (°)"),
                 QObject::tr("END 2 (°)"), QObject::tr("QTY")}};
        const auto cuts = doc::cutList(*view->part);
        const bool angled = std::any_of(cuts.begin(), cuts.end(), [](const auto& r) { return !r.cuts.isEmpty(); });
        for (const auto& r : cuts) {
            rows.push_back({r.profile, QString::number(r.length, 'f', 2), QString::number(r.angle1, 'f', 2),
                            QString::number(r.angle2, 'f', 2), QString::number(r.count)});
            if (angled) {
                rows.back().push_back(r.cuts.isEmpty() ? QObject::tr("square") : r.cuts);
            }
        }
        if (angled) {
            rows.front().push_back(QObject::tr("CUTS"));
        }
        return rows;
    }
    if (view && view->assembly) {
        const auto items = assembly::billOfMaterials(*view->assembly, table.bomKind, false);
        const bool makers = std::ranges::any_of(items, [](const auto& item) { return !item.maker.isEmpty(); });
        if (makers) {
            rows.front() << QObject::tr("MANUFACTURER");
        }
        const bool lengths = std::ranges::any_of(items, &assembly::BomItem::byLength), onBoards = std::ranges::any_of(items, &assembly::BomItem::onBoard);
        if (lengths) {
            rows.front() << QObject::tr("CUT LENGTHS");
        }
        if (onBoards) {
            rows.front() << QObject::tr("REFERENCES");
        }
        for (const auto& item : items) {
            rows.push_back({QString::number(item.number),
                            item.partNumber.isEmpty() ? QFileInfo(item.file).completeBaseName() : item.partNumber,
                            item.description, item.material, item.quantityText(model.units)});
            if (makers) {
                rows.back() << item.maker;
            }
            if (lengths) {
                rows.back() << item.cutText(model.units);
            }
            if (onBoards) {
                rows.back() << (item.onBoard ? QString(item.note).replace(QLatin1Char('\n'), QStringLiteral("; ")) : QString());
            }
        }
    }
    // Columns nobody filled in take no room.
    for (int column = 3; column >= 2; --column) {
        const bool empty = std::all_of(rows.begin() + 1, rows.end(), [column](const QStringList& r) { return r[column].isEmpty(); });
        if (empty) {
            for (QStringList& r : rows) {
                r.removeAt(column);
            }
        }
    }
    return rows;
}

std::vector<double> tableColumns(const std::vector<QStringList>& rows, const Annotation& table, double textHeight) {
    std::vector<double> widths;
    for (const QStringList& row : rows) {
        widths.resize(std::max<size_t>(widths.size(), row.size()), 10.0);
        for (int c = 0; c < row.size(); ++c) {
            widths[c] = std::max(widths[c], textWidth(row[c], textHeight) + 2.0 * textHeight);
        }
    }
    for (size_t c = 0; c < std::min(widths.size(), table.columns.size()); ++c) {
        widths[c] = std::max(table.columns[c], 3.0);
    }
    return widths;
}

// --- Drawing ------------------------------------------------------------------------------------------------

namespace {

class Pen {
public:
    Pen(const Annotation& n, Layer layer) : m_owner(n.id), m_layer(layer) {}

    void line(P2 a, P2 b) {
        if (sketch::length(b - a) > 1e-9) {
            add(Curve2::line(a, b));
        }
    }
    void curve(const Curve2& c) { add(c); }
    void arrow(P2 tip, P2 towards, double length) {
        const P2 d = sketch::normalized(towards), side = sketch::perpendicular(d) * (length / 6.0);
        const P2 base = tip - d * length;
        add(std::vector<P2>{tip, base + side, base - side});
    }
    void dot(P2 at, double radius) { add(Curve2::circle(at, radius).tessellate(0.05)); }
    void text(P2 at, const QString& words, double height, double angle = 0.0, TextAlign align = TextAlign::Left) {
        if (!words.isEmpty()) {
            add(Label{at, words, height, angle, align, 0.0});
        }
    }
    std::vector<Item> take() { return std::move(m_items); }

private:
    void add(std::variant<Curve2, Label, std::vector<P2>> shape) { m_items.push_back({m_layer, m_owner, -1, std::move(shape)}); }

    QUuid m_owner;
    Layer m_layer;
    std::vector<Item> m_items;
};

double wordsWidth(const Words& w, double height) {
    const double stacked = std::max(textWidth(w.upper, 0.7 * height), textWidth(w.lower, 0.7 * height));
    return textWidth(w.main, height) + (stacked > 0.0 ? stacked + (w.main.isEmpty() ? 0.0 : 0.3 * height) : 0.0);
}

// The words with their middle at `middle` of the baseline, along `angle`.
void drawWords(Pen& pen, const Words& w, P2 middle, double angle, double height) {
    const P2 along = unit(angle), up = sketch::perpendicular(along);
    const P2 start = middle - along * (0.5 * wordsWidth(w, height));
    pen.text(start, w.main, height, angle);
    if (!w.upper.isEmpty() || !w.lower.isEmpty()) {
        const P2 after = start + along * (textWidth(w.main, height) + (w.main.isEmpty() ? 0.0 : 0.3 * height));
        pen.text(after + up * (0.65 * height), w.upper, 0.7 * height, angle);
        pen.text(after - up * (0.35 * height), w.lower, 0.7 * height, angle);
    }
}

// Texts read from the bottom or the right of the sheet.
double readable(double angle) {
    angle = std::remainder(angle, 2.0 * kPi);
    if (angle > 0.5 * kPi + 1e-6) {
        angle -= kPi;
    } else if (angle <= -0.5 * kPi + 1e-6) {
        angle += kPi;
    }
    return angle;
}

// A dimension line through `text` along `along`, between the feet of a and b on it.
void drawLinear(Pen& pen, const Style& style, P2 a, P2 b, P2 along, P2 text, const Words& words, double height) {
    const double ta = sketch::dot(a - text, along), tb = sketch::dot(b - text, along);
    const P2 feet[2] = {text + along * ta, text + along * tb};
    const P2 points[2] = {a, b};
    for (int i = 0; i < 2; ++i) {
        const P2 d = feet[i] - points[i];
        if (const double len = sketch::length(d); len > style.gap) {
            const P2 u = d * (1.0 / len);
            pen.line(points[i] + u * style.gap, feet[i] + u * style.overshoot);
        }
    }
    const double lo = std::min(ta, tb), hi = std::max(ta, tb), space = hi - lo;
    const double angle = style.textOnLine ? 0.0 : readable(angleOf(along));
    const double width = wordsWidth(words, height);
    // How much of the line the text takes up, along it.
    const double takes = style.textOnLine ? (std::abs(along.x) * width + std::abs(along.y) * height + 1.6) : width;
    const bool inside = lo <= -0.5 * takes + 1e-6 && hi >= 0.5 * takes - 1e-6;
    const bool between = lo < 0.0 && hi > 0.0;
    const bool arrowsInside = space >= 2.0 * style.arrow + (style.textOnLine && between ? takes : 1.5);
    const P2 low = text + along * lo, high = text + along * hi;
    if (space < 1e-9) {
        pen.text(text, words.main, height, angle, TextAlign::Centre);
        return;
    }
    pen.arrow(low, arrowsInside ? along * -1.0 : along, style.arrow);
    pen.arrow(high, arrowsInside ? along : along * -1.0, style.arrow);
    double from = arrowsInside ? lo : lo - 2.0 * style.arrow, to = arrowsInside ? hi : hi + 2.0 * style.arrow;
    if (!between && !style.textOnLine) { // beside the arrows: the line runs on under it
        from = std::min(from, -0.5 * takes);
        to = std::max(to, 0.5 * takes);
    }
    if (style.textOnLine) {
        const double gapFrom = -0.5 * takes, gapTo = 0.5 * takes; // the line breaks for the text
        if (between && !inside) {
            from = std::min(from, gapFrom);
            to = std::max(to, gapTo);
        } else if (!between) {
            from = lo > 0.0 ? std::min(from, gapTo) : from;
            to = hi < 0.0 ? std::max(to, gapFrom) : to;
        }
        if (from < gapFrom) {
            pen.line(text + along * from, text + along * std::min(gapFrom, to));
        }
        if (to > gapTo) {
            pen.line(text + along * std::max(gapTo, from), text + along * to);
        }
        drawWords(pen, words, text - P2{0.0, 0.5 * height}, 0.0, height);
    } else {
        pen.line(text + along * from, text + along * to);
        drawWords(pen, words, text + sketch::perpendicular(unit(angle)) * (0.25 * height), angle, height);
    }
}

// A level text beside `at` with a short landing, and a leader from there to `tip`.
void drawLeader(Pen& pen, const Style& style, P2 tip, P2 text, double width, double height, const Words& words) {
    const double side = text.x >= tip.x ? 1.0 : -1.0;
    const P2 landing = {text.x - side * (0.5 * width + 1.0), text.y};
    pen.line(tip, landing);
    pen.arrow(tip, tip - landing, style.arrow);
    if (style.textOnLine) {
        drawWords(pen, words, text - P2{0.0, 0.5 * height}, 0.0, height);
    } else {
        pen.line(landing, {text.x + side * 0.5 * width, text.y});
        drawWords(pen, words, text + P2{0.0, 0.25 * height}, 0.0, height);
    }
}

void drawRound(Pen& pen, const Style& style, const View& view, const Annotation& n, const AnchorGeometry& g,
               const AnchorGeometry* b, P2 text, const Words& words, double height) {
    const double r = roundRadius(g, b) * view.drawnScale;
    if (g.across) { // between the outlines, square to the axis
        const P2 c = view.toSheet(g.center);
        P2 on = c;
        if (g.curve && n.anchors[0].kind == Anchor::Kind::Face) {
            segmentDistance(text, view.toSheet(g.curve->a), view.toSheet(g.curve->b), &on);
        }
        const P2 side = sketch::perpendicular(g.axis);
        drawLinear(pen, style, on - side * r, on + side * r, side, text, words, height);
        return;
    }
    const P2 c = view.toSheet(g.center);
    P2 d = text - c;
    const double width = wordsWidth(words, height);
    const bool inside = sketch::length(d) < r && r > 2.0 * style.arrow;
    if (!inside) { // the leader, not the text, points at the middle
        d.x -= (d.x >= 0.0 ? 1.0 : -1.0) * (0.5 * width + 1.0);
    }
    double angle = sketch::length(d) > 1e-6 ? angleOf(d) : 0.25 * kPi;
    if (!b && g.curve && g.curve->type == Curve2::Type::Arc && !g.curve->isCircle()) { // on the arc itself
        const double at = std::remainder(angle - (g.curve->start + 0.5 * g.curve->sweep), 2.0 * kPi);
        angle = g.curve->start + 0.5 * g.curve->sweep + std::clamp(at, -0.5 * g.curve->sweep, 0.5 * g.curve->sweep);
    }
    const P2 u = unit(angle), tip = c + u * r;
    if (inside) { // from the middle out
        pen.arrow(tip, u, style.arrow);
        if (n.dimension == DimensionType::Diameter) {
            pen.arrow(c - u * r, u * -1.0, style.arrow);
            pen.line(c - u * r, tip);
        } else {
            pen.line(c, tip);
        }
        drawWords(pen, words, text + sketch::perpendicular(unit(readable(angle))) * (0.25 * height), readable(angle), height);
        return;
    }
    drawLeader(pen, style, tip, text, width, height, words);
}

void drawAngle(Pen& pen, const Style& style, const View& view, const Corner& c, P2 text, const Words& words, double height) {
    const P2 v = view.toSheet(c.vertex);
    const double r = std::max(sketch::length(text - v), 2.0 * style.arrow);
    for (int i = 0; i < 2; ++i) {
        const P2 u = unit(c.from + (i == 0 ? 0.0 : c.sweep));
        const double reach = sketch::dot(view.toSheet(c.ends[i]) - v, u);
        if (reach < r - style.gap) {
            pen.line(v + u * (reach + style.gap), v + u * (r + style.overshoot));
        }
    }
    const double head = style.arrow / r;
    const bool inside = c.sweep * r > 2.0 * style.arrow + 1.5;
    const double extra = inside ? 0.0 : 2.0 * head;
    const P2 first = v + unit(c.from) * r, last = v + unit(c.from + c.sweep) * r;
    const double lean = 0.5 * head; // the arrow follows the arc's chord
    pen.arrow(first, sketch::perpendicular(unit(c.from + (inside ? lean : -lean))) * (inside ? -1.0 : 1.0), style.arrow);
    pen.arrow(last, sketch::perpendicular(unit(c.from + c.sweep + (inside ? -lean : lean))) * (inside ? 1.0 : -1.0), style.arrow);
    double from = c.from - extra, to = c.from + c.sweep + extra;
    const double at = c.from + 0.5 * c.sweep + std::remainder(angleOf(text - v) - c.from - 0.5 * c.sweep, 2.0 * kPi);
    from = std::min(from, at);
    to = std::max(to, at);
    if (style.textOnLine) {
        const double half = (0.5 * wordsWidth(words, height) + 1.0) / r;
        if (at - half > from) {
            pen.curve(Curve2::arc(v, r, from, at - half - from));
        }
        if (to > at + half) {
            pen.curve(Curve2::arc(v, r, at + half, to - at - half));
        }
        drawWords(pen, words, text - P2{0.0, 0.5 * height}, 0.0, height);
    } else {
        pen.curve(Curve2::arc(v, r, from, to - from));
        const double angle = readable(at - 0.5 * kPi);
        drawWords(pen, words, text + sketch::perpendicular(unit(angle)) * (0.3 * height), angle, height);
    }
}

void drawDimension(Pen& pen, const DrawingModel& model, const Style& style, const Sheet& sheet, const Annotation& n,
                   const Found& f, double height) {
    const P2 text = originOf(sheet, n) + n.place;
    const P2 inView = f.view->fromSheet(text);
    const Words words = wordsOf(model, n);
    switch (n.dimension) {
    case DimensionType::Radius:
    case DimensionType::Diameter: drawRound(pen, style, *f.view, n, *f.a, f.b, text, words, height); return;
    case DimensionType::Chamfer: {
        const P2 tip = f.view->toSheet(f.a->curve->at(0.5));
        drawLeader(pen, style, tip, text, wordsWidth(words, height), height, words);
        return;
    }
    case DimensionType::Angle:
        if (const std::optional<Corner> c = f.b ? cornerOf(*f.a, *f.b, inView) : std::nullopt) {
            drawAngle(pen, style, *f.view, *c, text, words, height);
        }
        return;
    default: break;
    }
    const std::optional<Span> s = spanOf(*f.view, n, *f.a, f.b, inView);
    if (!s) {
        return;
    }
    const P2 a = f.view->toSheet(s->a), b = f.view->toSheet(s->b);
    if (n.dimension == DimensionType::OrdinateX || n.dimension == DimensionType::OrdinateY) {
        // One line out from the point, jogged to where the text is, with the text at its end.
        const P2 out = sketch::perpendicular(s->along);
        const double reach = sketch::dot(text - b, out), side = reach >= 0.0 ? 1.0 : -1.0;
        const double angle = readable(angleOf(out)), width = wordsWidth(words, height);
        const P2 end = text - out * (side * (0.5 * width + 1.0));
        const P2 start = b + out * (side * style.gap);
        const double shift = sketch::dot(end - b, s->along);
        if (std::abs(shift) < 0.05) {
            pen.line(start, end);
        } else {
            const P2 bend = end - out * (side * 2.0);
            const P2 before = bend - s->along * shift - out * (side * std::min(std::abs(shift), 0.5 * std::abs(reach)));
            pen.line(start, before);
            pen.line(before, bend);
            pen.line(bend, end);
        }
        drawWords(pen, words, text - sketch::perpendicular(unit(angle)) * (0.5 * height), angle, height);
        return;
    }
    drawLinear(pen, style, a, b, s->along, text, words, height);
}

void drawCentreMark(Pen& pen, const View& view, const AnchorGeometry& g) {
    if (g.across) {
        return;
    }
    const P2 c = view.toSheet(g.center);
    const double r = g.radius * view.drawnScale;
    const double reach = r + std::clamp(0.3 * r, 1.0, 3.0);
    pen.line(c - P2{reach, 0}, c + P2{reach, 0});
    pen.line(c - P2{0, reach}, c + P2{0, reach});
}

void drawCentreline(Pen& pen, const View& view, const AnchorGeometry& a, const AnchorGeometry* b) {
    constexpr double beyond = 3.0;
    P2 p, q;
    if (b && a.round && b->round && !a.across && !b->across) { // a bolt circle
        pen.curve(Curve2::circle(view.toSheet(a.center), roundRadius(a, b) * view.drawnScale));
        return;
    }
    if (b && a.across && b->across && a.curve && b->curve) { // two round faces on one axis
        const double from = sketch::dot(a.curve->a, a.axis);
        double lo = 0.0, hi = 0.0;
        for (const P2 end : {a.curve->b, b->curve->a, b->curve->b}) {
            lo = std::min(lo, sketch::dot(end, a.axis) - from);
            hi = std::max(hi, sketch::dot(end, a.axis) - from);
        }
        p = view.toSheet(a.curve->a + a.axis * lo);
        q = view.toSheet(a.curve->a + a.axis * hi);
    } else if (b) { // midway between two edges
        if (!a.curve || !b->curve) {
            return;
        }
        const P2 a0 = a.curve->a, a1 = a.curve->b;
        P2 b0 = b->curve->a, b1 = b->curve->b;
        if (sketch::dot(a1 - a0, b1 - b0) < 0.0) {
            std::swap(b0, b1);
        }
        p = view.toSheet(mid(a0, b0));
        q = view.toSheet(mid(a1, b1));
    } else if (a.across && a.curve) {
        p = view.toSheet(a.curve->a);
        q = view.toSheet(a.curve->b);
    } else {
        drawCentreMark(pen, view, a);
        return;
    }
    if (sketch::length(q - p) > 1e-9) {
        const P2 u = sketch::normalized(q - p);
        pen.line(p - u * beyond, q + u * beyond);
    }
}

// `tip`, or when it is on a part of the edge that is hidden, the place nearest to `text` that is not (sheet
// coordinates): a little in from where the edge goes out of sight, as something else begins there.
P2 seenTip(const View& view, const AnchorGeometry& g, P2 tip, P2 text) {
    const P2 at = view.fromSheet(tip), from = view.fromSheet(text);
    const double near_ = 0.05 / view.drawnScale;
    const Curve2* best = nullptr;
    double least = 0.0;
    P2 found;
    for (const Curve2& c : g.seen) {
        P2 q;
        if (distanceTo(c, at, &q) < near_) {
            return tip;
        }
        const double d = distanceTo(c, from, &q);
        if (!best || d < least) {
            best = &c;
            least = d;
            found = q;
        }
    }
    if (!best) {
        return tip;
    }
    const double in = std::min(0.5, 2.0 / view.drawnScale / std::max(best->length(), 1e-9));
    if (sketch::length(found - best->at(0.0)) < near_) {
        found = best->at(in);
    } else if (sketch::length(found - best->at(1.0)) < near_) {
        found = best->at(1.0 - in);
    }
    return view.toSheet(found);
}

// Where on the curve a leader from `text` points (sheet coordinates).
P2 tipOn(const View& view, const AnchorGeometry& g, P2 text) {
    P2 tip;
    distanceTo(*g.curve, view.fromSheet(text), &tip);
    tip = view.toSheet(tip);
    const P2 along = g.curve->b - g.curve->a;
    const bool axis = g.across && g.round && g.curve->type == Curve2::Type::Line &&
                      std::abs(sketch::cross(along, g.axis)) < 1e-6 * sketch::length(along);
    if (axis) { // a cylinder's outline rather than its axis
        const P2 side = sketch::perpendicular(g.axis) * (g.radius * view.drawnScale);
        tip = tip + side * (sketch::dot(text - tip, side) >= 0.0 ? 1.0 : -1.0);
    }
    return seenTip(view, g, tip, text);
}

// Notes and callouts: lines of text around `text`, with a leader when there is something to point at.
void drawNote(Pen& pen, const Style& style, const View* view, const AnchorGeometry* g, P2 text, const QString& words,
              double height) {
    const QStringList lines = words.split(QLatin1Char('\n'));
    double width = 0.0;
    for (const QString& l : lines) {
        width = std::max(width, textWidth(l, height));
    }
    const double step = 1.6 * height, tall = step * (lines.size() - 1) + height;
    if (g && view) {
        P2 tip;
        bool onCurve = true;
        if (g->round && !g->across) {
            const P2 c = view->toSheet(g->center);
            const double r = g->radius * view->drawnScale;
            double angle = angleOf(text - c);
            if (g->curve && g->curve->type == Curve2::Type::Arc && !g->curve->isCircle()) {
                const double half = 0.5 * g->curve->sweep, middle = g->curve->start + half;
                angle = middle + std::clamp(std::remainder(angle - middle, 2.0 * kPi), -half, half);
            }
            tip = seenTip(*view, *g, c + unit(angle) * r, text);
        } else if (g->curve) {
            tip = tipOn(*view, *g, text);
        } else {
            tip = view->toSheet(g->nearest(view->fromSheet(text)));
            onCurve = g->point.has_value();
        }
        const double side = text.x >= tip.x ? 1.0 : -1.0;
        const P2 landing{text.x - side * (0.5 * width + 1.0), text.y + (lines.size() > 1 ? 0.5 * tall - 0.5 * height : 0.0)};
        const P2 elbow = landing - P2{side * 3.0, 0.0};
        pen.line(tip, elbow);
        pen.line(elbow, landing);
        if (onCurve) {
            pen.arrow(tip, tip - elbow, style.arrow);
        }
    }
    P2 at{text.x - 0.5 * width, text.y + 0.5 * tall - height};
    for (const QString& l : lines) {
        pen.text(at, l, height);
        at.y -= step;
    }
}

void drawBalloon(Pen& pen, const Style& style, const View* view, const AnchorGeometry* g, P2 text, const QString& words, double height) {
    const QString number = words.section(QLatin1Char('\n'), 0, 0);
    const double r = std::max(1.5 * height, 0.5 * textWidth(number, height) + 1.0);
    pen.curve(Curve2::circle(text, r));
    pen.text(text - P2{0.0, 0.5 * height}, number, height, 0.0, TextAlign::Centre);
    P2 tip = text;
    if (g && view) {
        tip = g->curve && !g->point ? tipOn(*view, *g, text) : view->toSheet(g->nearest(view->fromSheet(text)));
    }
    if (words.contains(QLatin1Char('\n'))) {
        pen.text(balloonLengthAt(text, r, tip, height), words.section(QLatin1Char('\n'), 1), height, 0.0, TextAlign::Centre);
    }
    if (g && view) {
        const P2 d = tip - text;
        if (sketch::length(d) > r) {
            pen.line(text + sketch::normalized(d) * r, tip);
            pen.arrow(tip, d, style.arrow);
        }
    }
}

void drawTable(Pen& pen, const DrawingModel& model, const Sheet& sheet, const Annotation& n, double height) {
    const std::vector<QStringList> rows = tableRows(model, sheet, n);
    const std::vector<double> columns = tableColumns(rows, n, height);
    const double tall = tableRowHeight(height);
    double width = 0.0;
    for (double c : columns) {
        width += c;
    }
    P2 at = n.place;
    for (size_t r = 0; r <= rows.size(); ++r) {
        const double y = at.y - tall * static_cast<double>(r);
        pen.line({at.x, y}, {at.x + width, y});
    }
    double x = at.x;
    for (size_t c = 0; c <= columns.size(); ++c) {
        pen.line({x, at.y}, {x, at.y - tall * static_cast<double>(rows.size())});
        if (c < columns.size()) {
            for (size_t r = 0; r < rows.size(); ++r) {
                if (static_cast<int>(c) < rows[r].size()) {
                    bool number = false;
                    rows[r][static_cast<int>(c)].toDouble(&number);
                    const double y = at.y - tall * static_cast<double>(r + 1) + 0.5 * (tall - height);
                    const bool middle = number || r == 0;
                    pen.text({middle ? x + 0.5 * columns[c] : x + 0.8 * height, y}, rows[r][static_cast<int>(c)], height, 0.0,
                             middle ? TextAlign::Centre : TextAlign::Left);
                }
            }
            x += columns[c];
        }
    }
}

} // namespace

std::optional<DimensionLine> lineOf(const DrawingModel& model, const Sheet& sheet, const Annotation& n, P2 text) {
    const Found f = foundOf(sheet, n);
    if (n.type != AnnotationType::Dimension || !f.view || !f.a || (!f.b && n.anchors[1].kind != Anchor::Kind::None)) {
        return std::nullopt;
    }
    const double height = n.textHeight > 0.0 ? n.textHeight : styleFor(model.standard).text;
    const double width = wordsWidth(wordsOf(model, n), height);
    if (n.dimension == DimensionType::Radius || n.dimension == DimensionType::Diameter) {
        if (!f.a->across) {
            return std::nullopt;
        }
        P2 on = f.view->toSheet(f.a->center);
        if (f.a->curve && n.anchors[0].kind == Anchor::Kind::Face) {
            segmentDistance(text, f.view->toSheet(f.a->curve->a), f.view->toSheet(f.a->curve->b), &on);
        }
        const P2 side = sketch::perpendicular(f.a->axis);
        const double r = f.a->radius * f.view->drawnScale;
        return DimensionLine{on - side * r, on + side * r, side, width};
    }
    const std::optional<Span> s = spanOf(*f.view, n, *f.a, f.b, f.view->fromSheet(text));
    if (!s) {
        return std::nullopt;
    }
    return DimensionLine{f.view->toSheet(s->a), f.view->toSheet(s->b), s->along, width};
}

std::vector<Item> itemsOf(const DrawingModel& model, const Sheet& sheet, const Annotation& n) {
    const Style style = styleFor(model.standard);
    const Found f = foundOf(sheet, n);
    const double height = n.textHeight > 0.0 ? n.textHeight : style.text;
    const P2 text = originOf(sheet, n) + n.place;
    const bool mark = n.type == AnnotationType::CentreMark || n.type == AnnotationType::Centreline;
    const auto sketchLayer = [&n] {
        switch (n.style) {
        case SketchStyle::Thick: return Layer::Visible;
        case SketchStyle::Thin: return Layer::Dimension;
        case SketchStyle::Dashed: return Layer::Hidden;
        case SketchStyle::Centre: return Layer::Centre;
        }
        return Layer::Visible;
    };
    Pen pen(n, n.state == AnnotationState::Dangling ? Layer::Lost
               : mark                              ? Layer::Centre
               : n.type == AnnotationType::Table  ? Layer::Table
               : n.type == AnnotationType::Sketch ? sketchLayer()
                                                  : Layer::Dimension);
    switch (n.type) {
    case AnnotationType::Dimension:
        if (f.view && f.a && n.state != AnnotationState::Dangling && (f.b || n.anchors[1].kind == Anchor::Kind::None)) {
            drawDimension(pen, model, style, sheet, n, f, height);
        } else if (f.view) { // dangling: what it said, where it was
            drawWords(pen, wordsOf(model, n), text, 0.0, height);
        }
        break;
    case AnnotationType::CentreMark:
        if (f.view && f.a) {
            drawCentreMark(pen, *f.view, *f.a);
        }
        break;
    case AnnotationType::Centreline:
        if (f.view && f.a) {
            drawCentreline(pen, *f.view, *f.a, f.b);
        }
        break;
    case AnnotationType::Note:
    case AnnotationType::HoleCallout: drawNote(pen, style, f.view, f.a, text, textOf(model, sheet, n), height); break;
    case AnnotationType::Balloon: drawBalloon(pen, style, f.view, f.a, text, textOf(model, sheet, n), height); break;
    case AnnotationType::Table: drawTable(pen, model, sheet, n, n.textHeight > 0.0 ? n.textHeight : 2.5); break;
    case AnnotationType::Sketch:
        for (const Curve2& c : n.curves) {
            pen.curve(f.view ? c.placed(f.view->drawnScale, f.view->toSheet({}) + n.place) : c.placed(1.0, n.place));
        }
        break;
    }
    return pen.take();
}

} // namespace bl::drawing
