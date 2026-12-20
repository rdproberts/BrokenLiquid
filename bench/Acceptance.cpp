// Phase 8 acceptance models. Tests and timings use the same builds, edits and checks.
#include "bench/Acceptance.h"

#include "assembly/AssemblyFile.h"
#include "assembly/AssemblyRebuild.h"
#include "assembly/Motion.h"
#include "assembly/StandardParts.h"
#include "bench/BenchAssemblies.h"
#include "bench/BenchModels.h"
#include "doc/Configurations.h"
#include "doc/PartExchange.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "doc/Weld.h"
#include "drawing/Annotations.h"
#include "drawing/AutoDrawing.h"
#include "drawing/DrawingRebuild.h"
#include "drawing/Output.h"
#include "kernel/ShapeInfo.h"
#include "sketch/Operations.h"

#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QMap>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace bl::bench {
namespace {

using doc::FeatureType;
using doc::PartModel;
using std::numbers::pi;

void require(bool ok, const char* message) {
    if (!ok) {
        throw std::runtime_error(message);
    }
}

void near(double actual, double expected, double tolerance = 1e-5) {
    if (!(std::abs(actual - expected) <= tolerance)) {
        throw std::runtime_error(QStringLiteral("Expected %1, measured %2").arg(expected, 0, 'g', 12)
                                     .arg(actual, 0, 'g', 12).toStdString());
    }
}

void build(PartModel& m) {
    doc::rebuild(m);
    for (const auto& f : m.features) {
        if (f.state == doc::FeatureState::Error || f.state == doc::FeatureState::RolledBack) {
            throw std::runtime_error((f.name + QStringLiteral(" failed. ") + f.message).toStdString());
        }
    }
    require(!m.bodies.empty(), "No body built");
}

double volume(const PartModel& m) {
    double sum = 0;
    for (const auto& b : m.bodies) {
        sum += kernel::shapeVolume(b.shape);
    }
    return sum;
}

doc::Feature& feature(PartModel& m, FeatureType type, const char* name) {
    auto& f = m.features.emplace_back();
    f.type = type;
    f.name = QString::fromLatin1(name);
    f.body = QUuid::createUuid();
    return f;
}

doc::PrimitiveParams& box(PartModel& m, double width, double depth, double height,
                          const char* name = "Box1") {
    auto& p = feature(m, FeatureType::Primitive, name).primitive;
    p.width = width;
    p.depth = depth;
    p.height = height;
    return p;
}

doc::PrimitiveParams& cylinder(PartModel& m, double diameter, double height, const char* name = "Cylinder1") {
    auto& p = feature(m, FeatureType::Primitive, name).primitive;
    p.kind = doc::PrimitiveKind::Cylinder;
    p.diameter = diameter;
    p.height = height;
    return p;
}

TopoDS_Face face(const PartModel& m, GeomAbs_SurfaceType type, double z = 0) {
    for (TopExp_Explorer it(m.bodies.at(0).shape, TopAbs_FACE); it.More(); it.Next()) {
        const auto f = TopoDS::Face(it.Current());
        BRepAdaptor_Surface s(f);
        if (s.GetType() == type && (type != GeomAbs_Plane ||
            (std::abs(s.Plane().Location().Z() - z) < 1e-6 &&
             std::abs(s.Plane().Axis().Direction().Z()) > 0.999))) {
            return f;
        }
    }
    throw std::runtime_error("Missing reference face");
}

kernel::FaceRef plane(const PartModel& m, double z) {
    return kernel::referenceTo(m.bodies.at(0).named, face(m, GeomAbs_Plane, z));
}

kernel::EdgeRef edge(const PartModel& m, const gp_Pnt& middle) {
    const auto& b = m.bodies.at(0);
    for (TopExp_Explorer it(b.shape, TopAbs_EDGE); it.More(); it.Next()) {
        const auto e = TopoDS::Edge(it.Current());
        if (kernel::edgeSignatureOf(e).middle.Distance(middle) < 1e-5) {
            return kernel::edgeReferenceTo(b.named, e);
        }
    }
    throw std::runtime_error("Missing reference edge");
}

void threads() {
    const auto thread = [](PartModel& m, double clearance) {
        build(m);
        auto& t = feature(m, FeatureType::Thread, "Thread1").thread;
        t.face = kernel::referenceTo(m.bodies.front().named, face(m, GeomAbs_Cylinder));
        t.clearance = clearance;
        build(m);
    };
    PartModel bolt, nut;
    cylinder(bolt, 6, 8);
    thread(bolt, 0.15);
    // Trapezoidal tooth, pitch 1. The last half pitch retains the full turned diameter.
    const double depth = 5 * std::sqrt(3.) / 16, minor = 2.85 - depth;
    const double area = depth * (0.75 + 0.125) / 2;
    const double centroid = minor + depth * (0.75 + 2 * 0.125) / (3 * (0.75 + 0.125));
    const double section = pi * (minor * minor + 2 * area * centroid);
    const double runout = (pi * 2.85 * 2.85 - section) / 2;
    near(volume(bolt), section * 8 + runout, 0.01);
    bolt.features.front().primitive.height = 9;
    cylinder(bolt, 10, 4, "Head").reverse = true;
    build(bolt);
    near(volume(bolt), section * 9 + runout + 100 * pi, 0.01);

    box(nut, 12, 12, 4);
    cylinder(nut, 5.36, 4).cut = true;
    thread(nut, 0.22);
    require(volume(nut) > 4 * (144 - pi * 3.22 * 3.22) && volume(nut) < 4 * (144 - pi * 2.68 * 2.68),
            "Thread outside diameter limits");
    auto& relief = cylinder(nut, 6.6, 1, "Relief");
    relief.plane.face = plane(nut, 4);
    relief.reverse = relief.cut = true;
    build(nut);
    for (double turns : {0., 0.5}) {
        gp_Trsf pose;
        pose.SetRotation(gp::OZ(), 2 * pi * turns);
        pose.SetTranslationPart(gp_Vec(0, 0, 1.5 + turns));
        const auto placed = nut.bodies.front().shape.Moved(TopLoc_Location(pose));
        BRepAlgoAPI_Common common(bolt.bodies.front().shape, placed);
        require(common.IsDone(), "Thread interference check failed");
        near(kernel::shapeVolume(common.Shape()), 0);
    }
}

void writeFile(QFile& file, const QByteArray& data) {
    require(file.open(QIODevice::WriteOnly) && file.write(data) == data.size(), "Cannot write example file");
    file.close();
}

void bracket(const QDir& dir) {
    PartModel m;
    const auto outline = addSketch(m, 0, [](sketch::Sketch& s) {
        sketch::addRectangle(s, {0, 0}, {60, 40});
    });
    feature(m, FeatureType::SheetMetal, "BaseFlange1").sheet.sketch = outline;
    build(m);
    auto& flanges = feature(m, FeatureType::SheetMetal, "EdgeFlange1").sheet;
    flanges.kind = doc::SheetKind::Edge;
    flanges.edges = {edge(m, {0, 20, 1}), edge(m, {60, 20, 1})};
    flanges.length = 15;
    build(m);
    auto& hem = feature(m, FeatureType::SheetMetal, "Hem1").sheet;
    hem.kind = doc::SheetKind::Hem;
    hem.edges = {edge(m, {62, 20, 17})};
    feature(m, FeatureType::SheetMetal, "FlatPattern1").sheet.kind = doc::SheetKind::Flat;
    for (double length : {6., 8.}) {
        m.features.at(3).sheet.length = length;
        build(m);
        near(volume(m), 40 * (90 + length + 3 * pi), 1e-4);
        require(bool(m.flat), "No flat pattern");
        QFile file(dir.filePath(QStringLiteral("bracket.dxf")));
        writeFile(file, drawing::dxfOf(*m.flat));
        require(file.open(QIODevice::ReadOnly), "Cannot read the flat pattern");
        double perimeter = 0;
        int bends = 0;
        QMap<int, QByteArray> row;
        while (!file.atEnd()) {
            const int code = file.readLine().trimmed().toInt();
            const auto value = file.readLine().trimmed();
            if (code == 0) {
                if (row.value(0) == "LINE" && row.value(8) == "OUTLINE") {
                    perimeter += std::hypot(row.value(11).toDouble() - row.value(10).toDouble(),
                                            row.value(21).toDouble() - row.value(20).toDouble());
                } else if (row.value(0) == "LINE" && row.value(8).startsWith("BEND_")) {
                    ++bends;
                }
                row.clear();
            }
            row[code] = value;
        }
        require(bends == 3, "Wrong number of bend lines");
        near(perimeter, 2 * (40 + 90 + length + 2 * pi * 1.42), 0.001);
    }
}

void bottle() {
    PartModel m;
    const auto ring = [](sketch::Sketch& s) { s.addCircle(0, 0, 15); };
    const auto base = addSketch(m, 0, ring), top = addSketch(m, 60, ring);
    auto& wall = feature(m, FeatureType::Surface, "Wall").surface;
    wall.kind = doc::SurfaceKind::Lofted;
    wall.sketches = {base, top};
    wall.ruled = true;
    feature(m, FeatureType::Surface, "Base").surface.sketches = {base};
    build(m);
    auto& knit = feature(m, FeatureType::Surface, "Knit").surface;
    knit.kind = doc::SurfaceKind::Knit;
    for (const auto& b : m.bodies) {
        knit.bodies.push_back(b.id);
    }
    build(m);
    auto& thicken = feature(m, FeatureType::Surface, "Thicken").surface;
    thicken.kind = doc::SurfaceKind::Thicken;
    thicken.bodies = {m.bodies.at(0).id};
    thicken.reverse = true;
    for (double t : {2., 3.}) {
        m.features.back().surface.length = t;
        build(m);
        near(volume(m), pi * (225 * 60 - (15 - t) * (15 - t) * (60 - t)), 0.01);
    }
}

void housing() {
    PartModel m;
    box(m, 120, 80, 20);
    build(m);
    auto& shell = feature(m, FeatureType::Shell, "Shell1").shell;
    shell.faces = {plane(m, 20)};
    shell.thickness = 3;
    build(m);
    near(volume(m), 120 * 80 * 20 - 114 * 74 * 17);
    const auto rim = plane(m, 20);
    auto& lid = box(m, 120, 80, 4, "Cover");
    lid.plane.face = rim;
    lid.merge = false;
    build(m);
    auto& lip = feature(m, FeatureType::Plastic, "Lip").plastic;
    lip.face = rim;
    lip.outside = true;
    lip.target = m.bodies.at(1).id;
    for (TopExp_Explorer it(face(m, GeomAbs_Plane, 20), TopAbs_EDGE); it.More(); it.Next()) {
        const auto e = TopoDS::Edge(it.Current());
        const auto mid = kernel::edgeSignatureOf(e).middle;
        if (std::abs(mid.X()) > 59 || std::abs(mid.Y()) > 39) {
            lip.edges.push_back(kernel::edgeReferenceTo(m.bodies.front().named, e));
        }
    }
    const auto floor = plane(m, 3);
    auto& bosses = feature(m, FeatureType::Plastic, "Bosses").plastic;
    bosses.face = floor;
    bosses.kind = doc::PlasticKind::Boss;
    bosses.positions = {{-40, -20}, {-40, 20}, {40, -20}, {40, 20}};
    bosses.height = 9;
    bosses.ribs = 4;
    for (double y : {-30., 30.}) {
        auto& hook = feature(m, FeatureType::Plastic, y < 0 ? "NearHook" : "FarHook").plastic;
        hook.kind = doc::PlasticKind::Hook;
        hook.face = floor;
        hook.positions = {{0, y}};
        hook.direction = y < 0 ? -90 : 90;
        hook.width = 5;
    }
    build(m);
    const double before = volume(m);
    m.features.at(m.features.size() - 2).plastic.length = 14;
    build(m);
    require(m.bodies.size() == 2, "Missing lid");
    near(volume(m) - before, 5 * (2 + 1) / 2. * 2, 0.01);
}

std::vector<QStringList> table(const QString& file, const QUuid& exploded = {}) {
    drawing::DrawingModel drawing;
    auto& sheet = drawing.sheets.front();
    drawing::View v;
    v.file = file;
    v.scale = 0.1;
    v.at = {120, 90};
    v.exploded = exploded;
    const auto id = drawing::addView(drawing, sheet, v);
    assembly::PartCache cache;
    drawing::rebuild(drawing, cache);
    const auto& view = *sheet.view(id);
    require(view.state == drawing::ViewState::Ok, "Drawing failed");
    if (!exploded.isNull()) {
        require(view.explodeLines.size() == 11, "Missing explode lines in drawing");
    }
    const auto bom = drawing::addBom(drawing, sheet, id);
    const auto* annotation = sheet.annotation(bom);
    require(annotation, "Missing materials table");
    return drawing::tableRows(drawing, sheet, *annotation);
}

void weld(const QDir& dir) {
    auto m = weldTable();
    build(m);
    const double before = volume(m);
    // Square tube, four triangular gussets and four end plates. The mitres cancel in pairs.
    near(before, (20 * 20 - 16 * 16) * (2 * (800 + 500) + 4 * 690) +
                 4 * (30 * 30 / 2 * 3 + 20 * 20 * 3), 0.001);
    const auto cap = std::ranges::find_if(m.features, [](const auto& f) {
        return f.type == FeatureType::Weld && f.weld.kind == doc::WeldKind::Cap;
    });
    require(cap != m.features.end() && m.bodies.size() == 16, "Missing feet or gussets");
    cap->weld.thickness = 4;
    build(m);
    near(volume(m) - before, 400);
    const auto path = dir.filePath(QStringLiteral("frame.blpart"));
    require(doc::savePart(m, path), "Cannot save frame");
    auto rows = table(path);
    require(rows.size() == 4, "Expected three cuts");
    std::sort(rows.begin() + 1, rows.end(), [](const auto& a, const auto& b) { return a.at(1) < b.at(1); });
    for (size_t i = 1; i < rows.size(); ++i) {
        const auto& row = rows[i];
        require(row.at(0) == QLatin1String("SHS 20x20x2"), "Wrong section");
        near(row.at(1).toDouble(), std::array{520., 690., 820.}[i - 1]);
        near(row.at(2).toDouble(), i == 2 ? 0 : 45);
        near(row.at(3).toDouble(), i == 2 ? 0 : 45);
        near(row.at(4).toInt(), i == 2 ? 4 : 2);
    }
}

void rows(const QDir& dir) {
    PartModel m;
    box(m, 40, 30, 5);
    build(m);
    box(m, 10, 10, 2, "Pad").plane.face = plane(m, 5);
    build(m);
    QFile csv(dir.filePath(QStringLiteral("sizes.csv")));
    writeFile(csv, "Configuration,Box1.Height,suppress:Pad\nDefault,5,false\nTall,10,false\nBlank,3,true\n");
    QString error;
    std::vector<doc::Configuration> configurations;
    require(doc::readConfigurations(m, csv.fileName(), configurations, error),
            "Cannot read configuration table");
    m.configurations = configurations;
    const std::array names{"Default", "Tall", "Blank"};
    const std::array expected{6200., 12200., 3600.};
    const auto file = dir.filePath(QStringLiteral("sizes.blpart"));
    drawing::DrawingModel drawing;
    auto& sheet = drawing.sheets.front();
    assembly::AssemblyModel a;
    for (size_t i = 0; i < names.size(); ++i) {
        m.activeConfiguration = QString::fromLatin1(names[i]);
        build(m);
        near(volume(m), expected[i]);
        auto& c = a.components.emplace_back();
        c.file = file;
        c.configuration = m.activeConfiguration;
        c.name = c.configuration;
        c.placement.position.SetX(60. * i);
        c.fixed = true;
        drawing::View v;
        v.file = file;
        v.configuration = c.configuration;
        v.at = {50 + 75. * i, 80};
        drawing::addView(drawing, sheet, v);
    }
    require(doc::savePart(m, file), "Cannot save configurations");
    assembly::PartCache cache;
    assembly::rebuild(a, cache, dir.path());
    drawing::rebuild(drawing, cache, dir.path());
    for (size_t i = 0; i < names.size(); ++i) {
        const auto& v = sheet.views.at(i);
        const auto& c = a.components.at(i);
        require(v.state == drawing::ViewState::Ok && v.part && c.part, "Missing configuration");
        near(volume(*v.part), expected[i]);
        near(volume(*c.part), expected[i]);
    }
}

void mesh(const QDir& dir) {
    PartModel source, m;
    cylinder(source, 20, 30);
    build(source);
    const auto file = dir.filePath(QStringLiteral("round.stl"));
    const auto path = file.toStdWString();
    require(kernel::exportBodies(doc::exportBodiesOf(source, true), path, kernel::ExportFormat::Stl,
                                 {kernel::MeshQuality::Fine}).ok, "STL export failed");
    require(doc::addImported(m, kernel::importFile(path), file) == 1, "STL import failed");
    build(m);
    const auto& b = m.bodies.at(0);
    int planes = 0, rounds = 0;
    for (TopExp_Explorer it(b.shape, TopAbs_FACE); it.More(); it.Next()) {
        const auto type = BRepAdaptor_Surface(TopoDS::Face(it.Current())).GetType();
        planes += type == GeomAbs_Plane;
        rounds += type == GeomAbs_Cylinder;
    }
    require(planes == 2 && rounds > 0 && !b.isSurface(), "Expected planar caps and a round wall");
    near(volume(m), pi * 3000, 0.1);
    TopExp_Explorer rim(face(m, GeomAbs_Plane, 30), TopAbs_EDGE);
    require(rim.More(), "No top rim");
    feature(m, FeatureType::Fillet, "Fillet1").fillet.edges = {
        kernel::edgeReferenceTo(b.named, TopoDS::Edge(rim.Current()))};
    for (double r : {1., 2.}) {
        m.features.back().fillet.radius = r;
        build(m);
        const double lost = pi * 3000 - volume(m);
        const double section = (1 - pi / 4) * r * r;
        require(lost > 2 * pi * (10 - r) * section && lost < 2 * pi * 10 * section,
                "Fillet volume outside bounds");
    }
}

double plate() {
    auto m = perforatedSheet(32);
    build(m);
    const double area = 320 * 320 - 1024 * pi * 9;
    near(volume(m), area * 2, 0.001);
    QElapsedTimer timer;
    timer.start();
    m.features.back().extrude.depth = 3;
    build(m);
    const double elapsed = timer.nsecsElapsed() * 1e-9;
    near(volume(m), area * 3, 0.001);
    return elapsed;
}

void gears(const QDir& dir) {
    auto fixture = gearTrain(dir.path());
    require(fixture.problems.empty(), "Cannot build gears");
    auto& m = fixture.model;
    assembly::PartCache cache;
    assembly::rebuild(m, cache, dir.path());
    auto& study = m.studies.emplace_back();
    study.name = QStringLiteral("Drive");
    study.seconds = 1;
    study.fps = 6;
    auto& drive = study.motors.emplace_back();
    drive.mate = m.mates.at(0).id;
    for (double speed : {60., 90.}) {
        // The fixture's first concentric mate measures positive turns about -Z.
        drive.speed = -speed;
        study.result = assembly::recordMotion(m, study);
        if (study.result && !study.result->stopped.isEmpty()) {
            throw std::runtime_error(study.result->stopped.toStdString());
        }
        require(study.result && study.result->frames.size() == 7,
                "Incomplete recording");
        const std::array ratios{1., -0.5, 2. / 3};
        for (size_t i = 0; i < ratios.size(); ++i) {
            const auto angles = assembly::motionValues(*study.result,
                {assembly::MotionQuantity::Angle, m.components.at(i + 1).id});
            require(angles.size() == 7, "Missing angles");
            for (size_t j = 0; j < angles.size(); ++j) {
                near(angles[j] - angles[0], speed * ratios[i] * j / 6, 0.01);
            }
        }
    }
}

void viceDrawing(const QDir& dir) {
    auto fixture = explodedVice(dir.path());
    require(fixture.problems.empty(), "Cannot build vice");
    auto& m = fixture.model;
    assembly::PartCache cache;
    for (double distance : {40., 60.}) {
        m.explodedViews.at(0).steps.at(3).distance = distance;
        assembly::rebuild(m, cache, dir.path());
        require(m.explodeLines.size() == 11, "Missing assembly lines");
        near(m.components.at(8).exploded.X(), distance);
        near(m.components.at(8).exploded.Y(), 70);
        const auto path = dir.filePath(QStringLiteral("vice.blasm"));
        require(assembly::saveAssembly(m, path), "Cannot save vice");
        const auto bom = table(path, m.exploded);
        require(bom.size() == 8, "Expected seven parts");
        std::vector<int> quantities;
        for (size_t i = 1; i < bom.size(); ++i) {
            quantities.push_back(bom[i].back().toInt());
        }
        std::ranges::sort(quantities);
        require(quantities == std::vector{1, 1, 1, 1, 2, 2, 2}, "Wrong quantities");
    }
}

void bolted(const QDir& dir) {
    PartModel plate;
    box(plate, 60, 40, 5);
    cylinder(plate, 6.6, 5).cut = true;
    build(plate);
    const auto file = dir.filePath(QStringLiteral("plate.blpart"));
    require(doc::savePart(plate, file), "Cannot save plate");
    assembly::AssemblyModel m;
    assembly::PartCache cache;
    for (int i : {0, 1}) {
        auto& c = m.components.emplace_back();
        c.file = file;
        c.name = QStringLiteral("Plate%1").arg(i + 1);
        c.fixed = true;
        c.placement.position.SetZ(5 * i);
    }
    assembly::rebuild(m, cache, dir.path());
    const auto insert = [&](size_t index, const char* standard, double z, double length = 0.) {
        const auto& c = m.components.at(index);
        require(bool(c.part), "Missing plate or washer");
        const auto& b = c.part->bodies.at(0);
        std::optional<assembly::HoleFit> hole;
        for (const auto& [f, name] : b.named.faces) {
            BRepAdaptor_Surface s(f);
            if (s.GetType() == GeomAbs_Cylinder && s.Cylinder().Radius() < 4) {
                const assembly::MateRef ref{.kind = assembly::MateRef::Kind::Face, .component = c.id,
                                            .face = kernel::referenceTo(b.named, f)};
                hole = assembly::holeAt(m, ref, gp_Pnt(0, 0, z));
                break;
            }
        }
        const auto* family = assembly::standardFamily(QString::fromLatin1(standard));
        require(family && hole && hole->seat, "Cannot find seat");
        auto part = assembly::partForHole(*family, *hole);
        require(part && part->size == QLatin1String("M6"), "Expected M6");
        if (length) {
            part->length = length;
        }
        const auto path = assembly::standardPartFile(*part, dir.filePath(QStringLiteral("Standard Parts")));
        require(!path.isEmpty(), "Cannot make fastener");
        auto& fastener = m.components.emplace_back();
        fastener.file = path;
        fastener.name = assembly::standardPartName(*part) + QString::number(index);
        assembly::fitInHole(m, fastener.id, doc::loadPart(path).model, *family, *hole);
        assembly::rebuild(m, cache, dir.path());
    };
    insert(1, "ISO 7089", 50);
    insert(0, "ISO 7089", -50);
    insert(2, "ISO 4762", 50, 20);
    insert(3, "ISO 4032", -50);
    for (double gap : {0., 1.}) {
        m.components.at(1).placement.position.SetZ(5 + gap);
        assembly::rebuild(m, cache, dir.path());
        require(m.mates.size() == 8, "Missing mates");
        for (const auto& mate : m.mates) {
            require(mate.state == assembly::MateState::Ok, "Failed fastener mate");
        }
        const std::array seats{0., 5 + gap, 10 + gap, 0., 17.6 + gap, -1.6};
        for (size_t i = 0; i < seats.size(); ++i) {
            const auto& p = m.components.at(i).placement.position;
            near(p.X(), 0);
            near(p.Y(), 0);
            near(p.Z(), seats[i]);
        }
    }
}

} // namespace

AcceptanceResult acceptance(const QString& name, const QString& folder) {
    AcceptanceResult result;
    try {
        const QDir dir(folder);
        if (name == QLatin1String("threads")) {
            threads();
        } else if (name == QLatin1String("bracket")) {
            bracket(dir);
        } else if (name == QLatin1String("bottle")) {
            bottle();
        } else if (name == QLatin1String("housing")) {
            housing();
        } else if (name == QLatin1String("weld")) {
            weld(dir);
        } else if (name == QLatin1String("rows")) {
            rows(dir);
        } else if (name == QLatin1String("mesh")) {
            mesh(dir);
        } else if (name == QLatin1String("plate")) {
            result.editSeconds = plate();
        } else if (name == QLatin1String("gears")) {
            gears(dir);
        } else if (name == QLatin1String("vice")) {
            viceDrawing(dir);
        } else if (name == QLatin1String("bolted")) {
            bolted(dir);
        } else {
            result.error = QStringLiteral("Unknown acceptance model");
        }
    } catch (const std::exception& e) {
        result.error = QString::fromUtf8(e.what());
    }
    return result;
}

} // namespace bl::bench
