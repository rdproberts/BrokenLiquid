#include "bench/LayoutFixture.h"
#include "board/LayoutEdit.h"
#include "board/LayoutScene.h"
#include "board/Marks.h"
#include "board/Parts.h"
#include "kernel/Fonts.h"

#include <QFile>
#include <QTemporaryDir>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <numbers>

namespace bl::board {
namespace {
constexpr auto mm = planar::kPerMm;

TEST(BoardMarks, AlphabetAndStrokeWidth) {
    QString letters;
    for (ushort c = 33; c <= 126; ++c)
        letters.append(QChar(c));
    for (ushort c = 0xa1; c <= 0x17f; ++c)
        letters.append(QChar(c));
    letters += QStringLiteral("ΑΒΓΔΕΖΗΘΙΚΛΜΝΞΟΠΡΣΤΥΦΧΨΩ άέήώϋϊ ΑΒΓДЖЗИКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮЯЄІЇҐЋЉЊЂЏ µΩ°±→");
    letters += letters.toLower() + QStringLiteral("ς șț ẞ");
    for (const auto c : letters) {
        if (c.isSpace())
            continue;
        SCOPED_TRACE(QString(c).toStdString());
        const PrintText t{{}, QString(c), mm, 150'000, 0, kPen};
        const auto lines = lettering(t, false);
        ASSERT_FALSE(lines.empty());
        for (const auto& line : lines)
            EXPECT_EQ(line.width, 150'000);
        const auto ink = textInk(t, false);
        ASSERT_FALSE(ink.empty());
        const auto box = ink.bounds();
        EXPECT_GE(box.high.x - box.low.x, 149'000);
        EXPECT_LE(box.high.x - box.low.x, 2 * mm);
        EXPECT_GE(box.high.y - box.low.y, 149'000);
    }
}

TEST(BoardMarks, BottomMirrorsBeforeEachTurn) {
    const auto families = kernel::fontFamilies();
    ASSERT_FALSE(families.empty());
    for (const auto& font : {kPen, QString::fromStdString(families.front())}) {
        const Point at{8 * mm, 4 * mm};
        PrintText t{at, "F", 2 * mm, 180'000, 0, font};
        const auto ink = textInk(t, false);
        ASSERT_FALSE(ink.empty());
        for (bool bottom : {false, true})
            for (int i = 0; i < 4; ++i) {
                t.angle = i * 90;
                const auto turned = textInk(t, bottom);
                auto rings = ink.rings();
                for (auto& ring : rings)
                    for (auto& p : ring) {
                        p = p - at;
                        if (bottom)
                            p.x = -p.x;
                        p = at + planar::turned(p, t.angle);
                    }
                EXPECT_LT(turned.exclusiveOr(planar::Area::clean(rings)).area(), ink.area() * .001);
            }
    }
}

TEST(BoardMarks, LogosKeepScaleHolesAndThinStrokes) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const auto read = [&](QString name, QByteArray content) {
        QFile file(dir.filePath(name));
        if (!file.open(QIODevice::WriteOnly))
            throw std::runtime_error("Cannot write logo");
        file.write(content);
        file.close();
        return readLogo(file.fileName(), {LayerKind::Silkscreen, true}, {}, 10 * mm, 23, 2 * mm);
    };
    auto svg = read(
        "ring.svg",
        R"(<svg xmlns="http://www.w3.org/2000/svg" width="10mm" height="10mm" viewBox="0 0 10 10"><circle cx="5" cy="5" r="5"/><circle cx="5" cy="5" r="4"/></svg>)");
    auto dxf = read("ring.dxf", "0\nSECTION\n2\nENTITIES\n0\nCIRCLE\n8\n0\n10\n0\n20\n0\n40\n5\n0\nCIRCLE\n8"
                                "\n0\n10\n0\n20\n0\n40\n4\n0\nENDSEC\n0\nEOF\n");
    for (const auto& logo : {svg, dxf}) {
        const auto ink = areaOf(logo.print);
        EXPECT_NEAR(ink.area() / 1e12, 9 * std::numbers::pi, 9 * std::numbers::pi * .005);
        EXPECT_FALSE(ink.contains({}));
        EXPECT_NEAR(logo.thinnest, mm, 20000);
        EXPECT_FALSE(logo.warning.isEmpty());
    }
    auto bitmap = read("bar.pbm", "P1\n5 2\n1 1 1 1 1\n1 0 0 0 0\n");
    EXPECT_NEAR(areaOf(bitmap.print).area() / 1e12, 24., .12);
    auto mixed = read("mixed.pbm", "P1\n10 7\n1 1 1 1 1 1 1 1 1 1\n0 0 0 0 0 0 0 0 0 0\n"
                                   "1 1 1 1 1 1 1 1 1 1\n1 1 1 1 1 1 1 1 1 1\n1 1 1 1 1 1 1 1 1 1\n"
                                   "1 1 1 1 1 1 1 1 1 1\n1 1 1 1 1 1 1 1 1 1\n");
    EXPECT_NEAR(mixed.thinnest, mm, 20000);
    EXPECT_FALSE(mixed.warning.isEmpty());
}

TEST(BoardMarks, NegativeMarksCanBePickedBeforeFilling) {
    Design d;
    const auto id = putMark(d, {{LayerKind::Copper}, PrintText{{}, "H", mm, 150'000, 0, kPen}}, true);
    LayoutScene scene;
    scene.follow(d);
    EXPECT_EQ(scene.kindOf(id), LayoutKind::Drawing);
}

planar::Bounds boundsOf(const QString& words, const QString& font = kPen) {
    return textInk({{}, words, 6 * mm, 2, 0, font}, false).bounds();
}

TEST(BoardMarks, AccentsStandOnTheirLetter) {
    // Six units are a capital; a small letter without a stem is four high.
    for (const auto& [letter, top] : {std::pair(u'e', 4), {u'a', 4}, {u'E', 6}, {u'O', 6}}) {
        const QString accented = QString(QString(QChar(letter)) + QChar(0x301)).normalized(QString::NormalizationForm_C);
        ASSERT_EQ(accented.size(), 1);
        const auto box = boundsOf(accented);
        EXPECT_NEAR(box.high.y, (top + 2 - 3) * mm, 10) << accented.toStdString();
    }
    // The accent takes the place of the dot.
    EXPECT_EQ(lettering({{}, QStringLiteral("\u00ED"), 6 * mm, mm, 0, kPen}, false).size(), lettering({{}, "i", 6 * mm, mm, 0, kPen}, false).size());
    EXPECT_LT(boundsOf(QStringLiteral("\u00F8")).high.y, 2 * mm);
}

TEST(BoardMarks, ATextWithoutAFontIsPrintedWithThePen) {
    EXPECT_EQ(textInk({{}, "R1", mm, 150'000, 0, {}}, false), textInk({{}, "R1", mm, 150'000, 0, kPen}, false));
}

TEST(BoardMarks, TablesHaveColumnsUnderEachOther) {
    Design d;
    d.layout.stack.copper = {35'000, 18'000, 18'000, 35'000};
    d.layout.vias.put({.id = QUuid::createUuid(), .size = 600'000, .hole = 300'000});
    for (const char* field : {"{layers}", "{drills}"}) {
        const Print shown = filledIn(d, {{LayerKind::Notes}, PrintText{{}, field, mm, 150'000, 0, kPen}});
        const QStringList lines = std::get<PrintText>(shown.shape).displayed.split('\n');
        ASSERT_GE(lines.size(), 2);
        for (const QString& line : lines) EXPECT_EQ(line.size(), lines.front().size()) << line.toStdString();
    }
}

TEST(BoardMarks, ALogoIsMovedAndChangesSides) {
    Design d;
    const QUuid id = putMark(d, {{LayerKind::Silkscreen}, PrintArea{{{0, 0}, {4 * mm, 0}, {0, 2 * mm}}}});
    const auto set = [&](const char* key, const QVariant& to) { return setProperty(d, {id}, QLatin1String(key), to); };
    ASSERT_TRUE(set("at.x", QVariant::fromValue<qint64>(12 * mm)));
    const auto outline = [&] { return std::get<PrintArea>(d.layout.drawings.find(id)->print.shape).outline; };
    EXPECT_EQ(outline(), (QList<Point>{{10 * mm, 0}, {14 * mm, 0}, {10 * mm, 2 * mm}}));
    ASSERT_TRUE(set("layer", QStringLiteral("bottom-silkscreen")));
    EXPECT_EQ(outline(), (QList<Point>{{14 * mm, 0}, {10 * mm, 0}, {14 * mm, 2 * mm}}));
    ASSERT_TRUE(set("layer", QStringLiteral("bottom-copper")));
    ASSERT_TRUE(set("negative", true));
    EXPECT_FALSE(set("layer", QStringLiteral("top-silkscreen"))) << "what is cut out of copper stays on copper";
}

// However many pieces a logo has: 900 dots of 6 pixels, a tenth of a millimetre each.
TEST(BoardMarks, ALogoOfManyPieces) {
    QTemporaryDir folder;
    const QString file = folder.filePath(QStringLiteral("dots.pbm"));
    {
        QFile out(file);
        ASSERT_TRUE(out.open(QIODevice::WriteOnly));
        out.write("P1\n600 600\n");
        for (int y = 0; y < 600; ++y) {
            QByteArray row(600, '0');
            for (int x = 0; x < 600; ++x) {
                if (x % 20 >= 7 && x % 20 < 13 && y % 20 >= 7 && y % 20 < 13) row[x] = '1';
            }
            out.write(row + '\n');
        }
    }
    const Logo logo = readLogo(file, {LayerKind::Silkscreen}, {}, 58'600'000, 0.0, 150'000);
    EXPECT_EQ(areaOf(logo.print).rings().size(), 900u);
    EXPECT_NEAR(planar::toMm(logo.thinnest), 0.6, 0.02);
    EXPECT_TRUE(logo.warning.isEmpty()) << logo.warning.toStdString();
}

// The labels lie on no pad, on no other label, and none on a part that is not theirs.
void expectInOrder(const Design& d, const QStringList& without) {
    const Parts parts(d);
    std::vector<planar::Bounds> used[2];
    for (const Placement& p : d.layout.placements) {
        for (const PlacedPad& pad : parts.pads(p)) {
            for (const bool bottom : {false, true}) {
                if (pad.pad.hole || pad.pad.bottom == bottom) used[bottom].push_back(copperOf(pad.pad).bounds());
            }
        }
    }
    for (const Placement& p : d.layout.placements) {
        if (without.contains(p.taken->reference)) continue;
        for (const Print& print : parts.prints(p)) {
            const auto* text = std::get_if<PrintText>(&print.shape);
            if (!text) continue;
            EXPECT_DOUBLE_EQ(text->angle, 0.0);
            const auto box = areaOf(print).bounds();
            auto& obstacles = used[print.layer.bottom];
            for (const auto& b : obstacles) {
                ASSERT_TRUE(box.low.x > b.high.x || box.low.y > b.high.y || box.high.x < b.low.x || box.high.y < b.low.y) << p.taken->reference.toStdString();
            }
            obstacles.push_back(box);
        }
    }
}

TEST(BoardMarks, LabelsOfTwoHundredParts) {
    Design d = bench::boardOf(200);
    const ArrangedLabels done = arrangeLabels(d, {.height = 800'000, .width = 120'000});
    EXPECT_EQ(done.placed, 2 * d.layout.placements.size());
    EXPECT_TRUE(done.without.isEmpty()) << done.without.join(' ').toStdString();
    expectInOrder(d, done.without);
    EXPECT_EQ(layoutFrom(toJson(d.layout)), d.layout);
    // Doing it again changes nothing.
    const Layout once = d.layout;
    arrangeLabels(d, {.height = 800'000, .width = 120'000});
    EXPECT_EQ(d.layout, once);
}

TEST(BoardMarks, OnlySomeLabels) {
    Design d = bench::boardOf(20);
    const Layout before = d.layout;
    const Placement first = *d.layout.placements.begin();
    d.layout.placements.edit(first.id, [](Placement& p) { p.locked = true; });
    EXPECT_EQ(arrangeLabels(d, {}, {first.id}).placed, 0) << "a locked part keeps its labels";
    d.layout = before;
    EXPECT_EQ(arrangeLabels(d, {.values = false}, {first.id}).placed, 1);
    LayoutChange changed = changesBetween([&] { Design was = d; was.layout = before; return was; }(), d);
    EXPECT_EQ(changed.placements, std::vector{first.id});
}
} // namespace
} // namespace bl::board
