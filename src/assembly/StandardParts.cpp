#include "assembly/StandardParts.h"
#include "doc/Fitting.h"

#include "assembly/AssemblyDocument.h"
#include "assembly/AssemblyRebuild.h"
#include "assembly/MateGeometry.h"
#include "core/Paths.h"
#include "doc/Materials.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/Naming.h"
#include "kernel/ShapeInfo.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepLProp_SLProps.hxx>
#include <BRepTools.hxx>
#include <Bnd_Box.hxx>
#include <IntCurvesFace_ShapeIntersector.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <NCollection_List.hxx>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QObject>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <gp_Ax2.hxx>
#include <gp_Lin.hxx>
#include <gp_Quaternion.hxx>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <span>

namespace bl::assembly {
namespace {

constexpr double kInch = 25.4;
constexpr double kHeadEdge = 0.1; // mm: the rim of a countersunk head
const double kTan30 = std::tan(std::numbers::pi / 6.0);

// One size of a family: the nominal diameter and pitch (mm), the thread's name in the thread
// tables, and up to four dimensions whose meaning depends on the kind (see the tables below).
struct Size {
    const char* name;
    const char* thread; // "M6x1", "1/4-20 UNC"; empty for parts without a thread
    double d, pitch;
    std::array<double, 4> dims;
};

// Metric sizes: d, P.
#define M3 "M3", "M3x0.5", 3.0, 0.5
#define M4 "M4", "M4x0.7", 4.0, 0.7
#define M5 "M5", "M5x0.8", 5.0, 0.8
#define M6 "M6", "M6x1", 6.0, 1.0
#define M8 "M8", "M8x1.25", 8.0, 1.25
#define M10 "M10", "M10x1.5", 10.0, 1.5
#define M12 "M12", "M12x1.75", 12.0, 1.75
#define M16 "M16", "M16x2", 16.0, 2.0
#define M20 "M20", "M20x2.5", 20.0, 2.5
// Inch sizes (UNC): d in mm, P = 1 / threads per inch.
#define U(name, d, tpi) name, name " UNC", (d) * kInch, kInch / (tpi)

// ISO 4017 hexagon head screw: across flats, head height.
const Size kIso4017[] = {{M3, {5.5, 2.0}},   {M4, {7.0, 2.8}},    {M5, {8.0, 3.5}},
                         {M6, {10.0, 4.0}},  {M8, {13.0, 5.3}},   {M10, {16.0, 6.4}},
                         {M12, {18.0, 7.5}}, {M16, {24.0, 10.0}}, {M20, {30.0, 12.5}}};
// ISO 4762 hexagon socket head cap screw: head diameter, head height, socket across flats, depth.
const Size kIso4762[] = {
    {M3, {5.5, 3.0, 2.5, 1.3}},     {M4, {7.0, 4.0, 3.0, 2.0}},     {M5, {8.5, 5.0, 4.0, 2.5}},
    {M6, {10.0, 6.0, 5.0, 3.0}},    {M8, {13.0, 8.0, 6.0, 4.0}},    {M10, {16.0, 10.0, 8.0, 5.0}},
    {M12, {18.0, 12.0, 10.0, 6.0}}, {M16, {24.0, 16.0, 14.0, 8.0}}, {M20, {30.0, 20.0, 17.0, 10.0}}};
// ISO 10642 hexagon socket countersunk head screw (90°): head diameter, head height, socket, depth.
const Size kIso10642[] = {
    {M3, {6.72, 1.86, 2.0, 1.1}},   {M4, {8.96, 2.48, 2.5, 1.5}},  {M5, {11.2, 3.1, 3.0, 1.9}},
    {M6, {13.44, 3.72, 4.0, 2.2}},  {M8, {17.92, 4.96, 5.0, 3.0}}, {M10, {22.4, 6.2, 6.0, 3.6}},
    {M12, {26.88, 7.44, 8.0, 4.3}}, {M16, {33.6, 8.8, 10.0, 5.5}}, {M20, {40.32, 10.16, 12.0, 7.0}}};
// ISO 4032 hexagon nut: across flats, height.
const Size kIso4032[] = {{M3, {5.5, 2.4}},    {M4, {7.0, 3.2}},    {M5, {8.0, 4.7}},
                         {M6, {10.0, 5.2}},   {M8, {13.0, 6.8}},   {M10, {16.0, 8.4}},
                         {M12, {18.0, 10.8}}, {M16, {24.0, 14.8}}, {M20, {30.0, 18.0}}};
// ISO 7089 plain washer: inner diameter, outer diameter, thickness.
const Size kIso7089[] = {{"M3", "", 3.0, 0, {3.2, 7.0, 0.5}},     {"M4", "", 4.0, 0, {4.3, 9.0, 0.8}},
                         {"M5", "", 5.0, 0, {5.3, 10.0, 1.0}},    {"M6", "", 6.0, 0, {6.4, 12.0, 1.6}},
                         {"M8", "", 8.0, 0, {8.4, 16.0, 1.6}},    {"M10", "", 10.0, 0, {10.5, 20.0, 2.0}},
                         {"M12", "", 12.0, 0, {13.0, 24.0, 2.5}}, {"M16", "", 16.0, 0, {17.0, 30.0, 3.0}},
                         {"M20", "", 20.0, 0, {21.0, 37.0, 3.0}}};
// ISO 8734 dowel pin: diameter.
const Size kIso8734[] = {{"2", "", 2.0, 0, {}},   {"3", "", 3.0, 0, {}},   {"4", "", 4.0, 0, {}},
                         {"5", "", 5.0, 0, {}},   {"6", "", 6.0, 0, {}},   {"8", "", 8.0, 0, {}},
                         {"10", "", 10.0, 0, {}}, {"12", "", 12.0, 0, {}}, {"16", "", 16.0, 0, {}},
                         {"20", "", 20.0, 0, {}}};
// ISO 15 deep groove ball bearing, shielded: bore, outside diameter, width.
const Size kIso15[] = {{"608", "", 8.0, 0, {22.0, 7.0}},    {"6000", "", 10.0, 0, {26.0, 8.0}},
                       {"6001", "", 12.0, 0, {28.0, 8.0}},  {"6002", "", 15.0, 0, {32.0, 9.0}},
                       {"6003", "", 17.0, 0, {35.0, 10.0}}, {"6004", "", 20.0, 0, {42.0, 12.0}},
                       {"6005", "", 25.0, 0, {47.0, 12.0}}, {"6200", "", 10.0, 0, {30.0, 9.0}},
                       {"6201", "", 12.0, 0, {32.0, 10.0}}, {"6202", "", 15.0, 0, {35.0, 11.0}},
                       {"6203", "", 17.0, 0, {40.0, 12.0}}, {"6204", "", 20.0, 0, {47.0, 14.0}},
                       {"6205", "", 25.0, 0, {52.0, 15.0}}};
// ASME B18.2.1 hex bolt: across flats, head height (mm).
const Size kB1821[] = {{U("1/4-20", 0.25, 20), {7.0 / 16 * kInch, 5.0 / 32 * kInch}},
                       {U("5/16-18", 0.3125, 18), {0.5 * kInch, 13.0 / 64 * kInch}},
                       {U("3/8-16", 0.375, 16), {9.0 / 16 * kInch, 15.0 / 64 * kInch}},
                       {U("1/2-13", 0.5, 13), {0.75 * kInch, 5.0 / 16 * kInch}},
                       {U("5/8-11", 0.625, 11), {15.0 / 16 * kInch, 25.0 / 64 * kInch}},
                       {U("3/4-10", 0.75, 10), {1.125 * kInch, 15.0 / 32 * kInch}}};
// ASME B18.3 socket head cap screw: head diameter, head height, socket across flats, depth.
const Size kB183[] = {
    {U("#4-40", 0.112, 40), {0.183 * kInch, 0.112 * kInch, 3.0 / 32 * kInch, 0.051 * kInch}},
    {U("#6-32", 0.138, 32), {0.226 * kInch, 0.138 * kInch, 7.0 / 64 * kInch, 0.064 * kInch}},
    {U("#8-32", 0.164, 32), {0.270 * kInch, 0.164 * kInch, 9.0 / 64 * kInch, 0.077 * kInch}},
    {U("#10-24", 0.19, 24), {0.312 * kInch, 0.190 * kInch, 5.0 / 32 * kInch, 0.090 * kInch}},
    {U("1/4-20", 0.25, 20), {0.375 * kInch, 0.250 * kInch, 3.0 / 16 * kInch, 0.120 * kInch}},
    {U("5/16-18", 0.3125, 18), {0.469 * kInch, 0.312 * kInch, 0.25 * kInch, 0.151 * kInch}},
    {U("3/8-16", 0.375, 16), {0.562 * kInch, 0.375 * kInch, 5.0 / 16 * kInch, 0.182 * kInch}},
    {U("1/2-13", 0.5, 13), {0.750 * kInch, 0.500 * kInch, 3.0 / 8 * kInch, 0.245 * kInch}}};
// ASME B18.2.2 hex nut: across flats, height.
const Size kB1822[] = {{U("1/4-20", 0.25, 20), {7.0 / 16 * kInch, 7.0 / 32 * kInch}},
                       {U("5/16-18", 0.3125, 18), {0.5 * kInch, 17.0 / 64 * kInch}},
                       {U("3/8-16", 0.375, 16), {9.0 / 16 * kInch, 21.0 / 64 * kInch}},
                       {U("1/2-13", 0.5, 13), {0.75 * kInch, 7.0 / 16 * kInch}},
                       {U("5/8-11", 0.625, 11), {15.0 / 16 * kInch, 35.0 / 64 * kInch}},
                       {U("3/4-10", 0.75, 10), {1.125 * kInch, 41.0 / 64 * kInch}}};
// ASME B18.22.1 plain washer, narrow: inner diameter, outer diameter, thickness.
const Size kB18221[] = {{"#10", "", 0.19 * kInch, 0, {0.219 * kInch, 0.500 * kInch, 0.049 * kInch}},
                        {"1/4", "", 0.25 * kInch, 0, {0.281 * kInch, 0.625 * kInch, 0.065 * kInch}},
                        {"5/16", "", 0.3125 * kInch, 0, {0.344 * kInch, 0.688 * kInch, 0.065 * kInch}},
                        {"3/8", "", 0.375 * kInch, 0, {0.406 * kInch, 0.812 * kInch, 0.065 * kInch}},
                        {"1/2", "", 0.5 * kInch, 0, {0.531 * kInch, 1.062 * kInch, 0.095 * kInch}},
                        {"5/8", "", 0.625 * kInch, 0, {0.656 * kInch, 1.312 * kInch, 0.095 * kInch}},
                        {"3/4", "", 0.75 * kInch, 0, {0.812 * kInch, 1.469 * kInch, 0.134 * kInch}}};

#undef M3
#undef M4
#undef M5
#undef M6
#undef M8
#undef M10
#undef M12
#undef M16
#undef M20
#undef U

struct FamilyData {
    const char* id;
    const char* name;
    StandardKind kind;
    bool inch;
    std::span<const Size> sizes;
};

const FamilyData kFamilies[] = {
    {"ISO 4017", QT_TRANSLATE_NOOP("StandardParts", "Hexagon head screw"), StandardKind::HexBolt, false,
     kIso4017},
    {"ISO 4762", QT_TRANSLATE_NOOP("StandardParts", "Socket head cap screw"), StandardKind::SocketScrew,
     false, kIso4762},
    {"ISO 10642", QT_TRANSLATE_NOOP("StandardParts", "Countersunk socket screw"),
     StandardKind::CountersunkScrew, false, kIso10642},
    {"ISO 4032", QT_TRANSLATE_NOOP("StandardParts", "Hexagon nut"), StandardKind::HexNut, false, kIso4032},
    {"ISO 7089", QT_TRANSLATE_NOOP("StandardParts", "Plain washer"), StandardKind::Washer, false, kIso7089},
    {"ISO 8734", QT_TRANSLATE_NOOP("StandardParts", "Dowel pin"), StandardKind::DowelPin, false, kIso8734},
    {"ISO 15", QT_TRANSLATE_NOOP("StandardParts", "Deep groove ball bearing"), StandardKind::BallBearing,
     false, kIso15},
    {"ASME B18.2.1", QT_TRANSLATE_NOOP("StandardParts", "Hex bolt (inch)"), StandardKind::HexBolt, true,
     kB1821},
    {"ASME B18.3", QT_TRANSLATE_NOOP("StandardParts", "Socket head cap screw (inch)"),
     StandardKind::SocketScrew, true, kB183},
    {"ASME B18.2.2", QT_TRANSLATE_NOOP("StandardParts", "Hex nut (inch)"), StandardKind::HexNut, true,
     kB1822},
    {"ASME B18.22.1", QT_TRANSLATE_NOOP("StandardParts", "Plain washer (inch)"), StandardKind::Washer, true,
     kB18221},
};

const FamilyData* dataOf(const QString& id) {
    for (const FamilyData& f : kFamilies) {
        if (id == QLatin1String(f.id)) {
            return &f;
        }
    }
    return nullptr;
}

const Size* sizeOf(const FamilyData& f, const QString& size) {
    for (const Size& s : f.sizes) {
        if (size.compare(QLatin1String(s.name), Qt::CaseInsensitive) == 0) {
            return &s;
        }
    }
    return nullptr;
}

constexpr double kMetricLengths[] = {4,  5,  6,  8,  10, 12, 14,  16,  20,  25,  30,  35,  40,  45,  50,
                                     55, 60, 65, 70, 80, 90, 100, 110, 120, 130, 140, 150, 160, 180, 200};
struct InchLength {
    const char* name;
    double inches;
};
constexpr InchLength kInchLengths[] = {{"1/4", 0.25},  {"3/8", 0.375},  {"1/2", 0.5}, {"5/8", 0.625},
                                       {"3/4", 0.75},  {"7/8", 0.875},  {"1", 1.0},   {"1-1/4", 1.25},
                                       {"1-1/2", 1.5}, {"1-3/4", 1.75}, {"2", 2.0},   {"2-1/2", 2.5},
                                       {"3", 3.0},     {"3-1/2", 3.5},  {"4", 4.0}};

// A part made feature by feature. Profiles to revolve are drawn on the Top plane, where the sketch's
// (u, v) is the point (u, 0, -v): `radius, z` is (radius, -z), and the part turns about Z.
struct Builder {
    doc::PartModel m;

