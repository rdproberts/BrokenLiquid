// Board documents and their files (docs/adr/0017-board-design-document.md).

#include "bench/CircuitFixture.h"
#include "board/BoardDocument.h"
#include "board/DesignFile.h"
#include "core/NameOrder.h"
#include "core/ProcessInfo.h"
#include "core/SharedBlocks.h"
#include "doc/Archive.h"
#include "python/Host.h"

#include <QFile>
#include <QGuiApplication>
#include <QRandomGenerator>
#include <QTemporaryDir>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <random>
#include <set>

namespace bl::board {
namespace {

// The bench's symbols as symbols a design can keep.
electrical::Symbol symbolOf(const QString& name, int units) {
    static const bench::Symbols source;
    electrical::Symbol s;
    s.name = s.title = name;
    s.prefix = QStringLiteral("X");
    for (int u = 1; u <= units; ++u) {
        electrical::SymbolUnit unit;
        for (const Pin& pin : source.pins(name, u)) {
            unit.pins.append(pin);
        }
        unit.iec.push_back({drawing::Curve2::line({-1, 0}, {1, 0})});
        s.units.append(unit);
    }
    return s;
}

Design designOf(int parts) {
    Design d;
    d.circuit = bench::circuitOf(parts);
    d.keep(symbolOf(QStringLiteral("two"), 1));
    d.keep(symbolOf(QStringLiteral("chip"), 1));
    Footprint f;
    f.name = QStringLiteral("0603");
    f.pads = {{.number = QStringLiteral("1"), .at = {-800'000, 0}, .size = {800'000, 900'000}},
              {.number = QStringLiteral("2"), .at = {800'000, 0}, .size = {800'000, 900'000}}};
    d.keep(f);
    settle(d);
    return d;
}

bool same(const Design& a, const Design& b) {
    return sameInput(a, b) && a.circuit.nets == b.circuit.nets && a.fileId == b.fileId;
}

void needFonts() { // for the small picture
    if (!QCoreApplication::instance()) {
        static int argc = 1;
        static char name[] = "bl_tests";
        static char* argv[] = {name, nullptr};
        new QGuiApplication(argc, argv);
    }
}

TEST(BoardDesign, BlocksShareWhatIsTheSame) {
    using Blocks = SharedBlocks<QList<int>>;
    std::mt19937 rng(7);
    QList<int> list;
    for (int i = 0; i < 1000; ++i) {
        list.append(i);
    }
    Blocks last(list);
    EXPECT_EQ(last.list(), list);
    for (int step = 0; step < 2000; ++step) {
        const auto at = static_cast<qsizetype>(rng() % static_cast<unsigned>(list.size() + 1));
        switch (rng() % 4) {
        case 0: list.insert(at, step); break;
        case 1: list.append(step); break;
        case 2: if (at < list.size() && list.size() > 100) list.removeAt(at); break;
        default: if (at < list.size()) list[at] = -step; break;
        }
        const Blocks next(list, &last);
        ASSERT_EQ(next.list(), list) << step;
        const std::set<const void*> before = [&] {
            std::set<const void*> all;
            for (const auto& b : last.blocks()) all.insert(b.get());
            return all;
        }();
        size_t made = 0;
        for (const auto& b : next.blocks()) {
            made += before.contains(b.get()) ? 0 : b->size();
        }
        ASSERT_LE(made, 2 * Blocks::kBlock) << step; // one edit costs what is round it
        last = next;
    }
    EXPECT_LT(last.blocks().size(), 100u); // and does not leave the list in crumbs
    EXPECT_TRUE(Blocks(QList<int>{}, &last).list().isEmpty());
}

TEST(BoardDesign, BothKindsOfFileHoldTheSame) {
    needFonts();
    QTemporaryDir dir;
    Design d = designOf(70);
    d.units.system = UnitSystem::Inch;
    d.circuit.components[3].fields = {{QStringLiteral("Voltage"), QStringLiteral("50 V")}};
    d.circuit.components[3].doNotFit = true;
    const QString packed = dir.filePath("a.blpcb"), text = dir.filePath("b.blpcb"), again = dir.filePath("c.blpcb");
    QString error;
    const QByteArray picture = thumbnailOf(d);
    EXPECT_TRUE(picture.startsWith("\x89PNG"));
    ASSERT_TRUE(saveDesign(d, packed, &error, picture)) << error.toStdString();
    ASSERT_TRUE(saveDesign(d, text, &error, {}, true)) << error.toStdString();
    ASSERT_TRUE(saveDesign(d, again, &error, {}, true)) << error.toStdString();
    EXPECT_EQ(doc::readArchiveEntry(packed, QString::fromLatin1(doc::kThumbnailEntry)), picture);

    const LoadedDesign a = loadDesign(packed), b = loadDesign(text);
    ASSERT_TRUE(a.ok) << a.error.toStdString();
    ASSERT_TRUE(b.ok) << b.error.toStdString();
    EXPECT_FALSE(a.plainText);
    EXPECT_TRUE(b.plainText);
    EXPECT_TRUE(same(a.design, d));
    EXPECT_TRUE(same(b.design, d));
    EXPECT_EQ(a.design.symbols->names(), (QStringList{"chip", "two"}));
    EXPECT_TRUE(*a.design.footprints["0603"] == *d.footprints["0603"]);

    QFile one(text), two(again); // the same design is the same file
    ASSERT_TRUE(one.open(QIODevice::ReadOnly) && two.open(QIODevice::ReadOnly));
    EXPECT_EQ(one.readAll(), two.readAll());
}

TEST(BoardDesign, OtherFilesAreRefusedInWords) {
    QTemporaryDir dir;
    const auto refusal = [&](const QByteArray& bytes) {
        const QString path = dir.filePath("x.blpcb");
        QFile file(path);
        EXPECT_TRUE(file.open(QIODevice::WriteOnly));
        file.write(bytes);
        file.close();
        const LoadedDesign loaded = loadDesign(path);
        EXPECT_FALSE(loaded.ok);
        EXPECT_FALSE(loaded.error.contains(QLatin1String("json.exception"))) << loaded.error.toStdString();
        return loaded.error.toStdString();
    };
    EXPECT_NE(refusal("").find("not a BrokenLiquid circuit board"), std::string::npos);
    EXPECT_NE(refusal(R"({"format":"BrokenLiquid","type":"part","schema":1})").find("not a BrokenLiquid circuit board"), std::string::npos);
    EXPECT_NE(refusal(R"({"format":"BrokenLiquid","type":"board","schema":99,"app":"9.9"})").find("newer version"), std::string::npos);
    EXPECT_NE(refusal(R"({"format":"BrokenLiquid","type":"board","schema":1})").find("circuit"), std::string::npos);
    EXPECT_FALSE(refusal(R"({"format":)").empty());
}

TEST(BoardDesign, AHundredStepsAreUndoneAndRedone) {
    BoardDocument d(QStringLiteral("Board"), designOf(140));
    EXPECT_FALSE(d.isModified());
    std::vector<Design> steps{d.design()};
    QRandomGenerator random(3);
    for (int i = 0; i < 100; ++i) {
        ASSERT_TRUE(d.transact(QStringLiteral("Step %1").arg(i), [&](Design& design) {
            Circuit& c = design.circuit;
            Page& page = c.pages[random.bounded(static_cast<int>(c.pages.size()))];
            switch (i % 4) {
            case 0: c.components[random.bounded(static_cast<int>(c.components.size()))].value = QString::number(i); break;
            case 1: page.lines.removeAt(random.bounded(static_cast<int>(page.lines.size()))); break;
            case 2: page.symbols[random.bounded(static_cast<int>(page.symbols.size()))].pose.at.x += electrical::kGrid; break;
            default: page.labels.append({.id = QUuid::createUuid(), .at = page.lines.front().from, .text = QStringLiteral("L%1").arg(i)}); break;
            }
            return true;
        })) << i;
        steps.push_back(d.design());
    }
    for (int i = 100; i-- > 0;) {
        d.undo();
        ASSERT_TRUE(same(d.design(), steps[i])) << i;
    }
    EXPECT_FALSE(d.canUndo());
    EXPECT_FALSE(d.isModified());
    for (int i = 1; i <= 100; ++i) {
        d.redo();
        ASSERT_TRUE(same(d.design(), steps[i])) << i;
    }
    EXPECT_FALSE(d.transact(QStringLiteral("Nothing"), [](Design&) { return true; })); // no step for no change
    EXPECT_EQ(d.undoLabel(), QStringLiteral("Step 99"));
}

// 100 changes on a circuit of 2,000 parts take at most 10 MB: about 20 KB each. With lists of its own in every step it
// was 109 MB.
TEST(BoardDesign, UndoStepsShareTheirMemory) {
    BoardDocument d(QStringLiteral("Board"), designOf(2000));
    const auto edit = [&](int i) {
        d.transact(QStringLiteral("Step"), [&](Design& design) {
            Circuit& c = design.circuit;
            if (i % 2 == 0) {
                c.components[(i * 37) % c.components.size()].value = QString::number(i);
            } else {
                Page& page = c.pages[i % c.pages.size()];
                page.symbols[i % page.symbols.size()].pose.at.x += electrical::kGrid;
            }
            return true;
        });
    };
    for (int i = 0; i < 6; ++i) {
        edit(i); // the first steps fill what is kept once
    }
    const double before = process::memoryUse().privateMB;
    for (int i = 0; i < 100; ++i) {
        edit(i);
    }
    const double grown = process::memoryUse().privateMB - before;
    RecordProperty("grownMB", std::to_string(grown));
    EXPECT_LT(grown, 10.0);
}

TEST(BoardDesign, DraggingLeavesOneStepAndSavesWhatWasThere) {
    BoardDocument d(QStringLiteral("Board"), designOf(70));
    const Design start = d.design();
    const auto move = [&](int by) {
        d.preview([by](Design& design) { design.circuit.pages[0].symbols[0].pose.at.x += by * electrical::kGrid; });
    };
    move(1);
    move(2);
    EXPECT_TRUE(d.previewing());
    EXPECT_TRUE(same(d.committed(), start));
    d.cancelPreview();
    EXPECT_TRUE(same(d.design(), start));
    EXPECT_FALSE(d.canUndo());
    move(3);
    d.endPreview(QStringLiteral("Move"));
    EXPECT_FALSE(d.previewing());
    EXPECT_EQ(d.design().circuit.pages[0].symbols[0].pose.at.x, start.circuit.pages[0].symbols[0].pose.at.x + 3 * electrical::kGrid);
    d.undo();
    EXPECT_TRUE(same(d.design(), start));
    EXPECT_FALSE(d.canUndo());
}

TEST(BoardDesign, NamesInTheOrderPeopleExpect) {
    const QStringList order{"", "1", "02", "10", "A", "D", "d1", "D2", "D2A", "D10", "D10/1", "D10/3", "D99999999999999999999", "E", "R1", "R01"};
    for (qsizetype i = 0; i < order.size(); ++i) {
        for (qsizetype k = 0; k < order.size(); ++k) {
            const int found = compareNames(order[i], order[k]);
            if (order[i].endsWith("R1") && order[k].endsWith("R01")) {
                EXPECT_NE(found, 0); // the same number written in two ways: either order, but always the same one
                EXPECT_EQ(found < 0, compareNames(order[k], order[i]) > 0);
            } else if (!(order[i].endsWith("R01") && order[k].endsWith("R1"))) {
                EXPECT_EQ(found < 0, i < k) << order[i].toStdString() << " and " << order[k].toStdString();
                EXPECT_EQ(found == 0, i == k);
            }
        }
    }
}

TEST(BoardDesign, PagesAndReferences) {
    Design d = designOf(140);
    Circuit& c = d.circuit;
    const qsizetype parts = c.components.size(), first = c.pages[0].symbols.size();
    const QUuid page = c.pages[0].id;
    c.pages[1].symbols.append({QUuid::createUuid(), c.pages[0].symbols[0].part, 1, {}}); // drawn on both
    ASSERT_TRUE(deletePage(c, page));
    EXPECT_EQ(c.components.size(), parts - first + 1);
    EXPECT_FALSE(deletePage(c, page));
    while (c.pages.size() > 1) {
        ASSERT_TRUE(deletePage(c, c.pages[0].id));
    }
    EXPECT_FALSE(deletePage(c, c.pages[0].id)); // a board has a page

    Circuit few;
    few.components = {{.reference = "R1"}, {.reference = "R3", .references = {{{}, "R2"}}}};
    EXPECT_EQ(nextReference(few, "R"), QStringLiteral("R4"));
    EXPECT_EQ(nextReference(few, "C"), QStringLiteral("C1"));
    few.nets = {{.id = {}, .name = "D10"}, {.id = {}, .name = "D2"}, {.id = {}, .name = "a"}};
    QStringList names;
    for (const NamedNet& n : netsByName(few)) {
        names << n.name;
    }
    EXPECT_EQ(names, (QStringList{"a", "D2", "D10"}));
}

TEST(BoardDesign, TheHostMakesSavesOpensAndRecovers) {
    needFonts();
    const auto& types = python::documentTypes();
    const auto* kind = types.find(kBoardType);
    ASSERT_TRUE(kind);
    EXPECT_TRUE(kind->preview); // the window offers it only when that is turned on
    for (const auto& other : types.all()) {
        EXPECT_EQ(other.preview, other.type == kBoardType) << other.type.key.toStdString();
    }
    QTemporaryDir dir;
    python::HeadlessHost host;
    QString error;
    auto* d = qobject_cast<BoardDocument*>(host.create(kBoardType, std::nullopt, &error));
    ASSERT_TRUE(d) << error.toStdString();
    EXPECT_TRUE(d->isPristine());
    EXPECT_EQ(d->circuit().pages.size(), 1);
    d->transact(QStringLiteral("Fill"), [](Design& design) {
        design = designOf(70);
        return true;
    });
    const QUuid id = d->fileId();
    const QString path = dir.filePath("one.blpcb");
    ASSERT_TRUE(host.save(*d, path, &error)) << error.toStdString();
    EXPECT_FALSE(d->isModified());
    d->transact(QStringLiteral("Value"), [](Design& design) {
        design.circuit.components[0].value = QStringLiteral("changed");
        return true;
    });

    doc::AutosaveSession session(dir.filePath("autosave"), types.suffixes());
    ASSERT_TRUE(types.autosave(session, *d, &error)) << error.toStdString();
    session.leaveForRecovery();
    doc::AutosaveSession next(dir.filePath("autosave"), types.suffixes());
    const auto found = next.findRecoverable();
    ASSERT_EQ(found.size(), 1u);
    const auto back = types.recover(found[0], host.cache(), &error);
    ASSERT_TRUE(back) << error.toStdString();
    EXPECT_TRUE(back->isModified());
    EXPECT_EQ(back->filePath(), path);
    EXPECT_TRUE(same(static_cast<BoardDocument&>(*back).design(), d->design()));

    // A copy under another name is another file.
    ASSERT_TRUE(host.save(*d, dir.filePath("two.blpcb"), &error)) << error.toStdString();
    EXPECT_NE(d->fileId(), id);
    d->undo();
    EXPECT_NE(d->fileId(), id);
}

} // namespace
} // namespace bl::board
