#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "kernel/ShapeInfo.h"
#include "sketch/Geometry.h"

#include <BRepPrimAPI_MakeBox.hxx>

#include <gtest/gtest.h>

using namespace bl;

namespace {

// Adds an imported box (feature + body) to the model.
void addBox(doc::PartModel& m, const QString& name) {
    doc::addImport(m, BRepPrimAPI_MakeBox(10, 20, 30).Shape(), name, QString());
}

} // namespace

TEST(Document, TransactPushesUndoAndSignals) {
    doc::Document d(doc::DocumentType::Part, QStringLiteral("Part1"));
    int modelSignals = 0, historySignals = 0;
    QObject::connect(&d, &doc::Document::modelChanged, [&] { ++modelSignals; });
    QObject::connect(&d, &doc::Document::historyChanged, [&] { ++historySignals; });

    EXPECT_TRUE(d.isPristine());
    EXPECT_TRUE(d.transact(QStringLiteral("Import Body"), [](doc::PartModel& m) {
        addBox(m, QStringLiteral("Box"));
        return true;
    }));
    EXPECT_EQ(d.model().bodies.size(), 1u);
    EXPECT_TRUE(d.canUndo());
    EXPECT_EQ(d.undoLabel(), QStringLiteral("Import Body"));
    EXPECT_TRUE(d.isModified());
    EXPECT_FALSE(d.isPristine());
    EXPECT_EQ(modelSignals, 1);
    EXPECT_EQ(historySignals, 1);

    d.undo();
    EXPECT_TRUE(d.model().bodies.empty());
    EXPECT_FALSE(d.isModified());
    d.redo();
    ASSERT_EQ(d.model().bodies.size(), 1u);
    EXPECT_EQ(d.model().bodies.front().name, QStringLiteral("Box"));
}

TEST(Document, NoOpTransactionsAreDropped) {
    doc::Document d(doc::DocumentType::Part, QStringLiteral("Part1"));
    EXPECT_FALSE(d.transact(QStringLiteral("Nothing"), [](doc::PartModel&) { return true; }));
    EXPECT_FALSE(d.transact(QStringLiteral("Refused"), [](doc::PartModel& m) {
        m.importCount = 7;
        return false; // the change function can veto
    }));
    EXPECT_FALSE(d.canUndo());
    EXPECT_EQ(d.model().importCount, 0);
}

TEST(Document, UndoRestoresEditedBodies) {
    doc::PartModel initial;
    addBox(initial, QStringLiteral("A"));
    const QUuid id = initial.features.front().body;
    doc::Document d(doc::DocumentType::Part, QStringLiteral("Part1"), initial);
    EXPECT_FALSE(d.isModified());

    d.transact(QStringLiteral("Rename Body"), [&](doc::PartModel& m) {
        m.body(id)->name = QStringLiteral("B");
        return true;
    });
    d.transact(QStringLiteral("Hide Body"), [&](doc::PartModel& m) {
        m.body(id)->visible = false;
        return true;
    });
    d.transact(QStringLiteral("Change Units"), [&](doc::PartModel& m) {
        m.units.system = UnitSystem::Inch;
        return true;
    });
    EXPECT_EQ(d.model().units.system, UnitSystem::Inch);
    d.undo();
    EXPECT_EQ(d.model().units.system, UnitSystem::Millimetre);
    d.undo();
    EXPECT_TRUE(d.model().body(id)->visible);
    d.undo();
    EXPECT_EQ(d.model().body(id)->name, QStringLiteral("A"));
    EXPECT_FALSE(d.isModified());
}