    QUuid sketch(int plane, const std::function<void(sketch::Sketch&)>& draw) {
        doc::SketchFeature s;
        s.name = s.planeName = QStringLiteral("Sketch%1").arg(m.sketches.size() + 1);
        s.plane = doc::standardPlane(plane);
        draw(s.sketch);
        doc::Feature entry;
        entry.id = s.id;
        entry.type = doc::FeatureType::Sketch;
        m.features.push_back(entry);
        m.sketches.push_back(std::move(s));
        return entry.id;
    }
    static void polygon(sketch::Sketch& s, const std::vector<sketch::P2>& points) {
        for (size_t i = 0; i < points.size(); ++i) {
            const sketch::P2& a = points[i];
            const sketch::P2& b = points[(i + 1) % points.size()];
            s.addLine(a.x, a.y, b.x, b.y);
        }
    }
    // A closed profile of (radius, z) points turned about Z: added, or cut away.
    void revolve(const QString& name, const std::vector<std::pair<double, double>>& rz, bool cut = false) {
        std::vector<sketch::P2> points;
        for (const auto& [r, z] : rz) {
            points.push_back(sketch::P2{r, -z});
        }
        const QUuid s = sketch(1, [&points](sketch::Sketch& sk) { polygon(sk, points); });
        doc::Feature f;
        f.type = doc::FeatureType::Revolve;
        f.name = name;
        f.revolve.sketch = s;
        f.revolve.cut = cut;
        f.revolve.axisRef = doc::standardAxis(2);
        add(std::move(f));
    }
    // A regular hexagon `across` flats on the XY plane, extruded `depth` up from it (or down):
    // added, or cut away.
    void hexagon(const QString& name, double across, double depth, bool down, bool cut = false) {
        const double r = across / std::sqrt(3.0); // to the corners
        std::vector<sketch::P2> points;
        for (int i = 0; i < 6; ++i) {
            const double a = std::numbers::pi / 3.0 * i;
            points.push_back(sketch::P2{r * std::cos(a), r * std::sin(a)});
        }
        const QUuid s = sketch(0, [&points](sketch::Sketch& sk) { polygon(sk, points); });
        doc::Feature f;
        f.type = doc::FeatureType::Extrude;
        f.name = name;
        f.extrude.sketch = s;
        f.extrude.depth = depth;
        f.extrude.cut = cut;
        f.extrude.reverse = down;
        add(std::move(f));
    }
    void add(doc::Feature f) {
        // The first solid makes the body; the others merge into it or cut it.
        const bool first = std::ranges::none_of(
            m.features, [](const doc::Feature& x) { return x.type != doc::FeatureType::Sketch; });
        if (first) {
            f.body = QUuid::createUuid();
        }
        m.features.push_back(std::move(f));
    }
};

QString tr(const char* text) {
    return QCoreApplication::translate("StandardParts", text);
}

// The 30° chamfer round the corners of a hexagon `across` flats, at its end face at `z`: the
// material is below that face, or above it when `above`. A ring turned about Z and cut away.
void hexChamfer(Builder& b, double across, double z, bool above) {
    const double inner = across / 2.0 * 0.95;
    const double outer = across / std::sqrt(3.0) + 0.5;
    const double in =
        (outer - inner) * kTan30 * (above ? 1.0 : -1.0); // how far the cone goes into the material
    const double out = above ? -1.0 : 1.0;
    b.revolve(tr("Chamfer"), {{inner, z + out}, {inner, z}, {outer, z + in}, {outer, z + out}}, true);
}

// The end of a screw's shank: a 45° chamfer as deep as the thread.
double tipChamfer(double d, double pitch) {
    return std::min(pitch * 0.7, d / 4.0);
}

} // namespace

std::vector<double> StandardFamily::lengths(const QString& size) const {
    const FamilyData* f = dataOf(id);
    const Size* s = f ? sizeOf(*f, size) : nullptr;
    if (!s || !hasLength()) {
        return {};
    }
    std::vector<double> out;
    // Usual lengths: from twice the diameter (a countersunk screw's head counts) to ten times it.
    const double shortest = kind == StandardKind::DowelPin ? 2.0 * s->d : std::max(2.0 * s->d, 4.0);
    const double longest = std::min(10.0 * s->d + 0.01, kind == StandardKind::DowelPin ? 100.0 : 200.0);
    if (inch) {
        for (const InchLength& l : kInchLengths) {
            const double mm = l.inches * kInch;
            if (mm >= shortest - 0.01 && mm <= longest + kInch / 4.0) {
                out.push_back(mm);
            }
        }
    } else {
        for (const double l : kMetricLengths) {
            if (l >= shortest - 0.01 && l <= longest) {
                out.push_back(l);
            }
        }
    }
    return out;
}

QString StandardFamily::lengthName(double mm) const {
    if (inch) {
        for (const InchLength& l : kInchLengths) {
            if (std::abs(l.inches * kInch - mm) < 0.01) {
                return QString::fromLatin1(l.name);
            }
        }
        return QString::number(mm / kInch, 'g', 4);
    }
    return QString::number(mm, 'g', 6);
}

double StandardFamily::diameter(const QString& size) const {
    const FamilyData* f = dataOf(id);
    const Size* s = f ? sizeOf(*f, size) : nullptr;
    return s ? s->d : 0.0;
}

const std::vector<StandardFamily>& standardFamilies() {
    static const std::vector<StandardFamily> all = [] {
        std::vector<StandardFamily> out;
        for (const FamilyData& f : kFamilies) {
            StandardFamily family;
            family.id = QString::fromLatin1(f.id);
            family.name = tr(f.name);
            family.kind = f.kind;
            family.inch = f.inch;
            for (const Size& s : f.sizes) {
                family.sizes << QString::fromLatin1(s.name);
            }
            out.push_back(std::move(family));
        }
        return out;
    }();
    return all;
}

const StandardFamily* standardFamily(const QString& idOrName) {
    const QString wanted = idOrName.trimmed();
    for (const StandardFamily& f : standardFamilies()) {
        if (f.id.compare(wanted, Qt::CaseInsensitive) == 0 ||
            f.name.compare(wanted, Qt::CaseInsensitive) == 0) {
            return &f;
        }
    }
    for (const StandardFamily& f : standardFamilies()) {
        if (!wanted.isEmpty() && f.name.contains(wanted, Qt::CaseInsensitive)) {
            return &f;
        }
    }
    return nullptr;
}

QString standardPartName(const StandardPart& part) {
    if (part.fitting) return doc::fittingName(*part.fitting);
    const StandardFamily* f = standardFamily(part.family);
    if (!f) {
        return part.family + QLatin1Char(' ') + part.size;
    }
    QString name = f->id + QLatin1Char(' ') + part.size;
    if (f->hasLength()) {
        name += (f->inch ? QStringLiteral(" x %1") : QStringLiteral("x%1")).arg(f->lengthName(part.length));
    }
    if (part.modelledThread && f->threaded()) {
        name += tr(" (thread)");
    }
    return name;
}

std::optional<doc::PartModel> standardPart(const StandardPart& part, QString* error) {
    if (part.fitting) return doc::fittingPart(*part.fitting, error);
    const auto failed = [error](const QString& why) {
        if (error) {
            *error = why;
        }
        return std::nullopt;
    };
    const StandardFamily* family = standardFamily(part.family);
    const FamilyData* data = family ? dataOf(family->id) : nullptr;
    if (!data) {
        return failed(QObject::tr("There is no standard part '%1'.").arg(part.family));
    }
    const Size* s = sizeOf(*data, part.size);
    if (!s) {
        return failed(QObject::tr("%1 comes in %2, not '%3'.")
                          .arg(family->id, family->sizes.join(QStringLiteral(", ")), part.size));
    }
    const double d = s->d;
    const double length = part.length;
    const auto& x = s->dims;
    if (family->hasLength() && (length < 1.0 || length > 50.0 * d)) {
        return failed(QObject::tr("%1 %2 cannot be %3 mm long.").arg(family->id, part.size).arg(length));
    }

    Builder b;
    switch (family->kind) {
    case StandardKind::HexBolt: {
        // The head's top at the origin, the shank down -Z from its underside, `length` long.
        const double k = x[1], c = tipChamfer(d, s->pitch), end = -k - length;
        b.hexagon(tr("Head"), x[0], k, true);
        hexChamfer(b, x[0], 0.0, false);
        b.revolve(tr("Shank"),
                  {{0.0, -k / 2.0}, {d / 2.0, -k / 2.0}, {d / 2.0, end + c}, {d / 2.0 - c, end}, {0.0, end}});
        break;
    }
    case StandardKind::SocketScrew: {
        const double r = x[0] / 2.0, k = x[1], e = std::min(0.08 * x[0], k / 8.0);
        const double c = tipChamfer(d, s->pitch), end = -k - length;
        b.revolve(tr("Screw"), {{0.0, 0.0},
                                {r - e, 0.0},
                                {r, -e},
                                {r, -k},
                                {d / 2.0, -k},
                                {d / 2.0, end + c},
                                {d / 2.0 - c, end},
                                {0.0, end}});
        b.hexagon(tr("Socket"), x[2], x[3], true, true);
        break;
    }
    case StandardKind::CountersunkScrew: {
        // A 90° head from its diameter at the top down to the shank; the length is overall.
        const double r = x[0] / 2.0, cone = r - d / 2.0, edge = kHeadEdge, c = tipChamfer(d, s->pitch);
        if (length <= edge + cone + c) {
            return failed(QObject::tr("%1 %2 is at least %3 mm long.")
                              .arg(family->id, part.size)
                              .arg(std::ceil(edge + cone + c)));
        }
        b.revolve(tr("Screw"), {{0.0, 0.0},
                                {r, 0.0},
                                {r, -edge},
                                {d / 2.0, -edge - cone},
                                {d / 2.0, -length + c},
                                {d / 2.0 - c, -length},
                                {0.0, -length}});
        b.hexagon(tr("Socket"), x[2], x[3], true, true);
        break;
    }
    case StandardKind::HexNut: {
        // Standing on the XY plane; the bore at the tap drill, countersunk at both ends.
        const double m = x[1];
        b.hexagon(tr("Body"), x[0], m, false);
        hexChamfer(b, x[0], m, false);
        hexChamfer(b, x[0], 0.0, true);
        const double bore = (d - s->pitch) / 2.0;
        const double sink = std::min(s->pitch * 0.6, m / 4.0);
        b.revolve(tr("Bore"),
                  {{0.0, -1.0},
                   {bore + sink + 1.0, -1.0},
                   {bore, sink},
                   {bore, m - sink},
                   {bore + sink + 1.0, m + 1.0},
                   {0.0, m + 1.0}},
                  true);
        break;
    }
    case StandardKind::Washer:
        b.revolve(tr("Washer"),
                  {{x[0] / 2.0, 0.0}, {x[1] / 2.0, 0.0}, {x[1] / 2.0, x[2]}, {x[0] / 2.0, x[2]}});
        break;
    case StandardKind::DowelPin: {
        // From the origin down -Z, with a small chamfer at each end.
        const double c = std::max(0.1 * d, 0.2);
        b.revolve(tr("Pin"), {{0.0, 0.0},
                              {d / 2.0 - c, 0.0},
                              {d / 2.0, -c},
                              {d / 2.0, -length + c},
                              {d / 2.0 - c, -length},
                              {0.0, -length}});
        break;
    }
    case StandardKind::BallBearing: {
        // Inner and outer rings joined by shields set back from the faces; standing on the XY plane.
        const double ri = d / 2.0, ro = x[0] / 2.0, w = x[1];
        const double ring = (ro - ri) * 0.3, set = std::min(0.3, w / 20.0), c = std::min(0.3, ring / 4.0);
        b.revolve(tr("Bearing"), {{ri + c, 0.0},
                                  {ri + ring, 0.0},
                                  {ri + ring, set},
                                  {ro - ring, set},
                                  {ro - ring, 0.0},
                                  {ro - c, 0.0},
                                  {ro, c},
                                  {ro, w - c},
                                  {ro - c, w},
                                  {ro - ring, w},
                                  {ro - ring, w - set},
                                  {ri + ring, w - set},
                                  {ri + ring, w},
                                  {ri + c, w},
                                  {ri, w - c},
                                  {ri, c}});
        break;
    }
    }
    QString materialError;
    if (const std::optional<doc::Material> steel =
            doc::materialNamed(QStringLiteral("Plain carbon steel"), &materialError)) {
        b.m.material = *steel;
    }
    b.m.properties = {{QStringLiteral("Part number"), standardPartName(part)},
                      {QStringLiteral("Description"), family->name + QLatin1Char(' ') + part.size}};
    doc::rebuild(b.m);
    for (const doc::Feature& f : b.m.features) {
        if (f.state == doc::FeatureState::Error) {
            return failed(
                QObject::tr("%1 could not be made: %2: %3").arg(standardPartName(part), f.name, f.message));
        }
    }
    if (part.modelledThread && family->threaded() && *s->thread) {
        // On the shank (a bolt) or in the bore (a nut): the cylinder of the thread's size.
        const double wanted = family->kind == StandardKind::HexNut ? (d - s->pitch) / 2.0 : d / 2.0;
        std::optional<kernel::FaceRef> face;
        for (const doc::Body& body : b.m.bodies) {
            for (const auto& [f, name] : body.named.faces) {
                BRepAdaptor_Surface surface(f);
                if (!face && surface.GetType() == GeomAbs_Cylinder &&
                    std::abs(surface.Cylinder().Radius() - wanted) < 1e-6) {
                    face = kernel::referenceTo(body.named, f);
                }
            }
        }
        doc::Feature thread;
        thread.type = doc::FeatureType::Thread;
        thread.name = tr("Thread");
        thread.thread.face = face;
        thread.thread.family =
            family->inch ? doc::ThreadFamily::UnifiedCoarse : doc::ThreadFamily::MetricCoarse;
        thread.thread.size = QString::fromLatin1(s->thread);
        thread.thread.major = d;
        thread.thread.pitch = s->pitch;
        b.m.features.push_back(thread);
        doc::rebuild(b.m);
        if (b.m.features.back().state == doc::FeatureState::Error) {
            return failed(QObject::tr("%1 could not be made: %2")
                              .arg(standardPartName(part), b.m.features.back().message));
        }
    }
    return std::move(b.m);
}

QString standardPartsFolder(const QString& assemblyFile) {
    if (!assemblyFile.isEmpty()) {
        return QFileInfo(assemblyFile).absoluteDir().filePath(QStringLiteral("Standard Parts"));
    }
    return QDir(QString::fromStdWString(paths::localDataDir().wstring()))
        .filePath(QStringLiteral("standard-parts"));
}

namespace {

QString standardPartPath(const StandardPart& part, const QString& folder, int copy = 1) {
    QString name = standardPartName(part);
    name.replace(QLatin1Char('/'), QLatin1Char('_')).replace(QLatin1Char('#'), QStringLiteral("No"));
    if (copy > 1) {
        name += QStringLiteral(" (%1)").arg(copy);
    }
    return QDir(folder).filePath(name + QStringLiteral(".blpart"));
}

// How a part that should be `part` differs from it, for the user; empty if its shape is the same.
QString changedFromStandard(const doc::PartModel& found, const StandardPart& part) {
    const auto measure = [](const doc::PartModel& m) {
        double volume = 0.0;
        Bnd_Box box;
        for (const doc::Body& b : m.bodies) {
            volume += kernel::shapeVolume(b.shape);
            BRepBndLib::AddOptimal(b.shape, box, false, false);
        }
        std::array<double, 3> size{};
        if (!box.IsVoid()) {
            const gp_Pnt low = box.CornerMin(), high = box.CornerMax();
            size = {high.X() - low.X(), high.Y() - low.Y(), high.Z() - low.Z()};
        }
        return std::pair(volume, size);
    };
    const std::optional<doc::PartModel> made = standardPart(part);
    if (!made) {
        return {};
    }
    const auto [volume, size] = measure(found);
    const auto [wanted, wantedSize] = measure(*made);
    const auto text = [](const std::array<double, 3>& s) {
        return QStringLiteral("%1 \u00d7 %2 \u00d7 %3 mm").arg(s[0], 0, 'g', 5).arg(s[1], 0, 'g', 5).arg(s[2], 0, 'g', 5);
    };
    for (size_t i = 0; i < 3; ++i) {
        if (std::abs(size[i] - wantedSize[i]) > 0.005) {
            return QObject::tr("it is %1, the standard's %2").arg(text(size), text(wantedSize));
        }
    }
    if (std::abs(volume - wanted) > 1e-3 * wanted) {
        return QObject::tr("its volume is %1 mm\u00b3, the standard's %2 mm\u00b3").arg(volume, 0, 'g', 6).arg(wanted, 0, 'g', 6);
    }
    return {};
}

} // namespace

QString standardPartFile(const StandardPart& part, const QString& folder, QString* error) {
    const QString path = standardPartPath(part, folder);
    if (QFileInfo::exists(path)) {
        return path;
    }
    std::optional<doc::PartModel> made = standardPart(part, error);
    if (!made) {
        return {};
    }
    if (!QDir().mkpath(folder) || !doc::savePart(*made, path, error)) {
        if (error && error->isEmpty()) {
            *error = QObject::tr("%1 could not be saved.").arg(QDir::toNativeSeparators(path));
        }
        return {};
    }
    return path;
}

std::optional<QString> sizeForHole(const StandardFamily& family, double diameter, double tapped) {
    const FamilyData* data = dataOf(family.id);
    if (!data) {
        return std::nullopt;
    }
    const Size* best = nullptr;
    for (const Size& s : data->sizes) {
        switch (family.kind) {
        case StandardKind::BallBearing: // in a bore of its outside diameter
            if (std::abs(s.dims[0] - diameter) < 0.05) {
                return QString::fromLatin1(s.name);
            }
            break;
        case StandardKind::DowelPin: // in a hole of its own size
            if (std::abs(s.d - diameter) < 0.05) {
                return QString::fromLatin1(s.name);
            }
            break;
        default:
            // Screws in a tapped hole of their thread; screws, nuts and washers where the largest
            // screw that passes through a plain hole goes.
            if (tapped > 0.0 ? std::abs(s.d - tapped) < 0.05
                             : s.d <= diameter + 0.05 && (!best || s.d > best->d)) {
                best = &s;
            }
            break;
        }
    }
    return best ? std::optional(QString::fromLatin1(best->name)) : std::nullopt;
}

namespace {

// The normal of `face` at the middle of its parameters, out of the material.
gp_Dir outwardNormal(const TopoDS_Face& face) {
    double u0 = 0, u1 = 0, v0 = 0, v1 = 0;
    BRepTools::UVBounds(face, u0, u1, v0, v1);
    BRepAdaptor_Surface surface(face);
    BRepLProp_SLProps props(surface, 0.5 * (u0 + u1), 0.5 * (v0 + v1), 1, 1e-9);
    gp_Dir n = props.IsNormalDefined() ? props.Normal() : gp_Dir(0, 0, 1);
    if (face.Orientation() == TopAbs_REVERSED) {
        n.Reverse();
    }
    return n;
}

bool coaxial(const gp_Ax1& a, const gp_Ax1& b) {
    return a.Direction().IsParallel(b.Direction(), 1e-6) && gp_Lin(a).Distance(b.Location()) < 1e-6;
}

// A body's face the persistent name of which is `ref`, with its body.
const doc::Body* bodyWith(const doc::PartModel& part, const TopoDS_Shape& face) {
    for (const doc::Body& b : part.bodies) {
        for (const auto& [f, name] : b.named.faces) {
            if (f.IsSame(face)) {
                return &b;
            }
        }
    }
    return nullptr;
}

} // namespace

namespace {

// The round wall of a hole in a body: its cylinder, in one piece or several, and what is at its ends.
class Bore {
public:
    Bore(const TopoDS_Shape& body, const TopoDS_Face& face) : m_surface(face) {
        TopExp::MapShapesAndAncestors(body, TopAbs_EDGE, TopAbs_FACE, m_facesOf);
        m_axis = m_surface.Cylinder().Axis();
        for (int i = 1; i <= m_facesOf.Extent(); ++i) { // oriented as in the solid
            for (const TopoDS_Shape& f : m_facesOf.FindFromIndex(i)) {
                if (f.IsSame(face)) {
                    take(TopoDS::Face(f));
                    return;
                }
            }
        }
    }

