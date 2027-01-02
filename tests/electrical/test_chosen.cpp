// What is chosen on a board: what a pick in the circuit, the layout or in 3D means, what of it the others show, and finding.

#include "assembly/AssemblyFile.h"
#include "assembly/AssemblyModel.h"
#include "assembly/AssemblyRebuild.h"
#include "bench/ChosenFixture.h"
#include "bench/SchematicFixture.h"
#include "board/BoardDocument.h"
#include "board/Chosen.h"
#include "board/DesignFile.h"
#include "board/Find.h"
#include "board/Mounted.h"
#include "board/NetEdit.h"
#include "board/SolidBoard.h"
#include "board/Taken.h"
#include "python/Host.h"
#include "ui/board/LayoutPage.h"

#include <TopExp_Explorer.hxx>

#include <QElapsedTimer>
#include <QFileInfo>
#include <QTemporaryDir>
#include <gtest/gtest.h>

using namespace bl;
using namespace bl::board;

namespace {

struct Example {
    Design design = bench::chosenBoard();
    Drawn drawn = settle(design);
    LayoutScene scene;
    Look look;

    Example() {
        takeAll(design);
        scene.follow(design);
        look = lookOf(design.layout.stack);
    }
    const Page& page(const char* name) const { return *std::ranges::find(design.circuit.pages, QLatin1String(name), &Page::name); }
    QUuid id(const char* reference) const { return bench::partCalled(design, reference).id; }
    const Placement& placed(const char* name) const {
        return *std::ranges::find_if(design.layout.placements, [&](const Placement& p) { return referenceOf(design, p) == QLatin1String(name); });
    }
    QUuid symbolOf(const char* reference) const {
        for (const Page& p : design.circuit.pages) {
            for (const auto& s : p.symbols) {
                if (s.part == id(reference)) return s.id;
            }
        }
        return {};
    }
    PageShows on(const char* name, const Chosen& chosen) const { return shownOn(design, drawn, page(name), chosen); }
    QString told(const Chosen& chosen) const { return nameOf(design, chosen); }
};

} // namespace

TEST(BoardChosen, APartFromEachView) {
    const Example e;
    const Chosen part{.parts = {{{}, e.id("R1"), {}}}};
    EXPECT_EQ(chosenOnPage(e.design, e.drawn, e.page("Input").id, {e.symbolOf("R1")}), part);
    EXPECT_EQ(chosenOnBoard(e.design, {e.placed("R1").id}), part);
    const std::string key = solidKey({}, e.id("R1"));
    ASSERT_TRUE(partOfFace(key));
    EXPECT_EQ(*partOfFace(key), *part.parts.begin());
    EXPECT_EQ(partOfFace(key + "/Pin(2)")->number, "2");
    for (const char* plate : {"top", "bottom", "H3", "Side(4)", ""}) {
        EXPECT_FALSE(partOfFace(plate)) << plate;
    }
    EXPECT_EQ(e.on("Input", part).symbols, QSet<QUuid>{e.symbolOf("R1")});
    EXPECT_TRUE(e.on("Output", part).isEmpty());
    EXPECT_EQ(shownOn(e.scene, part).lit, QSet<QUuid>{e.placed("R1").id});
    EXPECT_FALSE(shownOn(e.scene, part).box.empty());
    EXPECT_EQ(shownOnSolid(e.scene, part).parts, std::vector<std::string>{key});
    EXPECT_FALSE(shownOnSolid(e.scene, part).bottom);
    EXPECT_TRUE(shownOnSolid(e.scene, {.parts = {{{}, e.id("R7"), {}}}}).bottom);
    EXPECT_EQ(e.told(part), "R1");
    EXPECT_EQ(pageFor(e.design, e.drawn, {.parts = {{{}, e.id("R6"), {}}}}, e.page("Input").id), e.page("Output").id);
}

