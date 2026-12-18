#include "assembly/AssemblyFile.h"
#include "bench/BenchModels.h"
#include "doc/Document.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"

#include <QTemporaryDir>
#include <gtest/gtest.h>

using namespace bl;

TEST(Rendering, PresetsAndCustomFinish) {
    QTemporaryDir dir;
    const auto file = dir.filePath("local.json");
    auto presets = doc::appearanceLibrary(file);
    EXPECT_GE(presets.size(), 13);
    EXPECT_GT(presets.value("Glass").transparency, 0.9);
    EXPECT_GT(presets.value("Brass").metalness, 0.8);
    auto warm = presets.value("Copper");
    warm.emission = 2;
    ASSERT_TRUE(doc::saveAppearance("Warm", warm, file).isEmpty());
    auto loaded = doc::appearanceLibrary(file);
    ASSERT_TRUE(loaded.contains("Warm"));
    doc::Scene scene;
    scene.paint({}, {}, loaded.value("Warm"));
    ASSERT_TRUE(scene.appearance());
    EXPECT_EQ(*scene.appearance(), warm);
    warm.refraction = 0.9;
    EXPECT_FALSE(doc::saveAppearance("Warm", warm, file).isEmpty());
    EXPECT_EQ(doc::appearanceLibrary(file).value("Warm").emission, 2);
}

TEST(Rendering, PartBodyFaceAndScene) {
    QTemporaryDir dir;
    auto m = bench::perforatedSheet(1);
    doc::rebuild(m);
    const auto& body = m.bodies.at(0);
    const auto id = body.id;
    const auto ref = kernel::referenceTo(body.named, body.named.faces.at(0).first);
    const auto presets = doc::appearanceLibrary(dir.filePath("none"));
    doc::Document d(doc::DocumentType::Part, "Panel", m);
    ASSERT_TRUE(d.transact("Finish", [&](auto& part) {
        part.scene.paint({}, {}, presets.value("Oak"));
        part.scene.paint(id, {}, presets.value("Copper"));
        part.scene.paint(id, ref, presets.value("Glass"));
        part.scene.environment = "studio";
        part.scene.ground = true;
        part.scene.lights.push_back({"spot"});
        part.scene.lights.push_back({"point"});
        part.scene.cameras.push_back({"Detail"});
        part.scene.camera = "Detail";
        return true;
    }));
    const auto scene = d.model().scene;
    d.undo();
    EXPECT_EQ(d.model().scene, doc::Scene{});
    d.redo();
    EXPECT_EQ(d.model().scene, scene);
    const auto file = dir.filePath("panel.blpart");
    ASSERT_TRUE(doc::savePart(d.model(), file));
    auto loaded = doc::loadPart(file);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    doc::rebuild(loaded.model);
    const auto& saved = loaded.model.scene;
    ASSERT_EQ(saved, scene);
    ASSERT_TRUE(saved.appearance(id, ref));
    EXPECT_EQ(*saved.appearance(id, ref), presets.value("Glass"));
    EXPECT_EQ(*saved.appearance(id), presets.value("Copper"));
    EXPECT_EQ(*saved.appearance(), presets.value("Oak"));

    assembly::AssemblyModel a;
    a.scene = scene;
    a.scene.finishes.clear();
    const auto file2 = dir.filePath("panel.blasm");
    ASSERT_TRUE(assembly::saveAssembly(a, file2));
    auto opened = assembly::loadAssembly(file2);
    ASSERT_TRUE(opened.ok);
    EXPECT_EQ(opened.model.scene, a.scene);
}

TEST(Rendering, Settings) {
    EXPECT_TRUE(doc::validate(doc::ImageSettings{3840, 2160, 64, true}).isEmpty());
    for (const auto& s : {doc::ImageSettings{-1, 100, 1}, doc::ImageSettings{1, 0, 1},
                          doc::ImageSettings{9000, 9000, 1}, doc::ImageSettings{1, 1, 0},
                          doc::ImageSettings{1, 1, 4097}}) {
        EXPECT_FALSE(doc::validate(s).isEmpty());
    }
    doc::Scene scene;
    scene.cameras.push_back({"Top"});
    scene.cameras.back().target = scene.cameras.back().eye;
    EXPECT_FALSE(doc::validate(scene).isEmpty());
    scene.cameras.clear();
    scene.lights.emplace_back().direction = {};
    EXPECT_FALSE(doc::validate(scene).isEmpty());
}

// Models have Y up: a new light shines down onto them from above, and a new camera stands upright.
TEST(Rendering, DefaultsHaveYUp) {
    const doc::Light light;
    EXPECT_LT(light.direction[1], 0);
    EXPECT_GT(light.position[1], 0);
    const doc::Camera camera;
    EXPECT_EQ(camera.up, (doc::Triple{0, 1, 0}));
    EXPECT_GT(camera.eye[1], camera.target[1]);
}

TEST(Rendering, ManyFaces) {
    auto m = bench::perforatedSheet(10);
    doc::rebuild(m);
    QTemporaryDir dir;
    const auto path = dir.filePath("finishes.blpart");
    ASSERT_TRUE(bench::finishSheet(m, path));
    auto saved = doc::loadPart(path);
    ASSERT_TRUE(saved.ok);
    EXPECT_EQ(saved.model.scene.finishes, m.scene.finishes);
}
