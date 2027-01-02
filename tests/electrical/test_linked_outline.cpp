#include "assembly/AssemblyRebuild.h"
#include "bench/SharedOutline.h"
#include "board/DesignFile.h"
#include "doc/EdgeProjection.h"

#include <QTemporaryDir>
#include "sketch/Geometry.h"
#include "sketch/Solver.h"

#include <algorithm>
#include <gtest/gtest.h>

namespace bl::board {
namespace {

TEST(BoardLinkedOutline, FiveMillimetresAndTheReturnLinks) {
    bench::SharedOutline pair;
    ASSERT_TRUE(pair.error.isEmpty()) << pair.error.toStdString();
    const auto& box = pair.model.components[0];
    const auto& card = pair.model.components[1];
    ASSERT_EQ(card.part->external.size(), 4u);
    ASSERT_TRUE(card.part->body(solidPlate()));
    const auto volume = [&] {
        double sum = 0;
        for (const auto& body : box.part->bodies)
            sum += kernel::shapeVolume(body.shape);
        return sum;
    };
    const auto start = volume();
    EXPECT_NEAR(kernel::shapeVolume(card.part->body(solidPlate())->shape),
                (40 * 30 - 2.25 * std::numbers::pi) * 1.6, 1.e-4);
    pair.widen();
    EXPECT_TRUE(pair.followed());
    EXPECT_NEAR(volume() - start, 5 * 30 * 2, 1.e-4);
    EXPECT_FALSE(assembly::refreshReferences(pair.model));
}

TEST(BoardLinkedOutline, SavedAloneAndInASecondProduct) {
    bench::SharedOutline pair;
    ASSERT_TRUE(pair.error.isEmpty()) << pair.error.toStdString();
    pair.widen();
    pair.card.form().refreshFromAssembly(*pair.model.components[1].part);
    QTemporaryDir dir;
    const auto path = dir.filePath("Card.blpcb");
    ASSERT_TRUE(saveDesign(pair.card.design(), path));
    auto loaded = loadDesign(path);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    settle(loaded.design);
    const auto alone = componentOf(loaded.design);
    ASSERT_EQ(alone->external.size(), 4u);
    for (const auto& link : alone->external) {
        EXPECT_TRUE(link.status.isEmpty());
        EXPECT_TRUE(follows(link, *alone).contains("edge follows Housing"));
    }
    EXPECT_NEAR(kernel::shapeBounds(alone->body(solidPlate())->shape)[0], -24.5, 1.e-5);
    assembly::AssemblyModel other;
    auto& use = other.components.emplace_back();
    use.name = "Second";
    use.file = path;
    use.fileId = alone->fileId;
    assembly::PartCache cache;
    cache.put(path, alone);
    assembly::rebuild(other, cache, dir.path());
    // That is no fault of it, so it is not reported as one.
    EXPECT_TRUE(other.components.front().message.isEmpty());
    EXPECT_TRUE(linkedElsewhere(*other.components.front().part, other.fileId).contains("another assembly"));
    EXPECT_TRUE(linkedElsewhere(*pair.model.components[1].part, pair.model.fileId).isEmpty());
    const auto before = pair.card.design().form;
    doc::ExternalReference refused;
    EXPECT_TRUE(projectOutline(pair.card, other, other.components.front().id, refused, true).contains("another assembly"));
    EXPECT_EQ(pair.card.design().form, before);
}

TEST(BoardLinkedOutline, ARealLoopNamesItsFeaturesAndChangesNothing) {
    bench::SharedOutline pair;
    ASSERT_TRUE(pair.error.isEmpty()) << pair.error.toStdString();
    const auto& box = pair.model.components.front();
    doc::ExternalReference opening;
    opening.source = box.id;
    const auto prefix = doc::namingKey(pair.opening.id) + "/";
    for (const auto& body : box.part->bodies) {
        for (const auto& [face, name] : body.named.faces) {
            if (name.starts_with(prefix))
                opening.face = kernel::referenceTo(body.named, face);
        }
    }
    ASSERT_FALSE(opening.face.isNull());
    const auto before = pair.card.design().form;
    const auto why = projectOutline(pair.card, pair.model, pair.model.components[1].id, opening, false);
    EXPECT_TRUE(why.contains("Outline") && why.contains("ConnectorOpenings")) << why.toStdString();
    EXPECT_EQ(before, pair.card.design().form);
}

TEST(BoardLinkedOutline, FreezeAndBreakEachEdge) {
    bench::SharedOutline pair;
    ASSERT_TRUE(pair.error.isEmpty()) << pair.error.toStdString();
    auto& form = pair.card.form();
    ASSERT_EQ(form.model().external.size(), 4u);
    const auto id = form.model().external.front().id;
    const auto edit = [&](bool remove) {
        return form.transact("Reference", [&](auto& m) {
            return assembly::changeReference(m, id, true, remove, &pair.model).isEmpty();
        });
    };
    ASSERT_TRUE(edit(false));
    EXPECT_TRUE(form.model().external[0].frozen);
    EXPECT_FALSE(form.model().external[1].frozen);
    ASSERT_TRUE(edit(true));
    EXPECT_EQ(form.model().external.size(), 3u);
    form.undo();
    EXPECT_EQ(form.model().external.size(), 4u);
    EXPECT_TRUE(form.model().external[0].frozen);
    form.undo();
    EXPECT_FALSE(form.model().external[0].frozen);
}

// The case gets wider on both sides. The frozen side stays and its neighbours still meet it.
TEST(BoardLinkedOutline, AFrozenEdgeKeepsTheOutlineClosed) {
    bench::SharedOutline pair;
    ASSERT_TRUE(pair.error.isEmpty()) << pair.error.toStdString();
    auto& form = pair.card.form();
    QUuid left;
    for (const auto& link : form.model().external) {
        if (follows(link, form.model()).startsWith("Left")) {
            left = link.id;
        }
    }
    ASSERT_FALSE(left.isNull());
    for (const bool gone : {false, true}) { // frozen, then broken
        ASSERT_TRUE(form.transact("Reference", [&](auto& m) { return assembly::changeReference(m, left, true, gone, &pair.model).isEmpty(); }));
        pair.model.components[1].part = form.forAssembly();
        pair.model.components[0].part = pair.housing.forAssembly();
        pair.model.components[1].placement.position.SetX(0);
        assembly::refreshReferences(pair.model);
        auto wide = std::make_shared<doc::PartModel>(pair.housing.model());
        wide->features.front().primitive.width = 45;
        doc::rebuild(*wide, &pair.housing.model());
        pair.model.components[0].part = wide;
        assembly::refreshReferences(pair.model);
        const auto& card = pair.model.components[1];
        EXPECT_TRUE(card.message.isEmpty()) << card.message.toStdString();
        const auto* plate = card.part->body(solidPlate());
        ASSERT_TRUE(plate);
        const auto box = kernel::shapeBounds(plate->shape);
        EXPECT_NEAR(box[0], -20, 1e-4);
        EXPECT_NEAR(kernel::shapeVolume(plate->shape), (42.5 * 30 - 2.25 * std::numbers::pi) * 1.6, 1e-3);
    }
}

// A track is not part of the solid, a part is: only the second concerns the assembly. Its name and colours do as well.
TEST(BoardLinkedOutline, AssembliesHearOfWhatTheyShow) {
    bench::SharedOutline pair;
    ASSERT_TRUE(pair.error.isEmpty()) << pair.error.toStdString();
    auto& form = pair.card.form();
    const auto first = form.forAssembly();
    EXPECT_EQ(first, form.forAssembly());
    pair.card.transact("Page", [](Design& d) { d.circuit.pages.append(Page{.name = "Another"}); return true; });
    EXPECT_EQ(first, form.forAssembly());
    pair.card.transact("Move", [](Design& d) {
        auto place = *d.layout.placements.begin();
        place.place.at.x += planar::kPerMm;
        d.layout.placements.put(place);
        return true;
    });
    EXPECT_NE(first, form.forAssembly());
    EXPECT_TRUE(designOf(*form.forAssembly())); // found behind the sketches
}

// 40 by 30 with corners of 3 mm. All but the left side move outwards by 2 mm.
TEST(BoardLinkedOutline, ARoundedCornerKeepsItsRadius) {
    using namespace sketch;
    const auto drawn = [](double x0, double grow) {
        Sketch s;
        const double x1 = 20 + grow, y = 15 + grow, r = 3, x = -20 - grow; // where the corners are: with the moved ones
        const auto fix = [&s](Id id) { s.addRelation(ConstraintType::Fix, {id}); };
        fix(s.addLine(x0, y - r, x0, -y + r));
        fix(s.addArc(x + r, -y + r, x, -y + r, x + r, -y));
        fix(s.addLine(x + r, -y, x1 - r, -y));
        fix(s.addArc(x1 - r, -y + r, x1 - r, -y, x1, -y + r));
        fix(s.addLine(x1, -y + r, x1, y - r));
        fix(s.addArc(x1 - r, y - r, x1, y - r, x1 - r, y));
        fix(s.addLine(x1 - r, y, x + r, y));
        fix(s.addArc(x + r, y - r, x + r, y, x, y - r));
        return s;
    };
    const Sketch before = drawn(-20, 0);
    Sketch now = drawn(-20, 2);
    doc::closeCorners(now, before);
    ASSERT_TRUE(solve(now).converged);
    std::vector<P2> ends;
    for (const Curve& c : now.curves()) {
        ends.push_back(pointOf(now, c.p1));
        ends.push_back(pointOf(now, c.p2));
        if (c.type == CurveType::Arc) {
            EXPECT_NEAR(length(pointOf(now, c.p1) - centerOf(now, c)), 3, 1e-9);
            EXPECT_NEAR(length(pointOf(now, c.p2) - centerOf(now, c)), 3, 1e-9);
        }
    }
    for (const P2 p : ends) {
        EXPECT_EQ(std::ranges::count_if(ends, [p](P2 q) { return length(p - q) < 1e-6; }), 2) << p.x << ", " << p.y;
        EXPECT_GE(p.x, -20 - 1e-9);
    }
    Sketch again = now;
    doc::closeCorners(again, now);
    EXPECT_TRUE(again == now); // nothing left to do
}

} // namespace
} // namespace bl::board
