// The sketches of a board as its design keeps them: how they and the rest of the design keep in step, what is wrong with them
// in words, how they are changed, and how a file has them.

#include "board/Form.h"

#include "board/Design.h"
#include "board/Lengths.h"
#include "board/Parts.h"
#include "core/NameOrder.h"
#include "doc/BoardShape.h"
#include "doc/Equations.h"
#include "doc/PartFile.h"
#include "doc/PartModel.h"
#include "doc/Rebuild.h"
#include "electrical/Json.h"
#include "planar/Neighbours.h"
#include "sketch/Geometry.h"
#include "sketch/Solver.h"

#include <QObject>

#include <algorithm>
#include <cmath>
#include <set>

namespace bl::board {

using doc::PartModel;
using doc::SketchFeature;
using sketch::Constraint;
using sketch::ConstraintType;
using sketch::Sketch;

const SketchFeature* Form::sketch(const QUuid& id) const { return sketches ? std::as_const(*sketches).sketch(id) : nullptr; }

bool operator==(const Form& a, const Form& b) {
    if (a.outline != b.outline || a.holes != b.holes) {
        return false;
    }
    if (a.sketches == b.sketches) {
        return true;
    }
    static const PartModel none;
    const PartModel &one = a.sketches ? *a.sketches : none, &other = b.sketches ? *b.sketches : none;
    return std::ranges::equal(one.sketches, other.sketches, [](const auto& x, const auto& y) { return x.same(y); }) &&
           std::ranges::equal(one.equations, other.equations, [](const auto& x, const auto& y) { return x.sameInput(y); }) && one.external == other.external &&
           one.configurations == other.configurations && one.activeConfiguration == other.activeConfiguration;
}

const BoardHole* FormShape::hole(const QUuid& id) const {
    const auto it = std::ranges::find(holes, id, &BoardHole::id);
    return it == holes.end() ? nullptr : &*it;
}

// --- faults in words ---------------------------------------------------------------------------------------

namespace {

QString upperFirst(QString text) {
    if (!text.isEmpty()) {
        text[0] = text[0].toUpper();
    }
    return text;
}

} // namespace

QString textOf(const Fault& fault, const Design& design) {
    using Kind = Fault::Kind;
    const BoardUnit unit = design.units.system == UnitSystem::Inch ? BoardUnit::Mil : BoardUnit::Millimetre;
    const auto place = [&](Point p) {
        const Point at = p - design.layout.origin;
        return QObject::tr("X %1, Y %2").arg(shown(at.x, unit, false), shown(at.y, unit));
    };
    const bool outline = fault.sketch == design.form.outline;
    const SketchFeature* sketch = design.form.sketch(fault.sketch);
    const QString name = sketch ? sketch->name : QString();
    const QString of = outline ? QObject::tr("the outline") : QObject::tr("the keep-out %1").arg(name);
    const auto thing = [&](int curve) {
        const QString hole = design.form.holes.value(curve).name;
        const bool isHole = design.form.shape && std::ranges::any_of(design.form.shape->holes, [&](const BoardHole& h) { return h.curve == curve; });
        return !isHole ? QObject::tr("a cut-out") : hole.isEmpty() ? QObject::tr("a hole") : QObject::tr("hole %1").arg(hole);
    };
    QString text;
    switch (fault.kind) {
    case Kind::Empty: return outline ? QObject::tr("The outline is empty: draw the edge of the board in it.") : QObject::tr("The keep-out %1 is empty: it forbids nothing.").arg(name);
    case Kind::Gap:
        text = fault.at == fault.to ? QObject::tr("%1 does not close: a line ends at %2, beside others.").arg(upperFirst(of), place(fault.at))
                                    : QObject::tr("%1 does not close: a line ends at %2, and the nearest other end is %3 away, at %4.")
                                          .arg(upperFirst(of), place(fault.at), shown(Length(std::llround(std::hypot(static_cast<double>(fault.to.x - fault.at.x), static_cast<double>(fault.to.y - fault.at.y)))), unit), place(fault.to));
        break;
    case Kind::Branch: text = QObject::tr("%1 lines of %2 meet at %3. Only two can meet, one going on from the other.").arg(fault.count).arg(of, place(fault.at)); break;
    case Kind::Crossing:
        text = !outline ? QObject::tr("%1 crosses or touches itself at %2.").arg(upperFirst(of), place(fault.at))
               : design.form.shape && !design.form.shape->board.empty()
                   ? QObject::tr("A cut-out crosses or touches itself at %1.").arg(place(fault.at))
                   : QObject::tr("The edge of the board crosses or touches itself at %1.").arg(place(fault.at));
        break;
    case Kind::OverEdge: return QObject::tr("%1 reaches over the edge of the board at %2.").arg(upperFirst(thing(fault.one)), place(fault.at));
    case Kind::Together:
        text = outline ? QObject::tr("%1 and %2 run into each other at %3.").arg(upperFirst(thing(fault.other)), thing(fault.one), place(fault.at))
                       : QObject::tr("Lines of %1 cross or touch at %2.").arg(of, place(fault.at));
        break;
    case Kind::Inside: return QObject::tr("%1 lies in %2 at %3, where there is no board any more.").arg(upperFirst(thing(fault.one)), thing(fault.other), place(fault.at));
    case Kind::Outside: return QObject::tr("%1 lies outside the edge of the board, at %2.").arg(upperFirst(thing(fault.one)), place(fault.at));
    case Kind::Text: return QObject::tr("The text in %1 at %2 is not cut into the board: only lines, arcs and curves are.").arg(of, place(fault.at));
    case Kind::TooFar:
        text = QObject::tr("%1 reaches further than %2 from the origin of its sketch, at %3. Move it nearer.").arg(upperFirst(of), shown(kBoardLimit, unit), place(fault.at));
        break;
    }
    return outline ? text : text + QLatin1Char(' ') + QObject::tr("Until that is put right it forbids nothing."); // see closedLoops()
}

QList<Fault> faultsOf(const Form& form) {
    QList<Fault> all = form.shape ? form.shape->faults : QList<Fault>();
    for (const QList<Fault>& faults : form.keepOutFaults) {
        all += faults;
    }
    return all;
}

QList<Finding> formFindings(const Design& design) {
    QList<Finding> out;
    for (const Fault& fault : faultsOf(design.form)) {
        out.append({fault.sketch, textOf(fault, design)});
    }
    if (design.form.sketches) {
        for (const QString& text : doc::equationProblems(*design.form.sketches)) {
            out.append({design.form.outline, text});
        }
    }
    return out;
}

// --- keeping in step ---------------------------------------------------------------------------------------

namespace {

QString freeName(const PartModel& sketches, const QString& wish, const QUuid& except = {}) {
    if (!doc::featureNameTaken(sketches, wish, except)) {
        return wish;
    }
    // "Keep-out" -> "Keep-out2", and "Keep-out2" -> "Keep-out3".
    QString stem = wish;
    while (!stem.isEmpty() && stem.back().isDigit()) {
        stem.chop(1);
    }
    for (int i = 2;; ++i) {
        if (const QString name = stem + QString::number(i); !doc::featureNameTaken(sketches, name, except)) {
            return name;
        }
    }
}

void add(PartModel& sketches, const QUuid& id, const QString& name, Sketch sketch) {
    SketchFeature s;
    s.id = id;
    s.name = freeName(sketches, name);
    s.planeName = QStringLiteral("Front Plane");
    s.plane = doc::standardPlane(0);
    s.sketch = std::move(sketch);
    s.status = sketch::solve(s.sketch).status;
    doc::Feature entry;
    entry.id = id;
    entry.type = doc::FeatureType::Sketch;
    sketches.features.push_back(entry);
    sketches.sketches.push_back(std::move(s));
    ++sketches.sketchCount;
}

// Points as lines that are joined. Straight up and straight across stays that when a dimension changes.
Sketch sketchOf(const QList<Point>& outline) {
    Sketch s;
    std::vector<sketch::Id> lines;
    const auto mm = [](Length l) { return planar::toMm(l); };
    for (qsizetype i = 0; i < outline.size(); ++i) {
        const Point a = outline[i], b = outline[(i + 1) % outline.size()];
        if (a != b) {
            lines.push_back(s.addLine(mm(a.x), mm(a.y), mm(b.x), mm(b.y)));
        }
    }
    for (std::size_t i = 0; i < lines.size() && lines.size() > 1; ++i) {
        const sketch::Id end = s.curve(lines[i])->p2, start = s.curve(lines[(i + 1) % lines.size()])->p1;
        s.addRelation(ConstraintType::Coincident, {end, start});
    }
    for (const sketch::Id id : lines) {
        const sketch::P2 a = sketch::pointOf(s, s.curve(id)->p1), b = sketch::pointOf(s, s.curve(id)->p2);
        if (a.x == b.x || a.y == b.y) {
            s.addRelation(a.x == b.x ? ConstraintType::Vertical : ConstraintType::Horizontal, {id});
        }
    }
    return s;
}

// Adds what is drawn on the outline layer to the outline. A text there stays what it is.
bool addDrawing(Sketch& s, const Print& print, std::vector<sketch::Id>& ends) {
    const auto mm = [](Point p) { return sketch::P2{planar::toMm(p.x), planar::toMm(p.y)}; };
    const auto line = [&](Point from, Point to) {
        const sketch::P2 a = mm(from), b = mm(to);
        if (from != to) {
            const sketch::Id id = s.addLine(a.x, a.y, b.x, b.y);
            ends.push_back(s.curve(id)->p1);
            ends.push_back(s.curve(id)->p2);
        }
    };
    if (const auto* straight = std::get_if<PrintLine>(&print.shape)) {
        line(straight->from, straight->to);
    } else if (const auto* arc = std::get_if<PrintArc>(&print.shape)) {
        const sketch::P2 c = mm(arc->centre);
        if (std::abs(arc->sweep) >= 360.0) {
            s.addCircle(c.x, c.y, planar::toMm(arc->radius));
        } else if (arc->sweep != 0.0) {
            const auto end = [&](double degrees) { return mm(arc->centre + planar::turned({arc->radius, 0}, degrees)); };
            sketch::P2 a = end(arc->from), b = end(arc->from + arc->sweep);
            if (arc->sweep < 0.0) {
                std::swap(a, b);
            }
            const sketch::Id id = s.addArc(c.x, c.y, a.x, a.y, b.x, b.y);
            ends.push_back(s.curve(id)->p1);
            ends.push_back(s.curve(id)->p2);
        }
    } else if (const auto* area = std::get_if<PrintArea>(&print.shape)) {
        for (qsizetype i = 0; i < area->outline.size(); ++i) {
            line(area->outline[i], area->outline[(i + 1) % area->outline.size()]);
        }
    } else {
        return false;
    }
    return true;
}

void drop(PartModel& sketches, const QUuid& id) {
    const PartModel before = sketches;
    std::erase_if(sketches.sketches, [&](const SketchFeature& s) { return s.id == id; });
    std::erase_if(sketches.features, [&](const doc::Feature& f) { return f.id == id; });
    std::erase_if(sketches.external, [&](const doc::ExternalReference& r) { return r.feature == id; });
    doc::dropLostEquations(sketches, before);
}

// Other lines in a sketch. What set the values of the old ones means nothing for the new ones.
void redraw(PartModel& sketches, SketchFeature& s, Sketch fresh) {
    std::erase_if(sketches.equations, [&](const doc::Equation& e) { return e.target.startsWith(s.name + QLatin1Char('.')); });
    std::erase_if(sketches.external, [&](const doc::ExternalReference& r) { return r.feature == s.id; });
    fresh.goOnFrom(s.sketch.nextId());
    s.sketch = std::move(fresh);
    s.status = sketch::solve(s.sketch).status;
}

QString freeHoleName(const QMap<int, HoleNote>& holes) {
    std::set<QString> taken;
    for (const HoleNote& note : holes) {
        taken.insert(note.name);
    }
    for (int i = 1;; ++i) {
        if (const QString name = QStringLiteral("H%1").arg(i); !taken.contains(name)) {
            return name;
        }
    }
}

} // namespace

void followForm(Design& design, const Design* before) {
    Form& form = design.form;
    auto& keepOuts = design.layout.keepOuts;
    if (form.isEmpty() && keepOuts.isEmpty() && design.layout.drawings.isEmpty() && !form.shape) {
        return;
    }
    std::shared_ptr<PartModel> next; // once something is taken in
    const auto edit = [&]() -> PartModel& {
        if (!next) {
            next = form.sketches ? std::make_shared<PartModel>(*form.sketches) : std::make_shared<PartModel>();
        }
        return *next;
    };
    const auto sketchNow = [&](const QUuid& id) { return next ? std::as_const(*next).sketch(id) : form.sketch(id); };

    if (form.sketches && !form.worked && !doc::hasBuildResults(*form.sketches)) {
        edit(); // from a file: its equations are worked out as those of a part are
    }
    if (before) {
        std::vector<QUuid> touched;
        SharedMap<KeepOut>::differences(before->layout.keepOuts, keepOuts, [&](const QUuid& id) { touched.push_back(id); });
        for (const QUuid& id : touched) {
            const KeepOut *was = before->layout.keepOuts.find(id), *is = keepOuts.find(id);
            const SketchFeature* sketch = sketchNow(id);
            if (!was || !sketch || form.sketches != before->form.sketches) {
                continue; // a change of the sketch itself counts for more
            }
            if (!is) {
                drop(edit(), id);
                continue;
            }
            if (is->name != was->name && !is->name.isEmpty() && is->name != sketch->name) {
                PartModel& model = edit();
                SketchFeature& s = *model.sketch(id);
                const QString old = std::exchange(s.name, freeName(model, is->name, id));
                doc::renameInEquations(model, old, s.name);
            }
            if (is->outline != was->outline && is->outline.size() > 2) {
                PartModel& model = edit();
                redraw(model, *model.sketch(id), sketchOf(is->outline));
            }
        }
    }

    std::vector<sketch::Id> ends;
    std::vector<QUuid> taken;
    Sketch lines;
    bool any = false;
    for (const Drawing& d : design.layout.drawings) {
        if (d.print.layer.kind == LayerKind::Outline && !std::holds_alternative<PrintText>(d.print.shape)) {
            taken.push_back(d.id);
        }
    }
    if (!taken.empty()) {
        std::ranges::sort(taken); // the numbers of the lines do not depend on where the list has them
        if (const SketchFeature* outline = sketchNow(form.outline)) {
            lines = outline->sketch;
        }
        for (const QUuid& id : taken) {
            any = addDrawing(lines, design.layout.drawings.find(id)->print, ends) || any;
            design.layout.drawings.remove(id);
        }
        sketch::joinEnds(lines, ends, planar::toMm(kJoined));
    }
    if (any) {
        PartModel& model = edit();
        if (SketchFeature* outline = model.sketch(form.outline)) {
            outline->sketch = std::move(lines);
            outline->status = sketch::solve(outline->sketch).status;
        } else {
            form.outline = QUuid::createUuid();
            add(model, form.outline, QStringLiteral("Outline"), std::move(lines));
        }
    }
    for (const KeepOut& k : std::as_const(keepOuts)) {
        if (!sketchNow(k.id) && k.outline.size() > 2) {
            add(edit(), k.id, k.name.isEmpty() ? QStringLiteral("Keep-out1") : k.name, sketchOf(k.outline));
        }
    }
    if (next) {
        doc::rebuild(*next, form.sketches.get());
        form.sketches = std::move(next);
    }
    if (!form.outline.isNull() && !form.sketch(form.outline)) {
        form.outline = {};
        form.holes.clear();
    }

    const auto isAsBefore = [&](const QUuid& id) {
        const SketchFeature* was = form.worked ? std::as_const(*form.worked).sketch(id) : nullptr;
        const SketchFeature* is = form.sketch(id);
        return was && is && (was == is || (was->name == is->name && was->sketch == is->sketch));
    };
    const SketchFeature* outline = form.sketch(form.outline);
    if (!outline) {
        form.shape.reset();
    } else if (!form.shape || form.shape->sketch != form.outline || form.shape->notes != form.holes || !isAsBefore(form.outline)) {
        FormShape shape = shapeOf(outline->sketch);
        for (const int curve : form.holes.keys()) {
            if (!outline->sketch.curve(curve)) {
                form.holes.remove(curve);
            }
        }
        for (BoardHole& hole : shape.holes) {
            HoleNote& note = form.holes[hole.curve];
            if (note.name.isEmpty()) {
                note.name = freeHoleName(form.holes);
            }
            hole.id = QUuid::createUuidV5(form.outline, QByteArray::number(hole.curve));
            hole.name = note.name;
            hole.plated = note.plated;
        }
        for (Fault& fault : shape.faults) {
            fault.sketch = form.outline;
        }
        shape.sketch = form.outline;
        shape.notes = form.holes;
        form.shape = std::make_shared<const FormShape>(std::move(shape));
    }
    QMap<QUuid, QList<Fault>> faults;
    std::vector<KeepOut> fresh;
    for (const KeepOut& k : std::as_const(keepOuts)) {
        const SketchFeature* sketch = form.sketch(k.id);
        if (!sketch) {
            continue;
        }
        if (k.name == sketch->name && !k.outline.isEmpty() && isAsBefore(k.id)) {
            if (const auto was = form.keepOutFaults.constFind(k.id); was != form.keepOutFaults.cend()) {
                faults.insert(k.id, *was); // of a text, say
            }
            continue;
        }
        QList<Fault> wrong;
        KeepOut now = k;
        now.outline = oneOutline(closedLoops(sketch->sketch, &wrong));
        now.name = sketch->name;
        fresh.push_back(std::move(now));
        for (Fault& fault : wrong) {
            fault.sketch = k.id;
        }
        if (!wrong.isEmpty()) {
            faults.insert(k.id, wrong);
        }
    }
    for (KeepOut& k : fresh) {
        keepOuts.put(std::move(k));
    }
    form.keepOutFaults = std::move(faults);
    form.worked = form.sketches;
}

// --- changing it --------------------------------------------------------------------------------------------

void setOutline(PartModel& sketches, Form& form, Sketch outline, const QMap<int, HoleNote>& notes) {
    QMap<int, HoleNote> holes = notes;
    if (form.shape) {
        const auto near = [](Point a, Point b) { return std::abs(a.x - b.x) <= kJoined && std::abs(a.y - b.y) <= kJoined; };
        for (const BoardHole& fresh : shapeOf(outline).holes) {
            if (holes.contains(fresh.curve)) {
                continue;
            }
            for (const BoardHole& old : form.shape->holes) {
                const bool known = std::ranges::any_of(holes, [&](const HoleNote& note) { return note.name == old.name; });
                if (!known && near(old.from, fresh.from) && near(old.to, fresh.to)) {
                    holes.insert(fresh.curve, {old.name, old.plated});
                    break;
                }
            }
        }
    }
    form.holes = std::move(holes);
    if (SketchFeature* there = sketches.sketch(form.outline)) {
        redraw(sketches, *there, std::move(outline));
        return;
    }
    form.outline = QUuid::createUuid();
    add(sketches, form.outline, QStringLiteral("Outline"), std::move(outline));
}

QUuid addSketch(PartModel& sketches, const QString& name, Sketch sketch) {
    const QUuid id = QUuid::createUuid();
    add(sketches, id, name, std::move(sketch));
    return id;
}

void removeSketch(PartModel& sketches, const QUuid& id) { drop(sketches, id); }

namespace {

// The dimension that sets the size of a circle or an arc, or of one that is held equal to it.
sketch::Id sizeDimension(const Sketch& s, sketch::Id curve) {
    std::set<sketch::Id> same{curve};
    for (bool grown = true; grown;) {
        grown = false;
        for (const Constraint& c : s.constraints()) {
            if (c.type == ConstraintType::Equal && c.refs.size() == 2 && same.contains(c.refs[0]) != same.contains(c.refs[1])) {
                same.insert(c.refs.begin(), c.refs.end());
                grown = true;
            }
        }
    }
    for (const Constraint& c : s.constraints()) {
        if ((c.type == ConstraintType::Radius || c.type == ConstraintType::Diameter) && c.driving && !c.refs.empty() && same.contains(c.refs[0])) {
            return c.with ? c.with : c.id;
        }
    }
    return 0;
}

} // namespace

QString changeHole(PartModel& sketches, Form& form, const BoardHole& hole, const HoleChange& change) {
    HoleNote note{hole.name, hole.plated};
    if (change.name) {
        note.name = change.name->trimmed();
        if (note.name.isEmpty()) {
            return QObject::tr("A hole needs a name.");
        }
        for (auto it = form.holes.cbegin(); it != form.holes.cend(); ++it) {
            if (it.key() != hole.curve && it->name == note.name) {
                return QObject::tr("There is a hole %1 already.").arg(note.name);
            }
        }
    }
    note.plated = change.plated.value_or(note.plated);
    if (change.size && *change.size != hole.size) {
        SketchFeature* outline = sketches.sketch(form.outline);
        if (!outline || !outline->sketch.curve(hole.curve)) {
            return QObject::tr("The hole is not there any more.");
        }
        if (*change.size < 10'000 || *change.size > kBoardLimit) {
            return QObject::tr("A hole is between 0.01 and %1 mm wide.").arg(planar::toMm(kBoardLimit));
        }
        Sketch s = outline->sketch;
        const double mm = planar::toMm(*change.size);
        // Of a slot the round ends have the size.
        sketch::Id round = hole.curve;
        if (s.curve(round)->type == sketch::CurveType::Line) {
            for (const FormLoop& loop : shapeOf(s).loops) {
                if (std::ranges::any_of(loop.lines, [&](const FormLine& l) { return l.curve == hole.curve; })) {
                    round = std::ranges::find_if(loop.lines, [](const FormLine& l) { return l.centre.has_value(); })->curve;
                }
            }
        }
        const sketch::Id dimension = sizeDimension(s, round);
        if (dimension) {
            if (const QString value = doc::dimensionValueName(sketches, form.outline, dimension); doc::equationSetting(sketches, value)) {
                return QObject::tr("An equation sets the size of %1 (%2). Change it there.").arg(hole.name, value);
            }
            Constraint& c = *s.constraint(dimension);
            c.value = c.type == ConstraintType::Radius ? mm / 2.0 : mm;
        } else if (s.curve(round)->type == sketch::CurveType::Circle) {
            s.curve(round)->radius = mm / 2.0;
        }
        const sketch::Id held = dimension ? 0 : s.addDimension(ConstraintType::Diameter, {round}, mm);
        s.followDimensions();
        const sketch::SolveResult solved = sketch::solve(s);
        if (!solved.converged) {
            return QObject::tr("The relations of the outline do not leave room for %1 to change its size. Edit the outline instead.").arg(hole.name);
        }
        if (held) {
            s.remove(held);
        }
        outline->sketch = std::move(s);
        outline->status = sketch::solve(outline->sketch).status;
    }
    form.holes.insert(hole.curve, note);
    return {};
}

// --- in three dimensions ------------------------------------------------------------------------------------

namespace {

using Loop = doc::BoardShape::Loop;

Loop loopFrom(const std::vector<FormLine>& lines) {
    Loop out;
    QHash<int, int> parts;
    const auto add = [&](int curve, Point from, Point to, std::optional<Point> via) {
        const int part = parts[curve]++; // the name of its wall: the number of its curve, which stays
        out.push_back({part == 0 ? std::to_string(curve) : std::to_string(curve) + "-" + std::to_string(part + 1), from, to, via});
    };
    for (const FormLine& line : lines) {
        if (!line.centre) {
            add(line.curve, line.from, line.to, {});
            continue;
        }
        const auto middle = [&](Point from, Point to) {
            const std::vector<Point> points = line.clockwise ? arcPoints(*line.centre, to, from) : arcPoints(*line.centre, from, to);
            return points[points.size() / 2];
        };
        if (line.from == line.to) { // round: in two halves
            const Point across = middle(line.from, line.to);
            add(line.curve, line.from, across, middle(line.from, across));
            add(line.curve, across, line.to, middle(across, line.to));
        } else {
            add(line.curve, line.from, line.to, middle(line.from, line.to));
        }
    }
    return out;
}

// An area without its inner boundaries: cut through the middle of each, until none is left.
void withoutHoles(const planar::Area& area, std::vector<planar::Ring>& out) {
    for (const planar::Ring& ring : area.rings()) {
        double twice = 0.0;
        for (std::size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
            twice += static_cast<double>(ring[j].x - ring[0].x) * static_cast<double>(ring[i].y - ring[0].y) - static_cast<double>(ring[i].x - ring[0].x) * static_cast<double>(ring[j].y - ring[0].y);
        }
        if (twice < 0.0) {
            planar::Bounds box, all = area.bounds();
            for (const Point p : ring) {
                box.add(p);
            }
            const Length middle = (box.low.x + box.high.x) / 2;
            withoutHoles(area.intersect(planar::Area::rectangle(all.low, {middle, all.high.y})), out);
            withoutHoles(area.intersect(planar::Area::rectangle({middle, all.low.y}, all.high)), out);
            return;
        }
    }
    out.insert(out.end(), area.rings().begin(), area.rings().end());
}

} // namespace

doc::BoardShape boardShapeOf(const Design& design) {
    doc::BoardShape out;
    out.thickness = design.layout.stack.thickness();
    const auto shape = design.form.shape;
    if (shape && !shape->board.empty()) {
        for (const FormLoop& loop : shape->loops) {
            const auto hole = std::ranges::find_if(shape->holes, [&](const BoardHole& h) {
                return loop.kind == FormLoop::Kind::Hole && std::ranges::any_of(loop.lines, [&](const FormLine& l) { return l.curve == h.curve; });
            });
            if (loop.kind == FormLoop::Kind::Edge) {
                out.outline = loopFrom(loop.lines);
            } else if (hole == shape->holes.end() || hole->isSlot()) {
                out.cutouts.push_back(loopFrom(loop.lines));
            }
        }
        for (const BoardHole& h : shape->holes) {
            if (!h.isSlot()) {
                out.holes.push_back({.name = h.name.toStdString(), .at = h.from, .diameter = h.size, .plated = h.plated, .sourceId = std::to_string(h.curve)});
            }
        }
    }
    std::vector<const KeepOut*> keepOuts;
    for (const KeepOut& k : design.layout.keepOuts) {
        keepOuts.push_back(&k);
    }
    std::ranges::sort(keepOuts, {}, [](const KeepOut* k) { return std::pair(k->name, k->id); });
    for (const KeepOut* k : keepOuts) {
        const SketchFeature* sketch = design.form.sketch(k->id);
        const auto has = [&](bool bottom) { return k->layers.isEmpty() || k->layers.contains(Layer{LayerKind::Copper, bottom}); };
        if (!sketch || (!has(false) && !has(true))) {
            continue; // of layers inside the board there is nothing to see
        }
        std::vector<Loop> boundaries;
        const std::vector<FormLoop> loops = closedLoops(sketch->sketch);
        if (loops.size() == 1) {
            boundaries.push_back(loopFrom(loops[0].lines));
        } else if (!loops.empty()) {
            std::vector<planar::Ring> rings, parts;
            for (const FormLoop& loop : loops) {
                rings.push_back(loop.ring);
            }
            withoutHoles(planar::Area::clean(rings), parts);
            for (const planar::Ring& ring : parts) {
                Loop loop;
                for (std::size_t i = 0; i < ring.size(); ++i) {
                    loop.push_back({std::to_string(i + 1), ring[i], ring[(i + 1) % ring.size()], {}});
                }
                boundaries.push_back(std::move(loop));
            }
        }
        using Kind = doc::BoardShape::Area::Kind;
        for (const Loop& boundary : boundaries) {
            doc::BoardShape::Area area;
            area.boundary = boundary;
            area.both = has(false) && has(true);
            area.bottom = !area.both && has(true);
            if (k->parts) {
                area.kind = Kind::Parts;
                area.height = k->height > 0 ? std::optional(k->height) : std::nullopt;
                out.areas.push_back(area);
            }
            area.height.reset();
            if (k->tracks || k->areas) {
                area.kind = Kind::Copper;
                out.areas.push_back(area);
            } else if (k->vias) {
                area.kind = Kind::Holes;
                area.both = true, area.bottom = false; // a hole goes through
                out.areas.push_back(area);
            }
        }
    }
    return out;
}

// --- what is outside ---------------------------------------------------------------------------------------

struct Outside::State {
    Parts parts;
    bool made = false;
    planar::Area board;
    planar::BoxIndex index; // of the lines of its edge and its cut-outs
    std::vector<std::pair<Point, Point>> lines;
    QSet<QUuid> found;

