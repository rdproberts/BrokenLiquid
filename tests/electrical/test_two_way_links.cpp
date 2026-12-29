#include "assembly/AssemblyDocument.h"
#include "assembly/AssemblyFile.h"
#include "assembly/Context.h"
#include "bench/BenchAssemblies.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/ShapeInfo.h"

#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <numbers>
#include <random>

namespace bl {
namespace {

using Part = doc::PartModel;
using Link = doc::ExternalReference;

double height(const assembly::Component& c) {
    if (!c.part || c.part->bodies.empty()) {
        ADD_FAILURE() << "Missing layer";
        return 0;
    }
    return kernel::computeStats(c.part->bodies.back().shape).bbox[5];
}

TEST(ElectricalLinks, TenPartsOutAndBack) {
    QTemporaryDir dir;
    auto stack = bench::returningPlates(dir.path(), 10);
    ASSERT_TRUE(stack.problems.empty()) << stack.problems.front();
    assembly::PartCache cache;
    auto& model = stack.model;
    assembly::rebuild(model, cache, dir.path());
    EXPECT_NEAR(height(model.components.front()), 59, 1e-5);
    EXPECT_TRUE(bench::raiseStack(model, cache));
    EXPECT_FALSE(assembly::refreshReferences(model));
    EXPECT_FALSE(assembly::heldInPlace(model, model.components.back()).isEmpty());
    EXPECT_TRUE(assembly::heldInPlace(model, model.components.front()).isEmpty());
}

TEST(ElectricalLinks, LidFollowsBoxAndSetsTheDepthOfItsCut) {
    QTemporaryDir dir;
    auto model = bench::linkedPlates(dir.path()).model;
    ASSERT_EQ(model.components.size(), 10u);
    model.components.resize(2);
    auto& box = model.components.front();
    auto& lid = model.components.back();
    auto cover = std::make_shared<Part>(*lid.part);
    // Use the whole face. The return cut must never project itself into the lid.
    auto& rim = cover->external.back();
    rim.face = cover->external.front().face;
    rim.edges.clear();
    cover->configurations.push_back({"Thick", {{"Extrude1.Depth", "6mm"}}});
    lid.part = cover;
    auto base = std::make_shared<Part>(*box.part);
    Link support;
    support.source = lid.id;
    const auto& shape = cover->bodies.front().named;
    const auto top = shape.find(doc::namingKey(cover->features.back().id) + "/EndCap");
    ASSERT_EQ(top.size(), 1u);
    support.face = kernel::referenceTo(shape, top.front());
    ASSERT_EQ(assembly::addReference(model, box, *base, support).toStdString(), "");
    base->sketch(support.feature)->sketch.addCircle(0, 0, 2);
    auto& cut = base->features.emplace_back();
    cut.type = doc::FeatureType::Extrude;
    cut.name = "Opening";
    cut.extrude.sketch = support.feature;
    cut.extrude.depth = 8;
    cut.extrude.cut = cut.extrude.reverse = true;
    doc::rebuild(*base);
    box.part = base;
    ASSERT_TRUE(doc::savePart(*base, box.file));
    ASSERT_TRUE(doc::savePart(*cover, lid.file));
    const auto file = dir.filePath("pair.blasm");
    ASSERT_TRUE(assembly::saveAssembly(model, file));
    auto alone = doc::loadPart(box.file);
    ASSERT_TRUE(alone.ok);
    doc::rebuild(alone.model);
    ASSERT_EQ(alone.model.external.size(), 1u);
    EXPECT_TRUE(alone.model.external.front().status.isEmpty());
    const auto volume = [](const Part& part) {
        return part.bodies.empty() ? 0.0 : kernel::computeStats(part.bodies.front().shape).volume;
    };
    EXPECT_NEAR(volume(alone.model), 6000 - 12 * std::numbers::pi, 1e-4);

    auto loaded = assembly::loadAssembly(file);
    ASSERT_TRUE(loaded.ok);
    assembly::PartCache cache;
    loaded.model.components.back().configuration = "Thick";
    assembly::rebuild(loaded.model, cache, dir.path());
    EXPECT_NEAR(volume(*loaded.model.components.front().part), 6000 - 8 * std::numbers::pi, 1e-4);
    EXPECT_NEAR(volume(*loaded.model.components.back().part), 7200, 1e-4);
    loaded.model.components.back().configuration.clear();
    assembly::AssemblyDocument opened("Pair", loaded.model, cache, file);
    doc::Document b(doc::DocumentType::Part, "Box", *base);
    b.setFilePath(box.file);
    opened.watchPart(b);
    doc::Document l(doc::DocumentType::Part, "Lid", *cover);
    l.setFilePath(lid.file);
    opened.watchPart(l);
    ASSERT_TRUE(b.transact("Width", [](Part& p) {
        p.features.front().primitive.width = 50;
        return true;
    }));
    EXPECT_NEAR(volume(l.model()), 7500, 1e-4);
    EXPECT_NEAR(volume(b.model()), 7500 - 12 * std::numbers::pi, 1e-4);
    b.undo();
    EXPECT_NEAR(volume(l.model()), 6000, 1e-4);
    const auto alter = [&](bool freeze, bool remove) {
        ASSERT_TRUE(b.transact("Link", [&](Part& p) {
            return assembly::changeReference(p, support.id, freeze, remove, &opened.model()).isEmpty();
        }));
    };
    alter(true, false);
    ASSERT_TRUE(l.transact("Depth", [](Part& p) {
        p.features.back().extrude.depth = 6;
        return true;
    }));
    EXPECT_NEAR(volume(b.model()), 6000 - 12 * std::numbers::pi, 1e-4);
    alter(false, false);
    EXPECT_NEAR(volume(b.model()), 6000 - 8 * std::numbers::pi, 1e-4);
    alter(false, true);
    EXPECT_TRUE(b.model().external.empty());
    l.undo();
    EXPECT_NEAR(volume(b.model()), 6000 - 8 * std::numbers::pi, 1e-4);
    b.undo();
    ASSERT_FALSE(b.model().external.empty());
    EXPECT_NEAR(volume(b.model()), 6000 - 12 * std::numbers::pi, 1e-4);
    EXPECT_FALSE(b.transact("Move sketch before box", [](Part& p) {
        std::swap(p.features[0], p.features[1]);
        return true;
    }));
    EXPECT_TRUE(b.editError().contains("Box1")) << b.editError().toStdString();
    EXPECT_TRUE(b.editError().contains("Extrude1"));
    EXPECT_EQ(b.model().features.front().name, "Box1");
}

TEST(ElectricalLinks, NamesEachStepOfTrueCirclesAndRefusesThawAtomically) {
    QTemporaryDir dir;
    auto model = bench::linkedPlates(dir.path()).model;
    ASSERT_EQ(model.components.size(), 10u);
    auto& owner = model.components[1];
    for (int count : {2, 3, 5}) {
        const auto& tail = model.components[static_cast<size_t>(count)];
        auto part = *owner.part;
        Link link;
        link.source = tail.id;
        link.feature = part.sketches.front().id;
        const auto& shape = tail.part->bodies.front().named;
        auto end = shape.find(doc::namingKey(tail.part->features.back().id) + "/EndCap");
        ASSERT_EQ(end.size(), 1u);
        link.face = kernel::referenceTo(shape, end.front());
        const auto why = assembly::addReference(model, owner, part, link);
        EXPECT_TRUE(why.contains("circular")) << why.toStdString();
        for (int i = 1; i <= count; ++i) {
            EXPECT_TRUE(why.contains(model.components[static_cast<size_t>(i)].name + "/Sketch1")) << why.toStdString();
        }
        EXPECT_TRUE(why.contains("Extrude1"));
        EXPECT_EQ(part.external, owner.part->external);
        link.frozen = true;
        part.external.front() = link;
        const auto before = part.external;
        EXPECT_TRUE(assembly::changeReference(part, {}, false, false, &model).contains("circular"));
        EXPECT_EQ(part.external, before);

        // Independently edited files may already contain a circle on opening.
        auto opened = model;
        part.external.front().frozen = false;
        opened.components[1].part = std::make_shared<Part>(part);
        assembly::refreshReferences(opened);
        for (int i = 1; i <= count; ++i) {
            const auto& c = opened.components[static_cast<size_t>(i)];
            EXPECT_TRUE(c.message.contains("circular")) << c.message.toStdString();
            EXPECT_EQ(c.part->rollback, -1);
        }
        EXPECT_FALSE(assembly::refreshReferences(opened));

        // That holds up neither the other parts nor the edit that mends it.
        const auto edited = [&](size_t at, const std::function<void(Part&)>& change) {
            auto next = *opened.components[at].part;
            change(next);
            return assembly::checkHistory(opened, next).toStdString();
        };
        EXPECT_EQ(edited(0, [](Part& p) { p.features.front().primitive.height = 9; }), "");
        EXPECT_EQ(edited(static_cast<size_t>(count) + 1, [](Part& p) { p.features.back().extrude.depth = 9; }), "");
        EXPECT_EQ(edited(1, [](Part& p) { p.features.back().extrude.depth = 9; }), "");
        EXPECT_EQ(edited(1, [](Part& p) { p.external.clear(); }), "");
        Link more;
        more.source = opened.components[0].id;
        more.standard = 1;
        auto next = *opened.components[static_cast<size_t>(count) + 1].part;
        EXPECT_EQ(assembly::addReference(opened, opened.components[static_cast<size_t>(count) + 1], next, more).toStdString(), "");
    }
}

TEST(ElectricalLinks, AStandardPlaneNeedsNoFeature) {
    QTemporaryDir dir;
    auto model = bench::linkedPlates(dir.path()).model;
    ASSERT_EQ(model.components.size(), 10u);
    auto part = *model.components[1].part;
    Link link;
    link.source = model.components[4].id; // which rests on this part, by three others
    link.feature = part.sketches.front().id;
    link.standard = 0;
    EXPECT_EQ(assembly::addReference(model, model.components[1], part, link).toStdString(), "");
    model.components[1].part = std::make_shared<Part>(part);
    assembly::refreshReferences(model);
    for (const auto& c : model.components) {
        EXPECT_TRUE(c.message.isEmpty()) << c.message.toStdString();
    }
    EXPECT_FALSE(assembly::refreshReferences(model));
}

TEST(ElectricalLinks, FourPartsAndBackWithSuppressionAndRecovery) {
    QTemporaryDir dir;
    auto stack = bench::returningPlates(dir.path(), 4);
    ASSERT_TRUE(stack.problems.empty()) << stack.problems.front();
    auto& model = stack.model;
    auto& final = model.components.back();
    auto changed = std::make_shared<Part>(*final.part);
    changed->features.back().suppressed = true;
    doc::rebuild(*changed);
    final.part = changed;
    assembly::refreshReferences(model);
    EXPECT_TRUE(model.components[2].part->external.back().failed);
    auto restored = std::make_shared<Part>(*changed);
    restored->features.back().suppressed = false;
    restored->features.back().extrude.depth = 7;
    doc::rebuild(*restored);
    final.part = restored;
    assembly::refreshReferences(model);
    EXPECT_FALSE(model.components[2].part->external.back().failed);
    EXPECT_NEAR(height(model.components.front()), 25, 1e-5);
    EXPECT_FALSE(assembly::refreshReferences(model));
}

TEST(ElectricalLinks, TwoHundredEditsMatchAFreshBuild) {
    QTemporaryDir dir;
    auto stack = bench::returningPlates(dir.path(), 5);
    ASSERT_TRUE(stack.problems.empty()) << stack.problems.front();
    auto& model = stack.model;
    auto inputs = model;
    std::mt19937 random(123);
    for (int step = 0; step < 200; ++step) {
        SCOPED_TRACE(step);
        const size_t at = random() % 5;
        const double size = 2.0 + (random() % 100) * 0.05;
        const bool back = at < 4 && random() % 2;
        for (auto* state : {&inputs, &model}) {
            auto& c = state->components[at];
            auto p = std::make_shared<Part>(*c.part);
            if (back) {
                p->features.back().extrude.depth = size;
            } else if (at == 0) {
                p->features.front().primitive.height = size;
            } else {
                p->features[1].extrude.depth = size;
            }
            doc::rebuild(*p, c.part.get());
            c.part = p;
        }
        auto fresh = inputs;
        std::ranges::reverse(fresh.components);
        for (auto& c : fresh.components) {
            auto p = std::make_shared<Part>(*c.part);
            doc::dropBuildResults(*p);
            doc::rebuild(*p);
            c.part = p;
        }
        assembly::refreshReferences(model);
        assembly::refreshReferences(fresh);
        double sum = 0;
        for (const auto& c : model.components) {
            const auto& other = *fresh.component(c.id)->part;
            const auto& p = *c.part;
            sum += p.features.front().type == doc::FeatureType::Primitive ? p.features.front().primitive.height
                                                                          : p.features[1].extrude.depth;
            if (p.features.back().name == "Return") {
                sum += p.features.back().extrude.depth;
            }
            ASSERT_EQ(p.bodies.size(), other.bodies.size());
            ASSERT_EQ(p.sketches.size(), other.sketches.size());
            for (size_t i = 0; i < p.sketches.size(); ++i) {
                EXPECT_NEAR(p.sketches[i].plane.Location().Z(), other.sketches[i].plane.Location().Z(), 1e-7);
            }
            for (const auto& link : p.external) {
                ASSERT_FALSE(link.failed) << link.status.toStdString();
            }
        }
        ASSERT_NEAR(height(model.components.front()), sum, 1e-5);
        ASSERT_NEAR(height(fresh.components.back()), sum, 1e-5);
    }
}

} // namespace
} // namespace bl
