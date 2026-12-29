#include "board/Packages.h"

#include "electrical/Json.h"

#include <QObject>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bl::board {
namespace {

using namespace electrical::files;
using Goals = LandRules::Goals;

constexpr double kMostSize = 200.0; // mm
constexpr int kMostPins = 5000;
constexpr double kDot = 0.3, kTextHeight = 1.0, kTextWidth = 0.15, kNoteWidth = 0.1; // mm: of what is printed

[[noreturn]] void say(const QString& what) { refuse(text(what)); }

Length fine(double mm) { return std::llround(mm * 100.0) * 10'000; }                    // to 0.01 mm
Length outwards(double mm) { return std::llround(std::ceil(mm / 0.05 - 1e-6)) * 50'000; } // to the next 0.05 mm
double square(double x) { return x * x; }

bool hasRows(PackageKind kind) { // leads on the sides, soldered to the surface
    return kind == PackageKind::SmallOutline || kind == PackageKind::Quad || kind == PackageKind::NoLeadTwo || kind == PackageKind::NoLeadFour;
}
bool isRound(PackageKind kind) { return kind == PackageKind::Quad || kind == PackageKind::NoLeadFour; } // on all four
bool isNoLead(PackageKind kind) { return kind == PackageKind::NoLeadTwo || kind == PackageKind::NoLeadFour; }
bool isTwoLead(PackageKind kind) { return kind == PackageKind::Chip || kind == PackageKind::Moulded; }
bool isCylinder(PackageKind kind) { return kind == PackageKind::Upright || kind == PackageKind::Lying; }

// The sizes of a pad and of the rows they are in, from the slides named in the header.
struct Land {
    double outer, inner, width;
};
Land landOf(const Range& span, const Range& foot, const Range& width, const Goals& goals, const LandRules& rules) {
    const double others = square(rules.boardTolerance) + square(rules.placing);
    // From the inner end of a lead to that of the lead opposite. The ends of one part are not all at their worst at
    // once, so its tolerance is the root of the squares as well.
    const double insideSpread = std::sqrt(square(span.spread()) + 2.0 * square(foot.spread()));
    const double insideMost = span.middle() - 2.0 * foot.middle() + 0.5 * insideSpread;
    return {span.least + 2.0 * goals.toe + std::sqrt(square(span.spread()) + others),
            insideMost - 2.0 * goals.heel - std::sqrt(square(insideSpread) + others),
            width.least + 2.0 * goals.side + std::sqrt(square(width.spread()) + others)};
}

class Maker {
public:
    Maker(const Package& package, Density density, const LandRules& rules)
        : p(package), m_density(static_cast<std::size_t>(density)), r(rules) {}

    std::vector<LeadPlace> leads() && { return std::move(m_leads); }
    Footprint run() {
        check();
        m_out.name = p.name;
        measureBody();
        switch (p.kind) {
        case PackageKind::Chip:
        case PackageKind::Moulded: placeTwo(); break;
        case PackageKind::BallGrid: placeBalls(); break;
        case PackageKind::DualInLine:
        case PackageKind::Header:
        case PackageKind::Upright:
        case PackageKind::Lying: placeHoles(); break;
        default: placeRows(); break;
        }
        for (const QString& place : p.without) {
            if (!m_leftOut.contains(place)) {
                say(QObject::tr("There is no place %1 to leave empty.").arg(place));
            }
        }
        if (m_out.pads.isEmpty()) {
            say(QObject::tr("No pins are left."));
        }
        addThermalPad();
        addCourtyard();
        addPrint();
        describe();
        return std::move(m_out);
    }

private:
    const Goals& goals(LandRules::Lead lead) const { return r.goals[lead][m_density]; }

    void check() const {
        for (const PackageField& f : fieldsOf(p.kind)) {
            const Range& x = p.*f.range;
            if (!x.given()) {
                if (f.needed) {
                    say(QObject::tr("%1 is missing.").arg(f.name));
                }
                continue;
            }
            if (x.least > x.most) {
                say(QObject::tr("%1: the smallest size is larger than the greatest. Swap them.").arg(f.name));
            }
            if (!(x.least > 0.0 && x.most <= kMostSize)) {
                say(QObject::tr("%1 must be above zero and at most %2 mm.").arg(f.name).arg(kMostSize));
            }
        }
        if (p.name.isEmpty()) {
            say(QObject::tr("The package has no name."));
        }
        if (p.pins < 1 || p.pins > kMostPins || p.pinsAcross < 0) {
            say(QObject::tr("The number of pins must be from 1 to %1.").arg(kMostPins));
        }
        if (isTwoLead(p.kind) || isCylinder(p.kind)) {
            if (p.pins != 2) {
                say(QObject::tr("A package of this kind has two pins."));
            }
        } else if (!(p.pitch > 0.0 && p.pitch <= kMostSize)) {
            say(QObject::tr("The pitch must be above zero."));
        } else if (p.leadWidth.most >= p.pitch) {
            say(QObject::tr("The pins are wider than their pitch."));
        }
        if (p.foot.given() && p.span.given() && 2.0 * p.foot.middle() >= p.span.middle()) {
            say(QObject::tr("The soldered parts of two leads opposite are longer than the package."));
        }
        if ((p.kind == PackageKind::SmallOutline || p.kind == PackageKind::Quad) && p.span.most <= p.bodyAcross.least) {
            say(QObject::tr("The leads end inside the body. Give the span from the end of one lead to the end of the lead opposite."));
        }
        if (p.kind == PackageKind::Upright && p.span.most + p.leadWidth.most > p.bodyAcross.most) {
            say(QObject::tr("The leads come out beside the body. Check its diameter, and the distance of the holes."));
        }
        if (p.kind == PackageKind::Lying && 0.5 * (p.span.middle() - p.bodyAcross.most) < p.leadWidth.most) {
            say(QObject::tr("The holes are too close to the body for leads that are bent down. Put them further apart."));
        }
        if (p.thermalAcross.given() != p.thermalAlong.given()) {
            say(QObject::tr("The thermal pad needs both sizes."));
        }
    }

    // Half sizes of the body, as it usually is and at its largest.
    void measureBody() {
        Range across = p.bodyAcross, along = p.bodyAlong;
        if (p.kind == PackageKind::Chip) {
            across = p.span;
            along = p.leadWidth;
        } else if (isNoLead(p.kind)) {
            across = across.given() ? across : p.span;
            along = along.given() ? along : p.spanAlong.given() ? p.spanAlong : p.span;
        } else if (p.kind == PackageKind::Header) {
            const int columns = std::max(1, p.pinsAcross);
            across = across.given() ? across : Range((columns - 1) * headerAcross() + p.pitch);
            along = along.given() ? along : Range(p.pins / columns * p.pitch);
        } else if (p.kind == PackageKind::Upright) {
            along = across;
        }
        m_bodyX = 0.5 * across.middle();
        m_bodyY = 0.5 * along.middle();
        m_mostX = 0.5 * across.most;
        m_mostY = 0.5 * along.most;
    }
    static double middleOf(const Land& land) { return planar::toMm(fine(0.25 * (land.outer + land.inner))); }
    double headerAcross() const { return p.span.given() ? p.span.middle() : p.pitch; }

    // Places are kept as they are, because a row that is rounded no longer has the pitch.
    void addPad(QString number, double x, double y, double width, double height, double angle, LeadPlace::Role role = LeadPlace::Role::Lead) {
        m_leads.push_back({number, x, y, angle, role});
        Pad pad;
        pad.number = std::move(number);
        pad.at = {planar::fromMm(x), planar::fromMm(y)};
        pad.size = {fine(width), fine(height)};
        pad.corner = std::min(std::llround(r.corner * static_cast<double>(std::min(pad.size.x, pad.size.y))), planar::fromMm(r.cornerMost));
        pad.shape = pad.corner > 0 ? PadShape::Rounded : PadShape::Rectangle;
        m_out.pads << pad;
    }

    // The number of the lead at this place, counted from 1, or nothing when there is none.
    QString numberOf(int place) {
        if (const QString own = QString::number(place); p.without.contains(own)) {
            m_leftOut << own;
            return {};
        }
        m_last = p.closeUp ? m_last + 1 : place;
        return QString::number(m_last);
    }

    void placeTwo() {
        const bool small = p.kind == PackageKind::Chip && p.span.middle() < r.smallChip;
        m_goals = goals(p.kind == PackageKind::Moulded ? (p.lead == LeadForm::Flat ? LandRules::FlatOut : LandRules::Inward)
                        : small                        ? LandRules::SmallChipEnd
                                                       : LandRules::ChipEnd);
        Land land = landOf(p.span, p.foot, p.leadWidth, m_goals, r);
        land.inner = std::max(land.inner, r.gap);
        for (int side : {-1, 1}) {
            addPad(numberOf(side < 0 ? 1 : 2), side * middleOf(land), 0.0, 0.5 * (land.outer - land.inner), land.width, side < 0 ? 180.0 : 0.0);
        }
    }

    void placeRows() {
        const bool round = isRound(p.kind), tab = p.tab.given();
        const auto lead = isNoLead(p.kind)              ? LandRules::Bottom
                          : p.lead == LeadForm::J       ? LandRules::Rolled
                          : p.lead == LeadForm::Flat    ? LandRules::FlatOut
                          : p.pitch <= r.finePitch      ? LandRules::FineGull
                                                        : LandRules::Gull;
        m_goals = goals(lead);
        // Left, below, right, above: the way the numbers go.
        std::array<int, 4> counts{};
        if (tab) {
            counts = {p.pins - 1, 0, 1, 0};
        } else if (round) {
            const int across = p.pinsAcross ? p.pinsAcross : p.pins / 4, along = p.pins / 2 - across;
            counts = {along, across, along, across};
        } else {
            counts = {p.pins / 2, 0, p.pins / 2, 0};
        }
        if (counts[0] < 1 || (round && (counts[1] < 1 || (!p.pinsAcross && p.pins % 4))) || counts[0] + counts[1] + counts[2] + counts[3] != p.pins) {
            say(round ? QObject::tr("The pins do not go round evenly. Say how many are on the upper side.")
                      : QObject::tr("There is a different number of pins on both sides."));
        }
        const Range spanAlong = p.spanAlong.given() ? p.spanAlong : p.span;
        const double rowY = (counts[0] - 1) * p.pitch, rowX = (counts[1] - 1) * p.pitch;
        if (rowY > (round ? spanAlong.most : 2.0 * m_mostY) || (round && rowX > p.span.most)) {
            say(QObject::tr("The pins do not fit along the body. Check the pitch, and which side of the body is the longer one."));
        }

        Land x = landOf(p.span, p.foot, p.leadWidth, m_goals, r), y = landOf(spanAlong, p.foot, p.leadWidth, m_goals, r);
        const double width = std::min(x.width, std::max(p.pitch - r.gap, 0.5 * p.pitch));
        // Pads stay away from the thermal pad, from those opposite, and from those round the corner.
        x.inner = std::max(x.inner, p.thermalAcross.middle() + (p.thermalAcross.given() ? 2.0 : 1.0) * r.gap);
        y.inner = std::max(y.inner, p.thermalAlong.middle() + (p.thermalAlong.given() ? 2.0 : 1.0) * r.gap);
        if (round) {
            const double dx = 0.5 * (x.inner - rowX - width), dy = 0.5 * (y.inner - rowY - width);
            if (std::hypot(std::max(dx, 0.0), std::max(dy, 0.0)) < r.gap) {
                x.inner = std::max(x.inner, rowX + width + std::sqrt(2.0) * r.gap);
                y.inner = std::max(y.inner, rowY + width + std::sqrt(2.0) * r.gap);
            }
        }
        if (x.outer - x.inner < 0.2 || (round && y.outer - y.inner < 0.2)) {
            say(QObject::tr("There is no room for the pads. Check the length of the soldered part and the size of the thermal pad."));
        }

        int place = 0;
        for (int side = 0; side < 4; ++side) {
            const Land& land = side % 2 ? y : x;
            const double middle = middleOf(land), length = 0.5 * (land.outer - land.inner);
            for (int i = 0; i < counts[side]; ++i) {
                const QString number = numberOf(++place);
                if (number.isEmpty()) {
                    continue;
                }
                const double along = (i - 0.5 * (counts[side] - 1)) * p.pitch;
                switch (side) {
                case 0: addPad(number, -middle, -along, length, width, 180.0); break;
                case 1: addPad(number, along, -middle, width, length, 270.0); break;
                case 2:
                    addPad(number, middle, along, length, tab ? landOf(p.span, p.foot, p.tab, m_goals, r).width : width, 0.0,
                           tab ? LeadPlace::Role::Tab : LeadPlace::Role::Lead);
                    break;
                default: addPad(number, -along, middle, width, length, 90.0); break;
                }
            }
        }
    }

    void placeBalls() {
        m_goals = goals(LandRules::Ball);
        const int columns = p.pinsAcross ? p.pinsAcross : static_cast<int>(std::lround(std::sqrt(p.pins)));
        const int rows = p.pins / columns;
        if (rows * columns != p.pins || (!p.pinsAcross && rows != columns)) {
            say(QObject::tr("The balls do not fill their rows. Give the number of columns, and leave places empty where no ball is."));
        }
        if ((columns - 1) * p.pitch > 2.0 * m_mostX || (rows - 1) * p.pitch > 2.0 * m_mostY) {
            say(QObject::tr("The balls do not fit under the body. Check the pitch."));
        }
        const double width = std::min(p.leadWidth.middle() * r.ballShare, p.pitch - 0.5 * r.gap);
        for (int row = 0; row < rows; ++row) {
            for (int column = 0; column < columns; ++column) {
                const QString number = ballRow(row + 1) + QString::number(column + 1);
                if (p.without.contains(number)) {
                    m_leftOut << number;
                    continue;
                }
                addPad(number, (column - 0.5 * (columns - 1)) * p.pitch, (0.5 * (rows - 1) - row) * p.pitch, width, width, 0.0);
                m_out.pads.back().shape = PadShape::Circle;
                m_out.pads.back().corner = 0;
            }
        }
    }

    void placeHoles() {
        m_goals = goals(LandRules::InHole);
        const bool header = p.kind == PackageKind::Header;
        const int columns = header ? std::max(1, p.pinsAcross) : 2, rows = p.pins / columns;
        if (rows * columns != p.pins) {
            say(QObject::tr("The pins do not fill their rows."));
        }
        if ((rows - 1) * p.pitch > 2.0 * m_mostY) {
            say(QObject::tr("The pins do not fit along the body. Check the pitch, and which side of the body is the longer one."));
        }
        const double across = header ? headerAcross() : p.span.middle(), pitch = isCylinder(p.kind) ? across : p.pitch;
        const double other = p.leadThickness.given() ? p.leadThickness.most : header ? p.leadWidth.most : 0.0;
        const Length hole = outwards(std::hypot(p.leadWidth.most, other) + r.holeRoom[m_density]);
        const double wanted = planar::toMm(hole) + 2.0 * r.ring[m_density], most = std::min(pitch, columns > 1 ? across : pitch) - r.gap;
        const double width = std::min(wanted, most);
        if (width < planar::toMm(hole) + 0.1) {
            say(QObject::tr("The holes are too close to each other for pads round them."));
        }
        for (int place = 1; place <= p.pins; ++place) {
            const QString number = numberOf(place);
            if (number.isEmpty()) {
                continue;
            }
            // A header is numbered row by row, a package down on the left and up on the right.
            const int i = place - 1, column = header ? i % columns : i / rows;
            const int row = header ? i / columns : column ? 2 * rows - 1 - i : i;
            addPad(number, (column - 0.5 * (columns - 1)) * across, (0.5 * (rows - 1) - row) * p.pitch, width, width, header || column ? 0.0 : 180.0);
            Pad& pad = m_out.pads.back();
            pad.shape = m_out.pads.size() == 1 ? PadShape::Rectangle : PadShape::Circle;
            pad.corner = 0;
            pad.hole = Hole{hole, hole};
            pad.hasPaste = false;
        }
    }

    void addThermalPad() {
        if (!p.thermalAcross.given() || !(hasRows(p.kind))) {
            return;
        }
        const double w = p.thermalAcross.middle(), h = p.thermalAlong.middle();
        Pad pad;
        pad.number = QString::number((p.closeUp ? m_last : p.pins) + 1);
        pad.size = {fine(w), fine(h)};
        pad.hasPaste = false; // but these windows
        m_out.pads << pad;
        m_leads.push_back({pad.number, 0.0, 0.0, 0.0, LeadPlace::Role::Thermal});
        const auto windows = [&](double size) { return std::max(1, static_cast<int>(std::ceil(size / r.pasteWindow - 1e-6))); };
        const int across = windows(w), along = windows(h);
        const Length halfW = fine(0.5 * w / across * std::sqrt(r.pasteShare)), halfH = fine(0.5 * h / along * std::sqrt(r.pasteShare));
        for (int row = 0; row < along; ++row) {
            for (int column = 0; column < across; ++column) {
                const Point at{fine((column + 0.5) * w / across - 0.5 * w), fine(0.5 * h - (row + 0.5) * h / along)};
                m_out.prints << Print{{LayerKind::Paste}, PrintArea{{at + Point{-halfW, -halfH}, at + Point{halfW, -halfH}, at + Point{halfW, halfH}, at + Point{-halfW, halfH}}}};
            }
        }
    }

    void addCourtyard() {
        planar::Bounds box;
        for (const Pad& pad : m_out.pads) {
            const Point half{pad.size.x / 2, (pad.shape == PadShape::Circle ? pad.size.x : pad.size.y) / 2};
            box.add(pad.at - half);
            box.add(pad.at + half);
        }
        const double room = m_goals.courtyard;
        const Length left = -outwards(std::max(-planar::toMm(box.low.x), m_mostX) + room), right = outwards(std::max(planar::toMm(box.high.x), m_mostX) + room);
        const Length low = -outwards(std::max(-planar::toMm(box.low.y), m_mostY) + room), high = outwards(std::max(planar::toMm(box.high.y), m_mostY) + room);
        m_out.courtyard = {{left, low}, {right, low}, {right, high}, {left, high}};
    }

    void line(LayerKind on, Point a, Point b, double width) {
        m_out.prints << Print{{on}, PrintLine{a, b, planar::fromMm(width)}};
    }

    // A straight line on the board, level or upright, without the pieces that would come too near to pads and the dot.
    void lineBetween(Point a, Point b) {
        const bool level = a.y == b.y;
        const Length away = planar::fromMm(r.printGap + 0.5 * r.printWidth);
        const auto along = [&](Point p) { return level ? p.x : p.y; };
        std::vector<std::pair<Length, Length>> blocked;
        const auto block = [&](Point at, Point half) {
            if (std::abs(level ? at.y - a.y : at.x - a.x) < (level ? half.y : half.x) + away) {
                blocked.emplace_back(along(at) - along(half) - away, along(at) + along(half) + away);
            }
        };
        for (const Pad& pad : m_out.pads) {
            block(pad.at, {pad.size.x / 2, pad.size.y / 2});
        }
        if (m_dot) {
            block(*m_dot, {planar::fromMm(0.5 * kDot), planar::fromMm(0.5 * kDot)});
        }
        std::ranges::sort(blocked);
        Length from = std::min(along(a), along(b));
        const Length end = std::max(along(a), along(b));
        const auto piece = [&](Length to) {
            if (to - from >= 200'000) {
                line(LayerKind::Silkscreen, level ? Point{from, a.y} : Point{a.x, from}, level ? Point{to, a.y} : Point{a.x, to}, r.printWidth);
            }
        };
        for (const auto& [low, high] : blocked) {
            piece(std::min(low, end));
            from = std::max(from, high);
        }
        piece(end);
    }

    void addPrint() {
        const Pad one = m_out.pads.front();
        const double half = 0.5 * r.printWidth, padX = planar::toMm(one.size.x / 2), padY = planar::toMm(one.size.y / 2);
        const bool mark = p.kind == PackageKind::Moulded || p.polarised;
        double x = m_mostX + half, y = m_mostY + half;
        if (isTwoLead(p.kind) && mark) {
            // Round the end with pin 1, open at the other.
            const double end = -planar::toMm(one.at.x) + padX + r.printGap + half;
            y = std::max(y, padY + r.printGap + half + 0.001);
            m_out.pinOne = Point{fine(-end), 0};
            line(LayerKind::Silkscreen, {fine(-end), fine(-y)}, {fine(-end), fine(y)}, r.printWidth);
            for (double way : {y, -y}) {
                line(LayerKind::Silkscreen, {fine(-end), fine(way)}, {fine(x), fine(way)}, r.printWidth);
            }
        } else if (p.kind == PackageKind::Upright) {
            // Round the body, with a gap where a pad is too near.
            const double at = -planar::toMm(one.at.x), away = padX * std::sqrt(2.0) + r.printGap + half; // pad 1 is square
            const double turn = (square(x) + square(at) - square(away)) / (2.0 * x * at);
            const double open = turn >= 1.0 ? 0.0 : std::acos(std::max(turn, 0.0)) * 180.0 / std::numbers::pi;
            const auto arc = [&](double from, double sweep) {
                m_out.prints << Print{{LayerKind::Silkscreen}, PrintArc{{}, fine(x), planar::fromMm(r.printWidth), from, sweep}};
            };
            if (open > 0.0) {
                arc(open, 180.0 - 2.0 * open);
                arc(180.0 + open, 180.0 - 2.0 * open);
            } else {
                arc(0.0, 360.0);
            }
            if (p.polarised) {
                m_dot = Point{fine(-std::max(x + half, at + padX) - r.printGap - 0.5 * kDot), 0};
                m_out.pinOne = m_dot;
                line(LayerKind::Silkscreen, *m_dot, *m_dot, kDot);
            }
        } else {
            if (p.kind == PackageKind::Lying && p.polarised) { // the ring on the body
                const Length ring = fine(-0.6 * m_bodyX);
                m_out.pinOne = Point{ring, 0};
                line(LayerKind::Silkscreen, {ring, fine(-y)}, {ring, fine(y)}, r.printWidth);
            }
            if (!isTwoLead(p.kind) && !isCylinder(p.kind)) { // a dot above pin 1, where the body does not hide it
                const double at = planar::toMm(one.at.x), above = planar::toMm(one.at.y) + padY + r.printGap + 0.5 * kDot;
                const bool beside = std::abs(at) - 0.5 * kDot >= x + half + 0.1;
                m_dot = Point{one.at.x, fine(beside ? above : std::max(above, y + half + 0.1 + 0.5 * kDot))};
                m_out.pinOne = m_dot;
                line(LayerKind::Silkscreen, *m_dot, *m_dot, kDot);
            }
            const Length sx = fine(x), sy = fine(y);
            lineBetween({-sx, sy}, {sx, sy});
            lineBetween({sx, -sy}, {sx, sy});
            lineBetween({-sx, -sy}, {sx, -sy});
            lineBetween({-sx, -sy}, {-sx, sy});
        }

        // The body as it is, with a corner cut at pin 1, for people who put the parts on.
        const Length bx = fine(m_bodyX), by = fine(m_bodyY), cut = (isTwoLead(p.kind) || isCylinder(p.kind)) && !mark ? 0 : fine(std::min(1.0, 0.5 * std::min(m_bodyX, m_bodyY)));
        QList<Point> body{{bx, by}, {bx, -by}, {-bx, -by}, {-bx, by - cut}, {-bx + cut, by}};
        if (!cut) {
            body.pop_back();
        }
        if (p.kind == PackageKind::Upright) {
            m_out.prints << Print{{LayerKind::Notes}, PrintArc{{}, bx, planar::fromMm(kNoteWidth)}};
            body.clear();
        }
        for (qsizetype i = 0; i < body.size(); ++i) {
            line(LayerKind::Notes, body[i], body[(i + 1) % body.size()], kNoteWidth);
        }

        const double top = std::max(planar::toMm(m_out.courtyard[2].y), m_dot ? planar::toMm(m_dot->y) + 0.5 * kDot : 0.0);
        const auto words = [&](LayerKind on, double at, const char* what, double height) {
            m_out.prints << Print{{on}, PrintText{{0, fine(at)}, what, fine(height), planar::fromMm(kTextWidth * height / kTextHeight)}};
        };
        const double beside = 0.2 + 0.5 * (kTextHeight + kTextWidth);
        words(LayerKind::Silkscreen, top + beside, "{reference}", kTextHeight);
        words(LayerKind::Notes, 0.0, "{reference}", std::clamp(0.5 * std::min(m_bodyX, m_bodyY), 0.2, kTextHeight));
        words(LayerKind::Notes, planar::toMm(m_out.courtyard[0].y) - beside, "{value}", kTextHeight);
    }

    void describe() {
        m_out.body.name = p.name;
        m_out.body.height = p.kind == PackageKind::Lying ? p.bodyAlong.most : p.height.most;
        const auto mm = [](double x) { return QString::number(x, 'f', 2); };
        m_out.description = isTwoLead(p.kind) || isCylinder(p.kind)
                                ? QObject::tr("Body %1 × %2 mm").arg(mm(2.0 * m_bodyX), mm(2.0 * m_bodyY))
                                : QObject::tr("%1 pins, pitch %2 mm, body %3 × %4 mm").arg(m_out.pads.size() - (p.thermalAcross.given() ? 1 : 0)).arg(mm(p.pitch), mm(2.0 * m_bodyX), mm(2.0 * m_bodyY));
    }

    const Package& p;
    const std::size_t m_density;
    const LandRules& r;
    Goals m_goals{};
    double m_bodyX = 0.0, m_bodyY = 0.0, m_mostX = 0.0, m_mostY = 0.0;
    int m_last = 0;
    QStringList m_leftOut;
    std::optional<Point> m_dot;
    std::vector<LeadPlace> m_leads;
    Footprint m_out;
};

constexpr std::array<const char*, LandRules::kLeads> kLeadNames{"gull-wing", "fine-gull-wing", "chip", "small-chip", "bottom", "inward", "ball", "hole", "j", "flat"};
constexpr std::array<const char*, 3> kDensityNames{"compact", "normal", "generous"};

struct RuleNumber {
    const char* key;
    double LandRules::*to;
    double most;
};
constexpr std::array<RuleNumber, 12> kRuleNumbers{{{"finePitch", &LandRules::finePitch, 5.0},
                                                   {"smallChip", &LandRules::smallChip, 10.0},
                                                   {"boardTolerance", &LandRules::boardTolerance, 1.0},
                                                   {"placing", &LandRules::placing, 1.0},
                                                   {"gap", &LandRules::gap, 2.0},
                                                   {"corner", &LandRules::corner, 0.5},
                                                   {"cornerMost", &LandRules::cornerMost, 5.0},
                                                   {"ballShare", &LandRules::ballShare, 1.5},
                                                   {"pasteShare", &LandRules::pasteShare, 1.0},
                                                   {"pasteWindow", &LandRules::pasteWindow, 50.0},
                                                   {"printWidth", &LandRules::printWidth, 2.0},
                                                   {"printGap", &LandRules::printGap, 2.0}}};
constexpr std::array<std::pair<const char*, std::array<double, 3> LandRules::*>, 2> kRuleRows{{{"holeRoom", &LandRules::holeRoom}, {"ring", &LandRules::ring}}};

double within(const json& j, double least, double most, const char* key) {
    const double n = j.is_number() ? j.get<double>() : NAN;
    if (!(n >= least && n <= most)) {
        refuse(std::string("\"") + key + "\" is not a number that can be used here");
    }
    return n;
}

constexpr std::array<const char*, kPackageKinds> kKindNames{"chip",          "moulded",   "small-outline", "quad",   "no-lead-two", "no-lead-four",
                                                            "ball-grid", "dual-in-line", "header",        "upright", "lying"};
constexpr std::array<const char*, 3> kFormNames{"bent", "flat", "j"};
constexpr std::array<std::pair<const char*, Range Package::*>, 11> kPackageSizes{{{"span", &Package::span},
                                                                                  {"spanAlong", &Package::spanAlong},
                                                                                  {"foot", &Package::foot},
                                                                                  {"leadWidth", &Package::leadWidth},
                                                                                  {"leadThickness", &Package::leadThickness},
                                                                                  {"bodyAcross", &Package::bodyAcross},
                                                                                  {"bodyAlong", &Package::bodyAlong},
                                                                                  {"height", &Package::height},
                                                                                  {"thermalAcross", &Package::thermalAcross},
                                                                                  {"thermalAlong", &Package::thermalAlong},
                                                                                  {"tab", &Package::tab}}};

} // namespace

json toJson(const Package& package) {
    json j{{"name", text(package.name)}, {"kind", kKindNames[static_cast<std::size_t>(package.kind)]}, {"pins", package.pins}};
    if (package.lead != LeadForm::Bent) {
        j["lead"] = kFormNames[static_cast<std::size_t>(package.lead)];
    }
    if (package.pinsAcross) {
        j["pinsAcross"] = package.pinsAcross;
    }
    if (package.pitch != 0.0) {
        j["pitch"] = package.pitch;
    }
    for (const auto& [key, size] : kPackageSizes) {
        if (const Range& r = package.*size; r.given()) {
            j[key] = r.least == r.most ? json(r.least) : json::array({r.least, r.most});
        }
    }
    for (const QString& place : package.without) {
        j["without"].push_back(text(place));
    }
    if (!package.closeUp) {
        j["closeUp"] = false;
    }
    if (package.polarised) {
        j["polarised"] = true;
    }
    return j;
}

Package packageFrom(const json& j) {
    Package p;
    const auto word = [&](const char* key, const auto& names, const char* otherwise) {
        const auto given = value<std::string>(j, key, otherwise);
        const auto it = std::ranges::find(names, given);
        if (it == names.end()) {
            refuse("\"" + given + "\" is no " + key + " of a package");
        }
        return it - names.begin();
    };
    need(j, "kind");
    p.name = string(j, "name");
    p.kind = static_cast<PackageKind>(word("kind", kKindNames, ""));
    p.lead = static_cast<LeadForm>(word("lead", kFormNames, "bent"));
    p.pins = value(j, "pins", 2);
    p.pinsAcross = value(j, "pinsAcross", 0);
    p.pitch = j.contains("pitch") ? within(j.at("pitch"), 0.0, kMostSize, "pitch") : 0.0;
    for (const auto& [key, size] : kPackageSizes) {
        if (!j.contains(key)) {
            continue;
        }
        const json& given = j.at(key);
        if (given.is_array() && given.size() != 2) {
            refuse(std::string("\"") + key + "\" is neither a number nor the least and the most");
        }
        const Range r = given.is_array() ? Range{within(given[0], 0.0, kMostSize, key), within(given[1], 0.0, kMostSize, key)}
                                         : Range{within(given, 0.0, kMostSize, key)};
        if (r.most < r.least) {
            refuse(std::string("\"") + key + "\": the least is more than the most");
        }
        p.*size = r;
    }
    each(j, "without", [&](const json& place) {
        if (!place.is_string()) {
            refuse("\"without\" is not a list of pin numbers in quotes");
        }
        p.without << QString::fromStdString(place.get<std::string>());
    });
    p.closeUp = value(j, "closeUp", true);
    p.polarised = value(j, "polarised", false);
    return p;
}

QList<PackageField> fieldsOf(PackageKind kind) {
    using P = Package;
    const PackageField foot{&P::foot, QObject::tr("Length of the soldered part"), true}, width{&P::leadWidth, QObject::tr("Lead width"), true};
    const PackageField across{&P::bodyAcross, QObject::tr("Body width"), true}, along{&P::bodyAlong, QObject::tr("Body length"), true};
    const PackageField height{&P::height, QObject::tr("Height"), false}, span{&P::span, QObject::tr("Span over the leads"), true};
    const QList<PackageField> thermal{{&P::thermalAcross, QObject::tr("Thermal pad width"), false}, {&P::thermalAlong, QObject::tr("Thermal pad length"), false}};
    const PackageField spanAlong{&P::spanAlong, QObject::tr("Span over the leads, the other way"), false};
    switch (kind) {
    case PackageKind::Chip:
        return {{&P::span, QObject::tr("Length"), true}, {&P::leadWidth, QObject::tr("Width"), true}, {&P::foot, QObject::tr("Length of the metal ends"), true}, height};
    case PackageKind::Moulded: return {span, foot, width, across, along, height};
    case PackageKind::SmallOutline: return QList{span, foot, width, across, along, height} + thermal + QList{PackageField{&P::tab, QObject::tr("Tab width"), false}};
    case PackageKind::Quad: return QList{span, spanAlong, foot, width, across, along, height} + thermal;
    case PackageKind::NoLeadTwo:
    case PackageKind::NoLeadFour: {
        const bool four = kind == PackageKind::NoLeadFour;
        QList<PackageField> out{{&P::span, QObject::tr("Body width"), true}};
        out << (four ? PackageField{&P::spanAlong, QObject::tr("Body length"), false} : along);
        return out + QList{foot, width, height} + thermal;
    }
    case PackageKind::BallGrid: return {{&P::leadWidth, QObject::tr("Ball diameter"), true}, across, along, height};
    case PackageKind::DualInLine:
        return {{&P::span, QObject::tr("From row to row"), true}, width, {&P::leadThickness, QObject::tr("Lead thickness"), false}, across, along, height};
    case PackageKind::Header:
        return {width, {&P::leadThickness, QObject::tr("Lead thickness"), false}, {&P::span, QObject::tr("From row to row"), false},
                {&P::bodyAcross, across.name, false}, {&P::bodyAlong, along.name, false}, height};
    case PackageKind::Upright:
        return {{&P::span, QObject::tr("From hole to hole"), true}, {&P::leadWidth, QObject::tr("Lead diameter"), true}, {&P::bodyAcross, QObject::tr("Body diameter"), true}, height};
    case PackageKind::Lying:
        return {{&P::span, QObject::tr("From hole to hole"), true}, {&P::leadWidth, QObject::tr("Lead diameter"), true}, {&P::bodyAcross, QObject::tr("Length of the body"), true},
                {&P::bodyAlong, QObject::tr("Body diameter"), true}};
    }
    return {};
}

json toJson(const LandRules& rules) {
    json j;
    for (std::size_t lead = 0; lead < kLeadNames.size(); ++lead) {
        for (std::size_t density = 0; density < kDensityNames.size(); ++density) {
            const Goals& g = rules.goals[lead][density];
            j["goals"][kLeadNames[lead]][kDensityNames[density]] = {{"toe", g.toe}, {"heel", g.heel}, {"side", g.side}, {"courtyard", g.courtyard}};
        }
    }
    for (const RuleNumber& n : kRuleNumbers) {
        j[n.key] = rules.*n.to;
    }
    for (const auto& [key, row] : kRuleRows) {
        for (std::size_t density = 0; density < kDensityNames.size(); ++density) {
            j[key][kDensityNames[density]] = (rules.*row)[density];
        }
    }
    return j;
}

LandRules landRulesFrom(const json& j) {
    LandRules rules;
    const json none = json::object();
    const auto part = [&](const json& of, const char* key) -> const json& {
        if (!of.is_object()) {
            refuse("the rules for pads cannot be read");
        }
        return of.contains(key) ? of.at(key) : none;
    };
    const auto read = [&](const json& of, const char* key, double least, double most, double& to) {
        if (const json& found = part(of, key); &found != &none) {
            to = within(found, least, most, key);
        }
    };
    for (std::size_t lead = 0; lead < kLeadNames.size(); ++lead) {
        for (std::size_t density = 0; density < kDensityNames.size(); ++density) {
            const json& row = part(part(part(j, "goals"), kLeadNames[lead]), kDensityNames[density]);
            Goals& g = rules.goals[lead][density];
            read(row, "toe", -1.0, 5.0, g.toe); // below zero: the pad ends under the lead
            read(row, "heel", -1.0, 5.0, g.heel);
            read(row, "side", -1.0, 5.0, g.side);
            read(row, "courtyard", 0.0, 20.0, g.courtyard);
        }
    }
    for (const RuleNumber& n : kRuleNumbers) {
        read(j, n.key, 0.0, n.most, rules.*n.to);
    }
    if (rules.pasteWindow < 0.1 || rules.printWidth < 0.01) {
        refuse("the rules for pads have a size that is too small");
    }
    for (const auto& [key, row] : kRuleRows) {
        for (std::size_t density = 0; density < kDensityNames.size(); ++density) {
            read(part(j, key), kDensityNames[density], 0.0, 5.0, (rules.*row)[density]);
        }
    }
    return rules;
}

Footprint footprintOf(const Package& package, Density density, const LandRules& rules) { return Maker(package, density, rules).run(); }

std::vector<LeadPlace> leadsOf(const Package& package) {
    const LandRules rules;
    Maker maker(package, Density::Normal, rules);
    maker.run();
    return std::move(maker).leads();
}

QString ballRow(int row) {
    static constexpr QLatin1StringView letters("ABCDEFGHJKLMNPRTUVWY");
    QString out;
    for (; row > 0; row = (row - 1) / static_cast<int>(letters.size())) {
        out.prepend(letters[(row - 1) % letters.size()]);
    }
    return out;
}

} // namespace bl::board