TEST(BoardChosen, ANetFromEachView) {
    const Example e;
    const QUuid net = bench::netCalled(e.design, "SIGNAL");
    ASSERT_FALSE(net.isNull());
    const Chosen signal{.nets = {net}};
    const Page &input = e.page("Input"), &output = e.page("Output");
    EXPECT_EQ(chosenOnPage(e.design, e.drawn, input.id, {input.lines[0].id}), signal);
    EXPECT_EQ(chosenOnPage(e.design, e.drawn, input.id, {input.labels[0].id}), signal);
    EXPECT_EQ(chosenOnPage(e.design, e.drawn, output.id, {output.labels[0].id}), signal);
    for (const Track& t : e.design.layout.tracks) {
        if (t.net == net) {
            EXPECT_EQ(chosenOnBoard(e.design, {t.id}), signal);
            const Point middle{(t.from.x + t.to.x) / 2, (t.from.y + t.to.y) / 2};
            EXPECT_EQ(chosenOnFace(e.scene, middle, t.layer.bottom).nets, signal.nets);
        }
    }
    EXPECT_TRUE(chosenOnFace(e.scene, {-900 * planar::kPerMm, 0}, false).isEmpty());
    const PageShows first = e.on("Input", signal), second = e.on("Output", signal);
    EXPECT_EQ(first.lines, QSet<QUuid>{input.lines[0].id});
    EXPECT_EQ(first.ends.size(), 2u); // R1.2 and R2.1
    EXPECT_EQ(second.lines, QSet<QUuid>{output.lines[1].id});
    EXPECT_EQ(second.ends.size(), 1u);
    EXPECT_TRUE(first.symbols.isEmpty());
    EXPECT_EQ(shownOn(e.scene, signal).lit, QSet<QUuid>{net});
    const SolidShows solid = shownOnSolid(e.scene, signal);
    EXPECT_TRUE(solid.parts.empty());
    ASSERT_FALSE(solid.copper.empty());
    for (const auto& layer : solid.copper) {
        EXPECT_EQ(layer.color, kChosenNet);
    }
    EXPECT_EQ(e.told(signal), "SIGNAL");
}

