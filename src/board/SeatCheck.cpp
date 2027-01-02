#include "board/Library.h"
#include "board/ModelFootprint.h"

#include <QFileInfo>
#include <QObject>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace bl::board {
namespace {
using planar::fromMm;
using planar::toMm;

gp_Pnt at(const SeatPoint& a) {
    return {a[0], a[1], a[2]};
}
gp_Dir axis(const SeatPoint& a) {
    return {a[0], a[1], a[2]};
}
Point xy(gp_Pnt p) {
    return {fromMm(p.X()), fromMm(p.Y())};
}

kernel::PackageFoot footOf(const SeatPin& pin, gp_Dir out, const gp_Trsf& where) {
    kernel::PackageFoot foot{"Pin(" + pin.number.toStdString() + ")", !pin.flat};
    auto along = gp_Vec(axis(pin.along));
    if (pin.round)
        along = gp_Vec(gp_Ax2(at(pin.at), out).XDirection());
    auto across = gp_Vec(out).Crossed(along);
    auto add = [&](double x, double y) {
        foot.outline.push_back(at(pin.at)
                                   .Translated(along * (pin.length * x / 2) + across * (pin.width * y / 2))
                                   .Transformed(where));
    };
    if (pin.round) {
        for (int i = 0; i < 64; ++i) {
            const double theta = 2 * std::numbers::pi * i / 64;
            add(std::cos(theta), std::sin(theta));
        }
    } else {
        add(-1, -1);
        add(1, -1);
        add(1, 1);
        add(-1, 1);
    }
    return foot;
}

// Signed distance to the nearest edge of the opening or land.
double gapAt(Point p, const planar::Area& area) {
    double best = 1.e12;
    for (const auto& ring : area.rings()) {
        auto a = ring.back();
        for (auto b : ring) {
            const auto d = b - a, q = p - a;
            const double l2 = double(d.x) * d.x + double(d.y) * d.y;
            const double s = l2 ? std::clamp((double(q.x) * d.x + double(q.y) * d.y) / l2, 0., 1.) : 0.;
            best = std::min(best, std::hypot(q.x - s * d.x, q.y - s * d.y));
            a = b;
        }
    }
    return (area.contains(p) ? best : -best) / planar::kPerMm;
}

// The name for the copy of a model. Those it had before go, unless something else uses them.
QString modelName(QMap<QString, QByteArray>& files, const QString& name, const QByteArray& bytes,
                  const QStringList& before, const auto& usedElsewhere) {
    if (bytes.isEmpty())
        throw std::runtime_error(QObject::tr("Choose a model file before saving its copy.").toStdString());
    const QFileInfo info(name);
    if (info.fileName() != name || name.isEmpty())
        throw std::runtime_error(QObject::tr("Use a file name for the model copy.").toStdString());
    for (const auto& old : before)
        if (!usedElsewhere(old))
            files.remove(old);
    auto key = name;
    for (int i = 2; files.contains(key) && files.value(key) != bytes; ++i)
        key = QStringLiteral("%1 (%2).%3").arg(info.completeBaseName()).arg(i).arg(info.suffix());
    return key;
}
} // namespace

