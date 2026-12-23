#include "python/Api.h"

#include "doc/Equations.h"
#include "drawing/Output.h"
#include "kernel/Fonts.h"
#include "sketch/Dxf.h"
#include "sketch/Geometry.h"
#include "sketch/Operations.h"
#include "sketch/Solver.h"
#include "sketch/Spline.h"
#include "sketch/Svg.h"

#include <QFileInfo>
#include <QSaveFile>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <numbers>

namespace bl::python {

using ::bl::sketch::ConstraintType;
using ::bl::sketch::Curve;
using ::bl::sketch::CurveType;
using ::bl::sketch::Id;
using ::bl::sketch::P2;
using ::bl::sketch::PatternCopy;
using ::bl::sketch::PatternKind;
using ::bl::sketch::Sketch;

const doc::SketchFeature& PySketch::get() const {
    const doc::SketchFeature* s = part.part().model().sketch(id);
    if (!s) {
        throw Error("The sketch has been deleted.");
    }
    return *s;
}

void PySketch::edit(const QString& label, const std::function<void(Sketch&)>& change) const {
    doc::Document& d = part.part();
    get();
    d.transact(label, [&](doc::PartModel& m) {
        doc::SketchFeature& s = *m.sketch(id);
        change(s.sketch);
        const ::bl::sketch::SolveResult r = ::bl::sketch::solve(s.sketch);
        if (r.collapsed) {
            fail(QStringLiteral("%1 cannot be solved this way: %2 would shrink to nothing.")
                     .arg(s.name, QString::fromStdString(s.sketch.name(r.collapsed))));
        }
        if (!r.converged) {
            QStringList names;
            for (const Id c : r.conflicting) {
                names << QString::fromStdString(s.sketch.name(c));
            }
            fail(names.isEmpty() ? QStringLiteral("%1 cannot be solved this way.").arg(s.name)
                 : names.size() == 1
                     ? QStringLiteral("%1 cannot be solved this way: %2 contradicts the rest of it.").arg(s.name, names.front())
                                 : QStringLiteral("%1 cannot be solved this way: %2 contradict each other.")
                                       .arg(s.name, names.join(QStringLiteral(", "))));
        }
        s.status = r.status;
        return true;
    });
}

namespace {

// What a curve is called in messages and by Entity.type.
std::string kindOf(const Curve& c) {
    switch (c.type) {
    case CurveType::Line: return "line";
    case CurveType::Circle: return "circle";
    case CurveType::Arc: return "arc";
    case CurveType::Spline: return "spline";
    case CurveType::Ellipse: return "ellipse";
    case CurveType::Conic: return "conic";
    }
    return "curve";
}

// "A spline", "An ellipse": a sentence's start for a curve of this kind.
std::string aKindOf(const Curve& c) {
    const std::string kind = kindOf(c);
    return (kind.front() == 'a' || kind.front() == 'e' ? "An " : "A ") + kind;
}

// A dimension: its value can be changed.
struct PyDimension {
    PySketch sketch;
    Id id = 0;
};

struct PyRectangle {
    PyEntity bottom, right, top, left;
};

const Sketch& of(const PySketch& s) { return s.get().sketch; }

const Curve& curveOf(const PyEntity& e) {
    const Curve* c = of(e.sketch).curve(e.id);
    if (!c) {
        throw Error(of(e.sketch).point(e.id) ? "This is a point, not a curve." : "It has been deleted from the sketch.");
    }
    return *c;
}

// A place in a sketch: (x, y), or one of its points. What is drawn at a point is joined to it.
struct Spot {
    P2 at;
    Id point = 0;
};

Id idOf(const PySketch& sketch, const PyEntity& e) {
    if (!(e.sketch.part == sketch.part) || e.sketch.id != sketch.id) {
        throw Error("That belongs to another sketch.");
    }
    if (!of(sketch).point(e.id) && !of(sketch).curve(e.id)) {
        throw Error("It has been deleted from the sketch.");
    }
    return e.id;
}

Spot spotOf(const PySketch& sketch, const py::handle& value) {
    if (py::isinstance<PyEntity>(value)) {
        const Id id = idOf(sketch, value.cast<PyEntity>());
        const ::bl::sketch::Point* const p = of(sketch).point(id);
        if (!p) {
            throw Error("This is a curve: give one of its points, such as its start, or (x, y).");
        }
        return {{p->x, p->y}, id};
    }
    if (!py::isinstance<py::sequence>(value) || py::isinstance<py::str>(value) || py::len(value) != 2) {
        throw Error("A point in a sketch needs two numbers: (x, y).");
    }
    const auto v = value.cast<py::sequence>();
    const Units units = sketch.part.get().units();
    return {{lengthOf(v[0], units), lengthOf(v[1], units)}};
}

P2 xy(const PySketch& sketch, const py::handle& value) { return spotOf(sketch, value).at; }

void join(Sketch& s, Id point, const Spot& to) {
    if (to.point) {
        s.addRelation(ConstraintType::Coincident, {point, to.point});
    }
}

py::tuple tuple2(P2 p) { return py::make_tuple(p.x, p.y); }

void construct(Sketch& s, Id id, bool on) {
    if (::bl::sketch::Text* t = s.text(id)) {
        t->construction = on;
        for (const Id c : t->curves) {
            s.curve(c)->construction = on;
        }
    } else if (Curve* c = s.curve(id)) {
        c->construction = on;
    } else if (::bl::sketch::Point* p = s.point(id)) {
        p->construction = on;
    }
}

// What a relation takes.
QString takes(ConstraintType type) {
    switch (type) {
    case ConstraintType::Parallel:
    case ConstraintType::Perpendicular:
    case ConstraintType::Collinear: return QStringLiteral("two lines");
    case ConstraintType::Equal: return QStringLiteral("two lines (as long as each other), or two circles or arcs (as large)");
    case ConstraintType::Tangent: return QStringLiteral("two curves, not both lines, that can touch");
    case ConstraintType::Concentric: return QStringLiteral("two circles or arcs, or one and a point");
    case ConstraintType::Curvature: return QStringLiteral("two curves with ends, at least one a spline or conic");
    case ConstraintType::Midpoint: return QStringLiteral("a point and a line");
    case ConstraintType::Symmetric:
        return QStringLiteral("two points, two lines, or two circles or arcs, and then the line they are symmetric about");
    case ConstraintType::Horizontal:
    case ConstraintType::Vertical: return QStringLiteral("a line, or two points");
    case ConstraintType::Coincident: return QStringLiteral("two points, or a point and a curve");
    default: return QStringLiteral("something else");
    }
}

// One relation for each of `sets`, all of them or, when one is refused, none.
void relateEach(const PySketch& sketch, ConstraintType type, const std::vector<std::vector<PyEntity>>& sets) {
    std::vector<std::vector<Id>> ids;
    for (const std::vector<PyEntity>& items : sets) {
        std::vector<Id>& refs = ids.emplace_back();
        for (const PyEntity& e : items) {
            refs.push_back(idOf(sketch, e));
            if (std::count(refs.begin(), refs.end(), refs.back()) > 1) {
                throw Error("A relation is between different curves or points, not of one with itself.");
            }
        }
    }
    if (ids.empty()) {
        return;
    }
    sketch.edit(QStringLiteral("Add Relation"), [&](Sketch& s) {
        for (const std::vector<Id>& refs : ids) {
            const Id added = s.addRelation(type, refs);
            if (!added || !::bl::sketch::holdsAnything(s, *s.constraint(added))) {
                fail(QStringLiteral("%1 does not fit what it was given: it takes %2.")
                         .arg(QLatin1String(::bl::sketch::typeName(type)), takes(type)));
            }
        }
    });
}

void relate(const PySketch& sketch, ConstraintType type, const std::vector<PyEntity>& items) {
    relateEach(sketch, type, {items});
}

// Joins points `made` was drawn with to the sketch points they were given as: to the point of the new
// curves that is there, or for a centre no curve has, to a construction point of its own.
void joinMade(Sketch& s, const std::vector<Id>& made, const Spot& to) {
    if (!to.point) {
        return;
    }
    for (const Id id : made) {
        const Curve* c = s.curve(id);
        for (const Id p : {c ? c->p1 : 0, c ? c->p2 : 0, c ? c->center : 0}) {
            if (p && ::bl::sketch::length(::bl::sketch::pointOf(s, p) - to.at) < 1e-9 * (1.0 + ::bl::sketch::length(to.at))) {
                s.addRelation(ConstraintType::Coincident, {p, to.point});
                return;
            }
        }
    }
}

// The value of a dimension from a script: mm or degrees, checked as the value box of the window does.
double dimensionValue(const PySketch& sketch, ConstraintType type, const py::object& value) {
    const bool angle = type == ConstraintType::Angle;
    const double v = angle ? radiansOf(value) : lengthOf(value, sketch.part.get().units());
    if (!(v > (angle ? 1e-9 : 1e-7))) {
        throw Error("A dimension has to be more than 0.");
    }
    if (angle && v > std::numbers::pi + 1e-9) {
        throw Error("An angle between two lines is up to 180 degrees.");
    }
    return v;
}

// Two places a curve is drawn between: they have to be apart.
void apart(const Spot& a, const Spot& b, const char* what) {
    if (!(::bl::sketch::length(b.at - a.at) > 1e-7)) {
        throw Error(what);
    }
}

PyDimension dimension(const PySketch& sketch, const PyEntity& a, py::object b, py::object value, const std::string& direction) {
    // dimension(line, 40) and dimension(line, other, 40)
    std::optional<PyEntity> second;
    if (py::isinstance<PyEntity>(b)) {
        second = b.cast<PyEntity>();
    } else if (!b.is_none()) {
        if (!value.is_none()) {
            throw py::type_error("dimension(a, value) or dimension(a, b, value)");
        }
        value = b;
    }
    const Sketch& s = of(sketch);
    std::vector<Id> refs{idOf(sketch, a)};
    if (second) {
        refs.push_back(idOf(sketch, *second));
    }
    const Curve* const first = s.curve(refs[0]);
    const Curve* const other = second ? s.curve(refs[1]) : nullptr;
    for (const Curve* k : {first, other}) {
        if (k && ::bl::sketch::isFreeform(*k)) {
            throw Error(aKindOf(*k) + " has no size of its own to dimension: dimension its points.");
        }
    }
    ConstraintType type = ConstraintType::Distance;
    if (!second) {
        if (!first) {
            throw Error("A single point has nothing to dimension.");
        }
        type = first->type == CurveType::Circle ? ConstraintType::Diameter
               : first->type == CurveType::Arc  ? ConstraintType::Radius
                                                : ConstraintType::Distance;
    } else if (first && other) {
        if (first->type != CurveType::Line || other->type != CurveType::Line) {
            // Between round things: between their centres.
            refs = {first->type == CurveType::Line ? first->id : first->center,
                    other->type == CurveType::Line ? other->id : other->center};
            if (first->type == CurveType::Line) {
                std::swap(refs[0], refs[1]); // point, line
            }
        } else if (!::bl::sketch::parallel(s, *first, *other)) {
            type = ConstraintType::Angle;
        }
    } else if (first || other) {
        const Curve* const curve = first ? first : other;
        const Id point = first ? refs[1] : refs[0];
        refs = {point, curve->type == CurveType::Line ? curve->id : curve->center};
    }
    if (direction == "horizontal" || direction == "vertical") {
        if (!second && first->type == CurveType::Line) {
            refs = {first->p1, first->p2};
        }
        if (refs.size() != 2 || !s.point(refs[0]) || !s.point(refs[1])) {
            throw Error("A horizontal or vertical dimension goes between two points.");
        }
        type = direction == "horizontal" ? ConstraintType::HorizontalDistance : ConstraintType::VerticalDistance;
    } else if (direction == "radius" || direction == "diameter") {
        if (second || first->type == CurveType::Line) {
            throw Error("Only circles and arcs have a radius.");
        }
        type = direction == "radius" ? ConstraintType::Radius : ConstraintType::Diameter;
    } else if (!direction.empty()) {
        throw Error("direction is \"horizontal\", \"vertical\", \"radius\" or \"diameter\", not '" + direction + "'.");
    }
    std::optional<double> wanted;
    if (!value.is_none()) {
        wanted = dimensionValue(sketch, type, value);
    }
    Id id = 0;
    sketch.edit(QStringLiteral("Add Dimension"), [&](Sketch& m) {
        id = m.addDimension(type, refs, wanted);
        if (!id) {
            throw Error("There is no dimension between these.");
        }
    });
    return {sketch, id};
}

double shownValue(const ::bl::sketch::Constraint& c) {
    return c.type == ConstraintType::Angle ? c.value * 180.0 / std::numbers::pi : c.value;
}

const ::bl::sketch::Constraint& constraintOf(const PyDimension& d) {
    const ::bl::sketch::Constraint* c = of(d.sketch).constraint(d.id);
    if (!c) {
        throw Error("The dimension has been deleted.");
    }
    return *c;
}

// Adds what `add` draws; `construction` for all of it.
std::vector<PyEntity> draw(const PySketch& sketch, const char* what, bool construction,
                           const std::function<std::vector<Id>(Sketch&)>& add) {
    std::vector<Id> ids;
    sketch.edit(QString::fromLatin1(what), [&](Sketch& s) {
        ids = add(s);
        if (construction) {
            for (const Id id : ids) {
                construct(s, id, true);
            }
        }
    });
    std::vector<PyEntity> out;
    for (const Id id : ids) {
        out.push_back({sketch, id});
    }
    return out;
}

// The ids of what sketch.delete() is given: entities, texts, patterns and dimensions, and lists of them.
void idsToDelete(const PySketch& s, const py::handle& item, std::vector<Id>& ids);

PyRectangle rectangleOf(const std::vector<PyEntity>& lines) { return {lines[0], lines[1], lines[2], lines[3]}; }

// A text of a sketch: its letters are curves the font gives.
struct PyText {
    PySketch sketch;
    Id id = 0;
};

const ::bl::sketch::Text& textOf(const PyText& t) {
    const ::bl::sketch::Text* x = of(t.sketch).text(t.id);
    if (!x) {
        throw Error("The text has been deleted.");
    }
    return *x;
}

::bl::sketch::TextAlign alignOf(const std::string& a) {
    if (a == "left") {
        return ::bl::sketch::TextAlign::Start;
    }
    if (a == "centre" || a == "center") {
        return ::bl::sketch::TextAlign::Middle;
    }
    if (a == "right") {
        return ::bl::sketch::TextAlign::End;
    }
    throw Error("align is \"left\", \"centre\" or \"right\", not '" + a + "'.");
}

std::string alignName(::bl::sketch::TextAlign a) {
    return a == ::bl::sketch::TextAlign::Middle ? "centre" : a == ::bl::sketch::TextAlign::End ? "right" : "left";
}

void layOut(::bl::sketch::Text& spec) {
    std::string error, left;
    if (!kernel::layoutText(spec, &error, &left)) {
        throw Error("No text: " + error + ".");
    }
    if (!left.empty()) {
        left.front() = static_cast<char>(std::toupper(static_cast<unsigned char>(left.front())));
        throw Error(left + ".");
    }
}

// Changes a text as `change` says; its letters are laid out again if its words, font or size changed.
void changeText(const PyText& t, const char* label, const std::function<void(::bl::sketch::Text&)>& change) {
    const ::bl::sketch::Text& now = textOf(t);
    ::bl::sketch::Text spec = now;
    change(spec);
    const bool relayout = spec.text != now.text || spec.font != now.font || spec.bold != now.bold ||
                          spec.italic != now.italic || spec.height != now.height;
    if (relayout) {
        layOut(spec);
    }
    t.sketch.edit(QString::fromLatin1(label), [&](Sketch& s) {
        ::bl::sketch::Text& x = *s.text(t.id);
        x.text = spec.text;
        x.font = spec.font;
        x.bold = spec.bold;
        x.italic = spec.italic;
        x.height = spec.height;
        x.angle = spec.angle;
        x.align = spec.align;
        x.flip = spec.flip;
        if (relayout) {
            s.setGlyphs(t.id, spec.glyphs);
        } else {
            s.placeText(t.id);
        }
    });
}

// A sketch pattern: copies of curves and points, each following its seed.
struct PyPattern {
    PySketch sketch;
    Id id = 0;
};

const ::bl::sketch::Pattern& patternOf(const PyPattern& p) {
    const ::bl::sketch::Pattern* x = of(p.sketch).pattern(p.id);
    if (!x) {
        throw Error("The pattern has been deleted.");
    }
    return *x;
}

void changePattern(const PyPattern& p, const std::function<void(::bl::sketch::Pattern&)>& change) {
    ::bl::sketch::Pattern wanted = patternOf(p);
    change(wanted);
    if (!::bl::sketch::countsFit(wanted)) {
        throw Error("A pattern has 1 to " + std::to_string(::bl::sketch::kMaxPatternPlaces) + " places.");
    }
    p.sketch.edit(QStringLiteral("Sketch Pattern"), [&](Sketch& s) { change(*s.pattern(p.id)); });
}

// What a pattern copies: curves other than letters, and sketch points.
std::vector<Id> seedsOf(const PySketch& s, const py::handle& items) {
    std::vector<Id> out;
    const py::sequence list = py::isinstance<PyEntity>(items) ? py::sequence(py::make_tuple(items)) : items.cast<py::sequence>();
    for (const py::handle& item : list) {
        if (py::isinstance<PyText>(item)) {
            throw Error("A text cannot be patterned; make another text.");
        }
        const Id id = idOf(s, item.cast<PyEntity>());
        const Curve* k = of(s).curve(id);
        const ::bl::sketch::Point* q = of(s).point(id);
        if ((k && k->text) || (q && (q->owner || id == of(s).origin()))) {
            throw Error("A pattern copies curves and sketch points, not " + of(s).name(id) + ".");
        }
        out.push_back(id);
    }
    if (out.empty()) {
        throw Error("A pattern needs something to copy.");
    }
    return out;
}

// A linear pattern's direction: a line of the sketch to follow, or an angle in degrees.
void directionOf(const PySketch& s, const py::object& value, Id& along, double& angle) {
    if (py::isinstance<PyEntity>(value)) {
        along = idOf(s, value.cast<PyEntity>());
        const Curve* k = of(s).curve(along);
        if (!k || k->type != CurveType::Line || k->text) {
            throw Error("A pattern's direction is a line, or an angle.");
        }
        return;
    }
    along = 0;
    angle = radiansOf(value);
}

py::object directionValue(const PySketch& s, Id along, double angle) {
    return along ? py::cast(PyEntity{s, along}) : py::cast(angle * 180.0 / std::numbers::pi);
}

int countOf(int n, int least) {
    if (n < least || n > 1000) {
        throw Error("The count is " + std::to_string(least) + " to 1000, not " + std::to_string(n) + ".");
    }
    return n;
}

double positive(double v, const char* what) {
    if (!(v > 0.0)) {
        throw Error(std::string(what) + " has to be more than 0.");
    }
    return v;
}

void idsToDelete(const PySketch& s, const py::handle& item, std::vector<Id>& ids) {
    const auto add = [&](const PySketch& owner, Id id) {
        if (!(owner.part == s.part) || owner.id != s.id) {
            throw Error("What is deleted has to be of this sketch.");
        }
        ids.push_back(id);
    };
    if (py::isinstance<PyEntity>(item)) {
        ids.push_back(idOf(s, item.cast<PyEntity>()));
    } else if (py::isinstance<PyText>(item)) {
        const auto t = item.cast<PyText>();
        add(t.sketch, textOf(t).id);
    } else if (py::isinstance<PyPattern>(item)) {
        const auto p = item.cast<PyPattern>();
        add(p.sketch, patternOf(p).id);
    } else if (py::isinstance<PyDimension>(item)) {
        const auto d = item.cast<PyDimension>();
        add(d.sketch, constraintOf(d).id);
    } else if (py::isinstance<py::iterable>(item) && !py::isinstance<py::str>(item)) {
        for (const py::handle& each : item) {
            idsToDelete(s, each, ids);
        }
    } else {
        throw Error("Give entities, patterns, texts or dimensions of the sketch to delete.");
    }
}

} // namespace

void defineSketch(py::module_& m) {
    py::class_<PyEntity>(m, "Entity", "A point, line, circle, arc, spline, ellipse or conic of a sketch.")
        .def_property_readonly("type",
                               [](const PyEntity& e) {
                                   const Curve* c = of(e.sketch).curve(e.id);
                                   if (!c) {
                                       idOf(e.sketch, e);
                                   }
                                   return c ? kindOf(*c) : std::string("point");
                               })
        .def_property_readonly("name", [](const PyEntity& e) { return of(e.sketch).name(idOf(e.sketch, e)); })
        .def_property_readonly(
            "xy",
            [](const PyEntity& e) {
                if (!of(e.sketch).point(e.id)) {
                    throw Error("Only points have a place: use start, end or center.");
                }
                return tuple2(::bl::sketch::pointOf(of(e.sketch), e.id));
            },
            "Where a point is in the sketch.")
        .def_property_readonly("start",
                               [](const PyEntity& e) {
                                   const Curve& c = curveOf(e);
                                   if (!c.p1) {
                                       throw Error("A closed curve has no start.");
                                   }
                                   return PyEntity{e.sketch, c.p1};
                               })
        .def_property_readonly("end",
                               [](const PyEntity& e) {
                                   const Curve& c = curveOf(e);
                                   if (!c.p2) {
                                       throw Error("A closed curve has no end.");
                                   }
                                   return PyEntity{e.sketch, c.p2};
                               })
        .def_property_readonly("center",
                               [](const PyEntity& e) {
                                   const Curve& c = curveOf(e);
                                   if (!c.center) {
                                       throw Error(aKindOf(c) + " has no centre.");
                                   }
                                   return PyEntity{e.sketch, c.center};
                               })
        .def_property_readonly("radius",
                               [](const PyEntity& e) {
                                   const Curve& c = curveOf(e);
                                   if (!::bl::sketch::isRound(c)) {
                                       throw Error(aKindOf(c) + " has no radius.");
                                   }
                                   return ::bl::sketch::radiusOf(of(e.sketch), c);
                               })
        .def_property_readonly("length",
                               [](const PyEntity& e) {
                                   const Sketch& s = of(e.sketch);
                                   const Curve& c = curveOf(e);
                                   if (c.type == CurveType::Line) {
                                       return ::bl::sketch::length(::bl::sketch::pointOf(s, c.p2) - ::bl::sketch::pointOf(s, c.p1));
                                   }
                                   if (::bl::sketch::isFreeform(c)) {
                                       std::vector<P2> pts;
                                       ::bl::sketch::splineOf(s, c)->sample(256, pts, nullptr, 4096);
                                       double total = 0.0;
                                       for (size_t i = 1; i < pts.size(); ++i) {
                                           total += ::bl::sketch::length(pts[i] - pts[i - 1]);
                                       }
                                       return total;
                                   }
                                   return ::bl::sketch::radiusOf(s, c) * ::bl::sketch::parameterEnd(s, c);
                               })
        .def_property_readonly(
            "points",
            [](const PyEntity& e) {
                const Curve& c = curveOf(e);
                std::vector<PyEntity> out;
                std::vector<Id> own = ::bl::sketch::pointsOf(c);
                if (c.type == CurveType::Spline) {
                    own = c.points;
                } else if (c.type == CurveType::Ellipse) {
                    own = {c.center, c.points.at(0), c.points.at(1)};
                    if (c.p1) {
                        own.insert(own.end(), {c.p1, c.p2});
                    }
                } else if (c.type == CurveType::Conic) {
                    own = {c.p1, c.points.at(0), c.p2};
                }
                for (Id p : own) {
                    out.push_back(PyEntity{e.sketch, p});
                }
                return out;
            },
            "A curve's own points: a spline's control points or the points it passes through, in order; a line's "
            "ends; a circle's centre; an arc's centre, start and end; an ellipse's centre, the ends of its major and "
            "minor half axes, then its start and end if it is partial; a conic's start, apex and end.")
        .def_property(
            "rho",
            [](const PyEntity& e) {
                const Curve& c = curveOf(e);
                if (c.type != CurveType::Conic) {
                    throw Error("Only a conic has a rho.");
                }
                return c.rho;
            },
            [](const PyEntity& e, double rho) {
                if (curveOf(e).type != CurveType::Conic) {
                    throw Error("Only a conic has a rho.");
                }
                if (!(rho >= 0.01 && rho <= 0.99)) {
                    throw Error("rho is between 0.01 and 0.99 (0.5: a parabola).");
                }
                e.sketch.edit(QStringLiteral("Conic Rho"), [&](Sketch& s) { s.curve(e.id)->rho = rho; });
            },
            "How far a conic swells towards its apex, between 0 and 1: below 0.5 a piece of an ellipse, 0.5 a "
            "parabola, above a piece of a hyperbola.")
        .def(
            "handle",
            [](const PyEntity& e, const std::string& at) {
                if (at != "start" && at != "end") {
                    throw Error("at is \"start\" or \"end\", not '" + at + "'.");
                }
                const Curve& c = curveOf(e);
                if (c.type != CurveType::Spline || !c.fit || c.closed) {
                    throw Error("Only an open spline through points has tangent handles.");
                }
                Id h = at == "end" ? c.endHandle : c.startHandle;
                if (!h) {
                    e.sketch.edit(QStringLiteral("Spline Handle"), [&](Sketch& s) { h = s.addHandle(e.id, at == "end"); });
                }
                return PyEntity{e.sketch, h};
            },
            py::arg("at") = "start",
            "The tangent handle at the start or end of a spline through points, made if it has none: a point that "
            "sets the direction the curve leaves (or reaches) that end in, and how far it carries on that way.")
        .def_property(
            "construction",
            [](const PyEntity& e) {
                const Curve* c = of(e.sketch).curve(e.id);
                const ::bl::sketch::Point* p = of(e.sketch).point(e.id);
                return c ? c->construction : p && p->construction;
            },
            [](const PyEntity& e, bool on) {
                e.sketch.edit(QStringLiteral("Construction Geometry"), [&](Sketch& s) { construct(s, e.id, on); });
            },
            "Construction geometry helps to place things; features leave it out.")
        .def("delete", [](const PyEntity& e) {
            const Id id = idOf(e.sketch, e);
            e.sketch.edit(QStringLiteral("Delete"), [&](Sketch& s) { s.remove(id); });
        })
        .def("__eq__", [](const PyEntity& a, const PyEntity& b) { return a.sketch.id == b.sketch.id && a.id == b.id; }, py::is_operator())
        .def("__hash__", [](const PyEntity& e) { return qHash(e.sketch.id) ^ static_cast<size_t>(e.id); })
        .def("__repr__", [](const PyEntity& e) {
            return reprOf("Entity", [&] { return "<" + of(e.sketch).name(e.id) + " of " + u8(e.sketch.get().name) + ">"; });
        });

    py::class_<PyText>(m, "Text", "Words in a sketch, their letters closed curves from an installed font.")
        .def_property_readonly("name", [](const PyText& t) { return of(t.sketch).name(textOf(t).id); })
        .def_property(
            "words", [](const PyText& t) { return textOf(t).text; },
            [](const PyText& t, const std::string& words) {
                if (words.find_first_not_of(" \t\r\n") == std::string::npos) {
                    throw Error("A text needs words: delete() takes it away.");
                }
                changeText(t, "Text", [&](::bl::sketch::Text& x) { x.text = words; });
            },
            "What it says; lines are split at \"\\n\".")
        .def_property(
            "font", [](const PyText& t) { return textOf(t).font; },
            [](const PyText& t, const std::string& font) {
                changeText(t, "Text Font", [&](::bl::sketch::Text& x) { x.font = font; });
            },
            "The font family. One that is not installed gives the nearest that is; reading it back says which.")
        .def_property(
            "height", [](const PyText& t) { return textOf(t).height; },
            [](const PyText& t, const py::object& height) {
                const double h = positive(lengthOf(height, t.sketch.part.get().units()), "The height");
                changeText(t, "Text Height", [&](::bl::sketch::Text& x) { x.height = h; });
            },
            "How tall its capital letters stand, mm.")
        .def_property(
            "bold", [](const PyText& t) { return textOf(t).bold; },
            [](const PyText& t, bool on) { changeText(t, "Text Style", [&](::bl::sketch::Text& x) { x.bold = on; }); })
        .def_property(
            "italic", [](const PyText& t) { return textOf(t).italic; },
            [](const PyText& t, bool on) { changeText(t, "Text Style", [&](::bl::sketch::Text& x) { x.italic = on; }); })
        .def_property(
            "angle", [](const PyText& t) { return textOf(t).angle * 180.0 / std::numbers::pi; },
            [](const PyText& t, const py::object& angle) {
                const double a = radiansOf(angle);
                changeText(t, "Text Angle", [&](::bl::sketch::Text& x) { x.angle = a; });
            },
            "Which way its lines run, degrees from the sketch's x axis (not for a text that follows a curve).")
        .def_property(
            "align", [](const PyText& t) { return alignName(textOf(t).align); },
            [](const PyText& t, const std::string& align) {
                const ::bl::sketch::TextAlign a = alignOf(align);
                changeText(t, "Text Alignment", [&](::bl::sketch::Text& x) { x.align = a; });
            },
            "\"left\", \"centre\" or \"right\": its lines about where it starts, or along the curve it follows.")
        .def_property(
            "flip", [](const PyText& t) { return textOf(t).flip; },
            [](const PyText& t, bool on) { changeText(t, "Text Side", [&](::bl::sketch::Text& x) { x.flip = on; }); },
            "Along a line from its end, or round an arc counter-clockwise and inside it.")
        .def_property_readonly(
            "anchor",
            [](const PyText& t) -> py::object {
                const Id a = textOf(t).anchor;
                return a ? py::cast(PyEntity{t.sketch, a}) : py::none();
            },
            "The point where it starts (dimension or relate it to place the text), or None if it follows a curve.")
        .def_property_readonly(
            "along",
            [](const PyText& t) -> py::object {
                const Id a = textOf(t).along;
                return a ? py::cast(PyEntity{t.sketch, a}) : py::none();
            },
            "The line or arc it follows, or None.")
        .def_property_readonly(
            "curves",
            [](const PyText& t) {
                std::vector<PyEntity> out;
                for (const Id c : textOf(t).curves) {
                    out.push_back({t.sketch, c});
                }
                return out;
            },
            "Its letters' outlines, closed curves.")
        .def("delete", [](const PyText& t) {
            textOf(t);
            t.sketch.edit(QStringLiteral("Delete"), [&](Sketch& s) { s.remove(t.id); });
        })
        .def("__repr__", [](const PyText& t) {
            return reprOf("Text", [&] { return "<Text " + of(t.sketch).name(t.id) + " '" + textOf(t).text + "'>"; });
        });

    py::class_<PyPattern>(m, "Pattern",
                          "Copies of curves and points in rows or round a centre. Each copy follows its seed: change "
                          "the seed (or dimension it) and every copy changes.")
        .def_property_readonly("name", [](const PyPattern& p) { return of(p.sketch).name(patternOf(p).id); })
        .def_property_readonly(
            "kind", [](const PyPattern& p) { return patternOf(p).kind == PatternKind::Linear ? "linear" : "circular"; })
        .def_property_readonly(
            "seeds",
            [](const PyPattern& p) {
                std::vector<PyEntity> out;
                for (const Id id : patternOf(p).seeds) {
                    out.push_back({p.sketch, id});
                }
                return out;
            },
            "What it copies.")
        .def_property_readonly(
            "copies",
            [](const PyPattern& p) {
                std::vector<std::vector<PyEntity>> out;
                for (const PatternCopy& c : patternOf(p).copies) {
                    std::vector<PyEntity> items;
                    for (const Id id : c.items) {
                        items.push_back({p.sketch, id});
                    }
                    out.push_back(std::move(items));
                }
                return out;
            },
            "One list per place, the seeds' copies in their order.")
        .def_property(
            "count", [](const PyPattern& p) { return patternOf(p).count; },
            [](const PyPattern& p, int n) {
                const int least = patternOf(p).kind == PatternKind::Circular ? 2 : 1;
                changePattern(p, [n = countOf(n, least)](::bl::sketch::Pattern& x) { x.count = n; });
            },
            "How many places in a row, or round the centre, the seed's counted.")
        .def_property(
            "spacing", [](const PyPattern& p) { return std::abs(patternOf(p).spacing); },
            [](const PyPattern& p, const py::object& v) {
                const double mm = positive(lengthOf(v, p.sketch.part.get().units()), "The spacing");
                changePattern(p, [mm](::bl::sketch::Pattern& x) { x.spacing = std::copysign(mm, x.spacing); });
            },
            "How far apart the places in a row are.")
        .def_property(
            "direction", [](const PyPattern& p) { return directionValue(p.sketch, patternOf(p).along, patternOf(p).angle); },
            [](const PyPattern& p, const py::object& v) {
                Id along = 0;
                double angle = patternOf(p).angle;
                directionOf(p.sketch, v, along, angle);
                changePattern(p, [&](::bl::sketch::Pattern& x) {
                    x.along = along;
                    x.angle = angle;
                });
            },
            "The line the rows follow, or their angle in degrees.")
        .def_property(
            "count2", [](const PyPattern& p) { return patternOf(p).count2; },
            [](const PyPattern& p, int n) { changePattern(p, [n = countOf(n, 1)](::bl::sketch::Pattern& x) { x.count2 = n; }); },
            "How many rows.")
        .def_property(
            "spacing2", [](const PyPattern& p) { return std::abs(patternOf(p).spacing2); },
            [](const PyPattern& p, const py::object& v) {
                const double mm = positive(lengthOf(v, p.sketch.part.get().units()), "The spacing");
                changePattern(p, [mm](::bl::sketch::Pattern& x) { x.spacing2 = std::copysign(mm, x.spacing2); });
            },
            "How far apart the rows are.")
        .def_property(
            "direction2", [](const PyPattern& p) { return directionValue(p.sketch, patternOf(p).along2, patternOf(p).angle2); },
            [](const PyPattern& p, const py::object& v) {
                Id along = 0;
                double angle = patternOf(p).angle2;
                directionOf(p.sketch, v, along, angle);
                changePattern(p, [&](::bl::sketch::Pattern& x) {
                    x.along2 = along;
                    x.angle2 = angle;
                });
            },
            "The line the rows are stacked along, or its angle in degrees.")
        .def_property_readonly(
            "center",
            [](const PyPattern& p) -> py::object {
                const Id c = patternOf(p).center;
                return c ? py::cast(PyEntity{p.sketch, c}) : py::none();
            },
            "The point a circular pattern goes round, or None.")
        .def_property(
            "angle", [](const PyPattern& p) { return patternOf(p).sweep * 180.0 / std::numbers::pi; },
            [](const PyPattern& p, const py::object& v) {
                const double a = radiansOf(v);
                if (a == 0.0 || std::abs(a) > 2.0 * std::numbers::pi + 1e-9) {
                    throw Error("A circular pattern's angle is up to 360 degrees either way, and not 0.");
                }
                changePattern(p, [a](::bl::sketch::Pattern& x) { x.sweep = a; });
            },
            "How far round a circular pattern goes, degrees, counter-clockwise (negative: clockwise); 360 spaces "
            "the copies evenly.")
        .def_property_readonly(
            "skipped", [](const PyPattern& p) { return patternOf(p).skip; },
            "The places whose copies were deleted, as (i, j): they stay empty until restore().")
        .def("restore", [](const PyPattern& p) { changePattern(p, [](::bl::sketch::Pattern& x) { x.skip.clear(); }); },
             "Brings back the copies that were deleted.")
        .def("delete", [](const PyPattern& p) {
            patternOf(p);
            p.sketch.edit(QStringLiteral("Delete"), [&](Sketch& s) { s.remove(p.id); });
        }, "Removes the copies; the seeds stay.")
        .def("__repr__", [](const PyPattern& p) {
            return reprOf("Pattern", [&] {
                const ::bl::sketch::Pattern& x = patternOf(p);
                return "<Pattern " + of(p.sketch).name(p.id) + ", " + std::to_string(x.copies.size()) + " copies>";
            });
        });

    py::class_<PyDimension>(m, "Dimension", "A dimension of a sketch.")
        .def_property(
            "value", [](const PyDimension& d) { return shownValue(constraintOf(d)); },
            [](const PyDimension& d, const py::object& value) {
                const double v = dimensionValue(d.sketch, constraintOf(d).type, value);
                d.sketch.edit(QStringLiteral("Edit Dimension"), [&](Sketch& s) { s.constraint(d.id)->value = v; });
            },
            "mm or degrees. Changing it changes the part.")
        .def_property_readonly("name",
                               [](const PyDimension& d) {
                                   constraintOf(d);
                                   return u8(doc::dimensionValueName(d.sketch.part.part().model(), d.sketch.id, d.id));
                               },
                               "What equations call it: \"Sketch1.D1\".")
        .def("__repr__", [](const PyDimension& d) {
            return reprOf("Dimension", [&] {
                return "<Dimension " + of(d.sketch).name(d.id) + " = " + std::to_string(shownValue(constraintOf(d))) + ">";
            });
        });

    py::class_<PyRectangle>(m, "Rectangle", "The four lines of a rectangle.")
        .def_readonly("bottom", &PyRectangle::bottom)
        .def_readonly("right", &PyRectangle::right)
        .def_readonly("top", &PyRectangle::top)
        .def_readonly("left", &PyRectangle::left)
        .def_readonly("width", &PyRectangle::bottom, "The line to dimension for the width.")
        .def_readonly("height", &PyRectangle::right, "The line to dimension for the height.")
        .def_property_readonly("lines", [](const PyRectangle& r) { return std::vector<PyEntity>{r.bottom, r.right, r.top, r.left}; })
        .def("__repr__", [](const PyRectangle& r) {
            return reprOf("Rectangle", [&] { return "<Rectangle of " + u8(r.bottom.sketch.get().name) + ">"; });
        });

    py::class_<PySketch> sketch(m, "Sketch", "A sketch of a part. Coordinates are in the sketch, from its origin.");
    sketch
        .def_property(
            "name", [](const PySketch& s) { return u8(s.get().name); },
            [](const PySketch& s, const std::string& name) {
                const QString wanted = q(name).trimmed();
                if (wanted.isEmpty()) {
                    throw Error("A sketch needs a name.");
                }
                s.get();
                if (doc::featureNameTaken(s.part.part().model(), wanted, s.id)) {
                    throw Error("There already is a feature called \"" + u8(wanted) + "\".");
                }
                s.part.part().transact(QStringLiteral("Rename Sketch"), [&](doc::PartModel& model) {
                    doc::SketchFeature& f = *model.sketch(s.id);
                    doc::renameInEquations(model, f.name, wanted);
                    f.name = wanted;
                    return true;
                });
            })
        .def_property(
            "visible", [](const PySketch& s) { return s.get().visible; },
            [](const PySketch& s, bool on) {
                s.get();
                s.part.part().transact(on ? QStringLiteral("Show Sketch") : QStringLiteral("Hide Sketch"),
                                       [&](doc::PartModel& model) {
                                           model.sketch(s.id)->visible = on;
                                           return true;
                                       });
            })
        .def_property_readonly("origin", [](const PySketch& s) { return PyEntity{s, of(s).origin()}; },
                               "The sketch's origin, a fixed point.")
        .def_property_readonly("status",
                               [](const PySketch& s) {
                                   return u8(QString::fromLatin1(::bl::sketch::statusName(s.get().status)).toLower());
                               },
                               "\"fully defined\", \"under defined\" or \"over defined\".")
        .def_property_readonly("curves",
                               [](const PySketch& s) {
                                   std::vector<PyEntity> out;
                                   for (const Curve& c : of(s).curves()) {
                                       out.push_back({s, c.id});
                                   }
                                   return out;
                               })
        .def_property_readonly("points",
                               [](const PySketch& s) {
                                   std::vector<PyEntity> out;
                                   for (const ::bl::sketch::Point& p : of(s).points()) {
                                       if (!p.owner && p.id != of(s).origin()) {
                                           out.push_back({s, p.id});
                                       }
                                   }
                                   return out;
                               },
                               "The points drawn on their own.")
        .def_property_readonly("patterns",
                               [](const PySketch& s) {
                                   std::vector<PyPattern> out;
                                   for (const ::bl::sketch::Pattern& p : of(s).patterns()) {
                                       out.push_back({s, p.id});
                                   }
                                   return out;
                               })
        .def_property_readonly("texts",
                               [](const PySketch& s) {
                                   std::vector<PyText> out;
                                   for (const ::bl::sketch::Text& t : of(s).texts()) {
                                       out.push_back({s, t.id});
                                   }
                                   return out;
                               })
        .def_property_readonly("dimensions",
                               [](const PySketch& s) {
                                   std::vector<PyDimension> out;
                                   for (const ::bl::sketch::Constraint& c : of(s).constraints()) {
                                       if (::bl::sketch::isDimension(c.type) && !c.with) {
                                           out.push_back({s, c.id});
                                       }
                                   }
                                   return out;
                               })
        .def(
            "delete",
            [](const PySketch& s, const py::args& items) {
                std::vector<Id> ids;
                idsToDelete(s, items, ids);
                if (ids.empty()) {
                    throw Error("Give what to delete: entities, patterns, texts or dimensions of the sketch.");
                }
                s.edit(QStringLiteral("Delete"), [&](Sketch& k) {
                    for (const Id id : ids) {
                        k.remove(id); // what went with one before it is gone already
                    }
                });
            },
            "Deletes entities, patterns, texts and dimensions of the sketch, or lists of them, all in one step: the part is "
            "built again once, and undo brings all of it back.")
        // Drawing
        .def(
            "point",
            [](const PySketch& s, const py::object& at, bool construction) {
                const Spot p = spotOf(s, at);
                return draw(s, "Point", construction, [&](Sketch& k) {
                    const Id id = k.addPoint(p.at.x, p.at.y);
                    join(k, id, p);
                    return std::vector<Id>{id};
                }).front();
            },
            py::arg("at"), py::arg("construction") = false)
        .def(
            "line",
            [](const PySketch& s, const py::object& from, const py::object& to, bool construction) {
                const Spot a = spotOf(s, from), b = spotOf(s, to);
                apart(a, b, "A line needs two different places.");
                return draw(s, "Line", construction, [&](Sketch& k) {
                    const Id id = k.addLine(a.at.x, a.at.y, b.at.x, b.at.y);
                    join(k, k.curve(id)->p1, a);
                    join(k, k.curve(id)->p2, b);
                    return std::vector<Id>{id};
                }).front();
            },
            py::arg("start"), py::arg("end"), py::arg("construction") = false,
            "From place to place: (x, y), or a point of the sketch, such as the end of another line, to be joined to.")
        .def(
            "polyline",
            [](const PySketch& s, const py::sequence& points, bool closed, bool construction) {
                std::vector<Spot> at;
                for (const py::handle p : points) {
                    at.push_back(spotOf(s, p));
                }
                if (at.size() < (closed ? 3u : 2u)) {
                    throw Error(closed ? "A closed outline needs three points." : "A line needs two points.");
                }
                for (size_t i = closed ? 0 : 1; i < at.size(); ++i) {
                    apart(at[(i + at.size() - 1) % at.size()], at[i], closed && i == 0
                              ? "The last point is where the first one is: closed=True joins them by itself."
                              : "Two points that follow one another are in the same place.");
                }
                return draw(s, "Lines", construction, [&](Sketch& k) {
                    std::vector<Id> ids;
                    const size_t n = closed ? at.size() : at.size() - 1;
                    for (size_t i = 0; i < n; ++i) {
                        const P2 a = at[i].at, b = at[(i + 1) % at.size()].at;
                        ids.push_back(k.addLine(a.x, a.y, b.x, b.y));
                        join(k, k.curve(ids[i])->p1, at[i]);
                        if (i > 0) {
                            k.addRelation(ConstraintType::Coincident, {k.curve(ids[i - 1])->p2, k.curve(ids[i])->p1});
                        }
                    }
                    if (closed) {
                        k.addRelation(ConstraintType::Coincident, {k.curve(ids.back())->p2, k.curve(ids.front())->p1});
                    } else {
                        join(k, k.curve(ids.back())->p2, at.back());
                    }
                    return ids;
                });
            },
            py::arg("points"), py::arg("closed") = false, py::arg("construction") = false, "Lines from point to point, joined at their ends.")
        .def(
            "circle",
            [](const PySketch& s, const py::object& center, const py::object& radius, const py::object& diameter, bool construction) {
                const Units u = s.part.get().units();
                if (radius.is_none() == diameter.is_none()) {
                    throw py::type_error("circle() needs a radius or a diameter");
                }
                const Spot c = spotOf(s, center);
                const double r = positive(radius.is_none() ? 0.5 * lengthOf(diameter, u) : lengthOf(radius, u), "The radius");
                return draw(s, "Circle", construction, [&](Sketch& k) {
                    const Id id = k.addCircle(c.at.x, c.at.y, r);
                    join(k, k.curve(id)->center, c);
                    return std::vector<Id>{id};
                }).front();
            },
            py::arg("center"), py::arg("radius") = py::none(), py::arg("diameter") = py::none(), py::arg("construction") = false)
        .def(
            "ellipse",
            [](const PySketch& s, const py::object& center, const py::object& major, const py::object& minor,
               const py::object& start, const py::object& end, bool construction) {
                const Units u = s.part.get().units();
                const Spot c = spotOf(s, center), a = spotOf(s, major);
                const double b = positive(lengthOf(minor, u), "The minor half axis");
                positive(::bl::sketch::length(a.at - c.at), "The major half axis");
                if (start.is_none() != end.is_none()) {
                    throw Error("A partial ellipse needs both its start and its end.");
                }
                std::optional<Spot> from, to;
                if (!start.is_none()) {
                    from = spotOf(s, start);
                    to = spotOf(s, end);
                    apart(*from, *to, "The start and the end are in the same place: leave both out for a whole ellipse.");
                }
                return draw(s, "Ellipse", construction, [&](Sketch& k) {
                    const Id id = k.addEllipse(c.at, a.at, b, from ? &from->at : nullptr, to ? &to->at : nullptr);
                    if (!id) {
                        throw Error("These do not make an ellipse.");
                    }
                    const Curve made = *k.curve(id);
                    join(k, made.center, c);
                    join(k, made.points[0], a);
                    if (from) {
                        join(k, made.p1, *from);
                        join(k, made.p2, *to);
                    }
                    return std::vector<Id>{id};
                }).front();
            },
            py::arg("center"), py::arg("major"), py::arg("minor"), py::arg("start") = py::none(), py::arg("end") = py::none(),
            py::arg("construction") = false,
            "An ellipse round center. major is where one half axis ends, (x, y) or a point; minor is the length of "
            "the other, at right angles to it. With start and end, only the part counter-clockwise from start to end, "
            "each put where the ray from the centre through it meets the ellipse. Points that are sketch points are "
            "joined to them.")
        .def(
            "conic",
            [](const PySketch& s, const py::object& start, const py::object& apex, const py::object& end, double rho,
               bool construction) {
                if (!(rho >= 0.01 && rho <= 0.99)) {
                    throw Error("rho is between 0.01 and 0.99 (0.5: a parabola).");
                }
                const Spot a = spotOf(s, start), m = spotOf(s, apex), b = spotOf(s, end);
                return draw(s, "Conic", construction, [&](Sketch& k) {
                    const Id id = k.addConic(a.at, m.at, b.at, rho);
                    if (!id) {
                        throw Error("A conic's apex must not lie on the line from its start to its end.");
                    }
                    const Curve made = *k.curve(id);
                    join(k, made.p1, a);
                    join(k, made.points[0], m);
                    join(k, made.p2, b);
                    return std::vector<Id>{id};
                }).front();
            },
            py::arg("start"), py::arg("apex"), py::arg("end"), py::arg("rho") = 0.5, py::arg("construction") = false,
            "A conic from start to end, tangent there to the lines to apex. rho, between 0 and 1, is how far it "
            "swells towards the apex: below 0.5 a piece of an ellipse, 0.5 a parabola, above a piece of a "
            "hyperbola. Points that are sketch points are joined to them.")
        .def(
            "text",
            [](const PySketch& s, const std::string& words, const py::object& at, const py::object& along,
               const py::object& height, const std::string& font, bool bold, bool italic, const py::object& angle,
               const std::string& align, bool flip, bool construction) {
                if (at.is_none() == along.is_none()) {
                    throw py::type_error("text() needs at or along");
                }
                if (words.find_first_not_of(" \t\r\n") == std::string::npos) {
                    throw Error("A text needs something to say.");
                }
                ::bl::sketch::Text spec;
                spec.text = words;
                spec.font = font;
                spec.bold = bold;
                spec.italic = italic;
                spec.height = height.is_none() ? 5.0 : positive(lengthOf(height, s.part.get().units()), "The height");
                spec.angle = angle.is_none() ? 0.0 : radiansOf(angle);
                spec.align = alignOf(align);
                spec.flip = flip;
                spec.construction = construction;
                std::optional<Spot> from;
                if (!at.is_none()) {
                    from = spotOf(s, at);
                } else {
                    if (!py::isinstance<PyEntity>(along)) {
                        throw Error("along is a line or an arc of the sketch.");
                    }
                    spec.along = idOf(s, along.cast<PyEntity>());
                    const Curve* k = of(s).curve(spec.along);
                    if (!k || (k->type != CurveType::Line && k->type != CurveType::Arc) || k->text) {
                        throw Error("A text follows a line or an arc.");
                    }
                }
                layOut(spec);
                Id made = 0;
                s.edit(QStringLiteral("Text"), [&](Sketch& k) {
                    made = from ? k.addText(spec, from->at) : k.addText(spec);
                    if (!made) {
                        throw Error("These do not make a text.");
                    }
                    if (from) {
                        join(k, k.text(made)->anchor, *from);
                    }
                });
                return PyText{s, made};
            },
            py::arg("words"), py::arg("at") = py::none(), py::arg("along") = py::none(), py::arg("height") = py::none(),
            py::arg("font") = "", py::arg("bold") = false, py::arg("italic") = false, py::arg("angle") = py::none(),
            py::arg("align") = "left", py::arg("flip") = false, py::arg("construction") = false,
            "Words whose letters are closed curves from an installed font, ready to extrude or cut. Give at, where "
            "the first line starts ((x, y) or a point, joined to it), or along, a line or an arc to follow: a line "
            "from its start with the letters on its left, an arc clockwise from its end with the letters outside "
            "(flip: the other way, inside). height (default 5 mm) is how tall capitals stand; angle, degrees, which "
            "way the lines run; align \"left\", \"centre\" or \"right\". An empty font, or one not installed, "
            "gives the nearest the computer has.")
        .def(
            "spline",
            [](const PySketch& s, const py::sequence& points, bool through, int degree, bool closed,
               const py::object& startTangent, const py::object& endTangent, bool construction) {
                std::vector<Spot> at;
                for (const py::handle& p : points) {
                    at.push_back(spotOf(s, p));
                }
                if (at.size() < (closed ? 3u : 2u)) {
                    throw Error(closed ? "A closed spline needs three points or more." : "A spline needs two points or more.");
                }
                for (size_t i = closed ? 0 : 1; through && i < at.size(); ++i) {
                    apart(at[(i + at.size() - 1) % at.size()], at[i], "Two points of the spline that follow one another are in the same place.");
                }
                if (degree < 2 || degree > 5 || (through && degree != 3 && degree != 5)) {
                    throw Error(through ? "A spline through points has degree 3 or 5." : "A spline's degree is 2 to 5.");
                }
                auto direction = [](const py::object& v) -> std::optional<P2> {
                    if (v.is_none()) {
                        return std::nullopt;
                    }
                    if (!py::isinstance<py::sequence>(v) || py::len(v) != 2) {
                        throw Error("A tangent is a direction: two numbers (dx, dy).");
                    }
                    const auto q = v.cast<py::sequence>();
                    const P2 d{q[0].cast<double>(), q[1].cast<double>()};
                    if (!(::bl::sketch::length(d) > 0.0) || !std::isfinite(::bl::sketch::length(d))) {
                        throw Error("A tangent direction is two finite numbers, not both 0.");
                    }
                    return ::bl::sketch::normalized(d);
                };
                const std::optional<P2> t1 = direction(startTangent), t2 = direction(endTangent);
                if ((t1 || t2) && (!through || closed)) {
                    throw Error("Only an open spline through points takes tangents.");
                }
                std::vector<P2> pts;
                for (const Spot& p : at) {
                    pts.push_back(p.at);
                }
                return draw(s, "Spline", construction, [&](Sketch& k) {
                    const Id id = k.addSpline(pts, through, degree, closed);
                    if (!id) {
                        throw Error("These points do not make a spline.");
                    }
                    const std::vector<Id> own = k.curve(id)->points;
                    for (size_t i = 0; i < own.size(); ++i) {
                        join(k, own[i], at[i]);
                    }
                    for (const bool atEnd : {false, true}) {
                        if (const std::optional<P2> d = atEnd ? t2 : t1) {
                            const P2 end = pts[atEnd ? pts.size() - 1 : 0], next = pts[atEnd ? pts.size() - 2 : 1];
                            const Id h = k.addHandle(id, atEnd);
                            const P2 to = end + *d * ((atEnd ? -1.0 : 1.0) * ::bl::sketch::length(next - end) / 3.0);
                            k.point(h)->x = to.x;
                            k.point(h)->y = to.y;
                        }
                    }
                    return std::vector<Id>{id};
                }).front();
            },
            py::arg("points"), py::arg("through") = true, py::arg("degree") = 3, py::arg("closed") = false,
            py::arg("start_tangent") = py::none(), py::arg("end_tangent") = py::none(), py::arg("construction") = false,
            "A smooth curve through the points, or with through=False one drawn towards them as control points "
            "(it starts and ends at the first and last). Degree 3 or 5 through points, 2 to 5 by control points. "
            "start_tangent and end_tangent, directions (dx, dy), set the way it leaves its start and reaches its end, "
            "with tangent handles there. Points that are sketch points are joined to them.")
        .def(
            "import_dxf",
            [](const PySketch& s, const py::object& path) {
                std::ifstream in(std::filesystem::path(pathOf(path).toStdU16String()), std::ios::binary);
                if (!in) {
                    throw Error("The DXF file cannot be opened.");
                }
                const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
                return draw(s, "Import DXF", false, [&](Sketch& k) {
                    const Id before = k.curves().empty() ? 0 : k.curves().back().id;
                    const ::bl::sketch::DxfImport r = ::bl::sketch::addDxf(k, text);
                    if (!r.error.empty()) {
                        throw Error(r.error);
                    }
                    if (!r.leftOut.empty()) {
                        warn(QObject::tr("%1: left out, not being curves: %2.")
                                 .arg(QFileInfo(pathOf(path)).fileName(), QString::fromStdString(r.leftOut.text())));
                    }
                    std::vector<Id> ids;
                    for (const auto& c : k.curves()) {
                        if (c.id > before) {
                            ids.push_back(c.id);
                        }
                    }
                    return ids;
                });
            },
            py::arg("path"),
            "Adds the lines, arcs, circles, ellipses and splines of a DXF file, in millimetres, at the sketch's "
            "origin. Ends that meet are joined; a warning says what was left out (text, hatches, dimensions). Returns the "
            "new entities.")
        .def(
            "import_svg",
            [](const PySketch& s, const py::object& path) {
                std::ifstream in(std::filesystem::path(pathOf(path).toStdU16String()), std::ios::binary);
                if (!in) {
                    throw Error("The SVG file cannot be opened.");
                }
                const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
                return draw(s, "Import SVG", false, [&](Sketch& k) {
                    const Id before = k.curves().empty() ? 0 : k.curves().back().id;
                    const ::bl::sketch::SvgImport r = ::bl::sketch::addSvg(k, text);
                    if (!r.error.empty()) {
                        throw Error(r.error);
                    }
                    if (!r.leftOut.empty()) {
                        warn(QObject::tr("%1: left out, not being curves: %2.")
                                 .arg(QFileInfo(pathOf(path)).fileName(), QString::fromStdString(r.leftOut.text())));
                    }
                    std::vector<Id> ids;
                    for (const auto& c : k.curves()) {
                        if (c.id > before) {
                            ids.push_back(c.id);
                        }
                    }
                    return ids;
                });
            },
            py::arg("path"),
            "Adds the paths, lines, rectangles, circles, ellipses and polygons of an SVG drawing at its true size "
            "(pixels at 96 to the inch), y up, its origin at the sketch's. Arcs stay arcs, Bezier curves become "
            "splines, and ends that meet are joined. Text and pictures are left out, with a warning. Returns the new entities.")
        .def(
            "export",
            [](const PySketch& s, const py::object& path, bool construction) {
                const QString to = outputPath(path);
                const QString suffix = QFileInfo(to).suffix().toLower();
                if (suffix != QLatin1String("dxf") && suffix != QLatin1String("svg")) {
                    throw Error("Sketches are exported as .dxf or .svg files.");
                }
                const QByteArray data = suffix == QLatin1String("svg") ? ::bl::drawing::svgOf(of(s), construction)
                                                                       : ::bl::drawing::dxfOf(of(s), construction);
                QSaveFile file(to);
                if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
                    throw Error(u8(QStringLiteral("Cannot write %1: %2").arg(to, file.errorString())));
                }
            },
            py::arg("path"), py::kw_only(), py::arg("construction") = false,
            "Saves the sketch's curves as a DXF or SVG file (by the suffix), in millimetres; construction "
            "geometry too with construction=True.")
        .def(
            "arc",
            [](const PySketch& s, const py::object& center, const py::object& from, const py::object& to, bool construction) {
                const Spot c = spotOf(s, center), a = spotOf(s, from), b = spotOf(s, to);
                positive(::bl::sketch::length(a.at - c.at), "The radius");
                positive(::bl::sketch::length(b.at - c.at), "The distance from the centre to the end");
                apart({c.at + ::bl::sketch::normalized(a.at - c.at) * 1.0}, {c.at + ::bl::sketch::normalized(b.at - c.at) * 1.0},
                      "The arc starts where it ends: draw a circle for a whole turn.");
                return draw(s, "Arc", construction, [&](Sketch& k) {
                    const Id id = k.addArc(c.at.x, c.at.y, a.at.x, a.at.y, b.at.x, b.at.y);
                    join(k, k.curve(id)->center, c);
                    join(k, k.curve(id)->p1, a);
                    join(k, k.curve(id)->p2, b);
                    return std::vector<Id>{id};
                }).front();
            },
            py::arg("center"), py::arg("start"), py::arg("end"), py::arg("construction") = false,
            "Counter-clockwise from start to end.")
        .def(
            "rectangle",
            [](const PySketch& s, const py::object& corner, const py::object& opposite, bool construction) {
                const Spot from = spotOf(s, corner), to = spotOf(s, opposite);
                const P2 a = from.at, b = to.at;
                positive(std::abs(a.x - b.x), "The width");
                positive(std::abs(a.y - b.y), "The height");
                return rectangleOf(draw(s, "Rectangle", construction, [&](Sketch& k) {
                    const auto ids = ::bl::sketch::addRectangle(k, {std::min(a.x, b.x), std::min(a.y, b.y)},
                                                                {std::max(a.x, b.x), std::max(a.y, b.y)});
                    std::vector<Id> made(ids.begin(), ids.end());
                    joinMade(k, made, from);
                    joinMade(k, made, to);
                    return made;
                }));
            },
            py::arg("corner"), py::arg("opposite"), py::arg("construction") = false)
        .def(
            "rectangle_center",
            [](const PySketch& s, const py::object& center, const py::object& width, const py::object& height, bool construction) {
                const Units u = s.part.get().units();
                const Spot middle = spotOf(s, center);
                const P2 c = middle.at;
                const double w = positive(lengthOf(width, u), "The width"), h = positive(lengthOf(height, u), "The height");
                return rectangleOf(draw(s, "Rectangle", construction, [&](Sketch& k) {
                    const auto ids = ::bl::sketch::addCenterRectangle(k, c, {c.x + 0.5 * w, c.y + 0.5 * h});
                    join(k, ids.back(), middle);
                    return std::vector<Id>(ids.begin(), ids.begin() + 4);
                }));
            },
            py::arg("center"), py::arg("width"), py::arg("height"), py::arg("construction") = false)
        .def(
            "slot",
            [](const PySketch& s, const py::object& from, const py::object& to, const py::object& width) {
                const Units u = s.part.get().units();
                const Spot first = spotOf(s, from), second = spotOf(s, to);
                const P2 a = first.at, b = second.at;
                const double w = positive(lengthOf(width, u), "The width");
                positive(::bl::sketch::length(b - a), "The distance between the centres");
                return draw(s, "Slot", false, [&](Sketch& k) {
                    const auto ids = ::bl::sketch::addSlot(k, a, b, 0.5 * w);
                    join(k, k.curve(ids[0])->center, first);
                    join(k, k.curve(ids[1])->center, second);
                    return std::vector<Id>(ids.begin(), ids.end());
                });
            },
            py::arg("center1"), py::arg("center2"), py::arg("width"),
            "A straight slot. Returns its two arcs, its two lines and its centreline.")
        .def(
            "polygon",
            [](const PySketch& s, const py::object& center, const py::object& vertex, int sides) {
                const Spot middle = spotOf(s, center), corner = spotOf(s, vertex);
                const P2 c = middle.at, v = corner.at;
                if (sides < 3 || sides > 200) {
                    throw Error("A polygon has 3 to 200 sides.");
                }
                positive(::bl::sketch::length(v - c), "The size");
                return draw(s, "Polygon", false, [&](Sketch& k) {
                    std::vector<Id> made = ::bl::sketch::addPolygon(k, c, v, sides);
                    join(k, k.curve(made.back())->center, middle);
                    join(k, k.curve(made.front())->p1, corner);
                    return made;
                });
            },
            py::arg("center"), py::arg("vertex"), py::arg("sides"), "A regular polygon. Returns its sides, then its construction circle.")
        .def(
            "fillet",
            [](const PySketch& s, const PyEntity& corner, const py::object& radius) {
                const Id at = idOf(s, corner);
                const double r = positive(lengthOf(radius, s.part.get().units()), "The radius");
                return draw(s, "Sketch Fillet", false, [&](Sketch& k) {
                    const std::optional<Id> arc = ::bl::sketch::filletCorner(k, at, r);
                    if (!arc) {
                        throw Error("There is no corner of two lines or arcs there that takes this radius.");
                    }
                    return std::vector<Id>{*arc};
                }).front();
            },
            py::arg("corner"), py::arg("radius"), "Rounds the corner of two lines, two arcs or one of each, given an end point there.")
        .def(
            "offset",
            [](const PySketch& s, const std::vector<PyEntity>& curves, const py::object& distance) {
                std::vector<Id> ids;
                for (const PyEntity& e : curves) {
                    ids.push_back(idOf(s, e));
                }
                const double d = lengthOf(distance, s.part.get().units());
                if (std::abs(d) < 1e-6) {
                    throw Error("The offset distance cannot be 0.");
                }
                if (std::abs(d) > 1e6) {
                    throw Error("These curves cannot be offset by that much.");
                }
                return draw(s, "Offset", false, [&](Sketch& k) {
                    std::vector<Id> made = ::bl::sketch::offset(k, ids, d);
                    if (made.empty()) {
                        throw Error("These curves cannot be offset by that much: the outline would close up or cross itself.");
                    }
                    return made;
                });
            },
            py::arg("curves"), py::arg("distance"))
        .def(
            "linear_pattern",
            [](const PySketch& s, const py::object& items, const py::object& spacing, int count, const py::object& direction,
               const py::object& spacing2, int count2, const py::object& direction2) {
                ::bl::sketch::Pattern spec;
                spec.seeds = seedsOf(s, items);
                const Units units = s.part.get().units();
                spec.spacing = positive(lengthOf(spacing, units), "The spacing");
                spec.count = countOf(count, 1);
                spec.count2 = countOf(count2, 1);
                spec.spacing2 = spacing2.is_none() ? spec.spacing : positive(lengthOf(spacing2, units), "The spacing");
                directionOf(s, direction, spec.along, spec.angle);
                directionOf(s, direction2, spec.along2, spec.angle2);
                if (spec.count * spec.count2 < 2) {
                    throw Error("A pattern needs a count or count2 of 2 or more.");
                }
                Id made = 0;
                s.edit(QStringLiteral("Sketch Pattern"), [&](Sketch& k) {
                    made = k.addPattern(spec);
                    if (!made) {
                        throw Error("These do not make a pattern.");
                    }
                });
                return PyPattern{s, made};
            },
            py::arg("items"), py::arg("spacing"), py::arg("count") = 3, py::arg("direction") = 0.0,
            py::arg("spacing2") = py::none(), py::arg("count2") = 1, py::arg("direction2") = 90.0,
            "Copies of items (curves and sketch points) in a row: count places (the seed's counted) spacing apart "
            "along direction, a line to follow or an angle in degrees. count2 rows of them stack spacing2 apart "
            "along direction2. Each copy follows its seed, so dimensions of the seed change them all.")
        .def(
            "circular_pattern",
            [](const PySketch& s, const py::object& items, int count, const py::object& center, const py::object& angle) {
                ::bl::sketch::Pattern spec;
                spec.kind = PatternKind::Circular;
                spec.seeds = seedsOf(s, items);
                spec.count = countOf(count, 2);
                spec.sweep = radiansOf(angle);
                if (spec.sweep == 0.0 || std::abs(spec.sweep) > 2.0 * std::numbers::pi + 1e-9) {
                    throw Error("A circular pattern's angle is up to 360 degrees either way, and not 0.");
                }
                std::optional<Spot> at;
                if (center.is_none()) {
                    spec.center = of(s).origin();
                } else if (py::isinstance<PyEntity>(center) && of(s).curve(idOf(s, center.cast<PyEntity>()))) {
                    spec.center = of(s).curve(idOf(s, center.cast<PyEntity>()))->center;
                    if (!spec.center) {
                        throw Error("A circular pattern goes round a point, or the centre of a circle, arc or ellipse.");
                    }
                } else {
                    at = spotOf(s, center);
                    spec.center = at->point;
                }
                Id made = 0;
                s.edit(QStringLiteral("Sketch Pattern"), [&](Sketch& k) {
                    if (!spec.center) {
                        spec.center = k.addPoint(at->at.x, at->at.y);
                    }
                    made = k.addPattern(spec);
                    if (!made) {
                        throw Error("These do not make a pattern.");
                    }
                });
                return PyPattern{s, made};
            },
            py::arg("items"), py::arg("count") = 6, py::arg("center") = py::none(), py::arg("angle") = 360.0,
            "Copies of items (curves and sketch points) round center (the origin by default; a point, (x, y) or a "
            "circle, arc or ellipse, its centre): count places, the seed's counted, over angle degrees counter-"
            "clockwise (negative: clockwise). 360 spaces them evenly round; less puts the last one at the end. "
            "Each copy follows its seed.")
        .def(
            "mirror",
            [](const PySketch& s, const std::vector<PyEntity>& items, const PyEntity& axis) {
                std::vector<Id> ids;
                for (const PyEntity& e : items) {
                    ids.push_back(idOf(s, e));
                }
                const Id line = idOf(s, axis);
                return draw(s, "Sketch Mirror", false, [&](Sketch& k) {
                    std::vector<Id> made = ::bl::sketch::mirror(k, ids, line);
                    if (made.empty()) {
                        throw Error("These cannot be mirrored about that.");
                    }
                    return made;
                });
            },
            py::arg("items"), py::arg("axis"))
        .def("dimension", &dimension, py::arg("a"), py::arg("b") = py::none(), py::arg("value") = py::none(),
             py::arg("direction") = "",
             "dimension(line, 40), dimension(circle, 10) (its diameter), dimension(a, b, 25): a distance, or the angle "
             "between two lines. Without a value it takes what is there.")
        .def("__eq__", [](const PySketch& a, const PySketch& b) { return a.id == b.id; }, py::is_operator())
        .def("__hash__", [](const PySketch& s) { return qHash(s.id); })
        .def("__repr__", [](const PySketch& s) {
            return reprOf("Sketch", [&] { return "<Sketch " + u8(s.get().name) + ">"; });
        });

