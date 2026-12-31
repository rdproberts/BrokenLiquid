#include "drawing/HoleTable.h"

#include "drawing/DrawingRebuild.h"

#include <BRepClass3d_SolidClassifier.hxx>
#include <Standard_Failure.hxx>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace bl::drawing {
namespace {

using Point3 = std::array<double, 3>;

P2 inView(const SquareView& s, const Point3& p) {
    return {s.sign[0] * p[static_cast<size_t>(s.axis[0])], s.sign[1] * p[static_cast<size_t>(s.axis[1])]};
}

// "A" to "Z", "AA", ...
QString letters(int i) {
    QString out;
    for (++i; i > 0; i = (i - 1) / 26) {
        out.prepend(QLatin1Char(static_cast<char>('A' + (i - 1) % 26)));
    }
    return out;
}

// One place where holes are, which may be several on one axis.
struct Place {
    P2 at;
    std::vector<int> rounds;
    double radius = 0.0; // of the widest that shows
    QString what;
};

bool solidAt(const std::vector<kernel::NamedShape>& bodies, const Point3& p) {
    return std::ranges::any_of(bodies, [&p](const kernel::NamedShape& b) {
        try {
            return BRepClass3d_SolidClassifier(b.shape, gp_Pnt(p[0], p[1], p[2]), 1e-7).State() == TopAbs_IN;
        } catch (const Standard_Failure&) {
            return false;
        }
    });
}

} // namespace

HoleList holesIn(const DrawingModel& model, const View& view, const PartStudy& study) {
    HoleList out;
    const std::optional<SquareView> square = view.projection && view.part && !view.assembly && !view.flatPattern ? squareView(view)
                                                                                                                 : std::nullopt;
    if (!square) {
        return out;
    }
    const SquareView& s = *square;
    const int k = s.axis[2];
    const double tolerance = std::max(1e-6, study.tolerance);
    // The holes whose rim is drawn, not only dashed.
    std::vector<Place> places;
    const auto placeAt = [&](P2 at) -> Place* {
        const auto it = std::ranges::find_if(places, [&](const Place& p) { return sketch::length(p.at - at) <= tolerance; });
        return it == places.end() ? nullptr : &*it;
    };
    std::set<int> seen;
    for (const ViewLine& line : view.projection->lines) {
        if (line.hidden() || line.curve.type != Curve2::Type::Arc) {
            continue;
        }
        Point3 at{};
        at[static_cast<size_t>(s.axis[0])] = s.sign[0] * line.curve.center.x;
        at[static_cast<size_t>(s.axis[1])] = s.sign[1] * line.curve.center.y;
        const int i = study.roundAt(k, at, line.curve.radius);
        if (i < 0 || !study.rounds[static_cast<size_t>(i)].hole || study.rounds[static_cast<size_t>(i)].blend ||
            study.rounds[static_cast<size_t>(i)].swept || !study.rounds[static_cast<size_t>(i)].full() || !seen.insert(i).second) {
            continue;
        }
        Place* place = placeAt(line.curve.center);
        if (!place) {
            place = &places.emplace_back();
            place->at = line.curve.center;
        }
        place->radius = std::max(place->radius, line.curve.radius);
    }
    // A part stands on the holes for its leads, and hides them. They are drilled all the same.
    if (std::ranges::any_of(view.part->bodies, [&](const doc::Body& b) { return b.visible && view.part->isFitted(b); })) {
        const auto axis = static_cast<size_t>(k);
        for (size_t i = 0; i < study.rounds.size(); ++i) {
            const Round& r = study.rounds[i];
            const bool open = s.sign[2] > 0.0 ? r.to > study.high[axis] - tolerance : r.from < study.low[axis] + tolerance;
            if (r.k == k && open && r.hole && r.full() && !r.blend && !r.swept && seen.insert(static_cast<int>(i)).second) {
                const P2 at = inView(s, r.at);
                Place* place = placeAt(at);
                if (!place) {
                    place = &places.emplace_back();
                    place->at = at;
                }
                place->radius = std::max(place->radius, r.radius);
            }
        }
    }
    for (size_t i = 0; i < study.rounds.size(); ++i) {
        const Round& r = study.rounds[i];
        if (r.k == k && r.hole && r.full() && !r.blend && !r.swept) {
            if (Place* place = placeAt(inView(s, r.at))) {
                place->rounds.push_back(static_cast<int>(i));
            }
        }
    }
    const std::vector<kernel::NamedShape> bodies = visibleBodies(*view.part, false); // a pin in a hole does not close it
    std::map<std::array<double, 3>, QString> known; // what a plain hole of this radius from here to there is called
    for (Place& place : places) {
        // As the feature that drilled or threaded it says, else as it is found.
        for (const int i : place.rounds) {
            const Round& r = study.rounds[static_cast<size_t>(i)];
            Anchor on;
            on.kind = Anchor::Kind::Face;
            on.face.name = r.original;
            if (r.feature >= 0 || r.threaded || threadOf(view, on)) {
                if (const QString text = holeText(model, view, on, 1); !text.isEmpty()) {
                    place.what = text;
                    break;
                }
            }
        }
        if (!place.what.isEmpty()) {
            continue;
        }
        std::ranges::sort(place.rounds, {}, [&](int i) { return study.rounds[static_cast<size_t>(i)].radius; });
        QStringList parts;
        for (const int i : place.rounds) {
            const Round& r = study.rounds[static_cast<size_t>(i)];
            const std::array<double, 3> key{std::round(r.radius / tolerance), std::round(r.from / tolerance), std::round(r.to / tolerance)};
            auto [it, fresh] = known.try_emplace(key);
            if (fresh) {
                const double far = s.sign[2] > 0.0 ? r.from : r.to;
                const auto beyond = [&](double by) {
                    Point3 p = r.at;
                    p[static_cast<size_t>(k)] = far - s.sign[2] * by;
                    return p;
                };
                // Its floor, flat or as a drill leaves it. A wider one ends where the next begins.
                const bool ends = i != place.rounds.front() || solidAt(bodies, beyond(0.01 * r.radius)) || solidAt(bodies, beyond(0.65 * r.radius));
                it->second = QStringLiteral("Ø%1 ").arg(lengthText(2.0 * r.radius, model)) +
                             (ends ? QStringLiteral("↧ ") + lengthText(r.to - r.from, model) : QStringLiteral("THRU"));
            }
            parts << it->second;
        }
        parts.removeDuplicates();
        place.what = parts.join(QStringLiteral(", "));
    }
    if (places.empty()) {
        return out;
    }
    const P2 a = inView(s, study.low), b = inView(s, study.high);
    out.zero = {std::min(a.x, b.x), std::min(a.y, b.y)};
    std::ranges::sort(places, [tolerance](const Place& p, const Place& q) {
        return std::abs(p.at.x - q.at.x) > tolerance ? p.at.x < q.at.x : p.at.y < q.at.y;
    });
    QStringList kinds;
    for (const Place& p : places) {
        if (!kinds.contains(p.what)) {
            kinds << p.what;
        }
    }
    out.rows.push_back({QObject::tr("TAG"), QObject::tr("X"), QObject::tr("Y"), QObject::tr("SIZE")});
    for (int kind = 0; kind < kinds.size(); ++kind) {
        int number = 0;
        for (const Place& p : places) {
            if (p.what != kinds[kind]) {
                continue;
            }
            const QString tag = letters(kind) + QString::number(++number);
            out.rows.push_back({tag, lengthText(p.at.x - out.zero.x, model), lengthText(p.at.y - out.zero.y, model), p.what});
            out.tags.push_back({p.at, p.radius, tag});
            out.rounds.insert(out.rounds.end(), p.rounds.begin(), p.rounds.end());
        }
    }
    return out;
}

