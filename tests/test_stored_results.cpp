// What a file keeps of what took long to work out: the shapes of a part's features, and the lines of a
// drawing's views. Opening takes them only when they are of the same model and made by the same code.

#include "assembly/AssemblyRebuild.h"
#include "doc/Archive.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "doc/StoredBuild.h"
#include "drawing/AutoDrawing.h"
#include "drawing/DrawingFile.h"
#include "drawing/DrawingRebuild.h"
#include "drawing/Projection.h"
#include "kernel/Features.h"
#include "kernel/Inside.h"
#include "kernel/ShapeInfo.h"

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <BRepPrimAPI_MakeTorus.hxx>

#include <QTemporaryDir>

#include <gtest/gtest.h>

#include <numbers>

using namespace bl;

namespace {

// A flanged bush on a shaft: two bodies, a plane and a warning.
doc::PartModel bush() {
    doc::PartModel m;
    const auto cylinder = [&m](const char* name, double diameter, double height, bool merge) {
        doc::Feature& f = m.features.emplace_back();
        f.type = doc::FeatureType::Primitive;
        f.name = QString::fromLatin1(name);
        f.primitive.kind = doc::PrimitiveKind::Cylinder;
        f.primitive.diameter = diameter;
        f.primitive.height = height;
        f.primitive.merge = merge;
    };
    cylinder("Shaft", 10, 60, true);
    cylinder("Flange", 40, 5, true);
    cylinder("Core", 4, 80, false);
    doc::rebuild(m);
    return m;
}

void pretendSlow(doc::PartModel& m) {
    for (doc::Feature& f : m.features) {
        f.buildTime = 1000.0;
    }
}

std::vector<std::string> namesOf(const doc::PartModel& m) {
    std::vector<std::string> out;
    for (const auto& b : m.bodies) {
        for (const auto& [face, name] : b.named.faces) {
            out.push_back(name);
        }
    }
    return out;
}

double volumeOf(const doc::PartModel& m) {
    double v = 0.0;
    for (const auto& b : m.bodies) {
        v += kernel::computeStats(b.shape).volume;
    }
    return v;
}

} // namespace

TEST(StoredResults, APartOpensWithItsShapes) {
    QTemporaryDir dir;
    const QString file = dir.filePath(QStringLiteral("bush.blpart"));
    doc::PartModel m = bush();
    ASSERT_EQ(m.bodies.size(), 2u);
    pretendSlow(m);
    ASSERT_TRUE(doc::savePart(m, file));

    doc::LoadedPart loaded = doc::loadPart(file);
    ASSERT_TRUE(loaded.ok);
    EXPECT_TRUE(loaded.model.stored);
    // They are there before anything is built, and stay when nothing changed.
    for (const doc::Feature& f : loaded.model.features) {
        EXPECT_NE(f.after, nullptr) << f.name.toStdString();
    }
    const auto after = loaded.model.features.back().after;
    doc::rebuild(loaded.model);
    EXPECT_EQ(loaded.model.features.back().after, after);
    EXPECT_FALSE(loaded.model.stored);
    EXPECT_EQ(namesOf(loaded.model), namesOf(m));
    EXPECT_NEAR(volumeOf(loaded.model), volumeOf(m), 1e-9 * volumeOf(m));

    // An edit afterwards builds from there on, as after building it all.
    doc::PartModel edited = loaded.model;
    edited.features[1].primitive.height = 8;
    doc::rebuild(edited, &loaded.model);
    EXPECT_EQ(edited.features[0].after, loaded.model.features[0].after);
    EXPECT_NE(edited.features[1].after, loaded.model.features[1].after);
    EXPECT_NEAR(volumeOf(edited) - volumeOf(m), std::numbers::pi / 4 * (40 * 40 - 10 * 10) * 3, 1e-6);
}

