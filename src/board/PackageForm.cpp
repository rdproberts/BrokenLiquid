#include "board/PackageForm.h"

#include "electrical/Json.h"

#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>

#include <QHash>
#include <QObject>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bl::board {
namespace {

using Form = kernel::PackageForm;
using Material = kernel::PackageMaterial;
using Role = LeadPlace::Role;
using Path = std::vector<std::array<double, 2>>;

// Guesses of ours, for what data sheets leave open or nobody checks a fit by. mm.
constexpr double kLean = 0.12;        // of the sides of a moulded body: 7 degrees
constexpr double kUnder = 0.1;        // air below a body on leads
constexpr double kSheet = 0.2;        // a lead's thickness, at most
constexpr double kContact = 0.2;      // height of the contacts at the side of a package without leads, at most
constexpr double kFlush = 0.02;       // how far these stand out below, and metal ends round a chip
constexpr double kBelow = 3.0;        // of leads in holes, from the board's upper side
constexpr double kMark = 0.01;        // height of what is printed on a body
constexpr double kBallHeight = 0.75;  // of its diameter, once it is soldered

class Shaper {
public:
    Shaper(const Package& package, BodySize size) : p(package), m_largest(size == BodySize::Largest), m_leads(leadsOf(package)) {}

    Form run() {
        switch (p.kind) {
        case PackageKind::Chip: chip(); break;
        case PackageKind::Moulded:
        case PackageKind::SmallOutline:
        case PackageKind::Quad: leaded(); break;
        case PackageKind::NoLeadTwo:
        case PackageKind::NoLeadFour: noLeads(); break;
        case PackageKind::BallGrid: balls(); break;
        case PackageKind::DualInLine: dualInLine(); break;
        case PackageKind::Header: header(); break;
        case PackageKind::Upright: upright(); break;
        case PackageKind::Lying: lying(); break;
        }
        return std::move(m_out);
    }

private:
    [[noreturn]] static void say(const QString& what) { electrical::files::refuse(electrical::files::text(what)); }

    double size(const Range& range) const { return m_largest ? range.most : range.middle(); }
    double heightOr(double guess) const { return p.height.given() ? size(p.height) : guess; }
    static std::string pin(const LeadPlace& lead, const char* name = "Pin") { return std::string(name) + "(" + lead.number.toStdString() + ")"; }
    static bool isLevel(const LeadPlace& lead) { return lead.angle == 0.0 || lead.angle == 180.0; }
    static double sign(const LeadPlace& lead) { return lead.angle == 180.0 || lead.angle == 270.0 ? -1.0 : 1.0; }

    // A lead that starts at the middle of the package, at its place along the side.
    void strip(const LeadPlace& lead, Path path, double thickness, double width) {
        m_out.strips.push_back({pin(lead), isLevel(lead) ? 0.0 : lead.x, isLevel(lead) ? lead.y : 0.0, lead.angle, std::move(path), thickness, width});
    }

    // The moulded body, with its mark for pin 1 on top. The leads leave it between `from` and `to`, where it is widest.
    void body(double width, double depth, double bottom, double top, double from, double to, bool ring = false) {
        top -= kMark;
        const double rise = std::max({from - bottom, top - to, 1e-3}), lean = std::min(kLean, 0.15 * std::min(width, depth) / rise);
        m_out.blocks.push_back({"Body", Material::Mould, 0, 0, width, depth, bottom, top, lean, from, to});
        const double x = 0.5 * width - (top - to) * lean, y = 0.5 * depth - (top - to) * lean;
        if (ring) { // across the end with pin 1
            m_out.blocks.push_back({"Mark", Material::Mark, -0.72 * x, 0, 0.2 * x, 2.0 * y, top, top + kMark});
        } else {
            const double dot = std::clamp(0.2 * std::min(x, y), 0.1, 1.0);
            m_out.rounds.push_back({"Mark", Material::Mark, -x + 1.2 * dot, y - 1.2 * dot, top, dot, kMark});
        }
    }

    void chip() {
        const double length = size(p.span), width = size(p.leadWidth), height = heightOr(0.5 * width), foot = p.foot.middle(), inner = length - 2.0 * foot;
        const double in = std::min(kFlush, 0.05 * std::min(width, height));
        m_out.blocks.push_back({"Body", Material::Ceramic, 0, 0, inner, width - 2.0 * in, in, height - in});
        for (const LeadPlace& lead : m_leads) {
            m_out.blocks.push_back({pin(lead), Material::Metal, sign(lead) * 0.5 * (length - foot), 0, foot, width, 0, height});
        }
        if (p.polarised) {
            m_out.blocks.push_back({"Mark", Material::Mark, -0.35 * inner, 0, 0.2 * inner, width - 2.0 * in, height - in, height});
        }
    }