    // Material round it, not in it (a shaft or boss).
    bool isHole() const { return !m_faces.empty() && facesAxis(m_faces.front()); }
    const TopoDS_Face& face() const { return m_faces.front(); }
    double radius() const { return m_radius; }
    const gp_Ax1& axis() const { return m_axis; }
    double along(const gp_Pnt& p) const { return gp_Vec(m_axis.Location(), p).Dot(gp_Vec(m_axis.Direction())); }

    // Down a counterbore or countersink into the hole it is for: the narrowest it leads to.
    void narrow() {
        for (bool deeper = true; deeper;) {
            deeper = false;
            std::optional<TopoDS_Face> best;
            double radius = m_radius - 1e-6;
            const auto look = [&](const TopoDS_Face& f) {
                const BRepAdaptor_Surface s(f);
                if (s.GetType() == GeomAbs_Cylinder && coaxial(s.Cylinder().Axis(), m_axis) && s.Cylinder().Radius() < radius &&
                    facesAxis(f)) {
                    radius = s.Cylinder().Radius();
                    best = f;
                }
            };
            for (const TopoDS_Face& mine : m_faces) {
                for (const auto& [next, edge] : around(mine)) {
                    look(next);
                    if (isStep(next)) {
                        for (const auto& [after, further] : around(next)) {
                            look(after);
                        }
                    }
                }
            }
            if (best) {
                take(*best);
                deeper = true;
            }
        }
    }