    void setBoard(const planar::Area& now) {
        board = now;
        index.clear();
        lines.clear();
        for (const planar::Ring& ring : board.rings()) {
            for (std::size_t i = 0; i < ring.size(); ++i) {
                planar::Bounds box;
                box.add(ring[i]);
                box.add(ring[(i + 1) % ring.size()]);
                index.put(static_cast<int>(lines.size()), box);
                lines.emplace_back(ring[i], ring[(i + 1) % ring.size()]);
            }
        }
    }
    // Touching the edge is no harm.
    bool isOut(const planar::Shape& shape) const {
        const auto near = [&] { return index.meeting(planar::bounds(shape)); };
        if (const auto* area = std::get_if<planar::Area>(&shape)) {
            return !area->empty() && (near().empty() ? !board.contains(area->rings()[0][0]) : !area->subtract(board).empty());
        }
        for (const int i : near()) {
            const auto& [a, b] = lines[static_cast<std::size_t>(i)];
            if (planar::distance(shape, planar::Line{a, b, 0}).nm <= 0.0) {
                return true;
            }
        }
        const auto* line = std::get_if<planar::Line>(&shape);
        return !board.contains(line ? line->start : std::get<planar::Circle>(shape).centre);
    }
    static Length thinner(Length half) { return std::max<Length>(0, half - 1); }

