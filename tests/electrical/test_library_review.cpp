#include "BoardHand.h"
#include "bench/LibraryReviewFixture.h"
#include "board/BoardDocument.h"
#include "board/LayoutUpdate.h"
#include "board/Parts.h"

#include <BRepPrimAPI_MakeBox.hxx>
#include <gtest/gtest.h>

namespace bl::board {
namespace {

bool has(const LibraryIssues& issues, const QString& what) {
    return std::ranges::any_of(issues,
                               [&](const auto& i) { return i.reason.contains(what, Qt::CaseInsensitive); });
}

TEST(BoardLibraryReview, CleanLibraryAndOneHundredMovedPads) {
    bench::ReviewFixture fixture;
    const auto issues = checkLibrary(*fixture.libraries.entry(fixture.library)->library);
    for (const auto& issue : issues)
        ADD_FAILURE() << issue.reason.toStdString();
    EXPECT_TRUE(fixture.matches(LibraryReview(fixture.design, fixture.libraries)));
}

TEST(BoardLibraryReview, TheProgramsOwnLibraryIsClean) {
    for (const auto& issue : checkLibrary(*Library::program()))
        ADD_FAILURE() << issue.part.toStdString() << ": " << issue.reason.toStdString();
}

TEST(BoardLibraryReview, ComponentProblemsHaveLocations) {
    auto whole = bench::resistorFamily();
    const auto key = whole.part.footprints[0].footprint;
    auto bad = [&](const auto& damage, const char* what) {
        auto broken = whole;
        auto fp = std::make_shared<Footprint>(*whole.footprints.value(key));
        broken.footprints[key] = fp;
        damage(*fp);
        const auto issues = checkPart(broken);
        EXPECT_TRUE(has(issues, what)) << what;
        for (const auto& issue : issues) {
            EXPECT_EQ(issue.part, whole.part.name);
            EXPECT_FALSE(issue.item.isEmpty());
            EXPECT_FALSE(issue.area.isEmpty());
        }
    };
    bad([](auto& fp) { fp.pads[0].number = "3"; }, "no pad");
    bad([](auto& fp) { fp.pads[0].number = "3"; }, "no pin");
    bad([](auto& fp) { fp.pads[1].at = fp.pads[0].at; }, "touch");
    bad([](auto& fp) { fp.pads[1].at.x = fp.pads[0].at.x + fp.pads[0].size.x + 10'000; }, "apart");
    bad([](auto& fp) { fp.courtyard = {{0, 0}, {1, 0}, {1, 1}, {0, 1}}; }, "courtyard");
    bad(
        [](auto& fp) {
            auto p = fp.pads[0].at;
            fp.prints.append(Print{{LayerKind::Silkscreen}, PrintLine{p, p, 100'000}});
        },
        "print on pad");
    bad([](auto& fp) { fp.body.offset[2] = -1; }, "sunk");
    bad([](auto& fp) { fp.body.offset[0] = 10; }, "3D body reaches out");
    auto symbol = std::make_shared<electrical::Symbol>(*whole.symbol);
    symbol->units[0].pins[0].at.x++;
    whole.symbol = symbol;
    EXPECT_TRUE(has(checkPart(whole), "grid"));
    whole.symbol.reset();
    whole.footprints.clear();
    EXPECT_TRUE(has(checkPart(whole), "not there"));

    auto reg = bench::partOf("Test", "regulator", bench::sot223());
    auto& choice = reg.part.footprints[0];
    choice.pins = {{"2", {"2", "4"}}};
    auto fp = std::make_shared<Footprint>(*reg.footprints.value(choice.footprint));
    fp->pinOne.reset();
    reg.footprints[choice.footprint] = fp;
    choice.package = bench::resistor0603();
    const auto issues = checkPart(reg);
    EXPECT_TRUE(has(issues, "no mark for pin 1"));
    EXPECT_TRUE(has(issues, "body has no mark"));
    EXPECT_FALSE(has(issues, "no pin"));
    choice.package.reset();
    choice.model = "absent.step";
    EXPECT_TRUE(has(checkPart(reg), "absent.step"));
}

TEST(BoardLibraryReview, FolderChecksDuplicateNamesAndMissingFiles) {
    bench::ReviewFixture f(1);
    const auto path = f.libraries.entry(f.library)->folder;
    QDir dir(path + "/components");
    auto files = dir.entryList({"*.json"});
    ASSERT_EQ(files.size(), 1);
    ASSERT_TRUE(QFile::copy(dir.filePath(files[0]), dir.filePath("another.json")));
    ASSERT_TRUE(QFile::remove(path + "/footprints/0603.json"));
    auto issues = checkLibrary(*Library::read(path));
    EXPECT_GE(issues.size(), 2);
    EXPECT_TRUE(has(issues, "not there"));
}

TEST(BoardLibraryReview, AcceptanceKeepsCopperAndOverridesAndCanBeUndone) {
    bench::ReviewFixture f(2);
    f.design.circuit.components[0].fields[0].value = "Mine";
    BoardDocument doc("Board", f.design);
    const auto before = doc.design();
    const LibraryReview review(before, f.libraries);
    ASSERT_EQ(review.changes().size(), 1);
    EXPECT_TRUE(has(checkCopies(before), "courtyard"));
    EXPECT_THROW(review.apply(doc, QSet<QString>{"unknown"}), std::runtime_error);
    EXPECT_EQ(review.apply(doc, QSet<QString>{}), 0);
    EXPECT_TRUE(sameInput(before, doc.design()));
    EXPECT_EQ(review.apply(doc, QSet<QString>{f.name}), 1);
    EXPECT_THROW(review.apply(doc), std::runtime_error);
    const auto& now = doc.design();
    EXPECT_EQ(now.circuit.components[0].fields[0].value, "Mine");
    EXPECT_EQ(now.circuit.components[1].fields[0].value, "1%");
    // The new copy has the name of the old one, which nobody uses any more.
    EXPECT_EQ(now.circuit.components[0].footprint, before.circuit.components[0].footprint);
    EXPECT_EQ(now.footprints.keys(), before.footprints.keys());
    EXPECT_NE(*now.footprints.first(), *before.footprints.first());
    EXPECT_EQ(now.layout.placements, before.layout.placements);
    EXPECT_EQ(now.layout.tracks, before.layout.tracks);
    EXPECT_TRUE(LibraryReview(now, f.libraries).changes().empty());
    doc.undo();
    EXPECT_TRUE(sameInput(doc.design(), before));
}

TEST(BoardLibraryReview, SelectedEntriesAndAllFiveKindsOfChange) {
    bench::ReviewFixture f(1);
    auto other = bench::resistorFamily();
    other.part.name = "Spare";
    f.libraries.save(other);
    const auto found = f.libraries.find(PartKey{f.library, other.part.name});
    ASSERT_TRUE(found);
    auto saved = found->library->whole(*found->part);
    saved.part.description = "Old version";
    take(f.design, saved);
    auto fresh = bench::resistorFamily();
    auto symbol = std::make_shared<electrical::Symbol>(*fresh.symbol);
    symbol->title = "New title";
    fresh.symbol = symbol;
    auto& choice = fresh.part.footprints.first();
    choice.package->height = {0.4, 0.6};
    choice.pins = {{"1", {"2"}}, {"2", {"1"}}};
    f.libraries.save(fresh);
    BoardDocument doc("Board", f.design);
    const LibraryReview review(doc.design(), f.libraries);
    ASSERT_EQ(review.changes().size(), 2);
    const auto& changed = review.changes().first();
    ASSERT_EQ(changed.name, f.name);
    for (const auto* area : {"symbol", "fields", "body", "footprint", "pins", "pad", "track"})
        EXPECT_TRUE(std::ranges::any_of(changed.differences, [&](const auto& d) { return d.area == area; }))
            << area;
    ASSERT_EQ(review.apply(doc, QSet<QString>{f.name}), 1);
    const LibraryReview remaining(doc.design(), f.libraries);
    ASSERT_EQ(remaining.changes().size(), 1);
    EXPECT_EQ(remaining.changes().first().name, other.part.name);
    EXPECT_EQ(remaining.apply(doc), 1);
    EXPECT_TRUE(LibraryReview(doc.design(), f.libraries).changes().empty());
}

const PartDifference* find(const LibraryChange& change, const QString& area, const QString& item) {
    const auto it = std::ranges::find_if(change.differences,
                                         [&](const auto& d) { return d.area == area && d.item == item; });
    return it == change.differences.end() ? nullptr : &*it;
}

TEST(BoardLibraryReview, MorePadsPinsAndFieldsAreSaidInWords) {
    bench::ReviewFixture f(1);
    auto fresh = bench::resistorFamily();
    auto& choice = fresh.part.footprints.first();
    auto fp = std::make_shared<Footprint>(*fresh.footprints.value(choice.footprint));
    fp->pads.append(Pad{.number = "3", .at = {0, 2'000'000}, .size = {1'000'000, 500'000}});
    fresh.footprints[choice.footprint] = fp;
    auto symbol = std::make_shared<electrical::Symbol>(*fresh.symbol);
    auto pin = symbol->units[0].pins[0];
    pin.number = "3", pin.name = "TAP", pin.at.y += 2 * electrical::kGrid;
    symbol->units[0].pins.append(pin);
    fresh.symbol = symbol;
    fresh.part.fields.append(Field{"Voltage", "75 V"});
    fresh.part.words << "precision";
    f.libraries.save(fresh);
    const LibraryReview review(f.design, f.libraries);
    ASSERT_EQ(review.changes().size(), 1);
    const auto& change = review.changes().first();
    EXPECT_EQ(change.problem, QString());
    const auto* pad = find(change, "footprint", "Pad 3");
    ASSERT_TRUE(pad);
    EXPECT_EQ(pad->before, "None");
    EXPECT_EQ(pad->after, "rectangle 1 × 0.5 mm at (0, 2)");
    const auto* tap = find(change, "symbol", "Pin 3");
    ASSERT_TRUE(tap);
    EXPECT_TRUE(tap->after.startsWith("TAP, "));
    const auto* voltage = find(change, "fields", "Voltage");
    ASSERT_TRUE(voltage);
    EXPECT_EQ(voltage->after, "75 V");
    const auto* words = find(change, "fields", "Words");
    ASSERT_TRUE(words);
    EXPECT_EQ(words->after, "chip, precision");
}

TEST(BoardLibraryReview, CopiesDoNotPileUpAndNamesAreNoDifference) {
    bench::ReviewFixture f(2);
    BoardDocument doc("Board", f.design);
    for (int i = 1; i < 4; ++i) {
        auto fresh = bench::resistorFamily();
        const auto key = fresh.part.footprints[0].footprint;
        auto fp = std::make_shared<Footprint>(*fresh.footprints.value(key));
        fp->pads[0].size.x += i * 10'000;
        fresh.footprints[key] = fp;
        f.libraries.save(fresh);
        ASSERT_EQ(LibraryReview(doc.design(), f.libraries).apply(doc), 1);
        EXPECT_EQ(doc.design().footprints.keys(), QStringList{key});
        EXPECT_EQ(doc.design().symbols->names(), QStringList{fresh.part.symbol});
        doc.transact("Update Layout", [&](Design& d) {
            auto next = LayoutUpdate(d).apply({}).design;
            d = std::move(next);
            return true;
        });
        EXPECT_TRUE(LibraryReview(doc.design(), f.libraries).changes().empty());
    }
    // Another component holds on to the old footprint: the new one gets a count, here and nowhere else.
    Design d = f.design;
    d.circuit.components[1].part.clear();
    BoardDocument shared("Board", d);
    ASSERT_EQ(LibraryReview(shared.design(), f.libraries).apply(shared), 1);
    const auto& now = shared.design();
    EXPECT_EQ(now.circuit.components[0].footprint, now.circuit.components[1].footprint + " (2)");
    EXPECT_TRUE(LibraryReview(now, f.libraries).changes().empty());
    EXPECT_FALSE(publishCopy(now, f.name, f.libraries, f.library, false));
    const auto team = f.libraries.add(f.folder.filePath("Other"), "Other");
    ASSERT_TRUE(publishCopy(now, f.name, f.libraries, team, false));
    EXPECT_EQ(f.libraries.find(PartKey{team, f.name})->part->footprints[0].footprint,
              now.circuit.components[1].footprint);
}

TEST(BoardLibraryReview, APinThatMovesLeavesItsWire) {
    bench::ReviewFixture f(2);
    const auto& symbol = *f.design.symbols->find(f.design.circuit.components[0].symbol);
    auto& page = f.design.circuit.pages[0];
    for (const auto& placed : std::as_const(page.symbols))
        page.labels.append({QUuid::createUuid(), placed.pose.at + symbol.units[0].pins[0].at, "IN"});
    settle(f.design);
    auto fresh = bench::resistorFamily();
    auto moved = std::make_shared<electrical::Symbol>(*fresh.symbol);
    moved->units[0].pins[0].at.y += electrical::kGrid;
    fresh.symbol = moved;
    f.libraries.save(fresh);
    BoardDocument doc("Board", f.design);
    const LibraryReview review(doc.design(), f.libraries);
    ASSERT_EQ(review.changes().size(), 1);
    const auto* wire = find(review.changes().first(), "wire", "R1.1");
    ASSERT_TRUE(wire);
    EXPECT_EQ(wire->before, "On IN");
    EXPECT_EQ(wire->after, "Would leave its wire");
    EXPECT_FALSE(find(review.changes().first(), "wire", "R1.2"));
    EXPECT_EQ(std::ranges::count(review.changes().first().differences, QString("wire"), &PartDifference::area), 2);
}

TEST(BoardLibraryReview, WhatIsNotThereStandsInTheWayButNotAMissingBody) {
    bench::ReviewFixture f(1);
    auto fresh = bench::resistorFamily();
    fresh.part.footprints[0].package.reset(); // drawn by hand, without a body
    f.libraries.save(fresh);
    BoardDocument doc("Board", f.design);
    ASSERT_EQ(LibraryReview(doc.design(), f.libraries).apply(doc), 1);
    EXPECT_TRUE(publishCopy(doc.design(), f.name, f.libraries, f.libraries.add(f.folder.filePath("Other"), "Other"), false));

    // The part keeps its 0603 until somebody chooses another footprint for it.
    fresh = bench::partOf(f.name, "resistor", bench::sot223());
    const auto key = fresh.part.footprints[0].footprint;
    auto two = bench::resistorFamily();
    two.part.footprints.append(fresh.part.footprints[0]);
    two.footprints[key] = fresh.footprints.value(key);
    f.libraries.save(two);
    ASSERT_EQ(LibraryReview(doc.design(), f.libraries).apply(doc), 1);
    f.libraries.save(fresh);
    const auto before = doc.design();
    const LibraryReview review(before, f.libraries);
    ASSERT_EQ(review.changes().size(), 1);
    EXPECT_TRUE(review.changes().first().problem.contains("no longer offers"));
    EXPECT_EQ(review.apply(doc), 0);
    EXPECT_THROW(review.apply(doc, QSet<QString>{f.name}), std::runtime_error);
    EXPECT_TRUE(sameInput(before, doc.design()));
}

TEST(BoardLibraryReview, ModelsAreCheckedByWhereTheyStand) {
    auto whole = bench::partOf("Model", "regulator", bench::sot223());
    auto& choice = whole.part.footprints[0];
    choice.package.reset();
    choice.pins = {{"2", {"2", "4"}}};
    choice.model = "body.step";
    const auto stands = [&](double x, double z) {
        whole.models["body.step"] = byhand::stepOf(BRepPrimAPI_MakeBox(gp_Pnt(x - 1.7, -3.2, z), 3.4, 6.4, 1.6).Shape());
        return checkPart(whole);
    };
    const auto clean = stands(0, 0);
    for (const auto& issue : clean)
        ADD_FAILURE() << issue.reason.toStdString();
    EXPECT_TRUE(has(stands(0, -0.5), "0.50 mm deep"));
    EXPECT_TRUE(has(stands(40, 0), "away from its pads"));
    auto fp = std::make_shared<Footprint>(*whole.footprints.value(choice.footprint));
    for (auto& pad : fp->pads)
        pad.hole = Hole{600'000, 600'000};
    whole.footprints[choice.footprint] = fp;
    EXPECT_FALSE(has(stands(0, -0.5), "deep")); // its leads go through the board
}

TEST(BoardLibraryReview, UnknownLibraryKeepsItsCopy) {
    bench::ReviewFixture f(1);
    auto missing = std::make_shared<LibraryPart>(*f.design.parts.value(f.name));
    missing->library = QUuid::createUuid();
    f.design.parts[f.name] = missing;
    const LibraryReview review(f.design, f.libraries);
    ASSERT_EQ(review.changes().size(), 1);
    EXPECT_FALSE(review.changes().first().problem.isEmpty());
}

TEST(BoardLibraryReview, ADeletedEntryLeavesTheDesignCopyAlone) {
    bench::ReviewFixture f(1);
    BoardDocument doc("Board", f.design);
    f.libraries.remove(PartKey{f.library, f.name});
    const LibraryReview review(doc.design(), f.libraries);
    ASSERT_EQ(review.changes().size(), 1);
    EXPECT_FALSE(review.changes().first().problem.isEmpty());
    EXPECT_EQ(review.apply(doc), 0);
    EXPECT_TRUE(doc.design().parts.contains(f.name));
}

TEST(BoardLibraryReview, PublishRequiresConfirmationOnlyForDifferentCopies) {
    bench::ReviewFixture f(1);
    EXPECT_THROW(publishCopy(f.design, f.name, f.libraries, f.library, false), std::runtime_error);
    EXPECT_TRUE(publishCopy(f.design, f.name, f.libraries, f.library, true));
    EXPECT_FALSE(publishCopy(f.design, f.name, f.libraries, f.library, false));
    EXPECT_TRUE(LibraryReview(f.design, f.libraries).changes().empty());
    const auto team = f.libraries.add(f.folder.filePath("Other"), "Other");
    EXPECT_TRUE(publishCopy(f.design, f.name, f.libraries, team, false));
    EXPECT_FALSE(publishCopy(f.design, f.name, f.libraries, team, false));
}

} // namespace
} // namespace bl::board
