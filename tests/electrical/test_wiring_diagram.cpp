#include "bench/ProjectFixture.h"
#include "electrical/WiringDocument.h"

#include <QFile>
#include <QGuiApplication>
#include <QTemporaryDir>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <random>

namespace bl::electrical {
namespace {

void checkDrawing(const Project& p, const WiringDiagram& diagram) {
    QSet<QUuid> missing, drawn;
    for (const auto& w : p.wires)
        missing.insert(w.id);
    for (const auto& device : p.devices)
        for (const auto& pin : device.pins)
            missing.insert(pin.id);
    QMap<int, QList<drawing::Box2>> boxes;
    for (const auto& part : diagram.parts) {
        if (part.kind == DiagramKind::Pin || part.kind == DiagramKind::Wire) {
            ASSERT_TRUE(missing.remove(part.id));
        } else {
            auto& occupied = boxes[part.place.page];
            for (const auto& other : occupied)
                ASSERT_FALSE(other.overlaps(part.area));
            occupied.append(part.area);
        }
    }
    EXPECT_TRUE(missing.isEmpty());
    for (int page = 0; page < diagram.pages.size(); ++page) {
        for (const auto& l : diagram.pages[page].lines)
            drawn.insert(l.id);
        const auto display = diagram.sheets.sheet(page);
        QList<drawing::Label> labels;
        for (const auto& item : display.items) {
            const auto* text = std::get_if<drawing::Label>(&item.shape);
            if (!text || text->text.isEmpty())
                continue;
            const auto area = text->box();
            for (const auto& other : labels)
                ASSERT_FALSE(other.box().overlaps(area))
                    << other.text.toStdString() << " / " << text->text.toStdString();
            labels.append(*text);
        }
    }
    for (const auto& w : p.wires)
        EXPECT_TRUE(drawn.contains(w.id));
}

TEST(ElectricalDiagram, RandomConnectionsAndLongNames) {
    std::mt19937 rng(175);
    for (int trial = 0; trial < 200; ++trial) {
        SCOPED_TRACE(trial);
        auto p = bench::wiringRack(1 + rng() % 4, 1 + rng() % 19);
        QList<QUuid> pins;
        for (auto& device : p.devices) {
            for (auto& pin : device.pins) {
                pins.append(pin.id);
                if (rng() % 4 == 0)
                    pin.name = QString(120, 'X');
            }
        }
        for (auto& wire : p.wires) {
            wire.from = pins.at(rng() % pins.size());
            wire.to = rng() % 8 ? pins.at(rng() % pins.size()) : QUuid{};
        }
        checkProject(p);
        checkDrawing(p, wiringDiagram(p));
        if (testing::Test::HasFailure())
            return;
    }
}

TEST(ElectricalDiagram, TwoHundredWiresAndPageLinks) {
    auto p = bench::wiringRack();
    const auto diagram = wiringDiagram(p);
    ASSERT_TRUE(bench::rackComplete(diagram));
    checkDrawing(p, diagram);
    p.wires.first().to = p.devices.last().pins.last().id;
    auto split = wiringDiagram(p);
    // Make a continuation even if the layout put these neighbours together.
    ASSERT_TRUE(moveInDiagram(p, split, p.wires.first().id, int(split.pages.size() - 1), 0, 4).isEmpty());
    split = wiringDiagram(p);
    const auto links = split.sheets.extras();
    ASSERT_FALSE(links.links.empty());
    EXPECT_EQ(links.bookmarks.size(), split.pages.size());
    for (const auto& link : links.links) {
        EXPECT_NE(link.sheet, link.to);
        EXPECT_LT(link.to, split.pages.size());
    }
    if (!QCoreApplication::instance()) {
        static int argc = 1;
        static char name[] = "bl_tests";
        static char* argv[] = {name, nullptr};
        new QGuiApplication(argc, argv);
    }
    QTemporaryDir dir;
    QString reason;
    const auto file = dir.filePath("wires.pdf");
    ASSERT_FALSE(exportDiagram(split, file, &reason).isEmpty()) << reason.toStdString();
    QFile pdf(file);
    ASSERT_TRUE(pdf.open(QIODevice::ReadOnly));
    const auto bytes = pdf.readAll();
    EXPECT_TRUE(bytes.contains("/Link"));
    EXPECT_TRUE(bytes.contains("/ToUnicode"));
    auto many = bench::wiringRack(1, 90);
    checkDrawing(many, wiringDiagram(many));
}

TEST(ElectricalDiagram, EachReturnAddressHasItsOwnLink) {
    auto p = bench::wiringRack(2, 24);
    const auto pin = p.devices.front().pins.front().id;
    for (int i : {25, 26})
        p.wires[i].to = pin;
    p.wires.front().colour.reset();
    auto diagram = wiringDiagram(p);
    ASSERT_GT(diagram.pages.size(), 1);
    for (int i : {25, 26}) {
        ASSERT_TRUE(moveInDiagram(p, diagram, p.wires[i].id, 1, 0, i).isEmpty());
        diagram = wiringDiagram(p);
    }
    const auto home = diagram.layout.value(pin);
    const auto row = std::ranges::find(diagram.parts, pin, &DiagramPart::id);
    ASSERT_NE(row, diagram.parts.end());
    const auto extras = diagram.sheets.extras();
    std::vector<drawing::Box2> addresses;
    for (const auto& link : extras.links) {
        if (link.sheet == home.page && row->area.contains(link.area.middle()))
            addresses.push_back(link.area);
    }
    ASSERT_EQ(addresses.size(), 2u);
    EXPECT_FALSE(addresses.front().overlaps(addresses.back()));
    const auto sheet = diagram.sheets.sheet(home.page);
    // A wire without a specified colour prints in ink with no colour code.
    for (const auto& item : sheet.items)
        if (item.owner == p.wires.first().id)
            if (const auto* label = std::get_if<drawing::Label>(&item.shape))
                EXPECT_FALSE(label->text.contains("BK"));
}

TEST(ElectricalDiagram, StableUnderProjectEdits) {
    auto p = bench::wiringRack(1, 4);
    p.diagram = arrangeDiagram(p);
    auto id = p.devices.first().id;
    auto wire = p.wires.first().id;
    auto pin = p.devices.first().pins.first().id;
    ASSERT_TRUE(moveInDiagram(p, wiringDiagram(p), id, 0, 0, 12).isEmpty());
    ASSERT_TRUE(moveInDiagram(p, wiringDiagram(p), wire, 0, 0, 9).isEmpty());
    ASSERT_TRUE(moveInDiagram(p, wiringDiagram(p), pin, 0, 0, 0).isEmpty());
    const auto before = *p.diagram;
    WiringDocument d("Panel", p);
    const auto edit = [&](auto change) {
        ASSERT_TRUE(d.transact("Edit", [&](Project& next) {
            change(next);
            return true;
        }));
        const auto& now = *d.project().diagram;
        for (auto key : {id, pin, wire})
            EXPECT_EQ(now.value(key), before.value(key));
    };
    edit([](Project& a) { a.devices.first().tag = "Rack"; });
    edit([](Project& a) { a.devices.first().partNumber = "Panel"; });
    edit([](Project& a) { a.devices.first().pins.first().name = "Supply"; });
    edit([](Project& a) { a.devices.first().pins.first().signal = "+12V"; });
    edit([](Project& a) { a.wires.first().number = "W99"; });
    edit([](Project& a) { a.wires.first().colour = WireColour{Colour::Red}; });
    edit([](Project& a) { a.wires.first().size = WireSize{.value = 1.5}; });
    edit([](Project& a) { a.wires.first().to = a.devices.last().pins.last().id; });
    edit([&](Project& a) { a.harnesses.append(Harness{.name = "Front", .wires = {wire}}); });
    edit([&](Project& a) { a.cables.append(Cable{.tag = "C1", .cores = {wire}}); });
    edit([](Project& a) { a.devices.append(Device{.tag = "New"}); });
    auto added = d.project().devices.last().id;
    ASSERT_TRUE(d.project().diagram->value(added).fresh);
    d.undo();
    EXPECT_FALSE(d.project().diagram->contains(added));
    d.redo();
    EXPECT_EQ(d.project().diagram, projectFrom(toJson(d.project())).diagram);
    checkDrawing(d.project(), wiringDiagram(d.project()));
}

TEST(ElectricalDiagram, LookingIsNoChange) {
    WiringDocument d("Panel", bench::wiringRack(1, 4));
    ASSERT_TRUE(d.transact("Tag", [](Project& p) { p.devices.first().tag = "Rack"; return true; }));
    d.markSaved();
    d.keepDiagram();
    EXPECT_FALSE(d.isModified());
    ASSERT_TRUE(d.project().diagram);
    const auto seen = *d.project().diagram;
    d.undo(); // to a step from before
    EXPECT_EQ(d.project().diagram, seen);
    EXPECT_FALSE(d.canUndo());
    d.redo();
    EXPECT_FALSE(d.isModified());
    EXPECT_EQ(d.project().diagram, seen);
}

TEST(ElectricalDiagram, ToAnotherPageAndANewOne) {
    auto p = bench::wiringRack(2, 20);
    auto diagram = wiringDiagram(p);
    const int pages = int(diagram.pages.size());
    const auto box = p.devices.first().id, wire = p.wires.first().id;
    EXPECT_FALSE(moveToPage(p, diagram, box, pages + 1).isEmpty());
    ASSERT_TRUE(moveToPage(p, diagram, box, pages).isEmpty());
    diagram = wiringDiagram(p);
    EXPECT_EQ(diagram.pages.size(), pages + 1);
    EXPECT_EQ(diagram.layout.value(box).page, pages);
    EXPECT_EQ(diagram.layout.value(p.devices.first().pins.last().id).page, pages);
    ASSERT_TRUE(moveToPage(p, diagram, wire, pages).isEmpty());
    diagram = wiringDiagram(p);
    checkDrawing(p, diagram);
    // Onto a page where its rows are taken: to others, and nothing else moves.
    const auto before = diagram.layout;
    ASSERT_TRUE(moveToPage(p, diagram, wire, 0).isEmpty());
    for (const auto& [id, at] : p.diagram->asKeyValueRange())
        if (id != wire)
            EXPECT_EQ(at, before.value(id));
    checkDrawing(p, wiringDiagram(p));
}

TEST(ElectricalDiagram, TwoColourCoresAndSplices) {
    for (bool cable : {false, true}) {
        auto p = bench::wiringRack(1, 4);
        if (cable) {
            CableType type;
            type.name = "Paired";
            type.shield = Shield::Braid;
            Cable loom{.tag = "C1", .type = type.name};
            for (const auto& w : p.wires) {
                loom.cores.append(w.id);
                auto& core = type.cores.emplaceBack();
                core.twist = int(type.cores.size() + 1) / 2;
                core.wire.size = *w.size;
            }
            p.types.cables.append(type);
            p.cables.append(loom);
            p.splices.append(Splice{.tag = "S1"});
            p.wires.last().to = p.splices.last().id;
            p.harnesses.append(Harness{.name = "Panel", .wires = loom.cores});
        }
        const auto diagram = wiringDiagram(p);
        checkDrawing(p, diagram);
        const auto display = diagram.sheets.sheet(0);
        QSet<QRgb> colours;
        for (const auto& item : display.items)
            if (item.owner == p.wires.first().id)
                colours.insert(diagram.sheets.color(item).rgb() & 0xffffff);
        EXPECT_TRUE(colours.contains(rgbOf(Colour::Green)));
        EXPECT_TRUE(colours.contains(rgbOf(Colour::Yellow)));
        auto svg = drawing::svgOf(display, "Diagram", diagram.sheets.color);
        if (cable)
            EXPECT_TRUE(svg.contains("Shield") && svg.contains("Pair") && svg.contains("Panel"));
        QFile file(QStringLiteral(BL_GOLDEN "/") + (cable ? "diagram-cable.svg" : "diagram-rack.svg"));
        if (qEnvironmentVariableIsSet("BL_UPDATE_GOLDEN")) {
            ASSERT_TRUE(file.open(QIODevice::WriteOnly));
            file.write(svg);
            file.close();
        }
        ASSERT_TRUE(file.open(QIODevice::ReadOnly));
        EXPECT_TRUE(file.readAll().replace("\r", "") == svg);
    }
}
} // namespace
} // namespace bl::electrical