    void leaded() {
        const double height = heightOr(1.0), foot = p.foot.middle(), lead = size(p.leadWidth);
        const double t = p.leadThickness.given() ? size(p.leadThickness) : std::min({kSheet, 0.15 * height, 0.6 * lead});
        const bool under = p.lead == LeadForm::J || (p.kind == PackageKind::Moulded && p.lead == LeadForm::Bent), flat = p.lead == LeadForm::Flat;
        const Range spanAlong = p.spanAlong.given() ? p.spanAlong : p.span;
        double bottom = flat ? 0.0 : under ? std::max(t + kFlush, p.lead == LeadForm::J ? 0.17 * height : 0.0) : std::min(kUnder, 0.1 * height);
        if (p.thermalAcross.given()) {
            bottom = std::max(bottom, kFlush);
            plate(bottom);
        }
        const double exit = flat ? 0.5 * t : 0.5 * (bottom + height);
        double half[2]{0.5 * size(p.bodyAcross), 0.5 * size(p.bodyAlong)}; // of the body: across, along
        const auto endOf = [&](const LeadPlace& l) { return 0.5 * size(isLevel(l) ? p.span : spanAlong); };
        const auto halfOf = [&](const LeadPlace& l) -> double& { return half[isLevel(l) ? 0 : 1]; };
        if (under) { // where there is no room between the leads and the body they lie on its sides
            for (const LeadPlace& l : m_leads) {
                if (l.role != Role::Thermal && endOf(l) - 0.5 * t - halfOf(l) < 0.75 * t) {
                    halfOf(l) = std::min(halfOf(l), endOf(l) - t);
                }
            }
        }
        for (const LeadPlace& l : m_leads) {
            if (l.role == Role::Thermal) {
                continue;
            }
            const double end = endOf(l), side = halfOf(l), width = l.role == Role::Tab ? size(p.tab) : lead;
            if (end - side < 0.5 * t) {
                say(QObject::tr("The leads end inside the body. Give the span from the end of one lead to the end of the lead opposite."));
            }
            if (flat) {
                strip(l, {{side, exit}, {end, exit}}, t, width);
            } else if (under) {
                const double down = end - 0.5 * t, cut = std::min({0.3, 0.4 * foot, 0.4 * (exit - 0.5 * t)});
                Path path{{down, exit}, {down, 0.5 * t + cut}, {down - cut, 0.5 * t}, {std::min(end - foot, down - 2.0 * cut), 0.5 * t}};
                if (down - side > 0.6 * t) {
                    path.insert(path.begin(), {side, exit});
                }
                strip(l, std::move(path), t, width);
            } else {
                const double run = 0.1 * (exit - 0.5 * t); // nearly upright
                const double knee = std::max(side + 0.75 * t, end - foot + 0.45 * t - run);
                strip(l, {{side, exit}, {knee, exit}, {knee + run, 0.5 * t}, {std::max(end, knee + run + t), 0.5 * t}}, t, width);
            }
        }
        body(2.0 * half[0], 2.0 * half[1], bottom, height, exit - 0.5 * t, exit + 0.5 * t, p.kind == PackageKind::Moulded);
    }

    void plate(double height) { // the thermal pad
        for (const LeadPlace& l : m_leads) {
            if (l.role == Role::Thermal) {
                m_out.blocks.push_back({pin(l), Material::Metal, 0, 0, p.thermalAcross.middle(), p.thermalAlong.middle(), 0, height});
            }
        }
    }

    void noLeads() {
        const bool four = p.kind == PackageKind::NoLeadFour;
        const double height = heightOr(0.9), foot = p.foot.middle(), lead = size(p.leadWidth), contact = std::min(kContact, 0.3 * height);
        const double across = size(p.span), along = size(four ? (p.spanAlong.given() ? p.spanAlong : p.span) : p.bodyAlong);
        // The mould between the contacts is drawn back to their inner ends. It is dark there either way.
        m_out.blocks.push_back({"Body", Material::Mould, 0, 0, across - 2.0 * foot, four ? along - 2.0 * foot : along, kFlush, contact});
        for (const LeadPlace& l : m_leads) {
            if (l.role != Role::Thermal) {
                const bool level = isLevel(l);
                const double at = sign(l) * 0.5 * ((level ? across : along) - foot);
                m_out.blocks.push_back({pin(l), Material::Metal, level ? at : l.x, level ? l.y : at, level ? foot : lead, level ? lead : foot, 0, contact});
            }
        }
        plate(kFlush);
        body(across, along, contact, height, height, height);
    }