    struct End {
        double at = 0.0;                   // along the axis, a chamfer or countersink there included
        std::optional<TopoDS_Face> flat;   // round it, square to the axis
        bool floor = false;                // `flat` closes the hole off, or leaves a narrower one: a shoulder
        double mouth = 0.0, slope = 0.0;   // a countersink's radius at the mouth, and how fast it widens
    };
    // The lower end along the axis, or the upper one.
    End end(bool upper) const {
        const double sign = upper ? 1.0 : -1.0;
        End out;
        out.at = upper ? m_to : m_from;
        for (const TopoDS_Face& mine : m_faces) {
            for (const auto& [next, edge] : around(mine)) {
                const auto [t, r] = middleOf(edge);
                if (std::abs(t - out.at) > 1e-6 + 0.5 * (m_to - m_from) || (t - 0.5 * (m_from + m_to)) * sign < 0.0) {
                    continue;
                }
                if (isFlat(next)) {
                    out.flat = next;
                    out.at = t;
                    out.floor = outwardNormal(next).Dot(m_axis.Direction()) * sign < 0.0;
                    return out;
                }
                if (!isStep(next)) {
                    continue;
                }
                // A chamfer, countersink or fillet: to its far edge, if it widens.
                for (const auto& [after, further] : around(next)) {
                    const auto [t2, r2] = middleOf(further);
                    if (r2 < r + 1e-6 || (t2 - t) * sign < 0.0 || (t2 - out.at) * sign < 0.0) {
                        continue;
                    }
                    out.at = t2;
                    out.mouth = r2;
                    out.slope = std::abs(t2 - t) > 1e-9 ? (r2 - r) / std::abs(t2 - t) : 0.0;
                    if (isFlat(after)) {
                        out.flat = after;
                    }
                }
            }
        }
        return out;
    }

private:
    using Next = std::pair<TopoDS_Face, TopoDS_Edge>;