TEST(StoredResults, QuickPartsAndOtherModelsAreBuilt) {
    QTemporaryDir dir;
    const QString file = dir.filePath(QStringLiteral("bush.blpart"));
    doc::PartModel m = bush();
    for (doc::Feature& f : m.features) {
        f.buildTime = 0.1;
    }
    ASSERT_TRUE(doc::savePart(m, file)); // quick to build: nothing stored
    EXPECT_FALSE(doc::loadPart(file).model.stored);

    // Shapes of another model (the file changed by hand), and broken ones, are left alone.
    pretendSlow(m);
    ASSERT_TRUE(doc::savePart(m, file));
    auto entries = *doc::readArchive(file);
    const QString built = QString::fromLatin1(doc::kBuiltEntry), model = QStringLiteral("model.json");
    ASSERT_TRUE(entries.contains(built));
    const auto openWith = [&](QByteArray modelJson, QByteArray shapes) {
        doc::ArchiveEntries out;
        for (const auto& [name, data] : entries) {
            out.emplace_back(name, name == model ? modelJson : name == built ? shapes : data);
        }
        const QString other = dir.filePath(QStringLiteral("other.blpart"));
        EXPECT_TRUE(doc::writeArchive(other, out, nullptr));
        return doc::loadPart(other);
    };
    EXPECT_TRUE(openWith(entries[model], entries[built]).model.stored);
    // One byte that is not as it was, wherever it is: built again, and the same part.
    const QByteArray whole = entries[built];
    for (qsizetype at = 1; at < whole.size(); at += std::max<qsizetype>(whole.size() / 40, 1)) {
        QByteArray harmed = whole;
        harmed[at] = static_cast<char>(harmed[at] ^ 0x15);
        doc::LoadedPart loaded = openWith(entries[model], harmed);
        ASSERT_TRUE(loaded.ok) << at;
        EXPECT_FALSE(loaded.model.stored) << at;
        doc::rebuild(loaded.model);
        EXPECT_NEAR(volumeOf(loaded.model), volumeOf(m), 1e-9 * volumeOf(m)) << at;
    }
    QByteArray changed = entries[model];
    changed.replace("60.0", "50.0");
    ASSERT_NE(changed, entries[model]);
    doc::LoadedPart other = openWith(changed, entries[built]);
    ASSERT_TRUE(other.ok);
    EXPECT_FALSE(other.model.stored);
    doc::rebuild(other.model);
    EXPECT_LT(volumeOf(other.model), volumeOf(m) - 100);
    for (const qsizetype keep : {qsizetype(0), qsizetype(10), entries[built].size() / 2, entries[built].size() - 3}) {
        doc::LoadedPart cut = openWith(entries[model], entries[built].left(keep));
        ASSERT_TRUE(cut.ok) << keep;
        EXPECT_FALSE(cut.model.stored) << keep;
        doc::rebuild(cut.model);
        EXPECT_NEAR(volumeOf(cut.model), volumeOf(m), 1e-6) << keep;
    }
}

TEST(StoredResults, ADrawingOpensWithItsLines) {
    QTemporaryDir dir;
    const QString part = dir.filePath(QStringLiteral("bush.blpart")), file = dir.filePath(QStringLiteral("bush.bldraw"));
    doc::PartModel m = bush();
    ASSERT_TRUE(doc::savePart(m, part));
    assembly::PartCache cache;
    drawing::DrawingModel d;
    d.sheets.emplace_back().name = QStringLiteral("Sheet1");
    ASSERT_TRUE(drawing::autoDrawing(d, d.sheets.front(), part, cache));
    for (drawing::View& v : d.sheets.front().views) {
        ASSERT_NE(v.projection, nullptr);
        auto slow = std::make_shared<drawing::Projection>(*v.projection);
        slow->seconds = 2.0;
        v.projection = slow;
    }
    ASSERT_TRUE(drawing::saveDrawing(d, file));

    drawing::LoadedDrawing loaded = drawing::loadDrawing(file);
    ASSERT_TRUE(loaded.ok);
    drawing::rebuild(loaded.model, cache, dir.path());
    const auto& views = loaded.model.sheets.front().views;
    ASSERT_EQ(views.size(), d.sheets.front().views.size());
    for (size_t i = 0; i < views.size(); ++i) {
        const drawing::Projection &now = *views[i].projection, &was = *d.sheets.front().views[i].projection;
        EXPECT_EQ(now.seconds, 2.0) << "worked out again"; // the time goes with the lines
        ASSERT_EQ(now.lines.size(), was.lines.size());
        ASSERT_EQ(now.bodies.size(), was.bodies.size());
        for (size_t k = 0; k < now.lines.size(); ++k) {
            EXPECT_EQ(now.lines[k].kind, was.lines[k].kind);
            EXPECT_EQ(now.lines[k].body, was.lines[k].body);
            EXPECT_EQ(now.lines[k].edge.IsNull(), was.lines[k].edge.IsNull());
            EXPECT_EQ(now.lines[k].face.IsNull(), was.lines[k].face.IsNull());
        }
    }

    // The part changed since: the lines are worked out again.
    m.features[1].primitive.diameter = 44;
    doc::rebuild(m);
    ASSERT_TRUE(doc::savePart(m, part));
    drawing::LoadedDrawing later = drawing::loadDrawing(file);
    ASSERT_TRUE(later.ok);
    assembly::PartCache fresh;
    drawing::rebuild(later.model, fresh, dir.path());
    for (const drawing::View& v : later.model.sheets.front().views) {
        EXPECT_LT(v.projection->seconds, 2.0);
    }
}

TEST(StoredResults, TheKeyOfAViewIsOfItsGeometry) {
    const auto key = [](double height, double at, bool hidden) {
        kernel::NamedShape s;
        s.shape = BRepPrimAPI_MakeCylinder(5, height).Shape();
        gp_Trsf move;
        move.SetTranslation(gp_Vec(at, 0, 0));
        s.shape = s.shape.Moved(TopLoc_Location(move));
        drawing::ProjectionOptions options;
        options.hidden = hidden;
        return drawing::projectionKey({s}, drawing::axesOf(drawing::Orientation::Front), options);
    };
    const std::string one = key(20, 0, true);
    EXPECT_EQ(one, key(20, 0, true)); // built twice, the same
    EXPECT_NE(one, key(20.01, 0, true));
    EXPECT_NE(one, key(20, 0.01, true));
    EXPECT_NE(one, key(20, 0, false));
}