    void balls() {
        const double ball = size(p.leadWidth), up = kBallHeight * ball, height = heightOr(up + 0.8);
        if (height < up + 0.1) {
            say(QObject::tr("The package is hardly higher than its balls. Check its height and their diameter."));
        }
        for (const LeadPlace& l : m_leads) {
            m_out.balls.push_back({pin(l), l.x, l.y, ball, up});
        }
        body(size(p.bodyAcross), size(p.bodyAlong), up, height, height, height);
    }

    void dualInLine() {
        const double height = heightOr(4.0), bottom = std::min(0.4, 0.15 * height), exit = 0.5 * (bottom + height);
        const double lead = size(p.leadWidth), t = p.leadThickness.given() ? size(p.leadThickness) : std::min(0.25, lead);
        double half = 0.5 * size(p.bodyAcross);
        const double row = 0.5 * p.span.middle();
        const bool beside = row - half > 0.6 * t;
        if (!beside) {
            half = row - 0.5 * t;
        }
        for (const LeadPlace& l : m_leads) {
            Path path{{row, exit}, {row, -kBelow}};
            if (beside) {
                path.insert(path.begin(), {half, exit});
            }
            strip(l, std::move(path), t, lead);
        }
        body(2.0 * half, size(p.bodyAlong), bottom, height, exit - 0.5 * t, exit + 0.5 * t);
    }

    void header() {
        const int columns = std::max(1, p.pinsAcross);
        const double across = p.bodyAcross.given() ? size(p.bodyAcross) : (columns - 1) * (p.span.given() ? p.span.middle() : p.pitch) + p.pitch;
        const double along = p.bodyAlong.given() ? size(p.bodyAlong) : p.pins / columns * p.pitch;
        const double height = heightOr(3.3 * p.pitch), base = std::min(p.pitch, 0.4 * height);
        const double width = size(p.leadWidth), other = p.leadThickness.given() ? size(p.leadThickness) : width;
        m_out.blocks.push_back({"Body", Material::Mould, 0, 0, across, along, 0, base});
        for (const LeadPlace& l : m_leads) {
            m_out.blocks.push_back({pin(l), Material::Metal, l.x, l.y, width, other, -kBelow, 0});
            m_out.blocks.push_back({pin(l, "Post"), Material::Metal, l.x, l.y, width, other, base, height});
        }
    }

    void upright() {
        const double across = size(p.bodyAcross), height = heightOr(1.5 * across), top = p.polarised ? height - kMark : height;
        m_out.rounds.push_back({"Body", Material::Mould, 0, 0, 0, across, top});
        for (const LeadPlace& l : m_leads) {
            m_out.rounds.push_back({pin(l), Material::Metal, l.x, l.y, -kBelow, size(p.leadWidth), kBelow});
        }
        if (p.polarised) {
            m_out.rounds.push_back({"Mark", Material::Mark, -0.33 * across, 0, top, 0.15 * across, kMark});
        }
    }

    void lying() {
        const double length = size(p.bodyAcross), across = size(p.bodyAlong), lead = size(p.leadWidth), axis = 0.5 * across, row = 0.5 * p.span.middle();
        const auto part = [&](const char* name, Material material, double from, double to) { // shares of the length
            m_out.rounds.push_back({name, material, (from - 0.5) * length, 0, axis, across, (to - from) * length, true});
        };
        if (p.polarised) { // a ring at the end with pin 1
            part("Body", Material::Mould, 0.0, 0.12);
            part("Mark", Material::Mark, 0.12, 0.24);
            part("Body", Material::Mould, 0.24, 1.0);
        } else {
            part("Body", Material::Ceramic, 0.0, 1.0);
        }
        const double bend = std::min({1.5 * lead, 0.9 * (row - 0.5 * length), 0.9 * axis});
        if (bend < 0.6 * lead) {
            say(QObject::tr("The leads are too thick to be bent so close to the body."));
        }
        for (const LeadPlace& l : m_leads) {
            m_out.wires.push_back({pin(l), 0, 0, l.angle, {{0.5 * length, axis}, {row, axis}, {row, -kBelow}}, lead, bend});
        }
    }

    const Package& p;
    const bool m_largest;
    const std::vector<LeadPlace> m_leads;
    Form m_out;
};

} // namespace

kernel::PackageForm formOf(const Package& package, BodySize size) { return Shaper(package, size).run(); }

gp_Trsf poseOf(const FootprintBody& body) {
    gp_Trsf place;
    for (const auto& [i, axis] : {std::pair(0, gp::OX()), std::pair(1, gp::OY()), std::pair(2, gp::OZ())}) {
        gp_Trsf turn;
        turn.SetRotation(axis, body.turn[i] * std::numbers::pi / 180.0);
        place = turn * place;
    }
    gp_Trsf move;
    move.SetTranslation({body.offset[0], body.offset[1], body.offset[2]});
    return move * place;
}

