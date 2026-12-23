#include "doc/HoleTables.h"

#include <array>
#include <cmath>
#include <initializer_list>
#include <vector>

namespace bl::doc {
namespace {

constexpr double kInch = 25.4;

// ISO metric: clearance holes (ISO 273 normal), socket head counterbores, countersinks for flat
// heads (ISO 10642; twice the screw's diameter for the sizes it has no head for).
constexpr ClearanceSize kMetricClearance[] = {
    {"M1.6", 1.8, 3.5, 1.9, 3.7},    {"M2", 2.4, 4.4, 2.4, 4.6},      {"M2.5", 2.9, 5.4, 2.9, 5.7},
    {"M3", 3.4, 6.5, 3.4, 6.9},      {"M3.5", 3.9, 7.5, 3.9, 8.2},    {"M4", 4.5, 8.0, 4.4, 9.2},
    {"M5", 5.5, 10.0, 5.4, 11.4},    {"M6", 6.6, 11.0, 6.4, 13.7},    {"M8", 9.0, 15.0, 8.6, 18.2},
    {"M10", 11.0, 18.0, 10.6, 22.7}, {"M12", 13.5, 20.0, 12.6, 27.2}, {"M14", 15.5, 24.0, 14.6, 31.2},
    {"M16", 17.5, 26.0, 16.6, 34.0}, {"M18", 20.0, 30.0, 18.6, 36.0}, {"M20", 22.0, 33.0, 20.6, 40.7},
    {"M22", 24.0, 36.0, 22.8, 44.0}, {"M24", 26.0, 40.0, 24.8, 48.0}, {"M27", 30.0, 43.0, 28.0, 54.0},
    {"M30", 33.0, 48.0, 31.0, 60.0}, {"M36", 39.0, 57.0, 37.0, 72.0},
};

// ANSI inch, in inches here: free-fit clearance holes, socket head cap screw counterbores, and
// countersinks for 82 degree flat heads.
struct InchClearance {
    const char* name;
    double clearance, counterbore, counterboreDepth, countersink;
};
constexpr InchClearance kInchClearanceInches[] = {
    {"#2", 0.0960, 0.1875, 0.086, 0.172},    {"#4", 0.1285, 0.21875, 0.112, 0.225},
    {"#6", 0.1495, 0.28125, 0.138, 0.279},   {"#8", 0.1770, 0.3125, 0.164, 0.332},
    {"#10", 0.2010, 0.375, 0.190, 0.385},    {"1/4", 0.2660, 0.4375, 0.250, 0.507},
    {"5/16", 0.3320, 0.53125, 0.3125, 0.635}, {"3/8", 0.3970, 0.625, 0.375, 0.762},
    {"1/2", 0.5312, 0.8125, 0.500, 1.016},
};

template <class Out, class In, size_t N, class Convert>
std::array<Out, N> converted(const In (&in)[N], Convert convert) {
    std::array<Out, N> out{};
    for (size_t i = 0; i < N; ++i) {
        out[i] = convert(in[i]);
    }
    return out;
}

const auto& inchClearance() {
    static const auto table = converted<ClearanceSize>(kInchClearanceInches, [](const InchClearance& s) {
        return ClearanceSize{s.name, s.clearance * kInch, s.counterbore * kInch, s.counterboreDepth * kInch,
                             s.countersink * kInch};
    });
    return table;
}

// A length for a callout: mm with up to two decimals ("6.6", "11"), or inches with three and no
// leading zero (".201", "1.016"), as drawings write them.
QString length(double mm, HoleStandard standard) {
    if (standard == HoleStandard::Inch) {
        QString s = QString::number(mm / kInch, 'f', 3);
        if (s.startsWith(QLatin1String("0."))) {
            s.remove(0, 1);
        }
        return s;
    }
    QString s = QString::number(mm, 'f', 2);
    while (s.endsWith(QLatin1Char('0'))) {
        s.chop(1);
    }
    if (s.endsWith(QLatin1Char('.'))) {
        s.chop(1);
    }
    return s;
}

QString degrees(double angle) {
    QString s = QString::number(angle, 'f', 1);
    if (s.endsWith(QLatin1String(".0"))) {
        s.chop(2);
    }
    return s + QStringLiteral("°");
}

} // namespace

std::span<const ClearanceSize> clearanceSizes(HoleStandard standard) {
    if (standard == HoleStandard::Inch) {
        return inchClearance();
    }
    return kMetricClearance;
}

std::span<const ThreadSize> threadSizes(HoleStandard standard) {
    const auto joined = [](std::initializer_list<ThreadFamily> families) {
        std::vector<ThreadSize> all;
        for (const ThreadFamily family : families) {
            const auto specs = threadSpecs(family);
            all.insert(all.end(), specs.begin(), specs.end());
        }
        return all;
    };
    static const auto metric = joined({ThreadFamily::MetricCoarse, ThreadFamily::MetricFine, ThreadFamily::Pipe});
    static const auto inch = joined({ThreadFamily::UnifiedCoarse, ThreadFamily::UnifiedFine});
    return standard == HoleStandard::Inch ? inch : metric;
}

const ClearanceSize* findClearance(HoleStandard standard, const QString& name) {
    for (const bool whole : {true, false}) {
        // "M6x1" and "1/4-20 UNC" say a pitch, which the hole for a screw does not need.
        const QString wanted = whole ? name.trimmed() : name.trimmed().section(standard == HoleStandard::Inch ? QLatin1Char('-') : QLatin1Char('x'), 0, 0);
        for (const ClearanceSize& s : clearanceSizes(standard)) {
            if (wanted.compare(QLatin1String(s.name), Qt::CaseInsensitive) == 0) {
                return &s;
            }
        }
    }
    return nullptr;
}

const ThreadSize* nearestThread(HoleStandard standard, double major) {
    const ThreadSize* best = nullptr;
    for (const ThreadSize& s : threadSizes(standard)) {
        if (s.name[0] != 'G' && (!best || std::abs(s.major - major) < std::abs(best->major - major))) {
            best = &s;
        }
    }
    return best;
}

const ThreadSize* findThread(HoleStandard standard, const QString& name) {
    for (const ThreadSize& s : threadSizes(standard)) {
        if (name == QLatin1String(s.name)) {
            return &s;
        }
    }
    return nullptr;
}

double standardCountersinkAngle(HoleStandard standard) { return standard == HoleStandard::Inch ? 82.0 : 90.0; }

QString holeCallout(const HoleParams& p, int count, std::optional<HoleStandard> units) {
    const HoleStandard u = units.value_or(p.standard);
    const QString deep = QStringLiteral(" ↧ ");
    QString text = count > 1 ? QStringLiteral("%1× ").arg(count) : QString();
    const QString bore = p.throughAll ? QStringLiteral("THRU") : deep.trimmed() + QLatin1Char(' ') + length(p.depth, u);
    if (p.type == HoleType::Tapped) {
        const QString thread = p.thread.isEmpty() ? QStringLiteral("Ø%1 THREAD").arg(length(p.threadDiameter, u)) : p.thread;
        if (p.throughAll && p.threadThrough) {
            return text + thread + QStringLiteral(" THRU");
        }
        text += QStringLiteral("Ø%1 %2, ").arg(length(p.diameter, u), bore);
        return text + thread + deep + length(p.threadThrough ? p.depth : p.threadDepth, u);
    }
    text += QStringLiteral("Ø%1 %2").arg(length(p.diameter, u), bore);
    if (p.type == HoleType::Counterbore) {
        text += QStringLiteral(", ⌴ Ø%1").arg(length(p.counterboreDiameter, u)) + deep +
                length(p.counterboreDepth, u);
    } else if (p.type == HoleType::Countersink) {
        text += QStringLiteral(", ⌵ Ø%1 × %2").arg(length(p.countersinkDiameter, u), degrees(p.countersinkAngle));
    }
    return text;
}

QString threadCallout(const ThreadParams& p, HoleStandard units) {
    QString text = p.size.isEmpty() ? QStringLiteral("Ø%1 × %2 THREAD").arg(length(p.major, units), length(p.pitch, units)) : p.size;
    if (p.leftHand) {
        text += QStringLiteral(" LH");
    }
    return p.fullLength ? text : text + QStringLiteral(" × %1 LONG").arg(length(p.length, units));
}

} // namespace bl::doc
