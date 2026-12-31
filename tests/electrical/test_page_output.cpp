// Where signals go on, and the pages as files: marks, links, bookmarks, texts, colours and time.

#include "bench/Fonts.h"
#include "bench/OutputFixture.h"
#include "board/BoardDocument.h"
#include "board/DesignFile.h"
#include "board/PageLook.h"
#include "board/PageMarks.h"
#include "core/Settings.h"
#include "drawing/Output.h"
#include "tests/PdfReader.h"
#include "tests/TimeLimits.h"
#include "ui/board/PageJumps.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <random>
#include <set>

using namespace bl;
using namespace bl::board;
using bench::NetPage;
using bench::on;
using test::PdfReader;

namespace {

constexpr double kPoints = 72.0 / 25.4;

QByteArray bytesOf(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// "SDA: /2.E2 +1 | CS: /3.B5" for the marks of a page, in the order of its names.
std::string marksOf(const Design& design, int page) {
    QStringList out;
    QUuid last;
    for (const PageMark& mark : SignalPlaces(design).marksOn(page)) {
        const Page& on = design.circuit.pages.at(page);
        const auto label = std::ranges::find(on.labels, mark.owner, &electrical::Label::id);
        const auto box = std::ranges::find(on.uses, mark.owner, &electrical::BlockUse::id);
        if (mark.owner != last) {
            out << (label != on.labels.end() ? label->text : box->name) + ":";
        }
        out.last() += " " + mark.text.text;
        last = mark.owner;
    }
    return out.join(" | ").toStdString();
}

// The field of a place on an A3 page lying flat, as its border is ruled: eight columns share the 420 mm of the paper (52.5 each), six
// rows the 297 mm (49.5 each), the numbers from the left and the letters from the top.
std::string fieldOnA3(double x, double y) {
    const int column = static_cast<int>(std::floor(x / 52.5)) + 1;
    const int row = 6 - static_cast<int>(std::floor(y / 49.5));
    return std::string(1, static_cast<char>('A' + row - 1)) + std::to_string(column);
}

void golden(const char* name, const drawing::Display& sheet, const drawing::ColorOf& color = {}) {
    const QByteArray svg = drawing::svgOf(sheet, "Page 2", color);
    QFile file(QStringLiteral(BL_GOLDEN "/") + QLatin1String(name));
    if (qEnvironmentVariableIsSet("BL_UPDATE_GOLDEN")) {
        ASSERT_TRUE(file.open(QIODevice::WriteOnly));
        file.write(svg);
        drawing::imageOf(sheet, 150, color).save(QStringLiteral(BL_GOLDEN "/../../build/") + QString(name).replace("svg", "png"));
        return;
    }
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    EXPECT_TRUE(file.readAll().replace("\r", "") == svg) << name << " has changed: look at it, then set BL_UPDATE_GOLDEN";
}

} // namespace

TEST(DrawingZones, OfTheStandardBorders) {
    const auto field = [](drawing::DraftingStandard standard, double width, double height, double x, double y) {
        return drawing::Zones(drawing::standardFormat(standard, width, height, true)).at({x, y}).toStdString();
    };
    using drawing::DraftingStandard;
    // Around the middle of an A3 page four fields meet: rows C and D, columns 4 and 5.
    EXPECT_EQ(field(DraftingStandard::Iso, 420, 297, 209, 149.5), "C4");
    EXPECT_EQ(field(DraftingStandard::Iso, 420, 297, 211, 149.5), "C5");
    EXPECT_EQ(field(DraftingStandard::Iso, 420, 297, 209, 147.5), "D4");
    EXPECT_EQ(field(DraftingStandard::Iso, 420, 297, 211, 147.5), "D5");
    EXPECT_EQ(field(DraftingStandard::Iso, 420, 297, 25, 280), "A1"); // the corners; no letter I
    EXPECT_EQ(field(DraftingStandard::Iso, 420, 297, 400, 15), "F8");
    std::mt19937 random(7);
    const drawing::Zones a3(drawing::standardFormat(DraftingStandard::Iso, 420, 297, true));
    for (int i = 0; i < 2000; ++i) {
        const double x = 20.0 + random() % 3900 / 10.0 + 0.05, y = 10.0 + random() % 2770 / 10.0 + 0.05;
        ASSERT_EQ(a3.at({x, y}).toStdString(), fieldOnA3(x, y)) << x << ", " << y;
    }
    // Upright: 297 across is six columns, 420 up is eight rows.
    EXPECT_EQ(field(DraftingStandard::Iso, 297, 420, 280, 15), "H6");
    // The American border is lettered from the top left too (eight columns of 53.975 mm, six rows of 46.57 mm): what stands on the paper
    // is what counts, not that the American standard would begin at the lower right.
    EXPECT_EQ(field(DraftingStandard::Ansi, 431.8, 279.4, 420, 15), "F8");
    EXPECT_EQ(field(DraftingStandard::Ansi, 431.8, 279.4, 20, 270), "A1");
    EXPECT_EQ(field(DraftingStandard::Ansi, 431.8, 279.4, 109, 139), "D3");
}

// Borders of somebody's own: letters across and numbers up, unequal fields, more on the sheet than the fields, and none at all.
TEST(DrawingZones, OfOtherBorders) {
    drawing::SheetFormat format;
    format.area.add(drawing::P2{10, 10});
    format.area.add(drawing::P2{190, 90});
    EXPECT_TRUE(drawing::Zones(format).empty());
    EXPECT_EQ(drawing::Zones(format).at({50, 50}), "");
    const auto text = [&](double x, double y, const char* what) {
        format.texts.push_back({.at = {x, y}, .text = what, .height = 2.5, .align = drawing::TextAlign::Centre});
    };
    text(30, 4, "A"), text(80, 4, "B"), text(150, 4, "C");
    text(5, 30, "1"), text(5, 70, "2");
    text(100, 95, "Property of the workshop"); // stands outside too
    text(60, 50, "D");                         // inside: part of the drawing
    format.lines.push_back({.a = {40, 0}, .b = {40, 10}});  // the ticks: A ends at 40, B at 120
    format.lines.push_back({.a = {120, 0}, .b = {120, 10}});
    format.lines.push_back({.a = {55, 10}, .b = {55, 30}}); // of a table
    const drawing::Zones zones(format);
    EXPECT_FALSE(zones.empty());
    EXPECT_EQ(zones.at({39, 20}), "A1");
    EXPECT_EQ(zones.at({41, 20}), "B1");
    EXPECT_EQ(zones.at({119, 60}), "B2"); // without a tick the row ends half way, at 50
    EXPECT_EQ(zones.at({121, 49}), "C1");
    EXPECT_EQ(zones.at({500, -3}), "C1"); // outside: the nearest
}

namespace {

// Two places: on(30, 30) is (76.2, 76.2) mm: the second column from 60 to 110, the fifth row from 98.5 down to 48.5: E2. on(90, 79)
// is (228.6, 200.7) mm: the fifth column, and the second row: B5.
const Point kLow = on(30, 30), kHigh = on(90, 79);

NetPage fivePages() {
    NetPage n;
    for (int page = 0; page < 5; ++page) {
        if (page > 0) {
            n.next(QString("Sheet %1").arg(page + 1));
        }
        n.part("resistor", QString("R%1").arg(page + 1), on(60, 30));
        n.part("resistor", QString("R%1").arg(page + 11), on(120, 79));
        n.wire({kLow, n.pin(QString("R%1.1").arg(page + 1))});
        n.wire({kHigh, n.pin(QString("R%1.1").arg(page + 11))});
    }
    const auto label = [&](int page, const char* text, Point at, bool onPage = false) {
        n.number = page - 1;
        n.label(text, at, onPage);
    };
    // SDA is on 1, 2, 3 and 5, CS on 3 and 4, and there is an SDA of page 4 alone.
    label(1, "SDA", kLow), label(2, "SDA", kHigh), label(3, "SDA", kLow), label(5, "SDA", kHigh);
    label(4, "SDA", kHigh, true);
    label(3, "CS", kHigh), label(4, "CS", kLow);
    label(1, "ALONE", kHigh);
    n.number = 0;
    settle(n.design);
    return n;
}

} // namespace

TEST(BoardPageMarks, ThePageBeforeAndTheOneAfter) {
    const Design d = fivePages().design;
    EXPECT_EQ(marksOf(d, 0), "SDA: /2.B5 +2"); // the first: on to 2, and there are two more
    EXPECT_EQ(marksOf(d, 1), "SDA: /1.E2 /3.E2 +1");
    EXPECT_EQ(marksOf(d, 2), "SDA: /2.B5 /5.B5 +1 | CS: /4.E2");
    EXPECT_EQ(marksOf(d, 3), "CS: /3.B5");     // its SDA stays on the page
    EXPECT_EQ(marksOf(d, 4), "SDA: /3.E2 +2"); // the last
}

TEST(BoardPageMarks, FollowWhatIsDoneToThePages) {
    BoardDocument document("Marks", fivePages().design);
    const auto marks = [&](int page) { return marksOf(document.design(), page); };
    const auto change = [&](const std::function<void(Design&)>& how) {
        return document.transact("Change", [&](Design& d) {
            how(d);
            return true;
        });
    };
    // The third page goes to the front: 3 1 2 4 5.
    ASSERT_TRUE(change([](Design& d) { movePage(d.circuit, d.circuit.pages.at(2).id, 0); }));
    EXPECT_EQ(marks(0), "SDA: /2.E2 +2 | CS: /4.E2");
    EXPECT_EQ(marks(3), "CS: /1.B5");
    document.undo();
    EXPECT_EQ(marks(2), "SDA: /2.B5 /5.B5 +1 | CS: /4.E2");
    document.redo();
    EXPECT_EQ(marks(3), "CS: /1.B5");
    document.undo();

    // A page is taken out.
    ASSERT_TRUE(change([](Design& d) { deletePage(d.circuit, d.circuit.pages.at(1).id); }));
    EXPECT_EQ(marks(0), "SDA: /2.E2 +1");
    document.undo();

    // Another name for a page changes nothing: marks go by the number, which the title block says.
    ASSERT_TRUE(change([](Design& d) { d.circuit.pages[1].name = "Power"; }));
    EXPECT_EQ(marks(0), "SDA: /2.B5 +2");

    // Page 2 on A2, 594 by 420 mm: the middle is at (297, 210), so (228.6, 200.7) is in the second column left of it, of twelve (5), and
    // in the first row under it, of eight (E).
    ASSERT_TRUE(change([](Design& d) { d.circuit.pages[1].paper = drawing::Paper::A2; }));
    EXPECT_EQ(marks(0), "SDA: /2.E5 +2");
    // A4 has no fields.
    ASSERT_TRUE(change([](Design& d) { d.circuit.pages[1].paper = drawing::Paper::A4; }));
    EXPECT_EQ(marks(0), "SDA: /2 +2");
    document.undo(), document.undo();

    // The name itself moves, gets another text, or holds for its page alone.
    ASSERT_TRUE(change([](Design& d) { d.circuit.pages[1].labels[0].at = kLow; }));
    EXPECT_EQ(marks(0), "SDA: /2.E2 +2");
    ASSERT_TRUE(change([](Design& d) { d.circuit.pages[1].labels[0].onPage = true; }));
    EXPECT_EQ(marks(0), "SDA: /3.E2 +1");
    EXPECT_EQ(marks(1), "");

    // They are not in the file, and there again when it is read.
    const QByteArray text = plainTextOf(document.design());
    EXPECT_FALSE(text.contains("/3.E2"));
    const auto back = designFrom(text);
    ASSERT_TRUE(back);
    EXPECT_EQ(marksOf(*back, 0), "SDA: /3.E2 +1");
}

TEST(BoardPageMarks, BusesSuppliesAndBlocks) {
    NetPage n;
    n.bus({on(30, 30), on(30, 40)});
    n.label("D[0..7]", kLow);
    n.label("D3", on(40, 60)); // the bus has the mark
    n.supply("GND", on(20, 20), "ground");
    n.next("Page 2");
    n.label("D3", kHigh); // one signal of it goes on here
    n.supply("GND", on(20, 20), "ground");
    n.next("Filter");
    const Block block{QUuid::createUuid(), "Filter"};
    n.design.circuit.blocks.append(block);
    n.page().block = block.id;
    n.label("OUT", kLow);
    n.page().labels.last().port = true;
    n.label("D3", kHigh); // another D3: names of a block stay in it
    n.next("Filter 2");
    n.page().block = block.id;
    n.label("OUT", kHigh);
    n.number = 1;
    n.page().uses.append({QUuid::createUuid(), block.id, "Left", on(26, 25), on(14, 10), {{"OUT", on(4, 5)}}}); // its pin is at kLow
    settle(n.design);
    EXPECT_EQ(marksOf(n.design, 0), "D[0..7]: /2.B5");
    EXPECT_EQ(marksOf(n.design, 1), "D3: /1.E2 | Left: /3 +1"); // the box: two pages, from the third
    EXPECT_EQ(marksOf(n.design, 2), "OUT: /2.E2 /4.B5"); // the port: the box it comes out of first, then the other page of the block
    EXPECT_EQ(marksOf(n.design, 3), "OUT: /3.E2");
}

// As a person who double-clicks: from each mark there and back again to the name one came from.
TEST(BoardPageMarks, ThereAndBackAgain) {
    std::mt19937 random(3);
    const auto pick = [&](int below) { return static_cast<int>(random() % static_cast<unsigned>(below)); };
    int jumps = 0;
    for (int seed = 0; seed < 30; ++seed) {
        NetPage n;
        for (int page = 0; page < 6; ++page) {
            if (page > 0) {
                n.next(QString("Page %1").arg(page + 1));
            }
            for (int i = 0; i < 8; ++i) {
                n.label(QString("S%1").arg(pick(6)), on(10 + 18 * i, 20 + 8 * pick(10)), pick(5) == 0); // also twice on a page
            }
        }
        const Block block{QUuid::createUuid(), "Filter"};
        n.design.circuit.blocks.append(block);
        for (const int page : {4, 5}) {
            n.design.circuit.pages[page].block = block.id;
        }
        for (electrical::Label& l : n.design.circuit.pages[4].labels) {
            l.port = l.text == "S1" || l.text == "S2";
        }
        n.number = pick(4);
        n.page().uses.append({QUuid::createUuid(), block.id, "Left", on(60, 5), on(20, 10), {{"S1", on(0, 5)}, {"S2", on(20, 5)}}});
        settle(n.design);
        const SignalPlaces places(n.design);
        for (int page = 0; page < 6; ++page) {
            for (const PageMark& mark : places.marksOn(page)) {
                ui::PageJumps eyes;
                eyes.setMarks(places.marksOn(page));
                const PageMark* seen = eyes.markAt(mark.text.box().middle());
                ASSERT_TRUE(seen);
                if (seen->owner != mark.owner || seen->text.text != mark.text.text) {
                    continue; // names thrown at random lie over each other
                }
                const auto there = eyes.at(n.design, page, mark.text.box().middle());
                ASSERT_TRUE(there);
                ASSERT_EQ(there->to.has_value(), mark.to.has_value());
                if (!there->to || there->to->item.isNull()) {
                    continue;
                }
                eyes.went(n.design.circuit.pages.at(page).id, *there);
                eyes.setMarks(places.marksOn(there->to->page));
                bool back = false;
                for (const PageMark& other : eyes.marks()) {
                    if (const auto again = other.owner == there->to->item ? eyes.at(n.design, there->to->page, other.text.box().middle()) : std::nullopt; again && again->to) {
                        back |= again->to->page == page && again->to->item == mark.owner;
                    }
                }
                EXPECT_TRUE(back) << "seed " << seed << ", page " << page + 1 << ", " << mark.text.text.toStdString();
                ++jumps;
            }
        }
    }
    EXPECT_GT(jumps, 300);
}

TEST(BoardPageOutput, PagesAsPeopleWriteThem) {
    const auto pages = [](const char* text, int count = 6) {
        QString error;
        QStringList all;
        for (const int page : pagesFrom(text, count, &error)) {
            all << QString::number(page);
        }
        return (error.isEmpty() ? all.join(' ') : error).toStdString();
    };
    EXPECT_EQ(pages(""), "0 1 2 3 4 5");
    EXPECT_EQ(pages("1-3, 5"), "0 1 2 4");
    EXPECT_EQ(pages(" 5,1 , 1-2 "), "4 0 1"); // in this order, each once
    EXPECT_EQ(pages("7"), "There are pages 1 to 6.");
    EXPECT_EQ(pages("0"), "There are pages 1 to 6.");
    EXPECT_EQ(pages("2", 1), "There is one page only.");
    for (const char* wrong : {"3-1", "a", "1-", "1-2-3", "-4", "1.5"}) {
        EXPECT_TRUE(QString::fromStdString(pages(wrong)).contains("Write them as 1-3, 5.")) << wrong << ": " << pages(wrong);
    }
}

namespace {

// A text of a page whose base line starts in the area of the link, or on its edge.
QString textUnder(const std::vector<PdfReader::Text>& texts, const QRectF& area) {
    for (const PdfReader::Text& t : texts) {
        if (area.adjusted(-0.1, -0.1, 0.1, 0.1).contains(t.at)) {
            return t.text;
        }
    }
    return {};
}
// The references in "R1, R2, R5," and texts of one word, with the places where they begin; `high` is the capitals, all in points.
std::vector<PdfReader::Text> wordsOf(const std::vector<PdfReader::Text>& texts, double high) {
    std::vector<PdfReader::Text> out;
    for (const PdfReader::Text& t : texts) {
        for (qsizetype from = 0; from < t.text.size();) {
            const qsizetype comma = t.text.indexOf(u',', from), to = comma < 0 ? t.text.size() : comma;
            out.push_back({t.text.sliced(from, to - from), t.at + QPointF(drawing::textWidth(t.text.first(from), high), 0.0)});
            from = to + 2;
        }
    }
    return out;
}
QString wordIn(const std::vector<PdfReader::Text>& texts, const QRectF& area) { // 1.28 capitals high, 0.28 of it under the line
    const double high = area.height() / 1.28;
    for (const PdfReader::Text& word : wordsOf(texts, high)) {
        if (std::abs(word.at.x() - area.x()) < 0.5 && std::abs(word.at.y() - area.y() - 0.28 * high) < 0.5) {
            return word.text;
        }
    }
    return {};
}
// The place on the page that is meant, in mm, from the corner of what a reader shows: 40 mm beside it and 30 mm above.
drawing::P2 meant(const PdfReader::Place& to) { return {to.corner.x() / kPoints + 40.0, to.corner.y() / kPoints - 30.0}; }

} // namespace

// Every link of the file is read back: it lies on a text, and where it leads there is what the text says.
TEST(BoardPageOutput, LinksLeadWhereTheirTextSays) {
    bench::needFonts();
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    Design design = bench::pagesDesign(8);
    const QString path = folder.filePath("pages.pdf");
    QString error;
    ASSERT_EQ(exportPages(design, "Pages", path, {}, &error).size(), 1) << error.toStdString();
    const PdfReader pdf(bytesOf(path));
    ASSERT_EQ(pdf.pageCount(), design.circuit.pages.size());
    int marks = 0, references = 0, listed = 0;
    for (int page = 0; page < pdf.pageCount(); ++page) {
        const auto texts = pdf.texts(page);
        for (const PdfReader::Link& link : pdf.links(page)) {
            const QString text = page < 8 ? textUnder(texts, link.area) : wordIn(texts, link.area);
            ASSERT_FALSE(text.isEmpty()) << "page " << page + 1 << ", " << link.area.x() / kPoints << ", " << link.area.y() / kPoints;
            const auto there = pdf.texts(link.to.page);
            const drawing::P2 at = meant(link.to);
            const auto near = [&](const QString& wanted, double within) {
                return std::ranges::any_of(there, [&](const PdfReader::Text& t) {
                    return t.text == wanted && std::hypot(t.at.x() / kPoints - at.x, t.at.y() / kPoints - at.y) < within;
                });
            };
            if (text.startsWith('/')) { // "/3.B4": page 3, a name in the field B4 that stands beside this mark too
                const QStringList parts = text.mid(1).split('.');
                ASSERT_EQ(parts.size(), 2) << text.toStdString();
                EXPECT_EQ(parts[0].toInt(), link.to.page + 1);
                EXPECT_EQ(parts[1].toStdString(), fieldOnA3(at.x, at.y));
                bool same = false;
                for (const PdfReader::Text& own : texts) {
                    const QPointF off = (link.area.topLeft() - own.at) / kPoints; // the mark follows the name, which may read upwards
                    const bool follows = (off.x() > 0 && off.x() < 30 && std::abs(off.y()) < 3) || (off.y() > 0 && off.y() < 30 && std::abs(off.x()) < 3);
                    same = same || (follows && !own.text.startsWith('/') && near(own.text, 4.0));
                }
                EXPECT_TRUE(same) << "page " << page + 1 << ": " << text.toStdString() << " at " << link.area.x() / kPoints << ", " << link.area.y() / kPoints;
                ++marks;
            } else if (page < 8) { // a reference at a symbol: the next piece of it ("U1000B"), or its row in the parts list
                const bool gate = text.startsWith("U100");
                EXPECT_EQ(link.to.page < 8, gate) << text.toStdString();
                if (gate) { // "U1000B": from A to B, C, D and round to A
                    const QChar next = text.back() == 'D' ? QChar('A') : QChar(text.back().unicode() + 1);
                    EXPECT_NE(link.to.page, page);
                    EXPECT_TRUE(near(text.chopped(1) + next, 20.0)) << text.toStdString();
                } else { // the word in the list, whose capitals are 2.5 mm high, with 40 mm beside and 30 mm above it, or up to the paper's edge
                    const double height = pdf.pageSize(link.to.page).height();
                    EXPECT_TRUE(std::ranges::any_of(wordsOf(there, 2.5 * kPoints), [&](const PdfReader::Text& word) {
                        const QPointF corner(std::max(0.0, word.at.x() - 40.0 * kPoints), std::min(height, word.at.y() + 32.5 * kPoints));
                        return word.text == text && std::hypot(corner.x() - link.to.corner.x(), corner.y() - link.to.corner.y()) < 1.0;
                    })) << text.toStdString();
                }
                ++references;
            } else { // the list: from a reference to its symbol
                ASSERT_LT(link.to.page, 8);
                EXPECT_TRUE(near(text.startsWith("U100") ? text + 'A' : text, 30.0)) << text.toStdString();
                ++listed;
            }
        }
    }
    EXPECT_GT(marks, 40);
    EXPECT_EQ(references, 8 * 11); // four chips, six resistors and a gate on each page
    EXPECT_EQ(listed, 8 * 10 + 2); // each component once
}

TEST(BoardPageOutput, ReferencesOfTheListLeadToTheirSymbols) {
    bench::needFonts();
    QTemporaryDir folder;
    const Design design = bench::pagesDesign(3);
    const QString path = folder.filePath("list.pdf");
    ASSERT_EQ(exportPages(design, "List", path, {}, nullptr).size(), 1);
    const PdfReader pdf(bytesOf(path));
    // Each component is drawn once here but for the gates: a link from the list to each symbol, and no two to one.
    std::multiset<std::pair<int, std::pair<int, int>>> places;
    for (int page = 3; page < pdf.pageCount(); ++page) {
        for (const PdfReader::Link& link : pdf.links(page)) {
            const drawing::P2 at = meant(link.to);
            places.insert({link.to.page, {static_cast<int>(std::lround(at.x * 10)), static_cast<int>(std::lround(at.y * 10))}});
        }
    }
    int found = 0;
    QSet<QUuid> seen;
    for (int page = 0; page < 3; ++page) {
        for (const electrical::PlacedSymbol& s : design.circuit.pages.at(page).symbols) {
            if (!seen.contains(s.part)) {
                seen.insert(s.part);
                const std::pair<int, std::pair<int, int>> own{page, {static_cast<int>(std::lround(planar::toMm(s.pose.at.x) * 10)), static_cast<int>(std::lround(planar::toMm(s.pose.at.y) * 10))}};
                EXPECT_EQ(places.count(own), 1) << component(design.circuit, s.part)->reference.toStdString();
                ++found;
            }
        }
    }
    EXPECT_EQ(static_cast<int>(places.size()), found);
}

TEST(BoardPageOutput, BlocksAndPortsAreLinked) {
    bench::needFonts();
    QTemporaryDir folder;
    NetPage n;
    n.part("resistor", "R1", on(60, 60));
    n.next("Ä first; (Filter)"); // brackets, a letter that is not English, and the page of a block
    const Block block{QUuid::createUuid(), "Filter"};
    n.design.circuit.blocks.append(block);
    n.page().block = block.id;
    n.part("resistor", "R2", on(80, 60));
    n.label("OUT", on(70, 70));
    n.page().labels.last().port = true;
    n.number = 0;
    n.page().uses.append({QUuid::createUuid(), block.id, "Left", on(60, 40), on(20, 10), {{"OUT", on(0, 5)}}});
    settle(n.design);
    const QString path = folder.filePath("blocks.pdf");
    ASSERT_EQ(exportPages(n.design, "Blocks", path, {}, nullptr).size(), 1);
    const PdfReader pdf(bytesOf(path));
    const auto marks = pdf.bookmarks();
    ASSERT_EQ(marks.size(), 2u);
    EXPECT_EQ(marks[0].title.toStdString(), "Page 1");
    EXPECT_EQ(marks[1].title.toStdString(), "2: Ä first; (Filter) (Filter)");
    EXPECT_TRUE(marks[1].to.page == 1 && marks[1].to.whole);
    // The middle of the box leads to the page as a whole, its pin to the port. A reader takes the link that comes last.
    const auto at = [&](double x, double y) {
        std::optional<PdfReader::Place> last;
        for (const PdfReader::Link& link : pdf.links(0)) {
            if (link.area.contains(QPointF(x * 2.54 * kPoints, y * 2.54 * kPoints))) {
                last = link.to;
            }
        }
        return last;
    };
    ASSERT_TRUE(at(70, 43) && at(60.6, 45.4));
    EXPECT_TRUE(at(70, 43)->whole);
    EXPECT_EQ(at(70, 43)->page, 1);
    EXPECT_FALSE(at(60.6, 45.4)->whole);
    EXPECT_NEAR(meant(*at(60.6, 45.4)).x, 70 * 2.54, 0.1);
    EXPECT_NEAR(meant(*at(60.6, 45.4)).y, 70 * 2.54, 0.1);
}

// Some pages only: links go to the right sheets of the file, or are left out, and a reader shows the numbers the pages have.
TEST(BoardPageOutput, NamesOfPortsStandInsideTheBox) {
    const electrical::BlockUse box{.name = "Left", .at = on(60, 40), .size = on(20, 10), .pins = {{"SDA_FROM_OUTSIDE", on(0, 5)}, {"INTERRUPT", on(20, 5)}}};
    for (const electrical::BlockPin& pin : box.pins) {
        const drawing::Box2 name = nameOf(box, pin).box(); // the box is from 152.4 to 203.2 mm across
        EXPECT_GT(name.x0, 152.4) << pin.name.toStdString();
        EXPECT_LT(name.x1, 203.2) << pin.name.toStdString();
    }
}

TEST(BoardPageOutput, SomeOfThePages) {
    bench::needFonts();
    QTemporaryDir folder;
    const Design design = fivePages().design;
    const QString path = folder.filePath("some.pdf");
    ASSERT_EQ(exportPages(design, "Some", path, {{4, 1, 2}}, nullptr).size(), 1); // pages 5, 2 and 3
    const PdfReader pdf(bytesOf(path));
    ASSERT_EQ(pdf.pageCount(), 3);
    EXPECT_EQ(pdf.pageNumbers(), (std::vector<int>{5, 2, 3}));
    QStringList titles;
    for (const auto& mark : pdf.bookmarks()) {
        titles << mark.title;
    }
    EXPECT_EQ(titles.join("|").toStdString(), "5: Sheet 5|2: Sheet 2|3: Sheet 3");
    const auto leads = [&](int sheet) {
        QStringList all;
        for (const PdfReader::Link& link : pdf.links(sheet)) {
            all << QString("%1>%2").arg(textUnder(pdf.texts(sheet), link.area)).arg(link.to.page);
        }
        all.sort();
        return all.join(" ").toStdString();
    };
    EXPECT_EQ(leads(0), "/3.E2>2");
    EXPECT_EQ(leads(1), "/3.E2>2");         // /1.E2 is no link: page 1 is not here
    EXPECT_EQ(leads(2), "/2.B5>1 /5.B5>0"); // nor is page 4 with CS
}

TEST(BoardPageOutput, TextsCanBeSearched) {
    bench::needFonts();
    QTemporaryDir folder;
    NetPage n;
    const QStringList values{"4,7 kΩ", "10 µF", "10 μF", "Drosselspule für Gerät", "Резистор", "±5 % °C", "\"(x) \\ <y>"};
    for (int i = 0; i < values.size(); ++i) {
        n.part("resistor", QString("R%1").arg(i + 1), on(40, 30 + 8 * i), 0, values[i]);
    }
    n.label("NÄHE", on(80, 40));
    settle(n.design);
    const QString path = folder.filePath("texts.pdf");
    ASSERT_EQ(exportPages(n.design, "Texts", path, {}, nullptr).size(), 1);
    const PdfReader pdf(bytesOf(path));
    std::string all;
    for (const PdfReader::Text& t : pdf.texts(0)) {
        all += "\n    " + t.text.toStdString();
    }
    for (const QString& value : values + QStringList{"NÄHE", "R3"}) {
        EXPECT_TRUE(pdf.text(0, value)) << value.toStdString() << all;
    }
    // Where it is drawn: R1 is at (101.6, 76.2) mm.
    const auto r1 = pdf.text(0, "R1");
    ASSERT_TRUE(r1);
    EXPECT_NEAR(r1->at.x() / kPoints, 101.6, 15.0);
    EXPECT_NEAR(r1->at.y() / kPoints, 76.2, 6.0);
}

// What drawings write has no links: it is what Qt made of it, and the pages of a file with links are the same, byte by byte.
TEST(BoardPageOutput, FilesWithoutLinksStayAsTheyWere) {
    bench::needFonts();
    QTemporaryDir folder;
    const Design design = fivePages().design;
    drawing::SheetSet with = sheetsFor(design, "Same"), without = with;
    without.extras = {};
    std::vector<drawing::Display> sheets;
    for (int i = 0; i < with.names.size(); ++i) {
        sheets.push_back(displayOf(design, i, "Same"));
    }
    const QString a = folder.filePath("a.pdf"), b = folder.filePath("b.pdf"), c = folder.filePath("c.pdf");
    ASSERT_TRUE(drawing::writePdf(with, a));
    ASSERT_TRUE(drawing::writePdf(without, b));
    ASSERT_TRUE(drawing::writePdf(sheets, c, "Same"));
    const auto timeless = [](QByteArray pdf) { // without the hour and the id made of it
        static const QRegularExpression date(R"(D:\d+[^)]*)"), id(R"(/ID \[[^\]]*\]|uuid:[0-9a-f-]+|\d\d\d\d-\d\d-\d\dT[^<]*)");
        return QString::fromLatin1(pdf).replace(date, "D").replace(id, "I").toLatin1();
    };
    const QByteArray plain = timeless(bytesOf(b));
    EXPECT_EQ(plain, timeless(bytesOf(c)));
    EXPECT_FALSE(plain.contains("/Link") || plain.contains("/Outlines") || plain.count("startxref") != 1);
    const QByteArray more = timeless(bytesOf(a));
    ASSERT_GT(more.size(), plain.size());
    EXPECT_EQ(more.first(plain.size()), plain);
    EXPECT_EQ(PdfReader(bytesOf(b)).pageCount(), 5);
    EXPECT_TRUE(PdfReader(bytesOf(b)).links(0).empty() && PdfReader(bytesOf(b)).bookmarks().empty());
}

TEST(BoardPageOutput, StoppingLeavesTheOldFile) {
    bench::needFonts();
    QTemporaryDir folder;
    const Design design = fivePages().design;
    const QString path = folder.filePath("old.pdf");
    QFile old(path);
    ASSERT_TRUE(old.open(QIODevice::WriteOnly));
    old.write("what was there");
    old.close();
    drawing::SheetSet sheets = sheetsFor(design, "Stop");
    int told = 0;
    sheets.done = [&](int done) { return (told = done) < 2; };
    QString error;
    EXPECT_TRUE(drawing::exportSheets(sheets, path, &error).isEmpty());
    EXPECT_TRUE(error.isEmpty()) << error.toStdString();
    EXPECT_EQ(told, 2);
    EXPECT_EQ(bytesOf(path), "what was there");
    EXPECT_EQ(QDir(folder.path()).entryList(QDir::Files).size(), 1); // nothing half done beside it
    // Of single files those that are ready stay.
    EXPECT_EQ(drawing::exportSheets(sheets, folder.filePath("p.svg"), &error).size(), 2);
    EXPECT_TRUE(error.isEmpty());
    EXPECT_TRUE(exportPages(design, "Stop", folder.filePath("p.step"), {}, &error).isEmpty());
    EXPECT_EQ(error.toStdString(), "Pages are exported as PDF, SVG, DXF or PNG.");
}

TEST(BoardPageOutput, InColourAndInBlack) {
    bench::needFonts();
    QTemporaryDir folder;
    const Design design = fivePages().design;
    const auto pixels = [&](bool color) {
        const QString path = folder.filePath(color ? "c.png" : "b.png");
        EXPECT_EQ(exportPages(design, "Colour", path, {{0}, color}, nullptr).size(), 1);
        const QImage image(path);
        int coloured = 0, dark = 0;
        for (int y = 0; y < image.height(); y += 3) {
            for (int x = 0; x < image.width(); x += 3) {
                const QColor c = image.pixelColor(x, y);
                dark += c.lightness() < 128;
                coloured += c.hsvSaturation() > 60 && c.lightness() < 200;
            }
        }
        EXPECT_GT(dark, 100);
        return coloured;
    };
    EXPECT_EQ(pixels(false), 0);
    EXPECT_GT(pixels(true), 50);
    for (const bool color : {false, true}) {
        const drawing::SheetSet sheets = sheetsFor(design, "Colour", {{0}, color});
        EXPECT_EQ(drawing::svgOf(sheets.sheet(0), {}, sheets.color).contains("#006b2d"), color); // wires
        const QByteArray dxf = drawing::dxfOf(sheets.sheet(0), sheets.color);
        EXPECT_TRUE(dxf.contains("SDA"));
        EXPECT_EQ(dxf != drawing::dxfOf(sheets.sheet(0)), color);
    }
}

TEST(BoardPageOutput, ThePageWithItsMarks) {
    bench::needFonts();
    Design design = bench::pagesDesign(3);
    const drawing::SheetSet plain = sheetsFor(design, "Pages", {{1}}), coloured = sheetsFor(design, "Pages", {{1}, true});
    golden("schematic-pages.svg", plain.sheet(0));
    golden("schematic-pages-colour.svg", coloured.sheet(0), coloured.color);
}

// Ten seconds are what a person waits with a progress bar; it takes about one.
TEST(BoardPageOutput, AHundredPagesInTenSeconds) {
    bench::needFonts();
    QTemporaryDir folder;
    const Design design = bench::pagesDesign(100);
    const QString path = folder.filePath("many.pdf");
    int done = 0;
    drawing::SheetSet sheets = sheetsFor(design, "Many", {{}, true});
    sheets.done = [&](int number) {
        EXPECT_EQ(number, ++done);
        return true;
    };
    QElapsedTimer clock;
    clock.start();
    QString error;
    ASSERT_EQ(drawing::exportSheets(sheets, path, &error).size(), 1) << error.toStdString();
    const double seconds = clock.elapsed() / 1000.0;
    RecordProperty("seconds", std::to_string(seconds));
    std::cout << "           " << sheets.names.size() << " pages in " << seconds << " s, " << QFileInfo(path).size() / 1024 << " KiB\n";
    EXPECT_LT(seconds, test::timeLimit(10.0));
    EXPECT_EQ(done, design.circuit.pages.size());
    const PdfReader pdf(bytesOf(path));
    EXPECT_GT(pdf.pageCount(), 100);
    EXPECT_EQ(pdf.bookmarks().size(), static_cast<std::size_t>(pdf.pageCount()));
    EXPECT_FALSE(pdf.links(99).empty());
}

// The marks of a page are found anew with every change, and every step of a drag is one: within a picture of the screen (16 ms).
TEST(BoardPageMarks, KeepUpWithADragOnAHundredPages) {
    bench::needFonts();
    const Design design = bench::pagesDesign(100);
    std::vector<double> times;
    for (int page = 0; page < 100; page += 5) {
        QElapsedTimer clock;
        clock.start();
        const auto marks = SignalPlaces(design).marksOn(page);
        times.push_back(clock.nsecsElapsed() / 1e6);
        EXPECT_FALSE(marks.empty());
    }
    std::ranges::sort(times);
    std::cout << "           marks of a page in " << times[times.size() / 2] << " ms\n";
    EXPECT_LT(times[times.size() / 2], test::timeLimit(16.0));
}

TEST(BoardPageOutput, WhatHangsOverTheEdgeIsSaid) {
    Design design = fivePages().design;
    EXPECT_TRUE(pagesOffPaper(design, {0, 1, 2, 3, 4}).isEmpty());
    design.circuit.pages[3].symbols[0].pose.at = on(200, 30); // 508 mm on a page of 420
    EXPECT_EQ(pagesOffPaper(design, {0, 1, 2, 3, 4}), QList<int>{3});
}