    // Relations: horizontal(line), parallel(a, b) ... each of `horizontal` and `vertical` for any number of lines.
    const std::pair<const char*, ConstraintType> relations[] = {
        {"parallel", ConstraintType::Parallel},     {"perpendicular", ConstraintType::Perpendicular},
        {"collinear", ConstraintType::Collinear},   {"equal", ConstraintType::Equal},
        {"tangent", ConstraintType::Tangent},       {"concentric", ConstraintType::Concentric},
        {"curvature", ConstraintType::Curvature},
        {"midpoint", ConstraintType::Midpoint},     {"symmetric", ConstraintType::Symmetric}};
    for (const auto& [name, type] : relations) {
        sketch.def(name, [type](const PySketch& s, const py::args& items) { relate(s, type, items.cast<std::vector<PyEntity>>()); });
    }
    for (const auto& [name, type] : {std::pair{"horizontal", ConstraintType::Horizontal}, std::pair{"vertical", ConstraintType::Vertical}}) {
        sketch.def(
            name,
            [type](const PySketch& s, const py::args& items) {
                const auto all = items.cast<std::vector<PyEntity>>();
                if (all.size() == 2 && of(s).point(all[0].id) && of(s).point(all[1].id)) {
                    relate(s, type, all);
                    return;
                }
                std::vector<std::vector<PyEntity>> each;
                for (const PyEntity& e : all) {
                    each.push_back({e});
                }
                relateEach(s, type, each);
            },
            "Lines, or two points.");
    }
    sketch.def(
        "coincident",
        [](const PySketch& s, const PyEntity& a, const PyEntity& b) {
            const bool first = of(s).curve(a.id), second = of(s).curve(b.id);
            if (first && second) {
                throw Error("coincident() holds a point on another point or on a curve.");
            }
            relate(s, first || second ? ConstraintType::PointOnCurve : ConstraintType::Coincident,
                   first ? std::vector<PyEntity>{b, a} : std::vector<PyEntity>{a, b});
        },
        py::arg("point"), py::arg("other"), "Holds a point on another point or on a curve.");
    sketch.def(
        "add_found_relations",
        [](const PySketch& s, double within, bool coincident, bool horizontal, bool vertical, bool tangent, bool concentric) {
            if (!std::isfinite(within) || within < 0.0) {
                throw Error("within must be 0 or more.");
            }
            ::bl::sketch::RelationSearch search;
            search.within = within;
            search.coincident = coincident;
            search.horizontal = horizontal;
            search.vertical = vertical;
            search.tangent = tangent;
            search.concentric = concentric;
            int added = 0;
            s.edit(QStringLiteral("Add Relations to Sketch"), [&](Sketch& k) {
                added = static_cast<int>(::bl::sketch::addFoundRelations(k, search).size());
            });
            return added;
        },
        py::arg("within") = 0.0, py::arg("coincident") = true, py::arg("horizontal") = true, py::arg("vertical") = true,
        py::arg("tangent") = true, py::arg("concentric") = true,
        "Adds the relations the whole sketch's geometry already has: ends and points that meet, level and upright "
        "lines, lines and arcs that join smoothly, circles and arcs round one centre. within: how far off (mm) "
        "they may be and still be related. Relations the sketch has or that follow from the others are left out. "
        "Returns how many were added.");
    sketch.def(
        "fix",
        [](const PySketch& s, const py::args& items) {
            std::vector<std::vector<PyEntity>> each;
            for (const PyEntity& e : items.cast<std::vector<PyEntity>>()) {
                each.push_back({e});
            }
            relateEach(s, ConstraintType::Fix, each);
        },
        "Holds points or curves where they are.");
}

} // namespace bl::python