Footing footingOf(const kernel::PackageBody& body, const FootprintBody& at) {
    const gp_Trsf place = poseOf(at);
    Footing out{kernel::feetOf(body, place), {}};
    for (const auto& piece : body.pieces) {
        using enum kernel::PackageMaterial;
        if (piece.material == Mark) out.marked = true;
        if (piece.material == Mould || piece.material == Ceramic) {
            Bnd_Box housing;
            BRepBndLib::AddOptimal(piece.solid.Moved(TopLoc_Location(place)), housing, false, false);
            // Ignore a hundredth of a millimetre, as for lead fit below.
            if (!housing.IsVoid() && housing.CornerMin().Z() < -0.01) out.sunk = true;
        }
    }
    Bnd_Box box;
    BRepBndLib::AddOptimal(body.shape.shape.Moved(TopLoc_Location(place)), box, false, false);
    if (!box.IsVoid()) {
        out.extent.add({planar::fromMm(box.CornerMin().X()), planar::fromMm(box.CornerMin().Y())});
        out.extent.add({planar::fromMm(box.CornerMax().X()), planar::fromMm(box.CornerMax().Y())});
    }
    return out;
}

QStringList faultsOf(const Footprint& footprint, const kernel::PackageBody& body, double fillet) {
    return faultsOf(footprint, footingOf(body, footprint.body), fillet);
}

QStringList faultsOf(const Footprint& footprint, const Footing& footing, double fillet) {
    constexpr double kRounding = 0.01; // mm: pads are in whole hundredths
    // Of a lead's width. On fine pitches the pads are a little narrower than the widest lead, so that solder does not bridge
    // them (footprintOf). Our own limit.
    constexpr double kBeside = 0.1;

    QStringList out;
    QSet<QString> met;
    for (const kernel::PackageFoot& foot : footing.feet) {
        const QString name = QString::fromStdString(foot.name), number = name.section('(', 1).section(')', 0, 0);
        if (number.isEmpty() || met.contains(number)) {
            continue;
        }
        const auto at = [](const gp_Pnt& p) { return Point{planar::fromMm(p.X()), planar::fromMm(p.Y())}; };
        planar::Bounds foothold;
        for (const gp_Pnt& p : foot.outline) {
            foothold.add(at(p));
        }
        const Length mayHang = std::llround(kBeside * std::min(foothold.high.x - foothold.low.x, foothold.high.y - foothold.low.y));
        double least = 1e9; // how far beside its pad, for the best of all pads with this number
        bool hasHole = false;
        for (const Pad& pad : footprint.pads) {
            if (pad.number != number || (foot.through && !pad.hole)) {
                hasHole = hasHole || (pad.number == number && pad.hole);
                continue;
            }
            hasHole = hasHole || pad.hole;
            const planar::Area room = foot.through ? holeOf(pad) : copperOf(pad).offset(planar::fromMm(kRounding - fillet) + mayHang);
            double beside = room.empty() ? 1e9 : 0.0;
            for (const gp_Pnt& p : foot.outline) {
                if (!room.empty() && !room.contains(at(p))) {
                    beside = std::max(beside, planar::toMm(1000 + std::llround(room.distance(planar::Area::circle(at(p), 1000)))));
                }
            }
            least = std::min(least, beside);
        }
        met.insert(number);
        if (least >= 1e9) {
            out << QObject::tr("Lead %1 of the 3D body has no %2").arg(number, foot.through ? QObject::tr("hole to go through") : QObject::tr("pad to stand on"));
        } else if (least > 0.0) {
            out << (foot.through ? QObject::tr("Lead %1 of the 3D body does not go through its hole: it is %2 mm beside it")
                                 : QObject::tr("Lead %1 of the 3D body reaches %2 mm too far out on its pad"))
                       .arg(number, QString::number(least, 'f', 2));
        }
    }
    for (const Pad& pad : footprint.pads) {
        if (!pad.number.isEmpty() && !met.contains(pad.number)) {
            met.insert(pad.number);
            out << QObject::tr("No lead of the 3D body stands on pad %1").arg(pad.number);
        }
    }

    planar::Bounds room;
    for (const Point& corner : footprint.courtyard) {
        room.add(corner);
    }
    const Length much = planar::fromMm(kRounding);
    const planar::Bounds& body = footing.extent;
    if (!body.empty() && !room.empty() &&
        (body.low.x < room.low.x - much || body.low.y < room.low.y - much || body.high.x > room.high.x + much ||
         body.high.y > room.high.y + much)) {
        out << QObject::tr("The 3D body reaches out of the courtyard");
    }
    return out;
}

} // namespace bl::board