// ---- What makes a rebuild with threads quick ----

TEST(Inside, AgreesWithTheLibrary) {
    // Two solids: a box with a round hole, a cavity and a ring-shaped groove, and a ball beside it.
    TopoDS_Shape block = BRepPrimAPI_MakeBox(gp_Pnt(-20, -20, 0), 40, 40, 30).Shape();
    block = BRepAlgoAPI_Cut(block, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(8, 8, -1), gp::DZ()), 5, 40).Shape()).Shape();
    block = BRepAlgoAPI_Cut(block, BRepPrimAPI_MakeSphere(gp_Pnt(-8, -8, 15), 6).Shape()).Shape();
    block = BRepAlgoAPI_Cut(block, BRepPrimAPI_MakeTorus(gp_Ax2(gp_Pnt(0, 0, 30), gp::DZ()), 14, 3).Shape()).Shape();
    const TopoDS_Shape both = BRepAlgoAPI_Fuse(block, BRepPrimAPI_MakeSphere(gp_Pnt(40, 0, 10), 8).Shape()).Shape();
    kernel::Inside inside(both);
    BRepClass3d_SolidClassifier library(both);
    int in = 0;
    for (int i = 0; i < 11; ++i) {
        for (int j = 0; j < 9; ++j) {
            for (int k = 0; k < 9; ++k) {
                const gp_Pnt p(-23.3 + 7.31 * i, -22.1 + 5.37 * j, -2.7 + 4.43 * k);
                library.Perform(p, 1e-7);
                EXPECT_EQ(inside.at(p), library.State()) << p.X() << " " << p.Y() << " " << p.Z();
                in += library.State() == TopAbs_IN;
            }
        }
    }
    EXPECT_GT(in, 100);
    EXPECT_EQ(inside.at(gp_Pnt(0, 0, 0)), TopAbs_ON);
    EXPECT_EQ(inside.at(gp_Pnt(-20, 3, 11)), TopAbs_ON);
    EXPECT_EQ(inside.at(gp_Pnt(-8, -8, 15)), TopAbs_OUT); // in the cavity
}

TEST(Inside, TouchingAndRemovedVolume) {
    const TopoDS_Shape box = BRepPrimAPI_MakeBox(20, 20, 20).Shape();
    const auto cylinder = [](double x, double y, double z, double r, double h) {
        return BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x, y, z), gp::DZ()), r, h).Shape();
    };
    EXPECT_TRUE(kernel::touches(box, cylinder(10, 10, 10, 3, 30)));  // through the top
    EXPECT_TRUE(kernel::touches(box, cylinder(10, 10, 5, 3, 5)));    // wholly inside
    EXPECT_TRUE(kernel::touches(cylinder(10, 10, 5, 3, 5), box));    // the other way round
    EXPECT_TRUE(kernel::touches(box, cylinder(10, 10, 20, 3, 5)));   // standing on it
    EXPECT_TRUE(kernel::touches(box, cylinder(23, 10, 5, 3, 5)));    // touching along a line
    EXPECT_FALSE(kernel::touches(box, cylinder(23.01, 10, 5, 3, 5)));
    EXPECT_FALSE(kernel::touches(box, cylinder(22.5, 22.5, 5, 3, 5))); // only their boxes meet
    // Round ones in and beside a round one.
    const TopoDS_Shape ring = BRepAlgoAPI_Cut(cylinder(0, 0, 0, 100, 10), cylinder(0, 0, -1, 20, 12)).Shape();
    EXPECT_TRUE(kernel::touches(ring, cylinder(80, 0, -5, 4, 20)));   // across it, all corners outside
    EXPECT_TRUE(kernel::touches(ring, cylinder(0, 0, -5, 20, 20)));   // fills the bore
    EXPECT_FALSE(kernel::touches(ring, cylinder(0, 0, -5, 19.9, 20))); // with play
    EXPECT_TRUE(kernel::touches(ring, cylinder(0.1, 0, -5, 19.9, 20))); // against one side
    EXPECT_TRUE(kernel::touches(ring, cylinder(105, 0, 2, 5, 5)));
    EXPECT_FALSE(kernel::touches(ring, cylinder(105.01, 0, 2, 5, 5)));

    const TopoDS_Shape drilled = BRepAlgoAPI_Cut(box, cylinder(10, 10, -1, 3, 30)).Shape();
    double scale = 0.0;
    EXPECT_NEAR(kernel::removedVolume(box, drilled, &scale), std::numbers::pi * 9 * 20, 1e-6);
    EXPECT_GT(scale, std::numbers::pi * 9 * 20 * 0.5);
    EXPECT_NEAR(kernel::removedVolume(drilled, box), -std::numbers::pi * 9 * 20, 1e-6);
    EXPECT_EQ(kernel::removedVolume(box, box), 0.0);
}