SeatCheck checkSeat(const Footprint& f) {
    SeatCheck result;
    if (!f.seat)
        return result;
    const auto& seat = *f.seat;
    const auto t = poseOf(f.body);
    auto& feet = result.footing;
    double low = 1.e9;
    for (auto p : seat.shadow) {
        const auto base = at(p).Transformed(t);
        feet.extent.add(xy(base));
        low = std::min(low, base.Z());
    }
    constexpr double tolerance = 0.01; // match the package check's rounding allowance
    if (low < -tolerance)
        result.problems << QObject::tr("The housing is %1 mm under the board. Raise the body.").arg(-low);
    if (axis(seat.out).Transformed(t).Z() > -0.999999)
        result.problems << QObject::tr(
            "The pins are on a slant. Set the seating face parallel to the board.");
    for (const auto& pin : seat.pins) {
        auto foot = footOf(pin, axis(seat.out), t);
        const auto centre = at(pin.at).Transformed(t);
        const auto label = pin.peg ? QObject::tr("Peg") : QObject::tr("Pin %1").arg(pin.number);
        if (pin.flat ? std::abs(centre.Z()) > tolerance : centre.Z() >= 0.)
            result.problems
                << QObject::tr("%1 does not meet the board surface. Check its height.").arg(label);
        std::optional<double> best;
        for (const auto& pad : f.pads) {
            if (pad.number != pin.number || pin.flat == bool(pad.hole) ||
                (pad.hole && pad.hole->plated == pin.peg))
                continue;
            auto area = pin.flat ? copperOf(pad) : holeOf(pad);
            if (area.empty())
                continue;
            double gap = 1.e9;
            if (pin.round && pad.hole && pad.hole->width == pad.hole->height) {
                const auto diff = xy(centre) - pad.at;
                gap = (toMm(pad.hole->width) - pin.width) / 2 - std::hypot(toMm(diff.x), toMm(diff.y));
            } else {
                for (const auto& p : foot.outline)
                    gap = std::min(gap, gapAt(xy(p), area));
            }
            if (!best || gap > *best)
                best = gap;
        }
        if (!best)
            result.problems << QObject::tr("%1 needs a matching %2.")
                                   .arg(label, pin.peg    ? QObject::tr("unplated hole")
                                               : pin.flat ? QObject::tr("surface pad")
                                                          : QObject::tr("plated hole"));
        else {
            const auto message =
                QObject::tr("%1 has %2 mm free at the nearest edge.").arg(label).arg(*best, 0, 'f', 3);
            result.spaces << message;
            if (pin.peg && *best < -tolerance) // of pins it is said below, as of a package's leads
                result.problems << message;
            if (!pin.peg)
                feet.feet.push_back(std::move(foot));
        }
    }
    for (const auto& p : seat.under) {
        const auto lowest = at(p).Transformed(t);
        const auto where = xy(lowest);
        if (lowest.Z() < -tolerance && std::ranges::none_of(f.pads, [&](const Pad& pad) { return holeOf(pad).contains(where); }))
            result.problems << QObject::tr("The model reaches %1 mm under the board at (%2, %3) mm. Pick that as a pin or "
                                           "a peg, or raise the body.")
                                   .arg(-lowest.Z(), 0, 'f', 2).arg(toMm(where.x), 0, 'f', 2).arg(toMm(where.y), 0, 'f', 2);
    }
    result.problems.append(faultsOf(f, feet));
    return result;
}

void addModel(WholePart& whole, const FootprintWork& work) {
    auto f = work.drawing;
    if (!f.seat)
        throw std::runtime_error(QObject::tr("Choose a footprint with a model.").toStdString());
    auto& seat = *f.seat;
    auto& options = whole.part.footprints;
    auto it = std::ranges::find(options, f.name, &FootprintChoice::footprint);
    const auto name = modelName(whole.models, seat.file, work.model, it == options.end() ? QStringList() : QStringList{it->model},
                                [&](const QString& file) {
                                    return std::ranges::any_of(options, [&](const FootprintChoice& c) {
                                        return c.model == file && c.footprint != f.name;
                                    });
                                });
    seat.file = name;
    whole.models.insert(name, work.model);
    if (it == options.end()) {
        options.append(FootprintChoice{.footprint = f.name, .pins = work.pins});
        it = options.end() - 1;
    }
    it->package.reset();
    it->model = name;
    if (whole.part.partFile.isEmpty())
        whole.part.partFile = seat.source;
    const auto key = f.name;
    whole.footprints.insert(key, std::make_shared<const Footprint>(std::move(f)));
}

void saveModel(const QString& folder, const FootprintWork& work) {
    saveFootprint(folder, work.drawing);
    if (!work.drawing.seat || work.model.isEmpty())
        return;
    const auto library = Library::read(folder);
    for (const auto& part : library->parts())
        if (part->choice(work.drawing.name)) {
            auto whole = library->whole(*part);
            addModel(whole, work);
            savePart(folder, whole);
        }
}

void applyModel(Design& design, const FootprintWork& work) {
    auto f = work.drawing;
    if (f.seat) {
        auto& seat = *f.seat;
        QStringList before;
        if (const auto old = design.footprints.value(f.name); old && old->seat)
            before << old->seat->file;
        for (const auto& part : std::as_const(design.parts))
            if (const auto* choice = part->choice(f.name))
                before << choice->model;
        seat.file = modelName(
            design.models, seat.file, work.model, before, [&](const QString& file) {
                return std::ranges::any_of(std::as_const(design.parts), [&](const auto& part) {
                    return std::ranges::any_of(part->footprints, [&](const FootprintChoice& c) {
                        return c.model == file && c.footprint != f.name;
                    });
                }) || std::ranges::any_of(std::as_const(design.footprints), [&](const auto& other) {
                    return other->name != f.name && other->seat && other->seat->file == file;
                });
            });
        design.models.insert(seat.file, work.model);
        for (auto& part : design.parts) {
            if (!part->choice(f.name))
                continue;
            auto next = std::make_shared<LibraryPart>(*part);
            for (auto& choice : next->footprints)
                if (choice.footprint == f.name) {
                    choice.package.reset();
                    choice.model = seat.file;
                }
            if (next->partFile.isEmpty())
                next->partFile = seat.source;
            part = std::move(next);
        }
    }
    design.keep(std::move(f));
}
} // namespace bl::board