    bool isOut(const QUuid& id) const try {
        const Layout& layout = parts.design().layout;
        if (const Track* t = layout.tracks.find(id)) {
            const std::vector<Point> way = along(*t);
            for (std::size_t i = 1; i < way.size(); ++i) {
                if (isOut(planar::Line{way[i - 1], way[i], thinner(t->width / 2)})) {
                    return true;
                }
            }
            return false;
        }
        if (const Via* v = layout.vias.find(id)) {
            return isOut(planar::Circle{v->at, thinner(v->size / 2)});
        }
        if (const Drawing* d = layout.drawings.find(id)) {
            return d->print.layer.kind == LayerKind::Copper && isOut(planar::Shape(areaOf(d->print)));
        }
        if (const Placement* p = layout.placements.find(id)) {
            const std::vector<PlacedPad> pads = parts.pads(*p);
            for (const PlacedPad& placed : pads) {
                const planar::Area copper = copperOf(placed.pad);
                if (copper.empty() ? isOut(planar::Circle{placed.pad.at, placed.pad.hole ? thinner(std::min(placed.pad.hole->width, placed.pad.hole->height) / 2) : 0})
                                   : isOut(planar::Shape(copper))) {
                    return true;
                }
            }
            return pads.empty() && !board.contains(p->place.at);
        }
        return false;
    } catch (const std::exception&) { // so far out that nothing can be worked out there
        return true;
    }
    void look(const QUuid& id) {
        if (isOut(id)) {
            found.insert(id);
        } else {
            found.remove(id);
        }
    }
};

Outside::Outside() : m(std::make_unique<State>()) {}
Outside::~Outside() = default;
Outside::Outside(Outside&&) noexcept = default;
Outside& Outside::operator=(Outside&&) noexcept = default;

const QSet<QUuid>& Outside::follow(const Design& now) {
    static const planar::Area none;
    const planar::Area& board = now.form.shape ? now.form.shape->board : none;
    const bool all = !m->made || !(board == m->board);
    LayoutChange change;
    if (!all) {
        change = changesBetween(m->parts.design(), now);
    }
    m->parts.follow(now);
    m->made = true;
    if (all) {
        m->setBoard(board);
        m->found.clear();
        const auto take = [](const auto& map, std::vector<QUuid>& ids) {
            for (const auto& thing : map) {
                ids.push_back(thing.id);
            }
        };
        const Layout& l = now.layout;
        take(l.placements, change.placements), take(l.tracks, change.tracks), take(l.vias, change.vias), take(l.drawings, change.drawings);
    }
    if (!board.empty()) {
        for (const auto* ids : {&change.placements, &change.tracks, &change.vias, &change.drawings}) {
            for (const QUuid& id : *ids) {
                m->look(id);
            }
        }
    }
    return m->found;
}

QList<Finding> outsideFindings(const Design& design, const QSet<QUuid>& outside) {
    QStringList names;
    QHash<QString, QUuid> ids;
    int tracks = 0, vias = 0, others = 0;
    QUuid track, via, other;
    for (const QUuid& id : outside) {
        if (const Placement* p = design.layout.placements.find(id)) {
            const Component* c = component(design.circuit, p->component);
            const QString name = c ? referenceOf(design.circuit, *c, p->path) : QString();
            names << name;
            ids.insert(name, id);
        } else if (design.layout.tracks.contains(id)) {
            ++tracks, track = track.isNull() ? id : std::min(track, id);
        } else if (design.layout.vias.contains(id)) {
            ++vias, via = via.isNull() ? id : std::min(via, id);
        } else {
            ++others, other = other.isNull() ? id : std::min(other, id);
        }
    }
    std::ranges::sort(names, [](const QString& a, const QString& b) { return compareNames(a, b) < 0; });
    QList<Finding> out;
    for (const QString& name : names) {
        out.append({ids.value(name), QObject::tr("%1 is not wholly on the board.").arg(name)});
    }
    if (tracks > 0) {
        out.append({track, tracks == 1 ? QObject::tr("A track is not wholly on the board.") : QObject::tr("%1 tracks are not wholly on the board.").arg(tracks)});
    }
    if (vias > 0) {
        out.append({via, vias == 1 ? QObject::tr("A via is not wholly on the board.") : QObject::tr("%1 vias are not wholly on the board.").arg(vias)});
    }
    if (others > 0) {
        out.append({other, others == 1 ? QObject::tr("A line or text on copper is not wholly on the board.") : QObject::tr("%1 lines and texts on copper are not wholly on the board.").arg(others)});
    }
    return out;
}

// --- files --------------------------------------------------------------------------------------------------

using namespace electrical::files;

// The sketches are written as a part writes its own (doc/PartFile.h), without what a board says elsewhere.
nlohmann::json toJson(const Form& form) {
    json j = json::object();
    if (form.sketches && !form.sketches->sketches.empty()) {
        const json part = doc::partText(*form.sketches);
        j["schema"] = part.at("schema");
        json model = part.at("model");
        for (const char* elsewhere : {"fileId", "units"}) {
            model.erase(elsewhere);
        }
        json counters = json::object();
        for (const auto& [name, count] : model.at("counters").items()) {
            if (count != 0) {
                counters[name] = count;
            }
        }
        model["counters"] = std::move(counters);
        j["sketches"] = std::move(model);
    }
    if (!form.outline.isNull()) {
        j["outline"] = text(form.outline);
    }
    for (auto it = form.holes.cbegin(); it != form.holes.cend(); ++it) {
        json hole{{"curve", it.key()}, {"name", text(it->name)}};
        if (it->plated) {
            hole["plated"] = true;
        }
        j["holes"].push_back(std::move(hole));
    }
    return j;
}

Form formFrom(const nlohmann::json& j) {
    Form form;
    if (j.contains("sketches")) {
        json model = j.at("sketches");
        if (!model.is_object()) {
            refuse("the sketches of the board cannot be read");
        }
        model["units"] = json::object();
        doc::LoadedPart part = doc::partFrom({{"format", "BrokenLiquid"}, {"type", "part"}, {"schema", need(j, "schema")}, {"model", std::move(model)}});
        if (!part.ok) {
            refuse("the sketches of the board cannot be read: " + text(part.error));
        }
        form.sketches = std::make_shared<const PartModel>(std::move(part.model));
    }
    if (j.contains("outline")) {
        form.outline = id(j, "outline");
        if (!form.sketch(form.outline)) {
            refuse("the sketch of the outline is missing");
        }
    }
    each(j, "holes", [&](const json& h) {
        const int curve = value(h, "curve", 0);
        if (curve <= 0 || form.holes.contains(curve)) {
            refuse("a hole of the board has no line of its own");
        }
        form.holes.insert(curve, {string(h, "name"), value(h, "plated", false)});
    });
    return form;
}

} // namespace bl::board
