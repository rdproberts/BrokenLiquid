#include "assembly/AssemblyDocument.h"
#include "assembly/AssemblyFile.h"
#include "assembly/Bom.h"
#include "doc/Archive.h"
#include "drawing/Annotations.h"
#include "kernel/Weld.h"

#include <BRepPrimAPI_MakeBox.hxx>

#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <gtest/gtest.h>

namespace bl::assembly {
namespace {

void member(AssemblyModel& model, const QString& file, double length) {
    auto part = std::make_shared<doc::PartModel>();
    part->properties.push_back({QStringLiteral("BOM Length"), QStringLiteral("cut list")});
    auto stock = std::make_shared<kernel::Stock>();
    stock->section.name = "Tube 20";
    stock->length = length;
    part->bodies.emplace_back().stock = stock;
    auto& c = model.components.emplace_back();
    c.file = file;
    c.part = part;
}

TEST(ElectricalBom, GroupMembersAcrossFilesAndFollowBothComponents) {
    auto model = std::make_shared<AssemblyModel>();
    member(*model, QStringLiteral("left.blpart"), 25.4);
    member(*model, QStringLiteral("top.blpart"), 50.8);
    member(*model, QStringLiteral("spare.blpart"), 100);
    model->components.back().suppressed = true;
    const auto items = billOfMaterials(*model);
    ASSERT_EQ(items.size(), 1u);
    EXPECT_EQ(items.front().partNumber, QStringLiteral("Tube 20"));
    EXPECT_EQ(items.front().cuts, (std::vector<double>{25.4, 50.8}));
    EXPECT_DOUBLE_EQ(items.front().length(), 76.2);
    drawing::DrawingModel d;
    auto& sheet = d.sheets.front();
    auto& view = sheet.views.emplace_back();
    view.assembly = model;
    drawing::Annotation table, balloon;
    table.type = drawing::AnnotationType::Table;
    balloon.type = drawing::AnnotationType::Balloon;
    table.view = balloon.view = view.id;
    for (const auto unit : {UnitSystem::Millimetre, UnitSystem::Inch}) {
        d.units.system = unit;
        const auto total = unit == UnitSystem::Inch ? QStringLiteral("3.00 in") : QStringLiteral("76.20 mm");
        const auto rows = drawing::tableRows(d, sheet, table);
        ASSERT_EQ(rows.size(), 2u);
        EXPECT_TRUE(rows.back().contains(total));
        EXPECT_EQ(rows.back().back(), items.front().cutText(d.units));
        EXPECT_TRUE(bomCsv(items, d.units).contains(total));
        for (int i : {0, 1}) {
            balloon.component = model->components[i].id;
            EXPECT_EQ(drawing::textOf(d, sheet, balloon), QStringLiteral("1\n") + total);
        }
    }
}

TEST(ElectricalBom, MixedProfilesUseTheMemberUnderTheLeader) {
    auto model = std::make_shared<AssemblyModel>();
    auto& c = model->components.emplace_back();
    auto part = std::make_shared<doc::PartModel>();
    c.part = part;
    part->properties.push_back({QStringLiteral("BOM Length"), QStringLiteral("cut list")});
    for (int i : {1, 2}) {
        auto stock = std::make_shared<kernel::Stock>();
        stock->section.name = "Tube";
        stock->section.width = i * 10.0;
        stock->length = i * 50.0;
        auto& body = part->bodies.emplace_back();
        body.stock = stock;
        body.named.faces.emplace_back(TopoDS_Face{}, std::to_string(i));
    }
    const auto rows = billOfMaterials(*model);
    ASSERT_EQ(rows.size(), 2u);
    drawing::DrawingModel d;
    auto& sheet = d.sheets.front();
    auto& view = sheet.views.emplace_back();
    view.assembly = model;
    drawing::Annotation balloon;
    balloon.type = drawing::AnnotationType::Balloon;
    balloon.view = view.id;
    balloon.component = c.id;
    auto& on = balloon.anchors[0];
    on.kind = drawing::Anchor::Kind::Face;
    on.face.name = c.id.toString(QUuid::WithoutBraces).toStdString() + "|2";
    EXPECT_EQ(drawing::textOf(d, sheet, balloon), QStringLiteral("2\n100.00 mm"));
}

TEST(ElectricalBom, PlatesOfAFrameStayListed) {
    auto model = std::make_shared<AssemblyModel>();
    member(*model, QStringLiteral("frame.blpart"), 500.0);
    auto& c = model->components.back();
    auto part = std::make_shared<doc::PartModel>(*c.part);
    part->material = {QStringLiteral("Steel"), 7.85};
    auto& tube = part->bodies.front();
    tube.shape = BRepPrimAPI_MakeBox(500.0, 20.0, 20.0).Shape();
    tube.named.faces.emplace_back(TopoDS_Face{}, "tube");
    auto& plate = part->bodies.emplace_back();
    plate.shape = BRepPrimAPI_MakeBox(100.0, 100.0, 10.0).Shape();
    plate.named.faces.emplace_back(TopoDS_Face{}, "plate");
    c.part = part;
    model->components.push_back(c); // a second frame
    model->components.back().id = QUuid::createUuid();

    const auto rows = billOfMaterials(*model);
    ASSERT_EQ(rows.size(), 2u);
    EXPECT_EQ(rows[0].cuts, (std::vector<double>{500.0, 500.0}));
    EXPECT_EQ(rows[0].cutText({}), QStringLiteral("2 × 500.00 mm"));
    EXPECT_EQ(rows[1].partNumber, QStringLiteral("frame"));
    EXPECT_EQ(rows[1].quantity, 2);
    EXPECT_FALSE(rows[1].note.isEmpty());
    EXPECT_NEAR(rows[1].mass, 785.0, 1e-6); // the plate alone

    drawing::DrawingModel d;
    auto& sheet = d.sheets.front();
    auto& view = sheet.views.emplace_back();
    view.assembly = model;
    drawing::Annotation balloon;
    balloon.type = drawing::AnnotationType::Balloon;
    balloon.view = view.id;
    balloon.component = model->components.back().id;
    auto& on = balloon.anchors[0];
    on.kind = drawing::Anchor::Kind::Face;
    const auto component = balloon.component.toString(QUuid::WithoutBraces).toStdString();
    on.face.name = component + "|plate";
    EXPECT_EQ(drawing::textOf(d, sheet, balloon), QStringLiteral("2"));
    on.face.name = component + "|tube";
    EXPECT_EQ(drawing::textOf(d, sheet, balloon), QStringLiteral("1\n1000.00 mm"));

    // Without the property it is one thing, whatever the balloon points at.
    part->properties.clear();
    EXPECT_EQ(billOfMaterials(*model).size(), 1u);
    EXPECT_EQ(drawing::textOf(d, sheet, balloon), QStringLiteral("1"));
}

TEST(ElectricalBom, BlankPartNumberFallsBackToTheName) {
    AssemblyModel model;
    auto& tape = model.supplies.emplace_back();
    tape.name = QStringLiteral("Tape");
    tape.partNumber = QStringLiteral("  ");
    tape.amount = 10.0;
    const auto rows = billOfMaterials(model);
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows.front().partNumber, QStringLiteral("Tape"));
}

TEST(ElectricalBom, SaveUndoAndExportPurchases) {
    PartCache cache;
    AssemblyDocument doc(QStringLiteral("Kit"), {}, cache);
    ASSERT_TRUE(doc.transact(QStringLiteral("Order"), [](AssemblyModel& model) {
        auto& tape = model.supplies.emplace_back();
        tape.name = QStringLiteral("Tape");
        tape.partNumber = QStringLiteral("A");
        tape.note = QStringLiteral("red, blue");
        tape.amount = 25.4;
        auto& glue = model.supplies.emplace_back();
        glue.name = QStringLiteral("Glue");
        glue.amount = 2;
        return true;
    }));
    QTemporaryDir dir;
    const auto file = dir.filePath(QStringLiteral("kit.blasm"));
    ASSERT_TRUE(saveAssembly(doc.committed(), file));
    doc.undo();
    EXPECT_TRUE(doc.committed().supplies.empty());
    doc.redo();
    auto loaded = loadAssembly(file);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    EXPECT_EQ(loaded.model.supplies, doc.committed().supplies);
    const auto csv = bomCsv(billOfMaterials(loaded.model), Units{UnitSystem::Inch});
    EXPECT_TRUE(csv.contains(QStringLiteral("1.00 in")));
    EXPECT_TRUE(csv.contains(QStringLiteral("\"red, blue\"")));
    EXPECT_TRUE(csv.contains(QStringLiteral("Glue,,2,")));
    AssemblyModel parent;
    auto child = std::make_shared<AssemblyModel>(loaded.model);
    parent.components.emplace_back().assembly = child;
    parent.components.emplace_back().assembly = child;
    const auto rows = billOfMaterials(parent, BomKind::PartsOnly);
    ASSERT_EQ(rows.size(), 2u);
    EXPECT_DOUBLE_EQ(rows[0].length(), 50.8);
    EXPECT_EQ(rows[1].quantity, 4);
}

TEST(ElectricalBom, PieceLayoutAndStockInputs) {
    AssemblyModel model;
    model.components.emplace_back().file = QStringLiteral("nut.blpart");
    QTemporaryDir dir;
    const auto file = dir.filePath(QStringLiteral("parts.blasm"));
    ASSERT_TRUE(saveAssembly(model, file));
    const auto manifest = doc::readArchiveEntry(file, QStringLiteral("manifest.json"));
    EXPECT_EQ(QJsonDocument::fromJson(manifest).object().value(QStringLiteral("schema")).toInt(), 1);
    EXPECT_FALSE(doc::readArchiveEntry(file, QStringLiteral("model.json")).contains("supplies"));
    auto old = loadAssembly(file);
    ASSERT_TRUE(old.ok);
    EXPECT_TRUE(old.model.supplies.empty());
    const auto csv = bomCsv(billOfMaterials(old.model, BomKind::TopLevel, false), {});
    EXPECT_EQ(csv, QStringLiteral("Item,Part Number,Description,Material,Quantity,Mass (g)\r\n1,nut,,,1,\r\n"));
    std::vector<BomLength> cuts;
    for (int i = 0; i < 1000; ++i) {
        cuts.push_back({QString::number(i % 10), QStringLiteral("Tube"), 100.0 + i / 10});
    }
    const auto rows = billOfMaterials({}, BomKind::TopLevel, false, cuts);
    ASSERT_EQ(rows.size(), 10u);
    for (const auto& row : rows) {
        EXPECT_EQ(row.cuts.size(), 100u);
        EXPECT_DOUBLE_EQ(row.length(), 14950.0);
    }
    cuts[0].length = 0;
    EXPECT_THROW(billOfMaterials({}, BomKind::TopLevel, false, cuts), std::invalid_argument);
}

} // namespace
} // namespace bl::assembly
