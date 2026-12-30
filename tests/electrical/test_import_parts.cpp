#include "bench/BoardRead.h"
#include "board/Library.h"
#include "board/read/Parts.h"
#include "doc/Archive.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <gtest/gtest.h>
#include <numbers>

namespace bl::board::read {
namespace {
QByteArray data(const QString& file) {
    QFile f(QFileInfo(QString::fromUtf8(__FILE__)).absoluteDir().filePath("data/" + file));
    EXPECT_TRUE(f.open(QFile::ReadOnly));
    return f.readAll();
}

planar::Area roomOf(const Footprint& f) { return areaOf(Print{{}, PrintArea{f.courtyard}}); }

TEST(BoardImportParts, NestedZipToPlacedPart) {
    QTemporaryDir temp;
    auto path = temp.filePath("bundle.zip");
    auto sym = data("contact.board_sym"), fp = data("contact.board_mod");
    ASSERT_TRUE(doc::writeArchive(path, {{"parts/lib/set.board_sym", sym},
                                         {"parts/cases/type.board_mod", fp},
                                         {"models/nested/Pair.STEP", "model bytes"},
                                         {"terms/LICENSE.txt", "Original terms"}}));
    auto set = importParts({path});
    ASSERT_EQ(set.size(), 2);
    for (const auto& p : set) {
        EXPECT_TRUE(p.omitted.empty());
        auto& w = p.whole;
        EXPECT_EQ(w.part.symbol, w.part.name);
        EXPECT_TRUE(w.part.fields.contains(Field{"Licence", "For the reading test"}));
        EXPECT_TRUE(w.part.fields.contains(Field{"LICENSE.txt", "Original terms"}));
        EXPECT_TRUE(w.part.fields.contains(Field{"File notes", "Source: test parts drawn here"}));
        ASSERT_TRUE(w.symbol);
        ASSERT_EQ(w.symbol->units.front().pins.size(), 2);
        EXPECT_EQ(w.symbol->units.front().pins.last().side, electrical::Side::Right);
        EXPECT_EQ(w.models.value("Pair.STEP"), "model bytes");
        ASSERT_TRUE(w.footprints.contains("Pair"));
        auto& f = *w.footprints.first();
        EXPECT_EQ(f.body.turn[2], -90) << "models turn clockwise in the file";
        EXPECT_EQ(f.body.offset[2], 1.5);
        ASSERT_EQ(f.pads.size(), 2);
        EXPECT_EQ(f.pads[0].mask, 70000);
        EXPECT_EQ(f.pads[1].mask, 100000);
        EXPECT_EQ(f.pads[0].hole, (Hole{600000, 1200000, true}));
        ASSERT_EQ(f.courtyard.size(), 4);
        EXPECT_NEAR(roomOf(f).area() / 1e12, 32, 1e-6);
        ASSERT_EQ(f.prints.size(), 3) << "lines round the part are its courtyard, not a drawing";
        EXPECT_NEAR(std::get<PrintArc>(f.prints[0].shape).sweep, 180, 1e-6);
        EXPECT_EQ(std::get<PrintText>(f.prints[1].shape).text, "{reference}");
        EXPECT_EQ(std::get<PrintText>(f.prints[2].shape).text, "{reference} {value}");
        EXPECT_EQ(p.problems(), faultsOf(w) + electrical::faultsOf(*w.symbol) + faultsOf(f));
    }
    Design d;
    const auto folder = temp.filePath("library");
    makeLibrary(folder, "Test library");
    for (const auto& p : set) savePart(folder, p.whole);
    auto library = Library::read(folder);
    ASSERT_TRUE(library->find("Second"));
    auto saved = library->whole(*library->find("Second"));
    EXPECT_EQ(saved.part.fields, set.last().whole.part.fields);
    EXPECT_EQ(saved.models, set.last().whole.models);
    auto c = take(d, saved);
    EXPECT_EQ(c.reference, "S1");
    EXPECT_EQ(c.value, "Test contact");
    EXPECT_EQ(c.footprint, "Pair");
    EXPECT_EQ(d.models.value("Pair.STEP"), "model bytes");
}

TEST(BoardImportParts, CourtyardsOfArcsAndOpenOnes) {
    const auto one = [](const QByteArray& drawn) { return partsIn({{"a.board_mod", "(footprint A " + drawn + ")"}}).first(); };
    const auto line = [](const QByteArray& from, const QByteArray& to) {
        return "(fp_line (start " + from + ")(end " + to + ")(layer F.CrtYd)(width 0.05))";
    };
    const auto round = one("(fp_circle (center 1 2)(end 4 2)(layer F.CrtYd)(width 0.05))").whole.footprints.first();
    EXPECT_NEAR(roomOf(*round).area() / 1e12, 9 * std::numbers::pi, 0.02);
    EXPECT_TRUE(roomOf(*round).contains({1'000'000, -4'900'000}));
    // A slot, its ends a hundredth of a millimetre apart.
    const auto slot = one(line("-2 -1", "2 -1") + "(fp_arc (start 2 -1.008)(mid 3 0)(end 2 1)(layer F.CrtYd)(width 0.05))" + line("2 1", "-2 1") +
                          "(fp_arc (start -2 1)(mid -3 0)(end -2 -1)(layer F.CrtYd)(width 0.05))").whole.footprints.first();
    EXPECT_NEAR(roomOf(*slot).area() / 1e12, 8 + std::numbers::pi, 0.03);
    EXPECT_TRUE(slot->prints.isEmpty());
    const auto open = one(line("0 0", "5 0") + line("5 0", "5 5"));
    EXPECT_TRUE(open.whole.footprints.first()->courtyard.isEmpty());
    EXPECT_EQ(open.whole.footprints.first()->prints.size(), 2);
    EXPECT_EQ(open.omitted.size(), 1);
}

// As sites pack it: the same part for several programs, some with the same endings, and a file twice.
TEST(BoardImportParts, OtherFormatsInADownloadAreLeftOut) {
    QMap<QString, QByteArray> files{{"a/Pair.board_mod", data("contact.board_mod")}, {"b/Pair.board_mod", data("contact.board_mod")},
                                    {"b/set.board_sym", data("contact.board_sym")}, {"c/Pair.mod", "LIBRARY-MODULE-V1  text"}, {"d/Pair.sym", ""}};
    const auto set = partsIn(files);
    ASSERT_EQ(set.size(), 2);
    EXPECT_FALSE(set.first().whole.footprints.isEmpty());
    ASSERT_EQ(set.first().omitted.filter("Pair.mod, Pair.sym").size(), 1);
    try {
        partsIn({{"c/Pair.mod", "LIBRARY-MODULE-V1  text"}});
        ADD_FAILURE();
    } catch (const std::exception& e) {
        EXPECT_NE(QString::fromUtf8(e.what()).indexOf("Pair.mod"), -1);
    }
}

TEST(BoardImportParts, CommonAndIndividualUnits) {
    auto p = partsIn({{"multi.board_sym", R"((symbol Dual (pin_numbers hide)
      (symbol Dual_0_0 (rectangle (start -2 2)(end 2 -2))
         (pin power_in line (at 0 5.08 270)(length 2.54)(name V)(number 5)))
      (symbol Dual_1_1 (pin input inverted_clock (at -5.08 0 0)(length 2.54)(name A)(number 1))
         (arc (start 0 2)(mid 2 0)(end 0 -2)))
      (symbol Dual_1_2 (text "A" (at 0 0 0)))
      (symbol Dual_2_1 (pin open_collector line (at 0 -5.08 90)(length 2.54)(name B)(number 2))
         (bezier (pts (xy 0 0)(xy 1 1)(xy 2 1)(xy 3 0))))))"}})
                 .first();
    auto& u = p.whole.symbol->units;
    ASSERT_EQ(u.size(), 2);
    EXPECT_FALSE(u[0].pinNumbers);
    ASSERT_EQ(u[0].pins.size(), 2);
    EXPECT_EQ(u[0].pins[0].kind, electrical::PinKind::PowerInput);
    EXPECT_EQ(u[0].pins[1].shape, electrical::PinShape::InvertedClock);
    EXPECT_EQ(u[1].pins.last().side, electrical::Side::Bottom);
    EXPECT_EQ(u[1].pins.last().kind, electrical::PinKind::OpenCollector);
    EXPECT_EQ(u[0].iec.size(), 2);
    EXPECT_EQ(u[0].ansi.size(), 2);
    EXPECT_FALSE(p.omitted.empty());
}

TEST(BoardImportParts, PadAreasAndOlderDrawings) {
    auto p = partsIn({{"old.board_mod", R"((module Shapes (layer F.Cu)
      (pad 1 smd circle (at 0 0)(size 2 2)(layers F.Cu F.Paste)(solder_paste_margin -0.1))
      (pad 2 smd rect (at 4 1 90)(size 2 3)(layers B.Cu B.Mask B.Paste)(solder_paste_margin_ratio -0.1))
      (pad 3 smd oval (at 8 0)(size 2 4)(layers F.Cu))
      (pad 4 smd roundrect (at 12 0)(size 2 3)(roundrect_rratio 0.25)(layers F.Cu))
      (pad 5 smd trapezoid (at 16 0)(size 2 4)(rect_delta 1 0)(layers F.Cu))
      (pad 6 smd roundrect (at 20 0)(size 2 2)(chamfer_ratio 0.25)(chamfer top_left bottom_right)(layers F.Cu))
      (pad 7 smd custom (at 24 0)(size 1 1)(layers F.Cu)(options (anchor rect))
       (primitives (gr_poly (pts (xy 0 -0.5)(xy 2 -0.5)(xy 2 0.5)(xy 0 0.5))(width 0))))
      (pad "" np_thru_hole circle (at 28 0)(size 1 1)(drill 1)(layers *.Cu *.Mask))
      (pad 9 thru_hole rect (at 32 0)(size 2 2)(drill 0.5 (offset 0.25 0.1))(layers *.Cu))
      (fp_arc (start 1 0)(end 2 0)(angle 90)(layer F.SilkS)(width 0.15))
      (model test.stp (at (xyz 0.1 0 0)))))"}})
                 .first();
    auto& f = *p.whole.footprints.first();
    constexpr auto pi = std::numbers::pi;
    const double areas[]{pi, 6, 4 + pi, 5 + pi / 4, 8, 3.75, 2.5, 0, 4};
    ASSERT_EQ(f.pads.size(), std::size(areas));
    // Curved edges in Area use chords within 490 nm. Bound the lost area by
    // that strip round the curved part of the perimeter, plus rounding to nm.
    const double curved[]{2 * pi, 0, 2 * pi, pi, 0, 0, 0, 0, 0};
    for (int i = 0; i < f.pads.size(); ++i)
        EXPECT_NEAR(copperOf(f.pads[i]).area() / 1e12, areas[i], curved[i] * 0.00049 + 0.000001) << i;
    EXPECT_EQ(f.pads[0].paste, -100000);
    EXPECT_FALSE(f.pads[0].hasMask);
    EXPECT_EQ(f.pads[1].at, (Point{4000000, -1000000}));
    EXPECT_TRUE(f.pads[1].bottom);
    EXPECT_EQ(f.pads[1].angle, 90);
    EXPECT_EQ(copperOf(f.pads.last()).bounds().low, (Point{31250000, -1100000}));
    ASSERT_EQ(f.prints.size(), 2);
    EXPECT_NEAR(areaOf(f.prints[0]).area() / 1e12, 3.84, 0.0001);
    EXPECT_NEAR(std::get<PrintArc>(f.prints.last().shape).sweep, 90, 0.001);
    EXPECT_DOUBLE_EQ(f.body.offset[0], 2.54);
}

TEST(BoardImportParts, RejectDamagedOrAmbiguousInput) {
    for (const QByteArray& input :
         QList<QByteArray>{"(symbol", "(symbol X (extends Bad))", "(symbol X (extends X))",
                           "(board_symbol_lib (symbol A (extends B))(symbol B (extends A)))",
                           "(symbol X (pin input line (at 0 0 45)(number 1)(length 2)))",
                           "(symbol X (symbol X_99999_1))", "(module X (pad 1 smd oval (size -1 1)(at 0 0)))",
                           "(module X (pad 1 smd unknown (size 1 1)(at 0 0)))",
                           "(module X (fp_arc (start 0 0)(end 2 0)(width 1)))"}) {
        EXPECT_THROW(partsIn({{"bad.board_sym", input}}), std::exception) << input.toStdString();
    }
    EXPECT_THROW(partsIn({{"one.board_mod", "(module X)"}, {"two.board_mod", "(module X (descr other))"}}), std::exception);
    QTemporaryDir dir;
    auto path = dir.filePath("broken.zip");
    ASSERT_TRUE(doc::writeFileSafely(path, "bad bytes"));
    EXPECT_THROW(importParts({path}), std::exception);
}

TEST(BoardImportParts, UnnamedModelIsOnlySuggestedForOneFootprint) {
    QMap<QString, QByteArray> files{{"other.stp", "body"}, {"a.board_mod", "(module A)"}};
    auto one = partsIn(files);
    ASSERT_EQ(one.size(), 1);
    EXPECT_TRUE(one.first().whole.models.contains("other.stp"));
    EXPECT_FALSE(one.first().omitted.isEmpty());
    files.insert("b.board_mod", "(module B)");
    auto many = partsIn(files);
    ASSERT_EQ(many.size(), 2);
    for (const auto& p : many) {
        EXPECT_TRUE(p.whole.models.isEmpty());
        EXPECT_FALSE(p.omitted.isEmpty());
    }
}

TEST(BoardImportParts, ListLargeLibrary) {
    EXPECT_TRUE(bench::allSymbolsListed(symbolNames(bench::symbolLibraryText())));
}
} // namespace
} // namespace bl::board::read