    void take(const TopoDS_Face& face) {
        m_surface.Initialize(face);
        m_radius = m_surface.Cylinder().Radius();
        m_faces = {face};
        m_from = 1e300;
        m_to = -1e300;
        for (size_t i = 0; i < m_faces.size(); ++i) { // and the rest of the cylinder, if it is in pieces
            const BRepAdaptor_Surface s(m_faces[i]);
            double u0 = 0, u1 = 0, v0 = 0, v1 = 0;
            BRepTools::UVBounds(m_faces[i], u0, u1, v0, v1);
            for (const double v : {v0, v1}) {
                const double t = along(s.Value(u0, v));
                m_from = std::min(m_from, t);
                m_to = std::max(m_to, t);
            }
            for (const auto& [next, edge] : around(m_faces[i])) {
                const BRepAdaptor_Surface other(next);
                if (other.GetType() == GeomAbs_Cylinder && coaxial(other.Cylinder().Axis(), m_axis) &&
                    std::abs(other.Cylinder().Radius() - m_radius) < 1e-6 && facesAxis(next) == facesAxis(face) &&
                    std::ranges::none_of(m_faces, [&next](const TopoDS_Face& f) { return f.IsSame(next); })) {
                    m_faces.push_back(next);
                }
            }
        }
    }

    // The faces next to `face`, each with an edge they share.
    std::vector<Next> around(const TopoDS_Face& face) const {
        std::vector<Next> out;
        for (TopExp_Explorer e(face, TopAbs_EDGE); e.More(); e.Next()) {
            if (const int i = m_facesOf.FindIndex(e.Current()); i != 0) {
                for (const TopoDS_Shape& f : m_facesOf.FindFromIndex(i)) {
                    if (!f.IsSame(face)) {
                        out.emplace_back(TopoDS::Face(f), TopoDS::Edge(e.Current()));
                    }
                }
            }
        }
        return out;
    }
    // Where the middle of `edge` is along the axis, and how far from it.
    std::pair<double, double> middleOf(const TopoDS_Edge& edge) const {
        const BRepAdaptor_Curve c(edge);
        const gp_Pnt p = c.Value(0.5 * (c.FirstParameter() + c.LastParameter()));
        return {along(p), gp_Lin(m_axis).Distance(p)};
    }
    bool facesAxis(const TopoDS_Face& f) const {
        const BRepAdaptor_Surface s(f);
        double u0 = 0, u1 = 0, v0 = 0, v1 = 0;
        BRepTools::UVBounds(f, u0, u1, v0, v1);
        const gp_Pnt on = s.Value(0.5 * (u0 + u1), 0.5 * (v0 + v1));
        const gp_Vec out(m_axis.Location().Translated(gp_Vec(m_axis.Direction()) * along(on)), on);
        return out.Magnitude() > 1e-9 && out.Dot(gp_Vec(outwardNormal(f))) < 0.0;
    }
    bool isFlat(const TopoDS_Face& f) const {
        const std::optional<gp_Pln> plane = kernel::planeOfFace(f);
        return plane && plane->Axis().Direction().IsParallel(m_axis.Direction(), 1e-6);
    }
    // Flat, or turned about the axis: what a hole narrows or widens over.
    bool isStep(const TopoDS_Face& f) const {
        const BRepAdaptor_Surface s(f);
        switch (s.GetType()) {
        case GeomAbs_Cone: return coaxial(s.Cone().Axis(), m_axis);
        case GeomAbs_Torus: return coaxial(s.Torus().Axis(), m_axis);
        case GeomAbs_SurfaceOfRevolution: return coaxial(s.AxeOfRevolution(), m_axis);
        default: return isFlat(f);
        }
    }

