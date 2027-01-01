#include "python/Api.h"
#include "python/ApiBoardShape.h"

#include "drawing/Annotations.h"
#include "drawing/Arrange.h"
#include "drawing/AutoDimension.h"
#include "drawing/AutoDrawing.h"
#include "drawing/DrawingRebuild.h"
#include "drawing/HarnessView.h"
#include "drawing/HarnessArrange.h"
#include "doc/Route.h"
#include "drawing/Output.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRep_Tool.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <QDate>
#include <QDir>
#include <QFileInfo>

#include <algorithm>
#include <map>
#include <numbers>

namespace bl::python {
namespace {

using namespace py::literals;

struct PyView {
    PyDrawing drawing;
    QUuid id;

    const drawing::View& get() const {
        const drawing::Sheet* s = drawing.drawing().model().sheetOf(id);
        const drawing::View* v = s ? s->view(id) : nullptr;
        if (!v) {
            throw Error("The view has been deleted.");
        }
        return *v;
    }
};

// A dimension, note or the like on a sheet.
struct PyAnnotation {
    PyDrawing drawing;
    QUuid id;

    const drawing::Sheet& sheet() const {
        const drawing::Sheet* s = drawing.drawing().model().sheetOf(id);
        if (!s || !s->annotation(id)) {
            throw Error("The annotation has been deleted.");
        }
        return *s;
    }
    const drawing::Annotation& get() const { return *sheet().annotation(id); }
};

struct NamedType {
    drawing::DimensionType type;
    const char* name;
};
constexpr NamedType kDimensionNames[] = {
    {drawing::DimensionType::Horizontal, "horizontal"}, {drawing::DimensionType::Vertical, "vertical"},
    {drawing::DimensionType::Aligned, "aligned"},       {drawing::DimensionType::Angle, "angle"},
    {drawing::DimensionType::Radius, "radius"},         {drawing::DimensionType::Diameter, "diameter"},
    {drawing::DimensionType::OrdinateX, "ordinate_x"},  {drawing::DimensionType::OrdinateY, "ordinate_y"},
    {drawing::DimensionType::Chamfer, "chamfer"}};

const char* kindOf(const drawing::Annotation& a) {
    using Type = drawing::AnnotationType;
    switch (a.type) {
    case Type::Dimension: return "dimension";
    case Type::CentreMark: return "centre mark";
    case Type::Centreline: return "centreline";
    case Type::Note: return "note";
    case Type::HoleCallout: return "hole callout";
    case Type::Balloon: return "balloon";
    case Type::Table: return a.holes ? "hole table" : a.bom ? "bill of materials" : "table";
    case Type::Sketch: return "sketch";
    }
    return "annotation";
}

} // namespace

drawing::DraftingStandard standardFrom(const std::string& name) {
    const QString text = q(name).trimmed().toLower();
    if (text == QLatin1String("iso")) {
        return drawing::DraftingStandard::Iso;
    }
    if (text == QLatin1String("ansi") || text == QLatin1String("asme")) {
        return drawing::DraftingStandard::Ansi;
    }
    throw Error("The standard is \"ISO\" or \"ANSI\", not '" + name + "'.");
}

drawing::Paper paperFrom(const std::string& name) {
    const QString wanted = q(name).simplified();
    for (const drawing::PaperSize& p : drawing::paperSizes()) {
        if (wanted.compare(QLatin1String(p.name), Qt::CaseInsensitive) == 0) {
            return p.paper;
        }
    }
    throw Error("There is no paper '" + name + "': \"A4\" to \"A0\", \"ANSI A\" to \"ANSI E\".");
}

namespace {

drawing::Orientation orientationFrom(const std::string& name) {
    for (int i = 0; i < drawing::kOrientations; ++i) {
        const auto o = static_cast<drawing::Orientation>(i);
        if (q(name).compare(QLatin1String(drawing::orientationName(o)), Qt::CaseInsensitive) == 0) {
            return o;
        }
    }
    throw Error("There is no view '" + name + "': \"Front\", \"Back\", \"Left\", \"Right\", \"Top\", \"Bottom\" or \"Isometric\".");
}

std::optional<double> scaleOf(const py::object& value) {
    if (value.is_none()) {
        return std::nullopt;
    }
    const std::optional<double> scale =
        py::isinstance<py::str>(value) ? drawing::scaleFrom(q(value.cast<std::string>())) : std::optional(value.cast<double>());
    if (!scale || !(*scale > 0.0)) {
        throw Error("A scale is a number or like \"1:2\".");
    }
    if (*scale < 1e-5 || *scale > 1e5) {
        throw Error("A scale is between 1:100000 and 100000:1.");
    }
    return scale;
}

// The file a drawing can show: of a saved document, or a file name.
QString modelFile(const py::object& source) {
    if (!py::isinstance<PyDocument>(source)) {
        const QString path = pathOf(source);
        if (!QFileInfo::exists(path)) {
            PyErr_SetString(PyExc_FileNotFoundError, u8(path).c_str());
            throw py::error_already_set();
        }
        return path;
    }
    const doc::DocumentBase& d = source.cast<PyDocument&>().get();
    if (d.type() == doc::DocumentType::Drawing) {
        throw Error("A drawing shows parts and assemblies, not drawings.");
    }
    if (d.filePath().isEmpty() || d.isModified()) {
        fail(QStringLiteral("Save %1 first: a drawing shows files.").arg(d.title()));
    }
    return QFileInfo(d.filePath()).absoluteFilePath();
}

// `accept` looks at the result: an error it raises leaves everything as it was, with nothing to redo.
void change(const PyDrawing& d, const QString& what, const std::function<void(drawing::DrawingModel&)>& edit,
            const std::function<void(const drawing::DrawingModel&)>& accept = {}) {
    d.drawing().transact(
        what,
        [&edit](drawing::DrawingModel& m) {
            edit(m);
            return true;
        },
        [&accept](const drawing::DrawingModel& m) {
            if (accept) {
                accept(m);
            }
            return true;
        });
}

const drawing::HarnessPicture& harnessPicture(const PyView& v) {
    if (!v.get().picture || !v.get().projection)
        throw Error("Choose a harness view with a layout.");
    return *v.get().picture;
}

void rearrange(const PyView& v, const std::string& action, const std::string& id, double angle,
               double fraction, const std::optional<std::pair<double, double>>& target, bool snap) {
    using Action = drawing::HarnessAction;
    static const std::map<std::string, Action> actions{{"turn", Action::Turn}, {"move", Action::Move},
        {"rotate", Action::Rotate}, {"bend", Action::Bend}, {"flip", Action::Flip}, {"again", Action::Again}};
    if (!actions.contains(action)) throw Error("Choose turn, move, bend, rotate, flip or again.");
    harnessPicture(v);
    drawing::HarnessEdit edit{actions.at(action), id, finite(angle, "Angle"), finite(fraction, "Fraction")};
    if (target) edit.target = drawing::P2{finite(target->first, "X"), finite(target->second, "Y")};
    edit.snap = snap;
    change(v.drawing, QStringLiteral("Arrange Harness"), [&](drawing::DrawingModel& m) {
        try {
            drawing::arrangeHarness(*m.sheetOf(v.id)->view(v.id), edit);
        } catch (const std::exception& e) {
            throw Error(e.what());
        }
    }, [&](const drawing::DrawingModel& m) {
        const auto& view = *m.sheetOf(v.id)->view(v.id);
        if (!view.projection) fail(view.message);
    });
}

std::vector<PyAnnotation> dimensionHarness(const PyView& v, const std::string& first, const std::string& second,
                                            double tolerance, bool overall) {
    harnessPicture(v);
    std::vector<PyAnnotation> out;
    change(v.drawing, QStringLiteral("Dimension Harness"), [&](drawing::DrawingModel& m) {
        auto& s = *m.sheetOf(v.id);
        std::vector<QUuid> ids;
        try {
            for (auto& n : drawing::harnessDimensions(*s.view(v.id), first, second, tolerance, overall, s.annotations)) {
                out.push_back({v.drawing, n.id});
                ids.push_back(n.id);
                s.annotations.push_back(n);
            }
        } catch (const std::exception& e) {
            throw Error(e.what());
        }
        drawing::resolveAnnotations(m, s);
        if (first.empty() && second.empty()) ids = drawing::lengthsOf(s, v.id);
        drawing::arrange(m, s, ids);
    }, [&](const drawing::DrawingModel& m) {
        for (auto& item : out) {
            auto& a = *m.sheetOf(item.id)->annotation(item.id);
            if (a.state == drawing::AnnotationState::Dangling) fail(a.message);
        }
    });
    return out;
}

// A place on the sheet from a script.
drawing::P2 onSheet(const std::pair<double, double>& at) {
    return {finite(at.first, "A position"), finite(at.second, "A position")};
}

// The sheet scripts work on: the one shown.
drawing::Sheet& current(const PyDrawing& d, drawing::DrawingModel& m) {
    return m.sheets[static_cast<size_t>(d.drawing().sheetIndex())];
}

void warnOffPaper(const drawing::DrawingModel& model, const drawing::Sheet& sheet) {
    if (const QStringList off = drawing::offPaper(model, sheet); !off.isEmpty()) {
        warn(QStringLiteral("%1: off the paper, wholly or in part: %2.").arg(sheet.name, off.join(QStringLiteral(", "))));
    }
}

PyDrawing autoDrawing(const PyDrawing& d, const py::object& source, const py::object& sheet, const py::object& front, bool section,
                      bool isometric, bool dimensions, bool notes) {
    const QString file = modelFile(source);
    drawing::AutoDrawingOptions options;
    options.section = section;
    options.isometric = isometric;
    options.dimensions = dimensions;
    options.notes = notes;
    if (!sheet.is_none()) {
        options.paper = paperFrom(sheet.cast<std::string>());
    }
    if (!front.is_none()) {
        options.front = orientationFrom(front.cast<std::string>());
    }
    if (!d.drawing().sheet().views.empty()) {
        throw Error("The sheet has views already: add_sheet() makes an empty one.");
    }
    QString error;
    const bool done = d.drawing().transact(QStringLiteral("Auto Drawing"), [&](drawing::DrawingModel& m) {
        return drawing::autoDrawing(m, current(d, m), file, d.drawing().cache(), options, &error);
    });
    if (!done) {
        fail(error.isEmpty() ? QStringLiteral("The drawing could not be made.") : error);
    }
    warnOffPaper(d.drawing().model(), d.drawing().sheet());
    return d;
}

PyDrawing newDrawing(const std::string& standard, const py::object& sheet) {
    QString error;
    doc::DocumentBase* base = host().create(doc::DocumentType::Drawing, std::nullopt, &error);
    if (!base) {
        fail(error);
    }
    const PyDrawing d{{base}};
    change(d, QStringLiteral("New Drawing"), [&](drawing::DrawingModel& m) {
        m.standard = standardFrom(standard);
        m.firstAngle = m.standard == drawing::DraftingStandard::Iso;
        if (m.standard == drawing::DraftingStandard::Ansi) {
            m.units.system = UnitSystem::Inch;
            m.units.decimals = 3;
            m.sheets.front().paper = drawing::Paper::AnsiB;
        }
        if (!sheet.is_none()) {
            m.sheets.front().paper = paperFrom(sheet.cast<std::string>());
        }
        if (std::none_of(m.properties.begin(), m.properties.end(), [](const auto& p) { return p.name == QLatin1String("Date"); })) {
            m.properties.push_back({QStringLiteral("Date"), QDate::currentDate().toString(Qt::ISODate)});
        }
    });
    return d;
}

PyView addView(const PyDrawing& d, const py::object& source, const std::string& orientation, const py::object& at,
               const py::object& scale, int turns, bool hidden, const py::object& exploded,
               bool flat, bool table) {
    drawing::View v;
    v.file = modelFile(source);
    if (!exploded.is_none() && !(py::isinstance<py::bool_>(exploded) && !exploded.cast<bool>())) {
        // An exploded view of the assembly: by name, or True for the one it shows (or its first).
        const assembly::PartCache::Entry& entry = d.drawing().cache().get(v.file);
        if (!entry.assembly || entry.assembly->explodedViews.empty()) {
            fail(QStringLiteral("%1 has no exploded views.").arg(QFileInfo(v.file).fileName()));
        }
        const assembly::AssemblyModel& a = *entry.assembly;
        if (py::isinstance<py::bool_>(exploded)) {
            v.exploded = a.exploded.isNull() ? a.explodedViews.front().id : a.exploded;
        } else {
            const QString name = q(py::str(py::isinstance<py::str>(exploded) ? exploded : exploded.attr("name")).cast<std::string>());
            for (const assembly::ExplodedView& e : a.explodedViews) {
                if (e.name == name) {
                    v.exploded = e.id;
                }
            }
            if (v.exploded.isNull()) {
                fail(QStringLiteral("%1 has no exploded view '%2'.").arg(QFileInfo(v.file).fileName(), name));
            }
        }
    }
    v.flatPattern = flat || table;
    v.bendTable = table;
    v.orientation = orientationFrom(orientation);
    v.scale = scaleOf(scale);
    v.turns = ((turns % 4) + 4) % 4;
    v.hiddenLines = hidden;
    const drawing::Sheet& s = d.drawing().sheet();
    v.at = {s.width() / 2.0, s.height() / 2.0};
    if (!at.is_none()) {
        v.at = onSheet(at.cast<std::pair<double, double>>());
    }
    QUuid id;
    change(
        d, QStringLiteral("Model View"), [&](drawing::DrawingModel& m) { id = drawing::addView(m, current(d, m), v); },
        [&](const drawing::DrawingModel& m) {
            const drawing::View& made = *m.sheetOf(id)->view(id);
            if (made.state == drawing::ViewState::Failed || made.state == drawing::ViewState::Missing) {
                fail(made.message);
            }
        });
    return PyView{d, id};
}

PyView harnessView(const PyDrawing& d, const py::object& source, const std::string& style, const py::object& at,
                   const py::object& scale, int trunk, int direction, bool single, bool reverse, const std::string& route) {
    drawing::View v;
    v.kind = drawing::ViewKind::Harness;
    v.file = modelFile(source);
    const auto& entry = d.drawing().cache().get(v.file);
    if (!entry.part || entry.assembly) throw Error("Choose a saved part with a route.");
    const doc::Feature* feature = nullptr;
    for (const auto& f : entry.part->features) {
        if (!f.routed || (!route.empty() && f.name != q(route))) continue;
        if (feature) throw Error("Choose one route by name with route=.");
        feature = &f;
    }
    if (!feature || trunk < 0 || size_t(trunk) >= feature->route->segments.size())
        throw Error("Choose a built route and a zero-based trunk segment on it.");
    if (style != "compact" && style != "true")
        throw Error("Choose compact or true for the harness style.");
    if (direction % 90) throw Error("Choose a direction in steps of 90 degrees.");
    v.harness = {feature->id, feature->route->segments[trunk].id, style == "compact", single, reverse};
    v.turns = (direction / 90 % 4 + 4) % 4;
    v.scale = scaleOf(scale);
    v.at = at.is_none() ? drawing::formatOf(d.drawing().model(), d.drawing().sheet()).area.middle()
                        : onSheet(at.cast<std::pair<double, double>>());
    const auto id = v.id;
    change(d, QStringLiteral("Harness View"), [&](drawing::DrawingModel& m) {
        drawing::addView(m, current(d, m), v);
    }, [&](const drawing::DrawingModel& m) {
        const auto& made = *m.sheetOf(id)->view(id);
        if (!made.projection) fail(made.message);
    });
    return {d, id};
}

// A view made from another one, put beside its parent or at `at`.
PyView addFrom(const PyView& parent, const QString& what, drawing::View v, const py::object& at, std::optional<drawing::Side> side) {
    if (parent.get().kind == drawing::ViewKind::Harness) throw Error("Choose a model view as the parent.");
    v.parent = parent.id;
    std::optional<drawing::P2> place;
    if (!at.is_none()) {
        place = onSheet(at.cast<std::pair<double, double>>());
    }
    const PyDrawing& d = parent.drawing;
    QUuid id;
    change(
        d, what,
        [&](drawing::DrawingModel& m) {
            drawing::Sheet& s = *m.sheetOf(parent.id);
            v.at = s.view(parent.id)->at;
            if (v.kind != drawing::ViewKind::Projected && v.label.isEmpty()) {
                v.label = drawing::nextLabel(m);
            }
            id = drawing::addView(m, s, v);
            drawing::refresh(m);
            drawing::View& made = *s.view(id);
            const drawing::Box2 from = s.view(parent.id)->box(), own = made.box();
            const drawing::P2 middle = own.isEmpty() ? made.at : own.middle();
            if (!place) {
                constexpr double kGap = 20.0;
                const double dx = 0.5 * (from.width() + own.width()) + kGap, dy = 0.5 * (from.height() + own.height()) + kGap;
                const drawing::Side to = side.value_or(drawing::sectionSide(v.from, v.to, m.firstAngle));
                place = from.middle() + (to == drawing::Side::Left    ? drawing::P2{-dx, 0.0}
                                         : to == drawing::Side::Right ? drawing::P2{dx, 0.0}
                                         : to == drawing::Side::Above ? drawing::P2{0.0, dy}
                                                                      : drawing::P2{0.0, -dy});
            }
            made.at = made.at + (*place - middle); // refresh() lines it up with its parent
        },
        [&](const drawing::DrawingModel& m) {
            const drawing::View& made = *m.sheetOf(id)->view(id);
            if (made.state == drawing::ViewState::Failed) {
                fail(made.message);
            }
        });
    const PyView out{d, id};
    if (out.get().state == drawing::ViewState::Warning) {
        warn(out.get().message);
    }
    return out;
}

drawing::P2 inParent(const std::pair<double, double>& p) { return {finite(p.first, "A place"), finite(p.second, "A place")}; }

PyView sectionView(const PyView& parent, const std::pair<double, double>& from, const std::pair<double, double>& to,
                   const py::object& at, const std::string& label, const py::object& scale, bool cutAll) {
    drawing::View v;
    v.kind = drawing::ViewKind::Section;
    if (parent.get().kind == drawing::ViewKind::Detail) {
        throw Error("Cut the view the detail was made from.");
    }
    v.from = inParent(from);
    v.to = inParent(to);
    if (sketch::length(v.to - v.from) < 1e-6) {
        throw Error("The cutting line needs two different ends.");
    }
    v.label = q(label);
    v.scale = scaleOf(scale);
    v.hiddenLines = v.tangentLines = false;
    v.cutAll = cutAll;
    return addFrom(parent, QStringLiteral("Section View"), std::move(v), at, std::nullopt);
}

PyView detailView(const PyView& parent, const std::pair<double, double>& center, double radius, const py::object& at,
                  const std::string& label, const py::object& scale) {
    const drawing::View& p = parent.get();
    drawing::View v;
    v.kind = drawing::ViewKind::Detail;
    if (p.kind == drawing::ViewKind::Detail) {
        throw Error("A detail view cannot show a detail view: use the view it came from.");
    }
    if (!(radius > 1e-6 && radius < 1e9)) {
        throw Error("The circle of a detail needs a radius above zero.");
    }
    v.center = inParent(center);
    v.radius = radius;
    v.label = q(label);
    v.scale = scaleOf(scale);
    v.hiddenLines = p.hiddenLines;
    v.tangentLines = p.tangentLines;
    return addFrom(parent, QStringLiteral("Detail View"), std::move(v), at, drawing::Side::Right);
}

PyView projectedView(const PyView& parent, const std::string& side, const py::object& at, const std::optional<bool>& hidden) {
    static const std::map<std::string, drawing::Side> sides{{"left", drawing::Side::Left}, {"right", drawing::Side::Right},
                                                            {"above", drawing::Side::Above}, {"below", drawing::Side::Below}};
    const auto it = sides.find(side);
    if (it == sides.end()) {
        throw Error("The side is \"left\", \"right\", \"above\" or \"below\".");
    }
    if (parent.get().kind == drawing::ViewKind::Detail) {
        throw Error("Look at the view the detail was made from.");
    }
    drawing::View v;
    v.kind = drawing::ViewKind::Projected;
    v.side = it->second;
    v.hiddenLines = hidden.value_or(parent.get().hiddenLines);
    v.tangentLines = parent.get().tangentLines;
    return addFrom(parent, QStringLiteral("Projected View"), std::move(v), at, it->second);
}

// What a script points at, as the view holds on to it: an edge, a round face, or a point (a corner or a middle).
drawing::Anchor anchorOn(const drawing::View& view, const py::handle& what) {
    if (!view.projection) {
        throw Error("The view shows nothing to measure.");
    }
    if (view.picture) {
        const auto& lines = view.picture->lines;
        if (py::isinstance<py::str>(what)) {
            auto it = std::ranges::find(lines, py::cast<std::string>(what), &drawing::HarnessPicture::Line::name);
            if (it != lines.end()) return *drawing::anchorFor(view, int(it - lines.begin()));
        }
        throw Error("Choose a name from harness_lines.");
    }
    const std::vector<kernel::NamedShape>& bodies = view.projection->bodies;
    const auto eachEdge = [&](const auto& accept) -> std::optional<drawing::Anchor> {
        for (size_t b = 0; b < bodies.size(); ++b) {
            for (TopExp_Explorer it(bodies[b].shape, TopAbs_EDGE); it.More(); it.Next()) {
                const TopoDS_Edge edge = TopoDS::Edge(it.Current());
                if (!BRep_Tool::Degenerated(edge)) {
                    if (std::optional<drawing::Anchor> found = accept(static_cast<int>(b), edge, BRepAdaptor_Curve(edge))) {
                        return found;
                    }
                }
            }
        }
        return std::nullopt;
    };
    if (py::isinstance<PyEdge>(what)) {
        const PyEdge edge = what.cast<PyEdge>();
        const BRepAdaptor_Curve c(edge.shape);
        const gp_Pnt a = c.Value(c.FirstParameter()), b = c.Value(c.LastParameter()),
                     m = c.Value(0.5 * (c.FirstParameter() + c.LastParameter()));
        if (auto found = eachEdge([&](int body, const TopoDS_Edge& e, const BRepAdaptor_Curve& o) -> std::optional<drawing::Anchor> {
                const gp_Pnt x = o.Value(o.FirstParameter()), y = o.Value(o.LastParameter());
                const bool same = o.GetType() == c.GetType() && o.Value(0.5 * (o.FirstParameter() + o.LastParameter())).Distance(m) < 1e-5 &&
                                  ((x.Distance(a) < 1e-5 && y.Distance(b) < 1e-5) || (x.Distance(b) < 1e-5 && y.Distance(a) < 1e-5));
                return same ? std::optional(drawing::edgeAnchor(view, body, e)) : std::nullopt;
            })) {
            return *found;
        }
        throw Error("The view does not show this edge: save the model, and pick an edge of what the view shows.");
    }
    if (py::isinstance<PyFace>(what)) {
        const PyFace face = what.cast<PyFace>();
        const kernel::FaceSignature wanted = kernel::signatureOf(face.shape);
        for (const kernel::NamedShape& body : bodies) {
            for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
                const kernel::FaceSignature s = kernel::signatureOf(TopoDS::Face(it.Current()));
                if (s.surface == wanted.surface && s.centroid.Distance(wanted.centroid) < 1e-5 &&
                    std::abs(s.area - wanted.area) < 1e-6 * std::max(1.0, wanted.area)) {
                    drawing::Anchor a;
                    a.kind = drawing::Anchor::Kind::Face;
                    a.face = kernel::referenceTo(body, TopoDS::Face(it.Current()));
                    return a;
                }
            }
        }
        throw Error("The view does not show this face: save the model, and pick a face of what the view shows.");
    }
    std::array<double, 3> p{};
    try {
        p = what.cast<std::array<double, 3>>();
    } catch (const py::cast_error&) {
        throw Error("Give an edge, a round face or a point (x, y, z) of the model.");
    }
    const gp_Pnt at(p[0], p[1], p[2]);
    const auto pointOf = [&](int body, const TopoDS_Edge& e, drawing::Anchor::At where) {
        drawing::Anchor a = drawing::edgeAnchor(view, body, e, where);
        a.hint = p;
        return a;
    };
    if (auto found = eachEdge([&](int body, const TopoDS_Edge& e, const BRepAdaptor_Curve& c) -> std::optional<drawing::Anchor> {
            const bool closed = c.Value(c.FirstParameter()).Distance(c.Value(c.LastParameter())) < 1e-7;
            if (!closed && c.Value(c.FirstParameter()).Distance(at) < 1e-5) {
                return pointOf(body, e, drawing::Anchor::At::Start);
            }
            if (!closed && c.Value(c.LastParameter()).Distance(at) < 1e-5) {
                return pointOf(body, e, drawing::Anchor::At::End);
            }
            return std::nullopt;
        })) {
        return *found;
    }
    if (auto found = eachEdge([&](int body, const TopoDS_Edge& e, const BRepAdaptor_Curve& c) -> std::optional<drawing::Anchor> {
            if (c.GetType() == GeomAbs_Circle && c.Circle().Location().Distance(at) < 1e-5) {
                return pointOf(body, e, drawing::Anchor::At::Centre);
            }
            if (c.Value(0.5 * (c.FirstParameter() + c.LastParameter())).Distance(at) < 1e-5) {
                return pointOf(body, e, drawing::Anchor::At::Middle);
            }
            return std::nullopt;
        })) {
        return *found;
    }
    throw Error("There is no corner, middle of an edge or centre of a round edge at that point.");
}

drawing::Tolerance toleranceFrom(const py::object& value) {
    drawing::Tolerance t;
    if (value.is_none()) {
        return t;
    }
    if (py::isinstance<py::str>(value)) {
        if (value.cast<std::string>() != "reference") {
            throw Error("A tolerance is a number, (upper, lower), (upper, lower, \"limits\") or \"reference\".");
        }
        t.kind = drawing::Tolerance::Kind::Reference;
    } else if (py::isinstance<py::tuple>(value) || py::isinstance<py::list>(value)) {
        const auto all = value.cast<py::sequence>();
        const bool limits = all.size() == 3 && py::isinstance<py::str>(all[2]) && all[2].cast<std::string>() == "limits";
        if (all.size() != 2 && !limits) {
            throw Error("A tolerance is a number, (upper, lower), (upper, lower, \"limits\") or \"reference\".");
        }
        t.kind = limits ? drawing::Tolerance::Kind::Limits : drawing::Tolerance::Kind::Deviation;
        t.upper = finite(all[0].cast<double>(), "A tolerance");
        t.lower = finite(all[1].cast<double>(), "A tolerance");
    } else {
        t.kind = drawing::Tolerance::Kind::Symmetric;
        t.upper = std::abs(finite(value.cast<double>(), "A tolerance"));
    }
    return t;
}

PyAnnotation addDimension(const PyView& v, const py::object& first, const py::object& second, const std::string& type,
                          const py::object& at, const std::string& text, const std::string& prefix, const std::string& suffix,
                          const py::object& tolerance, const std::optional<int>& decimals) {
    const drawing::View& view = v.get();
    drawing::Annotation n;
    n.type = drawing::AnnotationType::Dimension;
    n.view = v.id;
    n.anchors[0] = anchorOn(view, first);
    const bool two = !second.is_none();
    if (two) {
        n.anchors[1] = anchorOn(view, second);
    }
    std::optional<drawing::P2> place;
    if (!at.is_none()) {
        place = onSheet(at.cast<std::pair<double, double>>());
    }
    if (type.empty()) {
        const drawing::Box2 box = view.box();
        const std::optional<drawing::DimensionType> fits =
            drawing::dimensionFor(view, n.anchors[0], two ? &n.anchors[1] : nullptr, view.fromSheet(place.value_or(box.middle())));
        if (!fits) {
            throw Error("What was given makes no dimension in this view.");
        }
        n.dimension = *fits;
    } else {
        const auto it = std::ranges::find_if(kDimensionNames, [&](const NamedType& t) { return type == t.name; });
        if (it == std::end(kDimensionNames)) {
            throw Error("There is no dimension '" + type + "': \"horizontal\", \"vertical\", \"aligned\", \"angle\", \"radius\", "
                        "\"diameter\", \"ordinate_x\", \"ordinate_y\" or \"chamfer\".");
        }
        n.dimension = it->type;
    }
    n.text = q(text);
    n.prefix = q(prefix);
    n.suffix = q(suffix);
    n.tolerance = toleranceFrom(tolerance);
    if (decimals && (*decimals < 0 || *decimals > 8)) {
        throw Error("Decimals are 0 to 8.");
    }
    n.decimals = decimals.value_or(-1);
    change(
        v.drawing, QStringLiteral("Dimension"),
        [&](drawing::DrawingModel& m) {
            drawing::Sheet& s = *m.sheetOf(v.id);
            s.annotations.push_back(n);
            drawing::resolveAnnotations(m, s);
            if (place) {
                drawing::Annotation& made = *s.annotation(n.id);
                made.place = *place - drawing::originOf(s, made);
            } else {
                drawing::arrange(m, s, {n.id});
            }
        },
        [&](const drawing::DrawingModel& m) {
            const drawing::Sheet& s = *m.sheetOf(n.id);
            const drawing::Annotation& made = *s.annotation(n.id);
            if (made.state == drawing::AnnotationState::Dangling || drawing::itemsOf(m, s, made).empty()) {
                fail(made.message.isEmpty() ? QStringLiteral("What was given makes no such dimension in this view.") : made.message);
            }
        });
    return {v.drawing, n.id};
}

std::vector<PyAnnotation> annotationsOf(const PyDrawing& d, const QUuid& view, bool dimensions) {
    std::vector<PyAnnotation> all;
    for (const drawing::Annotation& a : d.drawing().sheet().annotations) {
        if ((view.isNull() || a.view == view) && (!dimensions || a.type == drawing::AnnotationType::Dimension)) {
            all.push_back({d, a.id});
        }
    }
    return all;
}

std::vector<std::string> exportTo(const PyDrawing& d, const py::object& path) {
    const QString to = outputPath(path);
    const QString extension = QFileInfo(to).suffix().toLower();
    if (extension != QLatin1String("pdf") && extension != QLatin1String("dxf") && extension != QLatin1String("svg") &&
        extension != QLatin1String("png")) {
        throw Error("The file name has to end in .pdf, .dxf, .svg or .png.");
    }
    QString error;
    const drawing::DrawingDocument& doc = d.drawing();
    const QStringList written = drawing::exportSheets(doc.model(), doc.title(), to, &error);
    if (!error.isEmpty()) {
        fail(error);
    }
    for (const drawing::Sheet& s : doc.model().sheets) {
        for (const drawing::View& v : s.views) {
            if (v.state != drawing::ViewState::Ok && !v.message.isEmpty()) {
                warn(QStringLiteral("%1, %2: %3").arg(s.name, v.name, v.message));
            }
        }
        const auto lost = std::count_if(s.annotations.begin(), s.annotations.end(), [](const drawing::Annotation& n) {
            return n.state == drawing::AnnotationState::Dangling;
        });
        if (lost > 0) {
            warn(QStringLiteral("%1: %2 annotation(s) lost what they were attached to; they say what they last did, in red.").arg(s.name).arg(lost));
        }
        warnOffPaper(doc.model(), s);
    }
    std::vector<std::string> files;
    for (const QString& f : written) {
        files.push_back(u8(QDir::toNativeSeparators(f)));
    }
    return files;
}

} // namespace

