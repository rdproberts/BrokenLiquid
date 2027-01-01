#include "board/ModelFootprint.h"

#include "kernel/Mesher.h"
#include "kernel/Naming.h"

#include <BRepAdaptor_Surface.hxx>
#include <BRepGProp.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <QObject>
#include <QSet>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <algorithm>
#include <array>
#include <cmath>
#include <gp_Pln.hxx>
#include <gp_Quaternion.hxx>
#include <limits>
#include <numbers>
#include <numeric>

namespace bl::board {
namespace {
using planar::fromMm;
using planar::toMm;
constexpr double degrees = 180 / std::numbers::pi;
constexpr double tolerance = 0.01; // mm, as in the package fit check

[[noreturn]] void stop(const QString& message) {
    throw std::runtime_error(message.toStdString());
}

SeatPoint xyz(const auto& p) {
    return {p.X(), p.Y(), p.Z()};
}
gp_Pnt place(const SeatPoint& p) {
    return {p[0], p[1], p[2]};
}
gp_Dir direction(const SeatPoint& v) {
    return {v[0], v[1], v[2]};
}
Point xy(gp_Pnt p) {
    return {fromMm(p.X()), fromMm(p.Y())};
}
QString position(Point p) {
    return QStringLiteral("(%1, %2) mm").arg(toMm(p.x)).arg(toMm(p.y));
}

FootprintBody pose(const gp_Trsf& t, const BodySeat& seat) {
    FootprintBody b;
    b.name = seat.file;
    t.GetRotation().GetEulerAngles(gp_Extrinsic_XYZ, b.turn[0], b.turn[1], b.turn[2]);
    for (int i = 0; i < 3; ++i) {
        b.turn[i] *= degrees;
        b.offset[i] = t.TranslationPart().Coord(i + 1);
    }
    b.height = seat.height;
    return b;
}

const Pad& padOf(const Footprint& f, const QString& name) {
    auto it = std::ranges::find(f.pads, name, &Pad::number);
    if (it == f.pads.end())
        stop(QObject::tr("Choose a pad for pin %1.").arg(name));
    return *it;
}

// A surface-mounted part is placed by its middle, as assembly machines
// pick it up there, and one with pins in holes by its first pin.
gp_Trsf byMiddle(const gp_Trsf& base, const BodySeat& seat) {
    double low[2]{1e9, 1e9}, high[2]{-1e9, -1e9};
    for (const auto& pin : seat.pins) {
        if (pin.peg)
            continue;
        if (!pin.flat)
            return base;
        const auto at = place(pin.at).Transformed(base);
        for (int i = 0; i < 2; ++i) {
            low[i] = std::min(low[i], at.Coord(i + 1));
            high[i] = std::max(high[i], at.Coord(i + 1));
        }
    }
    gp_Trsf move;
    move.SetTranslation({-(low[0] + high[0]) / 2, -(low[1] + high[1]) / 2, 0});
    return move * base;
}

// Match two centres without scaling. Their spacing is a measurement,
// so a mismatch is reported before replacing the current body.
gp_Trsf frame(const BodySeat& seat, const Footprint& f, bool checkPitch = true) {
    const auto& first = seat.pins[0];
    const auto& second = seat.pins[1];
    const auto at = place(first.at);
    const auto up = direction(seat.out).Reversed();
    gp_Vec span(at, place(second.at));
    span -= gp_Vec(up) * span.Dot(gp_Vec(up));
    if (span.Magnitude() < tolerance)
        stop(QObject::tr("Pick two different pins to set the direction."));
    gp_Trsf base;
    base.SetTransformation(gp_Ax3(at, up, gp_Dir(span)));
    if (seat.generated)
        return byMiddle(base, seat);
    const auto a = padOf(f, first.number).at, b = padOf(f, second.number).at;
    const auto d = b - a;
    const auto pitch = std::hypot(toMm(d.x), toMm(d.y));
    if (pitch < tolerance || (checkPitch && std::abs(pitch - span.Magnitude()) > tolerance))
        stop(QObject::tr("The pins are %1 mm apart and the pads are %2 mm apart. Choose matching pairs.")
                 .arg(span.Magnitude())
                 .arg(pitch));
    gp_Trsf turn;
    turn.SetRotation(gp::OZ(), std::atan2(double(d.y), double(d.x)));
    turn.SetTranslationPart({toMm(a.x), toMm(a.y), 0});
    return turn * base;
}

using Corners = std::array<gp_Pnt, 3>;

// What reaches below a height, in pieces that hang together.
struct Piece {
    std::vector<gp_Pnt> points;
    gp_Pnt low{1e9, 1e9, 1e9}, high{-1e9, -1e9, -1e9};