    NCollection_IndexedDataMap<TopoDS_Shape, NCollection_List<TopoDS_Shape>, TopTools_ShapeMapHasher> m_facesOf;
    BRepAdaptor_Surface m_surface;
    gp_Ax1 m_axis;
    double m_radius = 0.0, m_from = 0.0, m_to = 0.0;
    std::vector<TopoDS_Face> m_faces;
};

// How far from `from` along `way` the first face of `rays`' shape is; infinite if there is none.
double clearAlong(IntCurvesFace_ShapeIntersector& rays, const gp_Pnt& from, const gp_Dir& way) {
    rays.PerformNearest(gp_Lin(from, way), 1e-6, RealLast());
    return rays.IsDone() && rays.NbPnt() > 0 ? rays.WParameter(1) : std::numeric_limits<double>::infinity();
}

// Whether the line `axis` passes through `box`, or within `near` of it.
bool passes(const Bnd_Box& box, const gp_Ax1& axis, double near) {
    if (box.IsVoid()) {
        return false;
    }
    Bnd_Box wide = box;
    wide.Enlarge(near);
    return !wide.IsOut(gp_Lin(axis));
}

// A hole of another component in line with one: from where to where along the line, and what is there.
struct Piece {
    double from, to, radius;
    const Component* component;
    const doc::Body* body;
    TopoDS_Face face;
    double thread = 0.0, threadFrom = 0.0, threadTo = 0.0;
};
struct Solid {
    TopoDS_Shape shape;
    gp_Trsf placed;
};

// The holes the other components than `own` have on `in`, but for a screw's that is there now; and in `solids` the
// bodies no further from it than `radius`.
std::vector<Piece> piecesOn(const AssemblyModel& model, const Component& own, const gp_Ax1& in, double radius,
                            std::vector<Solid>* solids = nullptr) {
    std::vector<Piece> pieces;
    const auto along = [&in](const gp_Pnt& p) { return gp_Vec(in.Location(), p).Dot(gp_Vec(in.Direction())); };
    for (const Component& c : model.components) {
        if (c.id == own.id || c.suppressed || !c.part) {
            continue;
        }
        const gp_Trsf placed = c.placement.trsf();
        const gp_Ax1 line = in.Transformed(placed.Inverted()); // in the component
        const std::vector<doc::BuiltThread> threads = knownThreads(*c.part);
        if (std::ranges::any_of(threads, [&line](const doc::BuiltThread& t) {
                return t.external && t.axis.Direction().IsParallel(line.Direction(), 1e-4) &&
                       gp_Lin(line).Distance(t.axis.Location()) < 0.05;
            })) {
            continue; // the screw that is in the hole now
        }
        for (const doc::Body& b : c.part->bodies) {
            Bnd_Box box;
            BRepBndLib::Add(b.shape, box);
            if (!passes(box, line, radius)) {
                continue;
            }
            if (solids) {
                solids->push_back({b.shape, placed});
            }
            for (TopExp_Explorer e(b.shape, TopAbs_FACE); e.More(); e.Next()) {
                const TopoDS_Face face = TopoDS::Face(e.Current());
                const BRepAdaptor_Surface s(face, false);
                if (s.GetType() != GeomAbs_Cylinder || !s.Cylinder().Axis().Direction().IsParallel(line.Direction(), 1e-4) ||
                    gp_Lin(line).Distance(s.Cylinder().Axis().Location()) > 0.05) {
                    continue;
                }
                const Bore bore(b.shape, face);
                if (!bore.isHole()) {
                    continue;
                }
                Piece p{1e300, -1e300, bore.radius(), &c, &b, face};
                for (const bool upper : {false, true}) {
                    const gp_Pnt at = bore.axis().Location().Translated(gp_Vec(bore.axis().Direction()) * bore.end(upper).at);
                    const double t = along(at.Transformed(placed));
                    p.from = std::min(p.from, t);
                    p.to = std::max(p.to, t);
                }
                for (const doc::BuiltThread& t : threads) {
                    const double a = along(t.axis.Location().Transformed(placed));
                    const double z = along(t.axis.Location().Translated(gp_Vec(t.axis.Direction()) * t.length).Transformed(placed));
                    if (!t.external && t.axis.Direction().IsParallel(line.Direction(), 1e-4) &&
                        gp_Lin(line).Distance(t.axis.Location()) < 0.05 && std::max(a, z) > p.from && std::min(a, z) < p.to) {
                        p.thread = t.diameter;
                        p.threadFrom = std::min(a, z);
                        p.threadTo = std::max(a, z);
                    }
                }
                pieces.push_back(p);
            }
        }
    }
    return pieces;
}

// The hole a screw through the one in `own` goes in from: `in` starts at the end that one is entered from, and
// other components may lie on it there, with holes for the same screw. The last of those, or nullopt.
std::optional<MateRef> outermost(const AssemblyModel& model, const Component& own, const gp_Ax1& in, double radius) {
    const std::vector<Piece> pieces = piecesOn(model, own, in, radius);
    const Piece* last = nullptr;
    const double gap = std::max(1.0, 0.5 * radius);
    double entry = 0.0;
    for (bool more = true; more;) {
        more = false;
        for (const Piece& p : pieces) {
            // Neither one the head goes into nor one the screw does not go through.
            if (p.radius > 1.3 * radius || p.radius < 0.75 * radius || p.from > entry - 1e-3 || p.to < entry - gap ||
                p.to > entry + 0.1 + 0.5 * (p.to - p.from)) {
                continue;
            }
            entry = p.from;
            last = &p;
            more = true;
            break;
        }
    }
    if (!last) {
        return std::nullopt;
    }
    return MateRef{.kind = MateRef::Kind::Face,
                   .component = last->component->id,
                   .face = kernel::referenceTo(last->body->named, last->face)};
}

// What the other components have in line with a hole that goes right through its own: their holes one behind
// the other, a thread among them, and the material that ends the way.
void followStack(const AssemblyModel& model, const Component& own, const gp_Ax1& in, HoleFit& fit) {
    const double most = 0.5 * fit.diameter;
    std::vector<Solid> solids;
    const std::vector<Piece> pieces = piecesOn(model, own, in, most, &solids);
    // From the far end of the hole on: each that begins where the last ended, a gasket or a gap between them.
    double narrowest = most, threadTo = 0.0;
    const double gap = std::max(1.0, 0.5 * most);
    for (bool more = true; more && fit.thread == 0.0;) {
        more = false;
        for (const Piece& p : pieces) {
            if (p.from > fit.stack + gap || p.to < fit.stack + 1e-3 || p.from < fit.stack - 0.1 - 0.5 * (p.to - p.from)) {
                continue;
            }
            fit.stack = p.to;
            narrowest = std::min(narrowest, p.radius);
            if (p.thread > 0.0) {
                fit.thread = p.thread;
                fit.threadAt = std::max(p.threadFrom, 0.0);
                threadTo = p.threadTo;
            }
            more = true;
            break;
        }
    }
    // What is in the way, as wide as the narrowest hole of them.
    double room = std::numeric_limits<double>::infinity();
    for (const Solid& s : solids) {
        IntCurvesFace_ShapeIntersector rays;
        rays.Load(s.shape, 1e-7);
        const gp_Ax2 round(in.Location(), in.Direction());
        for (int k = 0; k <= 8; ++k) {
            const double a = std::numbers::pi / 4.0 * k;
            const gp_Vec side = k == 8 ? gp_Vec() : (gp_Vec(round.XDirection()) * std::cos(a) + gp_Vec(round.YDirection()) * std::sin(a)) * (0.9 * narrowest);
            const gp_Pnt from = in.Location().Translated(gp_Vec(in.Direction()) * (fit.depth - 0.05) + side);
            const double clear = clearAlong(rays, from.Transformed(s.placed.Inverted()), in.Direction().Transformed(s.placed.Inverted()));
            room = std::min(room, clear + fit.depth - 0.05);
        }
    }
    if (fit.thread > 0.0 && std::isfinite(room)) { // blind: no deeper than its thread
        room = std::min(room, threadTo);
    }
    fit.room = std::min(fit.room, room);
}

std::optional<HoleFit> fitOf(const AssemblyModel& model, const MateRef& picked, const std::optional<gp_Pnt>& near, QString* error,
                             StandardKind forWhat, bool alone) {
    const bool bearing = forWhat == StandardKind::BallBearing;
    const auto failed = [error](const QString& why) {
        if (error) {
            *error = why;
        }
        return std::nullopt;
    };
    const Component* c = model.component(picked.component);
    if (!c || !c->part || picked.kind != MateRef::Kind::Face) {
        return failed(QObject::tr("Pick the round face of a hole in a component."));
    }
    const TopoDS_Shape shape = referencedShape(picked, c->part.get());
    const doc::Body* body = shape.IsNull() ? nullptr : bodyWith(*c->part, shape);
    if (!body || shape.ShapeType() != TopAbs_FACE ||
        BRepAdaptor_Surface(TopoDS::Face(shape)).GetType() != GeomAbs_Cylinder) {
        return failed(QObject::tr("Pick the round face of a hole in a component."));
    }
    Bore bore(body->shape, TopoDS::Face(shape));
    if (!bore.isHole()) {
        return failed(QObject::tr("That is the outside of a round shape, not a hole."));
    }
    if (!bearing) {
        bore.narrow();
    }
    const std::array<Bore::End, 2> ends{bore.end(false), bore.end(true)};
    const gp_Dir up = bore.axis().Direction();
    const auto at = [&](double t) { return bore.axis().Location().Translated(gp_Vec(up) * t); };
    IntCurvesFace_ShapeIntersector rays;
    rays.Load(body->shape, 1e-7);
    // What is past each end: nothing, something further on, or the hole's own bottom.
    std::array<int, 2> shut{};
    const double middle = 0.5 * (ends[0].at + ends[1].at), half = 0.5 * (ends[1].at - ends[0].at);
    for (size_t k = 0; k < 2; ++k) {
        const double clear = clearAlong(rays, at(middle), k == 1 ? up : up.Reversed());
        shut[k] = clear < half + 1.1 * bore.radius() ? 2 : std::isfinite(clear) ? 1 : 0;
    }
    const gp_Trsf placed = c->placement.trsf();
    // The end it is entered from: an open one, nearest `near`, or facing up most.
    size_t entry = 0;
    if (bearing && ends[0].floor != ends[1].floor) {
        entry = ends[0].floor ? 1 : 0; // it goes down to the shoulder
    } else if ((shut[0] == 2) != (shut[1] == 2)) {
        entry = shut[0] == 2 ? 1 : 0;
    } else if (near) {
        const double t = bore.along(near->Transformed(placed.Inverted()));
        entry = std::abs(t - ends[1].at) < std::abs(t - ends[0].at) ? 1 : 0;
    } else if (forWhat == StandardKind::CountersunkScrew && (ends[0].mouth > 0.0) != (ends[1].mouth > 0.0)) {
        entry = ends[0].mouth > 0.0 ? 0 : 1;
    } else if (shut[0] != shut[1]) {
        entry = shut[0] < shut[1] ? 0 : 1;
    } else {
        // Out of the far end is along the axis; up is +Y, then +Z for a hole lying down.
        const gp_Dir far = gp_Dir(up).Transformed(placed);
        entry = (std::abs(far.Y()) > 1e-6 ? far.Y() > 0.0 : far.Z() >= 0.0) ? 1 : 0;
    }
    const bool down = bearing && ends[1 - entry].floor; // rests on the shoulder at the far end
    const Bore::End& in = ends[entry];
    const Bore::End& rest = down ? ends[1 - entry] : in;
    const gp_Dir out = entry == 1 ? up : up.Reversed();
    HoleFit fit;
    fit.axis = gp_Ax1(at(rest.at), out).Transformed(placed);
    fit.diameter = 2.0 * bore.radius();
    fit.depth = std::abs(ends[1].at - ends[0].at);
    fit.shoulder = down;
    fit.sinkDiameter = 2.0 * in.mouth;
    fit.sinkSlope = in.slope;
    // How far something as wide as the hole goes in before it meets material.
    fit.room = clearAlong(rays, at(in.at), out.Reversed());
    const gp_Ax2 round(at(in.at), out);
    for (int k = 0; k < 8; ++k) {
        const double a = std::numbers::pi / 4.0 * k;
        const gp_Vec side = (gp_Vec(round.XDirection()) * std::cos(a) + gp_Vec(round.YDirection()) * std::sin(a)) * (0.97 * bore.radius());
        fit.room = std::min(fit.room, clearAlong(rays, at(in.at).Translated(side), out.Reversed()));
    }
    for (const doc::BuiltThread& t : c->part->threads) {
        const double mid = bore.along(t.axis.Location()) + 0.5 * t.length * t.axis.Direction().Dot(up);
        if (!t.external && coaxial(t.axis, bore.axis()) && mid > ends[0].at && mid < ends[1].at) {
            fit.tapped = t.diameter;
            if (std::isfinite(fit.room)) { // blind: no deeper than its thread
                fit.room = std::min(fit.room, std::abs(bore.along(t.axis.Location()) - in.at) + t.length);
            }
        }
    }
    // A screw's head goes on the outside of what is stacked there, whichever of the holes was picked.
    const bool screw = forWhat == StandardKind::HexBolt || forWhat == StandardKind::SocketScrew || forWhat == StandardKind::CountersunkScrew;
    if (screw && !alone) {
        const gp_Ax1 inwards = gp_Ax1(at(in.at), out.Reversed()).Transformed(placed);
        if (const auto outer = outermost(model, *c, inwards, 0.5 * std::max(fit.diameter, fit.tapped))) {
            const gp_Pnt beyond = inwards.Location().Translated(gp_Vec(inwards.Direction()) * -1e4);
            if (const auto there = fitOf(model, *outer, beyond, nullptr, forWhat, true)) {
                return there;
            }
        }
    }
    fit.stack = fit.depth;
    if (!bearing && shut[1 - entry] != 2 && fit.tapped == 0.0) {
        followStack(model, *c, gp_Ax1(at(in.at), out.Reversed()).Transformed(placed), fit);
    }
    fit.bore = MateRef{.kind = MateRef::Kind::Face,
                       .component = c->id,
                       .face = kernel::referenceTo(body->named, bore.face())};
    if (rest.flat) {
        fit.seat = MateRef{
            .kind = MateRef::Kind::Face, .component = c->id, .face = kernel::referenceTo(body->named, *rest.flat)};
    }
    return fit;
}

} // namespace

std::optional<HoleFit> holeAt(const AssemblyModel& model, const MateRef& picked,
                              const std::optional<gp_Pnt>& near, QString* error, StandardKind forWhat) {
    return fitOf(model, picked, near, error, forWhat, false);
}

std::optional<StandardPart> partForHole(const StandardFamily& family, const HoleFit& hole, const QString& given) {
    std::optional<QString> size = given.isEmpty() ? sizeForHole(family, hole.diameter, hole.tapped) : given;
    if (given.isEmpty() && hole.thread > 0.0 && hole.thread < hole.diameter + 0.05 && family.threaded()) {
        if (const auto inThread = sizeForHole(family, hole.diameter, hole.thread)) {
            size = inThread; // the screw for the thread behind this hole
        }
    }
    if (!size) {
        return std::nullopt;
    }
    StandardPart part{family.id, *size};
    if (family.hasLength()) {
        const double d = family.diameter(*size);
        const double wanted = family.kind == StandardKind::DowelPin ? std::min(hole.depth, 2.0 * d)
                              : hole.tapped > 0.0                   ? 1.5 * d
                              : hole.thread > 0.0                   ? hole.threadAt + 1.5 * d
                                                                    : std::max(hole.depth, hole.stack) + d; // and a nut
        part.length = lengthAtLeast(family, *size, wanted);
        if (part.length > hole.room + 0.05) { // the bottom of a blind hole, or what is behind it
            part.length = longestWithin(family, *size, hole.room + 0.05);
        }
    }
    return part;
}

void fitInHole(AssemblyModel& model, const QUuid& component, const doc::PartModel& given,
               const StandardFamily& family, const HoleFit& hole) {
    Component* c = model.component(component);
    if (!c) {
        return;
    }
    auto built = std::make_shared<doc::PartModel>(given);
    if (built->bodies.empty() ||
        std::ranges::any_of(built->bodies, [](const doc::Body& b) { return b.shape.IsNull(); })) {
        doc::rebuild(*built); // as opened from its file
    }
    const doc::PartModel& part = *built;
    // Which way the part goes: its Z out of the hole, or into it (a bearing).
    const bool into = family.kind == StandardKind::BallBearing && !hole.shoulder;
    const bool flush = family.kind == StandardKind::CountersunkScrew || family.kind == StandardKind::DowelPin;
    const bool under = family.kind == StandardKind::HexBolt ||
                       family.kind == StandardKind::SocketScrew; // a head's underside
    // The part's faces: the cylinder nearest the hole's size (a screw's shank, a washer's or nut's
    // bore, a bearing's outside), and the flat end that goes on the seat.
    const double wanted = 0.5 * hole.diameter;
    std::optional<std::pair<const doc::Body*, TopoDS_Face>> round, end;
    double roundBy = 1e300, endZ = 0.0;
    for (const doc::Body& b : part.bodies) {
        for (TopExp_Explorer e(b.shape, TopAbs_FACE); e.More(); e.Next()) { // oriented as in the solid
            const TopoDS_Face f = TopoDS::Face(e.Current());
            BRepAdaptor_Surface s(f);
            if (s.GetType() == GeomAbs_Cylinder &&
                s.Cylinder().Axis().Direction().IsParallel(gp::DZ(), 1e-9)) {
                if (const double by = std::abs(s.Cylinder().Radius() - wanted); by < roundBy) {
                    roundBy = by;
                    round = std::pair(&b, f);
                }
                continue;
            }
            const std::optional<gp_Pln> plane = kernel::planeOfFace(f);
            if (!plane) {
                continue;
            }
            const gp_Dir n = outwardNormal(f);
            const double z = plane->Location().Z();
            const bool down = n.Z() < -0.5, up = n.Z() > 0.5;
            // Flush parts: the top (+Z) at the highest z; screws: the lowest-facing face highest up
            // (the head's underside); the others: the bottom (-Z) lowest down.
            const bool better = flush   ? up && (!end || z > endZ)
                                : under ? down && (!end || z > endZ)
                                        : down && (!end || z < endZ);
            if (better) {
                end = std::pair(&b, f);
                endZ = z;
            }
        }
    }

    // A countersunk head in a countersink too small for it stands out of it by this much.
    double proud = 0.0;
    if (family.kind == StandardKind::CountersunkScrew && hole.sinkDiameter > 0.0) {
        double head = 0.0;
        for (const doc::Body& b : part.bodies) {
            Bnd_Box box;
            BRepBndLib::AddOptimal(b.shape, box, false, false);
            head = std::max(head, box.CornerMax().X());
        }
        const double short_ = head - 0.5 * hole.sinkDiameter;
        const double sticks = kHeadEdge + (short_ > 0.0 || hole.sinkSlope < 1e-9 ? short_ : short_ / hole.sinkSlope);
        proud = sticks > 0.01 && sticks < 0.5 * head ? sticks : 0.0;
    }

    // Placed on the hole's axis with its end on the seat, then held there by the mates.
    const gp_Dir zAxis = into ? hole.axis.Direction().Reversed() : hole.axis.Direction();
    gp_Trsf turn;
    turn.SetRotation(gp_Quaternion(gp_Vec(0, 0, 1), gp_Vec(zAxis)));
    c->placement.rotation = turn.GetRotation();
    c->placement.position = hole.axis.Location().XYZ() + gp_Vec(zAxis).XYZ() * (proud - endZ);
    c->part = built; // for orient(); the rebuild opens its file
    if (round) {
        Mate concentric;
        concentric.type = MateType::Concentric;
        concentric.name = mateName(model, MateType::Concentric);
        concentric.refs = {MateRef{.kind = MateRef::Kind::Face,
                                   .component = component,
                                   .face = kernel::referenceTo(round->first->named, round->second)},
                           hole.bore};
        orient(model, concentric);
        model.mates.push_back(concentric);
    }
    if (end && hole.seat) {
        Mate seated;
        seated.type = proud > 0.0 ? MateType::Distance : MateType::Coincident;
        seated.value = proud;
        seated.name = mateName(model, seated.type);
        seated.refs = {MateRef{.kind = MateRef::Kind::Face,
                               .component = component,
                               .face = kernel::referenceTo(end->first->named, end->second)},
                       *hole.seat};
        orient(model, seated);
        model.mates.push_back(seated);
    }
}

namespace {

// How `built`, read from `path`, differs from the standard part it was made as: looked at once for each version of a file.
QString differenceOf(const QString& path, const std::shared_ptr<const doc::PartModel>& built, const StandardPart& part) {
    static std::map<QString, std::pair<std::weak_ptr<const doc::PartModel>, QString>> looked;
    auto& [model, why] = looked[path];
    if (model.lock() != built) {
        model = built;
        why = changedFromStandard(*built, part);
    }
    return why;
}

} // namespace

QString changedStandardPart(AssemblyDocument& document, const StandardPart& part) {
    const QString path = standardPartPath(part, standardPartsFolder(document.filePath()));
    if (!QFileInfo::exists(path)) {
        return {};
    }
    const PartCache::Opening own(document.cache(), document.filePath());
    const std::shared_ptr<const doc::PartModel> built = document.cache().get(path).part;
    return built ? differenceOf(path, built, part) : QString();
}

QUuid insertStandardPart(AssemblyDocument& document, const StandardPart& part,
                         const std::optional<HoleFit>& hole, const Placement& at, std::optional<bool> fixed,
                         QString* error, IfChanged changed) {
    const StandardFamily* family = standardFamily(part.family);
    if (part.fitting ? hole.has_value() : !family) {
        if (error) {
            *error = QObject::tr("There is no standard part '%1'.").arg(part.family);
        }
        return {};
    }
    const auto failed = [error](const QString& why) {
        if (error) {
            *error = why;
        }
        return QUuid();
    };
    const PartCache::Opening own(document.cache(), document.filePath());
    const QString folder = standardPartsFolder(document.filePath());
    QString path = standardPartPath(part, folder), difference;
    std::shared_ptr<const doc::PartModel> built;
    for (int copy = 1;; ++copy) {
        if (copy > 1) {
            path = standardPartPath(part, folder, copy);
        }
        const bool there = QFileInfo::exists(path);
        if (!there) {
            std::optional<doc::PartModel> made = standardPart(part, error);
            if (!made) {
                return {};
            }
            QString why;
            if (!QDir().mkpath(folder) || !doc::savePart(*made, path, &why)) {
                return failed(why.isEmpty() ? QObject::tr("%1 could not be saved.").arg(QDir::toNativeSeparators(path)) : why);
            }
        }
        const PartCache::Entry& entry = document.cache().get(path);
        built = entry.part;
        if (!there && !built) {
            return failed(entry.error);
        }
        difference = !there || !built ? QString() : differenceOf(path, built, part);
        if (built && difference.isEmpty()) {
            break;
        }
        // Damaged, or changed since it was made.
        if (changed == IfChanged::New && copy < 1000) {
            continue;
        }
        if (changed == IfChanged::Replace) {
            if (document.cache().isLive(path)) {
                return failed(QObject::tr("%1 is open. Close it before it is replaced.").arg(QFileInfo(path).fileName()));
            }
            std::optional<doc::PartModel> made = standardPart(part, error);
            if (!made) {
                return {};
            }
            if (built) {
                made->fileId = built->fileId; // assemblies that use it find it still
            }
            QString why;
            if (!doc::savePart(*made, path, &why)) {
                return failed(why);
            }
            document.cache().forget(path);
            const PartCache::Entry& again = document.cache().get(path);
            built = again.part;
            if (!built) {
                return failed(again.error);
            }
            difference.clear();
            break;
        }
        if (!built) {
            return failed(entry.error);
        }
        break;
    }
    Component c;
    c.file = path;
    c.fileId = built->fileId;
    c.fixed = fixed.value_or(document.model().components.empty());
    c.placement = at;
    if (!difference.isEmpty()) {
        c.instead = QObject::tr("The file %1 used for it was changed since it was made: %2. Rename or delete that file to get the "
                                "standard's shape.").arg(QDir::toNativeSeparators(path), difference);
    }
    document.transact(QObject::tr("Insert Standard Part"), [&](AssemblyModel& m) {
        c.name = numberedName(m, standardPartName(part));
        m.components.push_back(c);
        if (hole) {
            fitInHole(m, c.id, *built, *family, *hole);
        }
        return true;
    });
    return c.id;
}

double longestWithin(const StandardFamily& family, const QString& size, double room) {
    const FamilyData* data = dataOf(family.id);
    const Size* s = data ? sizeOf(*data, size) : nullptr;
    if (!s) {
        return 0.0;
    }
    // Also the short ones, down to what such a screw can be.
    double shortest = std::max(0.5 * s->d, 1.0), best = 0.0;
    if (family.kind == StandardKind::CountersunkScrew) {
        shortest = kHeadEdge + 0.5 * (s->dims[0] - s->d) + tipChamfer(s->d, s->pitch) + 0.01;
    }
    const auto offer = [&](double l) {
        if (l >= shortest && (best == 0.0 || (l <= room && l > best))) {
            best = l;
        }
    };
    if (family.inch) {
        for (const InchLength& l : kInchLengths) {
            offer(l.inches * kInch);
        }
    } else {
        for (const double l : kMetricLengths) {
            offer(l);
        }
    }
    return best;
}

std::vector<doc::BuiltThread> knownThreads(const doc::PartModel& part) {
    std::vector<doc::BuiltThread> out = part.threads;
    const auto number = std::ranges::find(part.properties, QStringLiteral("Part number"), &doc::CustomProperty::name);
    if (number == part.properties.end()) {
        return out;
    }
    // One of the standard parts, plain at its thread's diameter: "ISO 4762 M6x20", "ASME B18.2.2 1/4-20".
    for (const FamilyData& f : kFamilies) {
        const QString id = QLatin1String(f.id) + QLatin1Char(' ');
        if (!number->value.startsWith(id)) {
            continue;
        }
        const QString rest = number->value.mid(id.size());
        const Size* size = nullptr;
        for (const Size& s : f.sizes) {
            const QLatin1String name(s.name);
            if (*s.thread != 0 && rest.startsWith(name) && (rest.size() == name.size() || !rest[name.size()].isDigit())) {
                size = &s;
            }
        }
        if (!size) {
            break;
        }
        const bool nut = f.kind == StandardKind::HexNut;
        const double wanted = nut ? 0.5 * (size->d - size->pitch) : 0.5 * size->d;
        for (const doc::Body& b : part.bodies) {
            for (TopExp_Explorer e(b.shape, TopAbs_FACE); e.More(); e.Next()) {
                const BRepAdaptor_Surface s(TopoDS::Face(e.Current()));
                if (s.GetType() != GeomAbs_Cylinder || std::abs(s.Cylinder().Radius() - wanted) > 1e-6 ||
                    !s.Cylinder().Axis().Direction().IsParallel(gp::DZ(), 1e-9)) {
                    continue;
                }
                double u0 = 0, u1 = 0, v0 = 0, v1 = 0;
                BRepTools::UVBounds(s.Face(), u0, u1, v0, v1);
                const gp_Pnt a = s.Value(u0, v0), c = s.Value(u0, v1);
                doc::BuiltThread t;
                // A nut's from face to face: its bore is countersunk.
                t.axis = gp_Ax1(gp_Pnt(0, 0, nut ? 0.0 : std::min(a.Z(), c.Z())), gp::DZ());
                t.diameter = size->d;
                t.length = nut ? size->dims[1] : std::abs(a.Z() - c.Z());
                t.cosmetic = false;
                t.external = !nut;
                out.push_back(t);
            }
        }
        break;
    }
    return out;
}

double lengthAtLeast(const StandardFamily& family, const QString& size, double wanted) {
    const std::vector<double> all = family.lengths(size);
    if (all.empty()) {
        return 0.0;
    }
    for (const double l : all) {
        if (l >= wanted - 1e-9) {
            return l;
        }
    }
    return all.back();
}

} // namespace bl::assembly