void followHoles(const DrawingModel& model, const View& view, Annotation& table) {
    if (!view.part || !view.projection) {
        return; // as it was last
    }
    const QString units = lengthText(1234.5678, model);
    if (table.holesFrom == view.projection && table.holesUnits == units && table.holeList) {
        return;
    }
    table.holeList = std::make_shared<const HoleList>(holesIn(model, view, PartStudy::of(*view.part)));
    table.holesFrom = view.projection;
    table.holesUnits = units;
    table.cells = table.holeList->rows;
    if (table.cells.empty()) {
        table.cells = {{QObject::tr("TAG"), QObject::tr("X"), QObject::tr("Y"), QObject::tr("SIZE")}};
    }
}

std::vector<Item> tagsOf(const DrawingModel& model, const Sheet& sheet, const Annotation& table) {
    std::vector<Item> out;
    const View* view = sheet.view(table.view);
    if (!table.holes || !view || !table.holeList) {
        return out;
    }
    const double height = table.textHeight > 0.0 ? table.textHeight : 2.5;
    const auto add = [&](auto shape) {
        Item item;
        item.shape = std::move(shape);
        item.layer = Layer::Dimension;
        item.owner = table.id;
        out.push_back(std::move(item));
    };
    for (const HoleTag& tag : table.holeList->tags) {
        // Up and to the right of the rim.
        const double off = tag.radius * view->drawnScale * std::sqrt(0.5) + 0.3 * height;
        add(Label{view->toSheet(tag.at) + P2{off, off}, tag.text, height, 0.0, TextAlign::Left, 0.0});
    }
    // The axes the places are counted along, just outside the corner.
    const P2 zero = view->toSheet(table.holeList->zero) - P2{1.2 * height, 1.2 * height};
    const double length = 4.0 * height;
    for (const P2 way : {P2{1.0, 0.0}, P2{0.0, 1.0}}) {
        const P2 tip = zero + way * length, side = sketch::perpendicular(way) * (height / 6.0);
        add(Curve2::line(zero, tip));
        add(std::vector<P2>{tip, tip - way * height + side, tip - way * height - side});
        add(Label{tip + way * (0.4 * height) - (way.x > 0.0 ? P2{0.0, 0.4 * height} : P2{0.4 * height, 0.0}),
                  way.x > 0.0 ? QStringLiteral("X") : QStringLiteral("Y"), 0.8 * height, 0.0, TextAlign::Left, 0.0});
    }
    (void)model;
    return out;
}

bool wantsHoleTable(const View& view, const HoleList& holes) {
    (void)view;
    std::set<QString> kinds;
    for (size_t i = 1; i < holes.rows.size(); ++i) {
        kinds.insert(holes.rows[i].back());
    }
    std::set<long long> along[2];
    for (const HoleTag& t : holes.tags) {
        along[0].insert(std::llround(t.at.x * 1e4));
        along[1].insert(std::llround(t.at.y * 1e4));
    }
    // What dimensions would take: a chain of places both ways, and a callout for each kind.
    return holes.tags.size() >= 12 && along[0].size() + along[1].size() + 2 * kinds.size() > 26;
}

} // namespace bl::drawing