void defineDrawing(py::module_& m) {
    py::class_<PyAnnotation> annotation(m, "Annotation",
                                        "A dimension, callout, note, table or mark on a sheet.");

    py::class_<PyView>(m, "View", "A view on a sheet.")
        .def_property(
            "configuration", [](const PyView& v) { return u8(v.get().configuration); },
            [](const PyView& v, const std::string& name) {
                const auto& item = v.get();
                if (!item.hasSource()) {
                    throw Error("Choose the configuration on the parent view.");
                }
                const auto& entry = v.drawing.drawing().cache().get(item.file, q(name));
                if (!entry.part) {
                    fail(entry.error);
                }
                change(v.drawing, QStringLiteral("Configuration"), [&](drawing::DrawingModel& m) {
                    m.sheetOf(v.id)->view(v.id)->configuration = q(name);
                });
            },
            "Part configuration name. An empty string follows the part's active configuration.")
        .def_property_readonly("name", [](const PyView& v) { return u8(v.get().name); })
        .def_property_readonly("harness_nodes", [](const PyView& v) {
            py::list out;
            static const char* kinds[] = {"connector", "clip", "junction", "splice", "free"};
            for (auto& [id, n] : harnessPicture(v).nodes) {
                const auto p = v.get().toSheet(n.at);
                const auto& edits = v.get().harness.edits;
                const auto rotation = edits && edits->rotations.contains(id) ? edits->rotations.at(id) : 0.;
                out.append(py::dict("id"_a = id, "kind"_a = kinds[n.kind], "at"_a = py::make_tuple(p.x, p.y),
                                    "angle"_a = rotation * 180 / std::numbers::pi));
            }
            return out;
        }, "Harness node ids, kinds, centres in sheet mm and connector turns in degrees.")
        .def_property_readonly("harness_runs", [](const PyView& v) {
            py::list out;
            for (auto& [id, r] : harnessPicture(v).runs)
                out.append(py::dict("id"_a = id, "parent"_a = r.reverse ? r.to : r.from, "child"_a = r.reverse ? r.from : r.to,
                                    "length"_a = r.length, "drawn"_a = r.drawn * v.get().drawnScale));
            return out;
        }, "Runs by id with node ids, model length and drawn length on paper in mm.")
        .def("arrange_harness", &rearrange, "action"_a, "id"_a = "", py::kw_only(), "angle"_a = 0.,
             "fraction"_a=.5, "at"_a = py::none(), "snap"_a = true,
             "Turn a run to an angle, bend it by an angle at a fraction, flip siblings or arrange again "
             "(again without id resets all). Use move on a node with at=(x,y) in sheet mm or rotate on a "
             "connector. Angles in degrees snap to 15 degree steps or other runs unless snap=False.")
        .def("dimension_harness", &dimensionHarness, "first"_a = "", "second"_a = "", py::kw_only(),
             "tolerance"_a = 0., "overall"_a = true,
             "Dimension the route between two node ids, or all runs and optionally the longest span in "
             "each group. Return the new aligned dimensions, with a symmetric tolerance in mm. What has one already gets no "
             "second one, but without node ids all of them are placed again, clear of the runs and of one another.")
        .def_property_readonly("harness_lines", [](const PyView& v) {
            std::vector<std::string> names;
            if (auto picture = v.get().picture)
                for (const auto& line : picture->lines) names.push_back(line.name);
            return names;
        }, "Persistent segment and node line names for dimension() in a harness view.")
        .def_property_readonly("scale", [](const PyView& v) { return v.get().drawnScale; }, "0.5 is 1:2.")
        .def_property(
            "position", [](const PyView& v) { return py::make_tuple(v.get().at.x, v.get().at.y); },
            [](const PyView& v, const std::pair<double, double>& at) {
                v.get();
                const auto to = onSheet(at);
                change(v.drawing, QStringLiteral("Move View"), [&](drawing::DrawingModel& m) { m.sheetOf(v.id)->view(v.id)->at = to; });
            },
            "Where the model's origin is: mm from the sheet's lower left corner.")
        .def_property_readonly("message", [](const PyView& v) { return u8(v.get().message); }, "What is wrong, if something is.")
        .def_property_readonly(
            "exploded",
            [](const PyView& v) {
                const drawing::View& view = v.get();
                const assembly::ExplodedView* e = view.assembly ? view.assembly->explodedView(view.exploded) : nullptr;
                return e ? py::object(py::str(u8(e->name))) : py::object(py::none());
            },
            "The name of the exploded view of the assembly it shows, or None.")
        .def_property_readonly("explode_lines", [](const PyView& v) { return v.get().explodeLines.size(); },
                               "How many explode lines it draws.")
        .def_property_readonly("label", [](const PyView& v) { return u8(v.get().label); }, "The letter of a section or detail.")
        .def_property_readonly(
            "kind",
            [](const PyView& v) {
                static const char* const names[] = {"model", "projected", "section", "detail"};
                return names[static_cast<int>(v.get().kind)];
            },
            "\"model\", \"projected\", \"section\" or \"detail\".")
        .def_property_readonly(
            "parent",
            [](const PyView& v) {
                const QUuid id = v.get().parent;
                return id.isNull() ? py::object(py::none()) : py::cast(PyView{v.drawing, id});
            },
            "The view it was made from, or None.")
        .def_property_readonly(
            "box",
            [](const PyView& v) {
                const drawing::Box2 b = v.get().box();
                return b.isEmpty() ? py::object(py::none()) : py::object(py::make_tuple(b.x0, b.y0, b.x1, b.y1));
            },
            "What it takes on the sheet: (left, bottom, right, top) in mm.")
        .def_property_readonly(
            "cut_area",
            [](const PyView& v) {
                double area = 0.0;
                if (const drawing::View& view = v.get(); view.projection) {
                    for (const drawing::CutFace& cut : view.projection->cuts) {
                        double face = 0.0; // holes go round the other way
                        for (const std::vector<drawing::P2>& loop : cut.loops) {
                            for (size_t i = 0; i < loop.size(); ++i) {
                                face += 0.5 * sketch::cross(loop[i], loop[(i + 1) % loop.size()]);
                            }
                        }
                        area += std::abs(face);
                    }
                }
                return area;
            },
            "Of a section: how much material it cuts, in mm² of the model.")
        .def(
            "place_of",
            [](const PyView& v, const std::array<double, 3>& p) {
                const drawing::P2 at = v.get().axes.project(gp_Pnt(p[0], p[1], p[2]));
                return py::make_tuple(at.x, at.y);
            },
            "point"_a, "Where the view shows a point of the model, in the view's own millimetres, as section and detail take them.")
        .def("section", &sectionView, "start"_a, "end"_a, "at"_a = py::none(), py::kw_only(), "label"_a = "", "scale"_a = py::none(),
             "cut_all"_a = false,
             "Cuts the model along a line across this view and shows the cut. The line is given in the view's own millimetres "
             "from the model's origin (see place_of); what lies to its left, going from start to end, is taken away. Screws, "
             "nuts, washers, pins and shafts of an assembly stay whole where the cut runs along them, unless cut_all. `at`: the "
             "middle of the new view on the sheet, beside this one if left out.")
        .def("detail", &detailView, "center"_a, "radius"_a, "at"_a = py::none(), py::kw_only(), "label"_a = "", "scale"_a = py::none(),
             "Shows the circle round a place of this view larger, twice its scale if none is given.")
        .def("projected", &projectedView, "side"_a, "at"_a = py::none(), py::kw_only(), "hidden_lines"_a = py::none(),
             "The model seen from the side: \"left\", \"right\", \"above\" or \"below\" says where the new view goes.")
        .def("dimension", &addDimension, "first"_a, "second"_a = py::none(), "type"_a = "", "at"_a = py::none(), py::kw_only(),
             "text"_a = "", "prefix"_a = "", "suffix"_a = "", "tolerance"_a = py::none(), "decimals"_a = py::none(),
             "Adds a dimension of an edge or a round face, or between two of them or points (x, y, z) of the model: a corner, "
             "the middle of an edge or the centre of a round one. The type follows from them, or is \"horizontal\", \"vertical\", "
             "\"aligned\", \"angle\", \"radius\", \"diameter\", \"ordinate_x\", \"ordinate_y\" or \"chamfer\". `at`: where its "
             "text goes on the sheet. `text` stands instead of the measured one, with <DIM> for it. tolerance: 0.1, (0.2, -0.1), "
             "(0.2, -0.1, \"limits\") or \"reference\".")
        .def_property_readonly("dimensions", [](const PyView& v) { v.get(); return annotationsOf(v.drawing, v.id, true); },
                               "The dimensions that belong to this view.")
        .def("delete",
             [](const PyView& v) {
                 v.get();
                 change(v.drawing, QStringLiteral("Delete"), [&](drawing::DrawingModel& m) { drawing::removeItems(m, {v.id}); });
             })
        .def("__eq__", [](const PyView& a, const PyView& b) { return a.id == b.id; }, py::is_operator())
        .def("__hash__", [](const PyView& v) { return qHash(v.id); })
        .def("__repr__", [](const PyView& v) {
            return reprOf("View", [&] { return "<View " + u8(v.get().name) + ">"; });
        });

    annotation
        .def_property_readonly("kind", [](const PyAnnotation& a) { return kindOf(a.get()); }, "\"dimension\", \"hole callout\", \"note\" ...")
        .def_property_readonly(
            "type",
            [](const PyAnnotation& a) {
                const drawing::Annotation& n = a.get();
                const auto it = std::ranges::find(kDimensionNames, n.dimension, &NamedType::type);
                return n.type == drawing::AnnotationType::Dimension ? py::object(py::str(it->name)) : py::object(py::none());
            },
            "Of a dimension: \"horizontal\", \"diameter\" ... None for others.")
        .def_property_readonly(
            "value",
            [](const PyAnnotation& a) {
                const drawing::Annotation& n = a.get();
                if (n.type != drawing::AnnotationType::Dimension) {
                    return py::object(py::none());
                }
                return py::object(py::float_(n.dimension == drawing::DimensionType::Angle ? n.value * 180.0 / std::numbers::pi : n.value));
            },
            "What a dimension measures, in mm or degrees; what it last did when it is lost. None for others.")
        .def_property_readonly(
            "text", [](const PyAnnotation& a) { return u8(drawing::textOf(a.drawing.drawing().model(), a.sheet(), a.get())); },
            "As it reads on the sheet.")
        .def_property_readonly(
            "state",
            [](const PyAnnotation& a) {
                static const char* const names[] = {"ok", "warning", "lost"};
                return names[static_cast<int>(a.get().state)];
            },
            "\"ok\", \"warning\" when what it holds on to was found again by its shape, or \"lost\" when it is gone.")
        .def_property_readonly("message", [](const PyAnnotation& a) { return u8(a.get().message); }, "What is wrong, if something is.")
        .def_property_readonly(
            "view",
            [](const PyAnnotation& a) {
                const QUuid id = a.get().view;
                return id.isNull() ? py::object(py::none()) : py::cast(PyView{a.drawing, id});
            },
            "The view it belongs to, or None.")
        .def_property_readonly(
            "rows",
            [](const PyAnnotation& a) {
                std::vector<std::vector<std::string>> rows;
                if (a.get().type == drawing::AnnotationType::Table) {
                    for (const QStringList& row : drawing::tableRows(a.drawing.drawing().model(), a.sheet(), a.get())) {
                        rows.emplace_back();
                        for (const QString& cell : row) {
                            rows.back().push_back(u8(cell));
                        }
                    }
                }
                return rows;
            },
            "The rows of a table, header first.")
        .def_property(
            "position",
            [](const PyAnnotation& a) {
                const drawing::P2 p = drawing::originOf(a.sheet(), a.get()) + a.get().place;
                return py::make_tuple(p.x, p.y);
            },
            [](const PyAnnotation& a, const std::pair<double, double>& at) {
                const drawing::P2 to = onSheet(at) - drawing::originOf(a.sheet(), a.get());
                change(a.drawing, QStringLiteral("Move"), [&](drawing::DrawingModel& m) { m.sheetOf(a.id)->annotation(a.id)->place = to; });
            },
            "Where its text (or a table's upper left corner) is on the sheet, in mm.")
        .def("delete",
             [](const PyAnnotation& a) {
                 a.get();
                 change(a.drawing, QStringLiteral("Delete"), [&](drawing::DrawingModel& m) { drawing::removeItems(m, {a.id}); });
             })
        .def("__eq__", [](const PyAnnotation& a, const PyAnnotation& b) { return a.id == b.id; }, py::is_operator())
        .def("__hash__", [](const PyAnnotation& a) { return qHash(a.id); })
        .def("__repr__", [](const PyAnnotation& a) {
            return reprOf("Annotation", [&] {
                return "<Annotation " + std::string(kindOf(a.get())) + " " +
                       u8(drawing::textOf(a.drawing.drawing().model(), a.sheet(), a.get())) + ">";
            });
        });

    py::class_<PyDrawing, PyDocument>(m, "Drawing", "A drawing document. Places are mm from the sheet's lower left corner.")
        .def("auto", &autoDrawing, "source"_a, py::kw_only(), "sheet"_a = py::none(), "front"_a = py::none(), "section"_a = true,
             "isometric"_a = true, "dimensions"_a = true, "notes"_a = true,
             "Fills the empty sheet with a finished drawing of a saved part or assembly. Without `sheet` it takes the "
             "smallest paper that shows it well, or keeps the sheet's own when that has a border or something is written on it "
             "already; the views leave room for that.")
        .def(
            "three_views",
            [](const PyDrawing& d, const py::object& source) {
                const QString file = modelFile(source);
                QString error;
                if (!d.drawing().transact(QStringLiteral("Three Views"), [&](drawing::DrawingModel& m) {
                        return drawing::threeViews(m, current(d, m), file, d.drawing().cache(), &error);
                    })) {
                    fail(error.isEmpty() ? QStringLiteral("The views could not be made.") : error);
                }
            },
            "source"_a, "Front, top and side view at a scale that fits.")
        .def("harness_view", &harnessView, "part"_a, "style"_a = "compact", py::kw_only(), "at"_a = py::none(),
             "scale"_a = py::none(), "trunk"_a = 0, "direction"_a = 0, "single"_a = false, "reverse"_a = false,
             "route"_a = "",
             "Lay out one route of a saved harness part on this sheet. Use compact for a dimensioned diagram "
             "or true for actual lengths at scale. Choose a zero-based trunk segment and direction in degrees "
             "(steps of 90). reverse swaps ends. single draws centrelines. Give route by name if there are several.")
        .def("view", &addView, "source"_a, "orientation"_a = "Front", "at"_a = py::none(), py::kw_only(), "scale"_a = py::none(),
             "turns"_a = 0, "hidden_lines"_a = true, "exploded"_a = py::none(),
             "flat_pattern"_a = false, "bend_table"_a = false,
             "Use flat_pattern=True for a sheet with bend notes or bend_table=True to include its table. "
             "A view of a saved part or assembly. `scale`: 0.5 or \"1:2\"; the sheet's without. `exploded`: an "
             "assembly's exploded view (its name, or True for the one it shows), drawn with its explode lines.")
        .def(
            "dimension",
            [](const PyDrawing& d) {
                size_t count = 0;
                change(d, QStringLiteral("Auto Dimension"),
                       [&](drawing::DrawingModel& m) { count = drawing::autoDimension(m, current(d, m)).size(); });
                return count;
            },
            "Adds the dimensions, centre marks and notes that are missing. Returns how many.")
        .def_property_readonly(
            "missing_dimensions",
            [](const PyDrawing& d) {
                std::vector<std::string> all;
                for (const QString& text : drawing::checkDimensions(d.drawing().model(), d.drawing().sheet()).missing) {
                    all.push_back(u8(text));
                }
                return all;
            },
            "What the sheet does not say about its part yet.")
        .def_property_readonly(
            "off_paper",
            [](const PyDrawing& d) {
                std::vector<std::string> all;
                for (const QString& text : drawing::offPaper(d.drawing().model(), d.drawing().sheet())) {
                    all.push_back(u8(text));
                }
                return all;
            },
            "What of the sheet lies outside its paper, wholly or in part: it would not be printed. export() warns of it.")
        .def(
            "note",
            [](const PyDrawing& d, const std::string& text, const std::pair<double, double>& at, double height) {
                onSheet(at);
                if (!(height >= 0.0 && height <= 1000.0)) {
                    throw Error("The height of a note is 0 (the standard's) to 1000 mm.");
                }
                change(d, QStringLiteral("Note"), [&](drawing::DrawingModel& m) {
                    drawing::Annotation a;
                    a.type = drawing::AnnotationType::Note;
                    a.text = q(text);
                    a.place = {at.first, at.second};
                    a.textHeight = height;
                    current(d, m).annotations.push_back(a);
                });
            },
            "text"_a, "at"_a, "height"_a = 0.0, "Writes a text on the sheet; height 0: the standard's.")
        .def(
            "bom",
            [](const PyDrawing& d, const PyView& view, bool partsOnly, bool boardParts) {
                view.get();
                bool done = false;
                change(d, QStringLiteral("Bill of Materials"), [&](drawing::DrawingModel& m) {
                    done = !drawing::addBom(m, *m.sheetOf(view.id), view.id,
                                            bomKind(partsOnly, boardParts))
                                .isNull();
                });
                if (!done) {
                    throw Error("Choose a view of an assembly or a frame.");
                }
            },
            "view"_a, "parts_only"_a = false, "board_parts"_a = false,
            "Add an assembly bill of materials or a structural cut list for a part view. board_parts=True: as for Assembly.bom().")
        .def(
            "hole_table",
            [](const PyDrawing& d, const PyView& view) {
                view.get();
                bool done = false;
                change(d, QStringLiteral("Hole Table"), [&](drawing::DrawingModel& m) {
                    done = !drawing::addHoleTable(m, *m.sheetOf(view.id), view.id).isNull();
                });
                if (!done) {
                    throw Error("Choose a view of a part that looks into its round holes, square to the part.");
                }
            },
            "view"_a, "Lists the holes the view shows with their tags, places from the lower left corner and sizes.")
        .def(
            "balloons",
            [](const PyDrawing& d, const PyView& view) {
                view.get();
                size_t count = 0;
                change(d, QStringLiteral("Auto Balloons"),
                       [&](drawing::DrawingModel& m) { count = drawing::autoBalloons(m, *m.sheetOf(view.id), view.id).size(); });
                return count;
            },
            "view"_a, "Adds a balloon for each item the view shows that has none. Returns how many.")
        .def_property_readonly("annotations", [](const PyDrawing& d) { return annotationsOf(d, {}, false); },
                               "The dimensions, callouts, notes, marks and tables on the sheet shown. The bend notes and the bend table of a "
                               "flat pattern belong to its view: the part's bend_table() has what they say.")
        .def_property_readonly("dimensions", [](const PyDrawing& d) { return annotationsOf(d, {}, true); },
                               "The dimensions on the sheet shown, with their values and whether one lost what it measured.")
        .def_property_readonly("views",
                               [](const PyDrawing& d) {
                                   std::vector<PyView> all;
                                   for (const drawing::View& v : d.drawing().sheet().views) {
                                       all.push_back({d, v.id});
                                   }
                                   return all;
                               },
                               "The views on the sheet shown.")
        .def_property_readonly("sheets",
                               [](const PyDrawing& d) {
                                   std::vector<std::string> all;
                                   for (const drawing::Sheet& s : d.drawing().model().sheets) {
                                       all.push_back(u8(s.name));
                                   }
                                   return all;
                               },
                               "The names of the sheets.")
        .def_property(
            "sheet", [](const PyDrawing& d) { return u8(d.drawing().sheet().name); },
            [](const PyDrawing& d, const std::string& name) {
                const std::vector<drawing::Sheet>& all = d.drawing().model().sheets;
                const auto at = std::find_if(all.begin(), all.end(), [&](const drawing::Sheet& s) { return s.name == q(name); });
                if (at == all.end()) {
                    throw py::key_error("there is no sheet '" + name + "'");
                }
                d.drawing().setSheetIndex(static_cast<int>(at - all.begin()));
            },
            "The sheet shown, which everything else works on.")
        .def(
            "add_sheet",
            [](const PyDrawing& d, const std::string& name, const py::object& paper) {
                for (const drawing::Sheet& s : d.drawing().model().sheets) {
                    if (!name.empty() && s.name.compare(q(name), Qt::CaseInsensitive) == 0) {
                        fail(QStringLiteral("There is a sheet called %1 already.").arg(s.name));
                    }
                }
                change(d, QStringLiteral("Add Sheet"), [&](drawing::DrawingModel& m) {
                    drawing::Sheet s;
                    const int number = ++m.sheetCount;
                    s.name = name.empty() ? QStringLiteral("Sheet%1").arg(number) : q(name);
                    s.paper = paper.is_none() ? m.sheets.front().paper : paperFrom(paper.cast<std::string>());
                    s.portrait = paper.is_none() && m.sheets.front().portrait;
                    if (s.paper == m.sheets.front().paper && s.portrait == m.sheets.front().portrait) {
                        s.format = m.sheets.front().format;
                    }
                    m.sheets.push_back(s);
                });
                d.drawing().setSheetIndex(static_cast<int>(d.drawing().model().sheets.size()) - 1);
            },
            "name"_a = "", "paper"_a = py::none(), "Adds an empty sheet and shows it.")
        .def_property(
            "scale", [](const PyDrawing& d) { return d.drawing().sheet().scale; },
            [](const PyDrawing& d, const py::object& value) {
                const std::optional<double> scale = scaleOf(value);
                if (!scale) {
                    throw Error("A scale is a number or like \"1:2\".");
                }
                change(d, QStringLiteral("Sheet Scale"), [&](drawing::DrawingModel& m) { current(d, m).scale = *scale; });
            },
            "Of the sheet shown: 0.5 or \"1:2\".")
        .def_property(
            "properties", [](const PyDrawing& d) { return propertiesOf(d.drawing().model().properties); },
            [](const PyDrawing& d, const py::dict& values) {
                const std::vector<doc::CustomProperty> all = propertiesFrom(values);
                change(d, QStringLiteral("Properties"), [&](drawing::DrawingModel& model) { model.properties = all; });
            },
            "The title block's: {\"Title\": ..., \"DrawnBy\": ...}. Set a whole new one to change them.")
        .def("export", &exportTo, "path"_a,
             "Writes every sheet: one .pdf, or a .dxf, .svg or .png for each. Returns the files written.");

    m.def("new_drawing", &newDrawing, "standard"_a = "ISO", "sheet"_a = py::none(),
          "A new drawing with an empty sheet. `standard`: \"ISO\" or \"ANSI\"; `sheet`: \"A3\", \"ANSI B\" ...");
    m.def(
        "auto_drawing",
        [](const py::object& source, const std::string& standard, const py::object& sheet) {
            modelFile(source); // before there is a drawing for nothing
            const PyDrawing d = newDrawing(standard, sheet);
            try {
                return autoDrawing(d, source, sheet, py::none(), true, true, true, true);
            } catch (...) {
                host().close(d.get());
                throw;
            }
        },
        "source"_a, "standard"_a = "ISO", "sheet"_a = py::none(), "A finished drawing of a saved part or assembly.");
}

} // namespace bl::python