TEST(Document, AppearanceAndPropertyChangesAreTransactions) {
    doc::Document d(doc::DocumentType::Part, QStringLiteral("Part1"));
    d.transact(QStringLiteral("Import Body"), [](doc::PartModel& m) {
        addBox(m, QStringLiteral("Box"));
        return true;
    });
    ASSERT_EQ(d.model().bodies.size(), 1u);
    EXPECT_TRUE(d.transact(QStringLiteral("Part colour"), [](doc::PartModel& m) {
        m.color = QColor(0x8A9199);
        return true;
    }));
    const kernel::NamedShape& named = d.model().bodies.front().named;
    const kernel::FaceRef face = kernel::referenceTo(named, named.faces.front().first);
    EXPECT_TRUE(d.transact(QStringLiteral("Face colour"), [&face](doc::PartModel& m) {
        m.bodies.front().faceColors.emplace_back(face, QColor(0xE67E22));
        return true;
    }));
    EXPECT_EQ(d.model().color, QColor(0x8A9199));
    ASSERT_EQ(d.model().bodies.front().faceColors.size(), 1u);
    EXPECT_TRUE(d.transact(QStringLiteral("Edit Properties"), [](doc::PartModel& m) {
        m.properties = {{QStringLiteral("Part Number"), QStringLiteral("BL-7")}};
        return true;
    }));
    EXPECT_FALSE(d.transact(QStringLiteral("Edit Properties"), [](doc::PartModel& m) {
        m.properties = {{QStringLiteral("Part Number"), QStringLiteral("BL-7")}}; // no change
        return true;
    }));
    d.undo();
    EXPECT_TRUE(d.model().properties.empty());
    d.undo();
    EXPECT_TRUE(d.model().bodies.front().faceColors.empty());
    d.undo();
    EXPECT_FALSE(d.model().color);
}

TEST(Document, SavedStateTracking) {
    doc::Document d(doc::DocumentType::Part, QStringLiteral("Part1"));
    d.transact(QStringLiteral("Import Body"), [](doc::PartModel& m) {
        addBox(m, QStringLiteral("Box"));
        return true;
    });
    d.markSaved();
    EXPECT_FALSE(d.isModified());
    d.undo();
    EXPECT_TRUE(d.isModified());
    d.redo();
    EXPECT_FALSE(d.isModified());
}

TEST(Document, OldUndoStepsAreRebuiltWhenRestored) {
    // A 10 x 10 block whose depth is edited many times: steps further back keep no shapes, so going
    // back to one rebuilds it, keeping the name the user gave the body.
    doc::PartModel m;
    doc::SketchFeature s;
    s.name = s.planeName = QStringLiteral("Sketch1");
    s.plane = doc::standardPlane(0);
    sketch::addRectangle(s.sketch, {0, 0}, {10, 10});
    doc::Feature entry;
    entry.id = s.id;
    entry.type = doc::FeatureType::Sketch;
    m.features.push_back(entry);
    doc::Feature extrude;
    extrude.type = doc::FeatureType::Extrude;
    extrude.name = QStringLiteral("Extrude1");
    extrude.body = QUuid::createUuid();
    extrude.extrude.sketch = s.id;
    extrude.extrude.depth = 1.0;
    m.sketches.push_back(std::move(s));
    m.features.push_back(extrude);

    doc::Document d(doc::DocumentType::Part, QStringLiteral("Block"), m);
    ASSERT_EQ(d.model().bodies.size(), 1u);
    ASSERT_TRUE(d.transact(QStringLiteral("Rename"), [](doc::PartModel& p) {
        p.bodies.front().name = QStringLiteral("Mine");
        return true;
    }));
    const int steps = 40;
    for (int i = 1; i <= steps; ++i) {
        ASSERT_TRUE(d.transact(QStringLiteral("Depth"), [&](doc::PartModel& p) {
            p.feature(extrude.id)->extrude.depth = 1.0 + i;
            return true;
        }));
    }
    const auto volume = [&d] { return kernel::computeStats(d.model().bodies.front().shape).volume; };
    for (int i = steps - 1; i >= 0; --i) {
        d.undo();
        ASSERT_EQ(d.model().bodies.size(), 1u);
        EXPECT_NEAR(volume(), 100.0 * (1.0 + i), 1e-6) << i;
        EXPECT_EQ(d.model().bodies.front().name, QStringLiteral("Mine"));
        EXPECT_TRUE(doc::hasBuildResults(d.model()));
    }
    d.undo(); // the rename
    EXPECT_NE(d.model().bodies.front().name, QStringLiteral("Mine"));
    for (int i = 0; i <= steps; ++i) {
        d.redo();
    }
    EXPECT_NEAR(volume(), 100.0 * (1.0 + steps), 1e-6);
    EXPECT_EQ(d.model().bodies.front().name, QStringLiteral("Mine"));
}