    void add(const gp_Pnt& p) {
        points.push_back(p);
        for (int i = 1; i <= 3; ++i) {
            low.SetCoord(i, std::min(low.Coord(i), p.Coord(i)));
            high.SetCoord(i, std::max(high.Coord(i), p.Coord(i)));
        }
    }
    bool has(const gp_Pnt& p) const {
        for (int i = 1; i <= 3; ++i)
            if (p.Coord(i) < low.Coord(i) - tolerance || p.Coord(i) > high.Coord(i) + tolerance)
                return false;
        return true;
    }
    bool meets(const Piece& o) const {
        for (int i = 1; i <= 3; ++i)
            if (o.high.Coord(i) < low.Coord(i) - tolerance || o.low.Coord(i) > high.Coord(i) + tolerance)
                return false;
        return true;
    }
};
std::vector<Piece> piecesBelow(const std::vector<std::vector<Corners>>& faces, double height) {
    std::vector<Piece> parts;
    for (const auto& face : faces) {
        Piece part;
        for (const auto& corners : face) {
            if (std::ranges::none_of(corners, [&](const gp_Pnt& p) { return p.Z() < height - tolerance; }))
                continue;
            for (int i = 0; i < 3; ++i) {
                const gp_Pnt &a = corners[i], &b = corners[(i + 1) % 3];
                if (a.Z() <= height)
                    part.add(a);
                if ((a.Z() < height) != (b.Z() < height))
                    part.add(a.Translated(gp_Vec(a, b) * ((height - a.Z()) / (b.Z() - a.Z()))));
            }
        }
        if (!part.points.empty())
            parts.push_back(std::move(part));
    }
    // Faces that meet are of one piece. Sorted, so that only neighbours are compared.
    std::ranges::sort(parts, {}, [](const Piece& p) { return p.low.X(); });
    std::vector<size_t> root(parts.size());
    std::iota(root.begin(), root.end(), size_t(0));
    const auto find = [&](size_t i) {
        while (root[i] != i)
            i = root[i] = root[root[i]];
        return i;
    };
    for (size_t i = 0; i < parts.size(); ++i)
        for (size_t j = i + 1; j < parts.size() && parts[j].low.X() <= parts[i].high.X() + tolerance; ++j)
            if (parts[i].meets(parts[j]))
                root[find(j)] = find(i);
    std::vector<Piece> out;
    std::vector<size_t> place(parts.size(), parts.size());
    for (size_t i = 0; i < parts.size(); ++i) {
        auto& slot = place[find(i)];
        if (slot == parts.size()) {
            slot = out.size();
            out.emplace_back();
        }
        for (const auto& p : parts[i].points)
            out[slot].add(p);
    }
    return out;
}

// A pin is often thinner at its end than where it goes through the board.
// A piece with two pins tells nothing about either.
void measure(SeatPin& pin, const std::vector<Piece>& pieces, const gp_Trsf& base, const QList<SeatPin>& all) {
    const auto at = place(pin.at).Transformed(base);
    const auto piece = std::ranges::find_if(pieces, [&](const Piece& p) { return p.has(at); });
    if (piece == pieces.end() || std::ranges::count_if(all, [&](const SeatPin& p) {
            return piece->has(place(p.at).Transformed(base));
        }) != 1)
        return;
    const auto along = gp_Vec(direction(pin.along)).Transformed(base), across = gp_Vec(0, 0, 1).Crossed(along);
    double length = 0, width = 0, radius = 0;
    for (const auto& p : piece->points) {
        const gp_Vec d(p.X() - at.X(), p.Y() - at.Y(), 0);
        length = std::max(length, std::abs(d.Dot(along)));
        width = std::max(width, std::abs(d.Dot(across)));
        radius = std::max(radius, d.Magnitude());
    }
    if (pin.round)
        length = width = radius;
    if (2 * length > pin.length + 1e-4)
        pin.length = 2 * length;
    if (2 * width > pin.width + 1e-4)
        pin.width = 2 * width;
}

gp_Trsf sit(BodySeat& seat, const PinModel& model, const Footprint& drawing, bool checkPitch) {
    const auto base = frame(seat, drawing, checkPitch);
    planar::Ring projection;
    std::optional<double> flat;
    double high = -1e9, tips = -1e9, deepest = 1e9;
    struct Underside {
        double z, area, across;
    };
    std::vector<Underside> undersides; // flat and facing the board, above the picked ends
    std::vector<std::vector<Corners>> faces;
    for (const auto& pin : seat.pins) {
        const double z = place(pin.at).Transformed(base).Z();
        if (pin.flat) {
            if (flat && std::abs(z - *flat) > tolerance)
                stop(QObject::tr("The flat pins do not stand on one plane."));
            flat = z;
        } else
            tips = std::max(tips, z), deepest = std::min(deepest, z);
    }
    for (const auto& shape : model.shapes) {
        kernel::triangulate(shape, tolerance, 0.25, false);
        for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
            const auto face = TopoDS::Face(it.Current());
            TopLoc_Location loc;
            if (auto mesh = BRep_Tool::Triangulation(face, loc); !mesh.IsNull()) {
                const auto t = base * loc.Transformation();
                std::vector<gp_Pnt> nodes;
                for (int i = 1; i <= mesh->NbNodes(); ++i) {
                    nodes.push_back(mesh->Node(i).Transformed(t));
                    projection.push_back(xy(nodes.back()));
                    high = std::max(high, nodes.back().Z());
                }
                auto& triangles = faces.emplace_back();
                for (int i = 1; i <= mesh->NbTriangles(); ++i) {
                    int a, b, c;
                    mesh->Triangle(i).Get(a, b, c);
                    triangles.push_back({nodes[size_t(a) - 1], nodes[size_t(b) - 1], nodes[size_t(c) - 1]});
                }
            }
            else
                continue;
            BRepAdaptor_Surface surface(face);
            if (surface.GetType() != GeomAbs_Plane)
                continue;
            auto plane = surface.Plane().Transformed(base);
            if (kernel::planeOfFace(face)->Axis().Direction().Transformed(base).Z() > -0.999999 || plane.Location().Z() <= tips + tolerance)
                continue;
            GProp_GProps properties;
            BRepGProp::SurfaceProperties(face, properties);
            planar::Bounds box;
            for (const auto& corners : faces.back())
                for (const auto& p : corners)
                    box.add(xy(p));
            undersides.push_back({plane.Location().Z(), properties.Mass(),
                                  toMm(std::max(box.high.x - box.low.x, box.high.y - box.low.y))});
        }
    }
    if (!flat && undersides.empty())
        stop(QObject::tr("No seating face is parallel to the pin ends. Check for pins on a slant or choose "
                         "flat contacts."));
    // It stands on its broadest face, or on a wide one below that, as the rim of a hollow housing.
    // One solid may hold the housing and the pins.
    double z = flat.value_or(0);
    if (!flat) {
        const auto broad = *std::ranges::max_element(undersides, {}, &Underside::area);
        z = broad.z;
        for (const auto& face : undersides)
            if (face.across >= broad.across / 2)
                z = std::min(z, face.z);
    }
    if (z <= tips + tolerance)
        stop(QObject::tr("The through pins must extend below the seating face."));
    auto pieces = piecesBelow(faces, z);
    const auto pinned = [&](const Piece& piece) {
        return std::ranges::any_of(seat.pins, [&](const SeatPin& p) { return piece.has(place(p.at).Transformed(base)); });
    };
    if (!flat) {
        // Short feet under a housing keep it off the board. What is longer than a quarter of the
        // pins goes into it: a peg, or a pin that was not picked.
        const double ground = z - (z - deepest) / 4;
        double feet = z;
        for (const auto& piece : pieces)
            if (!pinned(piece) && piece.low.Z() >= ground)
                feet = std::min(feet, piece.low.Z());
        if (feet < z && feet > tips + tolerance) {
            z = feet;
            pieces = piecesBelow(faces, z);
        }
    }
    if (high <= z + tolerance)
        stop(QObject::tr("Choose the ends that face the board."));
    seat.height = high - z;
    for (auto& pin : seat.pins)
        if (!pin.flat)
            measure(pin, pieces, base, seat.pins);
    const auto inverse = base.Inverted();
    for (const auto& piece : pieces)
        if (!pinned(piece))
            seat.under.append(xyz(gp_Pnt((piece.low.X() + piece.high.X()) / 2, (piece.low.Y() + piece.high.Y()) / 2,
                                         piece.low.Z())
                                      .Transformed(inverse)));
    for (auto p : envelope(std::move(projection)))
        seat.shadow.append(xyz(gp_Pnt(toMm(p.x), toMm(p.y), z).Transformed(inverse)));
    gp_Trsf lift;
    lift.SetTranslation({0, 0, -z});
    return lift * base;
}

FootprintWork fit(const FootprintWork& work, const PinModel& model, const QList<PickedEnd>& picks,
                  bool makePads, Density density, bool checkPitch) {
    if (picks.size() < 2 || picks.size() > 5000 || picks[0].number.isEmpty() || picks[1].number.isEmpty())
        stop(QObject::tr("Choose two numbered pin ends first, then any other pins or pegs."));
    BodySeat seat{.source = model.source, .file = model.file, .generated = makePads, .density = int(density)};
    QSet<int> seen;
    QSet<QString> numbers;
    for (const auto& pick : picks) {
        if (pick.index < 0 || pick.index >= int(model.ends.size()) || seen.contains(pick.index))
            stop(QObject::tr("Pick each end once on the model."));
        seen.insert(pick.index);
        if (!pick.number.isEmpty() && numbers.contains(pick.number))
            stop(QObject::tr("Pad %1 is already paired with a pin.").arg(pick.number));
        numbers.insert(pick.number);
        const auto& end = model.ends[pick.index];
        if (seat.pins.empty())
            seat.out = xyz(end.out);
        if (end.out.Dot(direction(seat.out)) < 0.999999)
            stop(
                QObject::tr("Pin %1 is on a slant. Choose parallel ends facing the board.").arg(pick.number));
        const bool peg = pick.number.isEmpty();
        const bool flat =
            pick.flat.value_or(makePads ? end.flat() : !peg && !padOf(work.drawing, pick.number).hole);
        seat.pins.append(
            {pick.number, xyz(end.at), xyz(end.along), end.size, end.length, end.round, !peg && flat, peg});
    }
    // Two picked pairs position the whole bank. Include its other contacts
    // in the fit check even when one is missing its pad.
    if (!makePads && picks.size() == 2) {
        const auto pose = frame(seat, work.drawing, checkPitch);
        for (const auto& bank : model.banks) {
            if (!bank.ends.contains(picks[0].index) || !bank.ends.contains(picks[1].index))
                continue;
            for (int i = 0; i < bank.ends.size(); ++i) {
                if (seen.contains(bank.ends[i]))
                    continue;
                const auto& end = model.ends[bank.ends[i]];
                const auto tip = xy(end.at.Transformed(pose));
                const Pad* nearest = nullptr;
                double gap = std::numeric_limits<double>::max();
                for (const auto& pad : work.drawing.pads) {
                    if (pad.number.isEmpty() || numbers.contains(pad.number))
                        continue;
                    auto d = tip - pad.at;
                    const auto distance = std::hypot(double(d.x), double(d.y));
                    if (distance < gap) {
                        gap = distance;
                        nearest = &pad;
                    }
                }
                const auto number = nearest ? nearest->number : bank.numbers[i];
                numbers.insert(number);
                seat.pins.append({number, xyz(end.at), xyz(end.along), end.size, end.length, end.round,
                                  nearest ? !nearest->hole : end.flat(), false});
            }
            break;
        }
    }
    FootprintWork next = work;
    next.package.reset();
    next.detached = !makePads;
    next.model = model.bytes;
    auto& f = next.drawing;
    const auto t = sit(seat, model, f, checkPitch);
    f.body = pose(t, seat);
    f.seat = std::move(seat);
    if (makePads)
        drawLands(f);
    return next;
}

} // namespace