TEST(BoardChosen, APinFromEachView) {
    const Example e;
    const auto pins = e.design.symbols->pins("resistor", 1);
    const Page& input = e.page("Input");
    const Point at = input.symbols[1].pose.apply(pins.front().at);
    const Chosen pin = chosenPin(e.design, input.id, at + Point{200'000, 0}, 300'000);
    const PinRef first{{}, e.id("R2"), "1"};
    EXPECT_EQ(pin.pins, QSet<PinRef>{first});
    EXPECT_EQ(pin.nets, QSet<QUuid>{bench::netCalled(e.design, "SIGNAL")});
    EXPECT_TRUE(pin.parts.isEmpty());
    EXPECT_EQ(chosenPin(e.design, input.id, at + Point{pins.front().length / 2, 0}, 300'000), pin); // on its line
    EXPECT_TRUE(chosenPin(e.design, input.id, at - Point{400'000, 0}, 300'000).isEmpty());
    const Placement& p = e.placed("R2");
    for (const PlacedPad& pad : e.scene.parts().pads(p)) {
        const Chosen there = chosenPad(e.scene, p.id, pad.pad.at, 0, e.look);
        EXPECT_EQ(there.pins, (QSet<PinRef>{{{}, e.id("R2"), pad.pad.number}}));
        EXPECT_EQ(there, chosenLead(e.scene, {{}, e.id("R2"), pad.pad.number}));
        EXPECT_EQ(there, chosenOnFace(e.scene, pad.pad.at, p.place.bottom));
        if (pad.pad.number == "1") {
            EXPECT_EQ(there, pin);
            EXPECT_EQ(shownOn(e.scene, pin).pads, std::vector<Point>{pad.pad.at});
        }
    }
    const PageShows shows = e.on("Input", pin);
    EXPECT_EQ(shows.pins, std::vector<Point>{at});
    EXPECT_EQ(shows.ends.size(), 1u); // the other end of the wire
    const SolidShows solid = shownOnSolid(e.scene, pin);
    EXPECT_TRUE(std::ranges::any_of(solid.copper, [](const auto& layer) { return layer.color == kChosenPin; }));
    EXPECT_EQ(e.told(pin), "R2.1   SIGNAL");
}

TEST(BoardChosen, ABlockThatIsUsedTwice) {
    const Example e;
    const Page &input = e.page("Input"), &half = e.page("Half");
    const Chosen both = chosenOnPage(e.design, e.drawn, half.id, {e.symbolOf("R4")}); // drawn once, and there twice
    EXPECT_EQ(both.parts.size(), 2);
    EXPECT_EQ(shownOn(e.scene, both).lit, (QSet<QUuid>{e.placed("Left/R4").id, e.placed("Right/R4").id}));
    EXPECT_EQ(e.told(both), "Left/R4, Right/R4");
    const Chosen left = chosenOnBoard(e.design, {e.placed("Left/R4").id});
    EXPECT_EQ(left.parts.size(), 1);
    EXPECT_EQ(e.on("Half", left).symbols, QSet<QUuid>{e.symbolOf("R4")});
    const QUuid box = std::ranges::find(input.uses, "Left", &electrical::BlockUse::name)->id;
    EXPECT_EQ(e.on("Input", left).boxes, QSet<QUuid>{box});
    EXPECT_EQ(pageFor(e.design, e.drawn, left, input.id), half.id); // where it is drawn itself
    const Chosen whole = chosenOnPage(e.design, e.drawn, input.id, {box});
    EXPECT_EQ(shownOn(e.scene, whole).lit, (QSet<QUuid>{e.placed("Left/R4").id, e.placed("Left/R5").id}));
    const Chosen middle = chosenOnPage(e.design, e.drawn, half.id, {half.lines[0].id});
    EXPECT_EQ(middle.nets.size(), 2); // one in each use
    EXPECT_EQ(e.on("Half", {.nets = {*middle.nets.begin()}}).lines, QSet<QUuid>{half.lines[0].id});
}

TEST(BoardChosen, APartThatIsNotOnTheBoardYet) {
    const Example e;
    const Chosen chosen = chosenOnPage(e.design, e.drawn, e.page("Input").id, {e.symbolOf("R3")});
    EXPECT_EQ(chosen.parts.size(), 1);
    EXPECT_TRUE(shownOn(e.scene, chosen).lit.isEmpty());
    EXPECT_TRUE(shownOnSolid(e.scene, chosen).parts.empty());
    EXPECT_EQ(notPlaced(e.design, chosen), QStringList{"R3"});
    EXPECT_TRUE(notPlaced(e.design, {.parts = {{{}, e.id("R1"), {}}}}).isEmpty());
}

TEST(BoardChosen, ItTellsOnceAndGoesWithTheDesign) {
    BoardDocument document("Board", bench::chosenBoard());
    Choice& choice = document.choice();
    int told = 0;
    const QObject* last = nullptr;
    QObject view;
    QObject::connect(&choice, &Choice::changed, &view, [&](const QObject* by) { ++told, last = by; });
    const QUuid r1 = bench::partCalled(document.design(), "R1").id, signal = bench::netCalled(document.design(), "SIGNAL");
    const Chosen chosen{.parts = {{{}, r1, {}}}, .nets = {signal}};
    choice.set(chosen, &view);
    choice.set(chosen, nullptr); // it is chosen already
    EXPECT_EQ(told, 1);
    EXPECT_EQ(last, &view);

    // Renamed it is another net for the circuit, or the same: it stays chosen either way.
    ASSERT_TRUE(document.transact("Rename", [](Design& d) {
        for (Page& page : d.circuit.pages) {
            for (auto& label : page.labels) {
                if (label.text == "SIGNAL") label.text = "OTHER";
            }
        }
        return true;
    }));
    EXPECT_EQ(choice.chosen().nets, QSet<QUuid>{bench::netCalled(document.design(), "OTHER")});
    ASSERT_TRUE(document.transact("Delete", [&](Design& d) {
        d.circuit.components.removeIf([&](const Component& c) { return c.id == r1; });
        for (Page& page : d.circuit.pages) page.symbols.removeIf([&](const auto& s) { return s.part == r1; });
        for (const Placement* p : d.layout.placements.sorted()) {
            if (p->component == r1) {
                d.layout.placements.remove(QUuid(p->id));
                break;
            }
        }
        return true;
    }));
    EXPECT_TRUE(choice.chosen().parts.isEmpty());
    EXPECT_EQ(told, 1); // the views look again after every change as it is
}

TEST(BoardChosen, ThePageShowsWhatFollows) {
    BoardDocument document("Board", bench::chosenBoard());
    bench::SchematicFixture canvas(document);
    const QUuid signal = bench::netCalled(document.design(), "SIGNAL");
    const Chosen chosen{.parts = {{{}, bench::partCalled(document.design(), "R1").id, {}}}, .nets = {signal}};
    const auto painted = [&] {
        QImage image = canvas.image.copy();
        QPainter painter(&image);
        canvas.owner.paintOver(painter, {{}, canvas.scale, [&](drawing::P2 p) { return QPointF(p.x * canvas.scale, image.height() - p.y * canvas.scale); }});
        return image;
    };
    const QImage before = painted();
    EXPECT_FALSE(canvas.owner.follow(chosen).empty());
    EXPECT_TRUE(canvas.owner.isFollowing());
    EXPECT_EQ(canvas.owner.told(), "R1   SIGNAL");
    EXPECT_NE(painted(), before);
    canvas.owner.show(document.circuit().pages.last().id);
    EXPECT_EQ(canvas.owner.shows().lines.size(), 1); // the net goes on there
    EXPECT_TRUE(canvas.owner.follow({.parts = chosen.parts}).empty());
    EXPECT_TRUE(canvas.owner.told().contains("Input")) << canvas.owner.told().toStdString();
    canvas.owner.show(document.circuit().pages.front().id);
    canvas.owner.follow({});
    EXPECT_EQ(painted(), before);
}

// --- a board that is built in ----------------------------------------------------------------------------

TEST(BoardChosenInAssemblies, APartIsFoundThroughAllLevels) {
    python::documentTypes(); // the readers of files belong to them
    QTemporaryDir folder;
    const Design design = bench::chosenBoard();
    const QString card = folder.filePath("card.blpcb"), inner = folder.filePath("inner.blasm");
    QString error;
    ASSERT_TRUE(saveDesign(design, card, &error)) << error.toStdString();
    assembly::PartCache cache;
    const auto put = [&](assembly::AssemblyModel& model, const QString& file, double x) {
        assembly::Component c;
        c.file = file;
        c.name = assembly::componentName(model, file);
        c.placement.position = gp_XYZ(x, 0, 0);
        c.fixed = true;
        model.components.push_back(c);
    };
    assembly::AssemblyModel both; // the board twice
    put(both, card, 0), put(both, card, 200);
    assembly::rebuild(both, cache, folder.path());
    ASSERT_TRUE(assembly::saveAssembly(both, inner, &error)) << error.toStdString();
    assembly::AssemblyModel outer;
    put(outer, inner, 0);
    assembly::rebuild(outer, cache, folder.path());

    const std::string wanted = solidKey({}, bench::partCalled(design, "R1").id);
    for (const assembly::AssemblyModel* model : {&both, &outer}) {
        int found = 0, others = 0;
        for (const assembly::Component& c : model->components) {
            ASSERT_TRUE(c.part) << c.message.toStdString();
            for (const doc::Body& body : c.part->bodies) {
                for (const auto& [face, name] : body.named.faces) {
                    const std::string own = kernel::boardRole(name.substr(name.rfind('|') + 1));
                    const auto part = mountedPart(*model, c.id, face);
                    if (own == "top") {
                        EXPECT_FALSE(part);
                        ++others;
                    } else if (own.starts_with(wanted)) {
                        ASSERT_TRUE(part) << name;
                        EXPECT_EQ(QFileInfo(part->file), QFileInfo(card));
                        EXPECT_EQ(part->part, (PinRef{{}, bench::partCalled(design, "R1").id, {}}));
                        EXPECT_TRUE(mountedPart(*model, c.id, TopExp_Explorer(face, TopAbs_EDGE).Current()));
                        ++found;
                    }
                }
            }
        }
        EXPECT_GT(found, 10);
        EXPECT_EQ(others, 2);
    }
    EXPECT_FALSE(mountedPart(both, QUuid::createUuid(), {}));
    EXPECT_FALSE(mountedPart(both, both.components[0].id, {}));
}

// --- finding ---------------------------------------------------------------------------------------------

TEST(BoardFind, ByReferenceValueNetAndPin) {
    const Example e;
    const auto names = [&](const char* text) {
        QStringList out;
        for (const Found& f : find(e.design, QString::fromUtf8(text))) out << f.name;
        return out;
    };
    EXPECT_EQ(names("R1").value(0), "R1");
    EXPECT_EQ(names("r1").value(0), "R1");
    EXPECT_EQ(names(" R1 ").value(0), "R1");
    EXPECT_EQ(names("SIG").value(0), "SIGNAL");
    EXPECT_EQ(names("R2.1").value(0), "R2.1");
    EXPECT_EQ(names("Left/R4").value(0), "Left/R4");
    EXPECT_TRUE(names("R4").contains("Left/R4"));
    EXPECT_TRUE(names("R4").contains("Right/R4"));
    EXPECT_TRUE(names("").isEmpty());
    EXPECT_TRUE(names("   ").isEmpty());
    EXPECT_TRUE(names("nothing of the kind").isEmpty());
    const QStringList values = names("470R");
    for (const char* part : {"R2", "Left/R4", "Right/R4", "R6"}) {
        EXPECT_TRUE(values.contains(part)) << part;
    }
    EXPECT_FALSE(values.contains("R1"));
    for (const Found& f : find(e.design, "R2.1")) {
        if (f.kind == Found::Kind::Pin) {
            EXPECT_EQ(f.chosen.pins, (QSet<PinRef>{{{}, e.id("R2"), "1"}}));
        }
    }
    EXPECT_EQ(find(e.design, "SIGNAL").front().chosen.nets, QSet<QUuid>{bench::netCalled(e.design, "SIGNAL")});
}

TEST(BoardFind, AmongThousandsItIsQuick) {
    const Design design = bench::boardOf(2'000);
    QElapsedTimer clock;
    clock.start();
    EXPECT_FALSE(find(design, design.circuit.components[700].reference).empty());
    EXPECT_LT(clock.elapsed(), 400); // it runs at each key
}
