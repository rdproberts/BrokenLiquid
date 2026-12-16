#include "doc/ThreadTables.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace bl::doc {
namespace {

constexpr double kInch = 25.4;

constexpr ThreadSpec kMetricCoarse[] = {
    {"M1.6x0.35", 1.6, 0.35}, {"M2x0.4", 2.0, 0.4},   {"M2.5x0.45", 2.5, 0.45}, {"M3x0.5", 3.0, 0.5},
    {"M3.5x0.6", 3.5, 0.6},   {"M4x0.7", 4.0, 0.7},   {"M5x0.8", 5.0, 0.8},     {"M6x1", 6.0, 1.0},
    {"M8x1.25", 8.0, 1.25},   {"M10x1.5", 10.0, 1.5}, {"M12x1.75", 12.0, 1.75}, {"M14x2", 14.0, 2.0},
    {"M16x2", 16.0, 2.0},     {"M18x2.5", 18.0, 2.5}, {"M20x2.5", 20.0, 2.5},   {"M22x2.5", 22.0, 2.5},
    {"M24x3", 24.0, 3.0},     {"M27x3", 27.0, 3.0},   {"M30x3.5", 30.0, 3.5},   {"M36x4", 36.0, 4.0},
};

constexpr ThreadSpec kMetricFine[] = {
    {"M6x0.75", 6.0, 0.75},  {"M8x1", 8.0, 1.0},       {"M10x1", 10.0, 1.0},     {"M10x1.25", 10.0, 1.25},
    {"M12x1.25", 12.0, 1.25}, {"M12x1.5", 12.0, 1.5},  {"M14x1.5", 14.0, 1.5},   {"M16x1.5", 16.0, 1.5},
    {"M18x1.5", 18.0, 1.5},  {"M20x1.5", 20.0, 1.5},   {"M22x1.5", 22.0, 1.5},   {"M24x2", 24.0, 2.0},
};

// Unified threads: major diameter in inches and threads per inch.
struct InchSpec {
    const char* name;
    double major;
    int perInch;
};

constexpr InchSpec kUnc[] = {
    {"#2-56 UNC", 0.086, 56},    {"#4-40 UNC", 0.112, 40},   {"#6-32 UNC", 0.138, 32},  {"#8-32 UNC", 0.164, 32},
    {"#10-24 UNC", 0.190, 24},   {"1/4-20 UNC", 0.250, 20},  {"5/16-18 UNC", 0.3125, 18}, {"3/8-16 UNC", 0.375, 16},
    {"7/16-14 UNC", 0.4375, 14}, {"1/2-13 UNC", 0.500, 13},  {"5/8-11 UNC", 0.625, 11}, {"3/4-10 UNC", 0.750, 10},
    {"1-8 UNC", 1.000, 8},
};

constexpr InchSpec kUnf[] = {
    {"#4-48 UNF", 0.112, 48},   {"#6-40 UNF", 0.138, 40},   {"#8-36 UNF", 0.164, 36},     {"#10-32 UNF", 0.190, 32},
    {"1/4-28 UNF", 0.250, 28},  {"5/16-24 UNF", 0.3125, 24}, {"3/8-24 UNF", 0.375, 24},  {"7/16-20 UNF", 0.4375, 20},
    {"1/2-20 UNF", 0.500, 20},  {"5/8-18 UNF", 0.625, 18},  {"3/4-16 UNF", 0.750, 16},   {"1-12 UNF", 1.000, 12},
};

// Parallel pipe threads (ISO 228 / BSPP): major diameter in mm and threads per inch.
struct PipeSpec {
    const char* name;
    double major;
    int perInch;
};

constexpr PipeSpec kPipe[] = {
    {"G1/16", 7.723, 28}, {"G1/8", 9.728, 28},   {"G1/4", 13.157, 19},  {"G3/8", 16.662, 19},
    {"G1/2", 20.955, 14}, {"G3/4", 26.441, 14},  {"G1", 33.249, 11},    {"G1-1/4", 41.910, 11},
    {"G1-1/2", 47.803, 11}, {"G2", 59.614, 11},
};

template <class In, size_t N, class Convert>
std::array<ThreadSpec, N> converted(const In (&in)[N], Convert convert) {
    std::array<ThreadSpec, N> out{};
    for (size_t i = 0; i < N; ++i) {
        out[i] = convert(in[i]);
    }
    return out;
}

const auto& unifiedCoarse() {
    static const auto table =
        converted(kUnc, [](const InchSpec& s) { return ThreadSpec{s.name, s.major * kInch, kInch / s.perInch}; });
    return table;
}

const auto& unifiedFine() {
    static const auto table =
        converted(kUnf, [](const InchSpec& s) { return ThreadSpec{s.name, s.major * kInch, kInch / s.perInch}; });
    return table;
}

const auto& pipe() {
    static const auto table =
        converted(kPipe, [](const PipeSpec& s) { return ThreadSpec{s.name, s.major, kInch / s.perInch}; });
    return table;
}

} // namespace

std::span<const ThreadSpec> threadSpecs(ThreadFamily family) {
    switch (family) {
    case ThreadFamily::MetricCoarse: return kMetricCoarse;
    case ThreadFamily::MetricFine: return kMetricFine;
    case ThreadFamily::UnifiedCoarse: return unifiedCoarse();
    case ThreadFamily::UnifiedFine: return unifiedFine();
    case ThreadFamily::Pipe: return pipe();
    }
    return {};
}

const ThreadSpec* findThreadSpec(ThreadFamily family, const QString& name) {
    for (const ThreadSpec& s : threadSpecs(family)) {
        if (name.compare(QLatin1String(s.name), Qt::CaseInsensitive) == 0) {
            return &s;
        }
    }
    return nullptr;
}

std::optional<ThreadFamily> familyOf(const QString& name) {
    for (int i = 0; i < kThreadFamilies; ++i) {
        if (findThreadSpec(static_cast<ThreadFamily>(i), name)) {
            return static_cast<ThreadFamily>(i);
        }
    }
    return std::nullopt;
}

QString familyName(ThreadFamily family) {
    switch (family) {
    case ThreadFamily::MetricCoarse: return QStringLiteral("Metric");
    case ThreadFamily::MetricFine: return QStringLiteral("Metric fine");
    case ThreadFamily::UnifiedCoarse: return QStringLiteral("UNC");
    case ThreadFamily::UnifiedFine: return QStringLiteral("UNF");
    case ThreadFamily::Pipe: return QStringLiteral("Pipe (BSPP)");
    }
    return {};
}

kernel::ThreadForm threadForm(ThreadFamily family, double major, double pitch) {
    kernel::ThreadForm f;
    f.major = major;
    f.pitch = pitch;
    if (family == ThreadFamily::Pipe) {
        // Whitworth: 55°, a sixth of the triangle's height off at the crest and at the root.
        f.angle = 55.0;
        f.crest = f.root = 1.0 / 6.0;
    }
    return f;
}

const ThreadSpec* nearestThreadSpec(ThreadFamily family, double diameter, bool internal) {
    const ThreadSpec* best = nullptr;
    double bestOff = 0.0;
    for (const ThreadSpec& s : threadSpecs(family)) {
        // A hole is drilled to about the major diameter less a pitch.
        const double fits = internal ? s.major - s.pitch : s.major;
        const double off = std::abs(fits - diameter);
        if (!best || off < bestOff) {
            best = &s;
            bestOff = off;
        }
    }
    return best && bestOff <= std::max(0.5, 0.15 * diameter) ? best : nullptr;
}

} // namespace bl::doc