FootprintWork fitModel(const FootprintWork& work, const PinModel& model, const QList<PickedEnd>& picks,
                       bool makePads, Density density) {
    return fit(work, model, picks, makePads, density, true);
}

ModelChange refreshModel(const FootprintWork& work) {
    const auto& before = work.drawing;
    if (!before.seat || before.seat->source.isEmpty())
        stop(QObject::tr("Choose a source model first."));
    const auto& seat = *before.seat;
    const auto model = readPinModel(seat.source);
    QList<PickedEnd> picks;
    QSet<int> used;
    // STEP face indices need not survive a re-export. Reserve all exact
    // matches before looking for the closest remaining end of each kind.
    picks.resize(seat.pins.size());
    for (auto& pick : picks)
        pick.index = -1;
    for (bool exact : {true, false}) {
        for (int i = 0; i < seat.pins.size(); ++i) {
            if (picks[i].index >= 0)
                continue;
            const auto& pin = seat.pins[i];
            int best = -1;
            double gap = exact ? tolerance : 1.e9;
            for (int j = 0; j < int(model.ends.size()); ++j) {
                const auto& end = model.ends[j];
                if (used.contains(j) || pin.round != end.round || end.out.Dot(direction(seat.out)) < 0.999999)
                    continue;
                const auto d = end.at.Distance(place(pin.at));
                if (d < gap) {
                    best = j;
                    gap = d;
                }
            }
            if (best < 0) {
                if (!exact)
                    stop(QObject::tr("Pin %1 is missing or on a slant. Pick its end again.").arg(pin.number));
                continue;
            }
            used.insert(best);
            picks[i] = {best, pin.number, pin.flat};
        }
    }
    ModelChange result{fit(work, model, picks, seat.generated, Density(seat.density), false)};
    auto& next = result.work;
    const auto& now = *next.drawing.seat;
    const auto oldPose = poseOf(before.body);
    auto automatic = frame(seat, before, false);
    auto translation = automatic.TranslationPart();
    translation.SetZ(translation.Z() - place(seat.shadow.first()).Transformed(automatic).Z());
    automatic.SetTranslationPart(translation);
    const auto adjusted = oldPose * automatic.Inverted() * poseOf(next.drawing.body);
    next.drawing.body = pose(adjusted, now);
    bool keep = work.detached || !seat.generated;
    if (!keep) {
        // A board copy may have been edited with no editor history.
        auto initial = before;
        initial.body = pose(automatic, seat);
        drawLands(initial);
        keep = initial.pads != before.pads || initial.prints != before.prints ||
               initial.courtyard != before.courtyard;
    }
    if (keep) {
        const auto body = next.drawing.body;
        auto update = now;
        next.drawing = before;
        next.drawing.seat = std::move(update);
        next.drawing.body = body;
        next.detached = true;
    }
    for (int i = 0; i < seat.pins.size(); ++i) {
        const auto& a = seat.pins[i];
        const auto& b = next.drawing.seat->pins[i];
        const auto p = xy(place(a.at).Transformed(oldPose)), q = xy(place(b.at).Transformed(adjusted));
        const auto label = a.peg ? QObject::tr("Peg") : QObject::tr("Pin %1").arg(a.number);
        if (p != q)
            result.notes << QObject::tr("%1 moved from %2 to %3.").arg(label, position(p), position(q));
        else if (a.at != b.at)
            result.notes << QObject::tr("%1 moved on the model. Its board position is unchanged.").arg(label);
        if (a.width != b.width || a.length != b.length)
            result.notes << QObject::tr("%1 changed size from %2 × %3 to %4 × %5 mm.")
                                .arg(label)
                                .arg(a.width)
                                .arg(a.length)
                                .arg(b.width)
                                .arg(b.length);
    }
    if (seat.shadow != next.drawing.seat->shadow || seat.height != next.drawing.seat->height)
        result.notes << QObject::tr("The housing outline or height changed.");
    if (result.notes.empty() && work.model != next.model)
        result.notes << QObject::tr("The model file changed. All selected pins are still in place.");
    if (result.notes.empty())
        result.work = work;
    return result;
}

} // namespace bl::board
