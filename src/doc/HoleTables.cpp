#include "doc/HoleTables.h"

#include <array>
#include <cmath>

namespace bl::doc {
namespace {

constexpr double kInch = 25.4;

// ISO metric: clearance holes (ISO 273 normal), socket head counterbores, countersinks for flat
// heads (ISO 10642).
constexpr ClearanceSize kMetricClearance[] = {
    {"M2", 2.4, 4.4, 2.4, 4.6},      {"M2.5", 2.9, 5.4, 2.9, 5.7},    {"M3", 3.4, 6.5, 3.4, 6.9},
    {"M4", 4.5, 8.0, 4.4, 9.2},      {"M5", 5.5, 10.0, 5.4, 11.4},    {"M6", 6.6, 11.0, 6.4, 13.7},
    {"M8", 9.0, 15.0, 8.6, 18.2},    {"M10", 11.0, 18.0, 10.6, 22.7}, {"M12", 13.5, 20.0, 12.6, 27.2},
    {"M16", 17.5, 26.0, 16.6, 34.0}, {"M20", 22.0, 33.0, 20.6, 40.7},
};

// ISO metric coarse threads and their tap drills.
constexpr ThreadSize kMetricThreads[] = {
    {"M2x0.4", 2.0, 0.4, 1.6},      {"M2.5x0.45", 2.5, 0.45, 2.05}, {"M3x0.5", 3.0, 0.5, 2.5},
    {"M4x0.7", 4.0, 0.7, 3.3},      {"M5x0.8", 5.0, 0.8, 4.2},      {"M6x1", 6.0, 1.0, 5.0},
    {"M8x1.25", 8.0, 1.25, 6.8},    {"M10x1.5", 10.0, 1.5, 8.5},    {"M12x1.75", 12.0, 1.75, 10.2},
    {"M16x2", 16.0, 2.0, 14.0},     {"M20x2.5", 20.0, 2.5, 17.5},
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

// Unified coarse (UNC) threads: major diameter and tap drill in inches, threads per inch.
struct InchThread {
    const char* name;
    double major;
    int perInch;
    double tapDrill;
};
constexpr InchThread kInchThreadsInches[] = {
    {"#2-56 UNC", 0.086, 56, 0.0700},  {"#4-40 UNC", 0.112, 40, 0.0890},  {"#6-32 UNC", 0.138, 32, 0.1065},
    {"#8-32 UNC", 0.164, 32, 0.1360},  {"#10-24 UNC", 0.190, 24, 0.1495}, {"1/4-20 UNC", 0.250, 20, 0.2010},
    {"5/16-18 UNC", 0.3125, 18, 0.2570}, {"3/8-16 UNC", 0.375, 16, 0.3125}, {"1/2-13 UNC", 0.500, 13, 0.4219},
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

const auto& inchThreads() {
    static const auto table = converted<ThreadSize>(kInchThreadsInches, [](const InchThread& s) {
        return ThreadSize{s.name, s.major * kInch, kInch / s.perInch, s.tapDrill * kInch};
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
    if (standard == HoleStandard::Inch) {
        return inchThreads();
    }
    return kMetricThreads;
}

const ClearanceSize* findClearance(HoleStandard standard, const QString& name) {
    for (const ClearanceSize& s : clearanceSizes(standard)) {
        if (name == QLatin1String(s.name)) {
            return &s;
        }
    }
    return nullptr;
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
