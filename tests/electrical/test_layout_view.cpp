// The layout of a board as it is shown: what is sent again after an edit, what clicks and rectangles take, layers, snapping,
// names and properties.

#include "bench/Fonts.h"
#include "bench/LayoutFixture.h"
#include "board/DesignFile.h"
#include "board/ScenePicture.h"
#include "ui/board/LayoutPage.h"

#include <QDir>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <map>
#include <random>
#include <set>

namespace bl::board {
namespace {

using bench::idOf;
using planar::kPerMm;

constexpr Layer kTop{LayerKind::Copper}, kBottom{LayerKind::Copper, true};

Point mm(double x, double y) { return {planar::fromMm(x), planar::fromMm(y)}; }

Design sample(int parts = 28, int tracks = 200) {
    bench::needFonts();
    Design d = bench::boardOf(parts);
    bench::route(d, tracks);
    bench::dress(d);
    return d;
}

struct Canvas : private ui::CanvasPage { // as SheetCanvas has it, without a window
    explicit Canvas(Design design) : CanvasPage(page), document("Test", std::move(design)), page(&document) { follow(); }
    std::size_t follow() {
        const std::size_t count = page.follow();
        reload();
        return count;
    }
    template <class F> std::size_t change(F&& f) {
        document.transact("Change", [&](Design& d) { f(d); return true; });
        return follow();
    }
    const Layout& layout() const { return document.design().layout; }

    using CanvasPage::below;
    using CanvasPage::hit;
    using CanvasPage::inRectangle;
    using CanvasPage::select;
    using CanvasPage::selected;
    using CanvasPage::under;

    BoardDocument document;
    ui::LayoutPage page;
};

// Everything the scene shows, however it is numbered.
std::multiset<std::string> contentsOf(const LayoutScene& layout) {
    std::multiset<std::string> all;
    const auto text = [](Point p) { return std::to_string(p.x) + "," + std::to_string(p.y) + " "; };
    for (const int n : layout.scene().meeting({{-planar::kLimit, -planar::kLimit}, {planar::kLimit, planar::kLimit}})) {
        const Shape& s = layout.scene().shape(n);
        std::string one = s.id.toString().toStdString() + s.group.toString().toStdString() + std::to_string(s.layer) + " " + std::to_string(s.figure.index()) + " ";
        std::visit([&](const auto& f) {
            using T = std::decay_t<decltype(f)>;
            if constexpr (std::is_same_v<T, Stroke>) {
                one += text(f.from) + text(f.to) + std::to_string(f.width);
            } else if constexpr (std::is_same_v<T, Bend>) {
                one += text(f.centre) + text(f.start) + std::to_string(f.sweep) + " " + std::to_string(f.width);
            } else if constexpr (std::is_same_v<T, Rounded>) {
                one += text(f.centre) + text(f.size) + std::to_string(f.corner) + " " + std::to_string(f.angle);
            } else {
                for (const auto& ring : f.rings) {
                    for (const Point p : ring) {
                        one += text(p);
                    }
                }
            }
        }, s.figure);
        all.insert(std::move(one));
    }
    return all;
}

// --- following ------------------------------------------------------------------------------------------

TEST(BoardLayoutView, OnlyWhatHasChangedIsSentAgain) {
    Canvas c(sample());
    const std::size_t all = c.page.layout().scene().size();
    EXPECT_GT(all, 800u);
    EXPECT_EQ(c.follow(), 0u);

    const auto same = [&](const char* what) {
        LayoutScene fresh;
        fresh.follow(c.document.design());
        fresh.setOpen(c.document.continuity().open());
        EXPECT_EQ(contentsOf(c.page.layout()), contentsOf(fresh)) << what;
    };
    same("at first");
    const QUuid track = c.layout().tracks.sorted().front()->id, via = c.layout().vias.sorted().front()->id;
    const QUuid part = c.layout().placements.sorted().front()->id, area = c.layout().areas.sorted().front()->id;

    EXPECT_EQ(c.change([&](Design& d) { d.layout.tracks.edit(track, [](Track& t) { t.width += 50'000; }); }), 1u);
    same("a wider track");
    EXPECT_LE(c.change([&](Design& d) { d.layout.vias.edit(via, [](Via& v) { v.size += 100'000; }); }), 3u); // two layers, and its hole
    same("a bigger via");
    const std::size_t shapesOfPart = c.page.layout().scene().of(part).size();
    EXPECT_LE(c.change([&](Design& d) { d.layout.placements.edit(part, [](Placement& p) { p.place.at = p.place.at + mm(0.1, 0); }); }), shapesOfPart + 40);
    same("a part moved");
    c.change([&](Design& d) { d.layout.placements.edit(part, [](Placement& p) { p.place.bottom = !p.place.bottom, p.place.angle = 30; }); });
    same("a part on the other side");
    c.change([&](Design& d) { d.layout.tracks.remove(track); });
    same("a track taken away");
    c.change([&](Design& d) { d.layout.areas.edit(area, [](CopperArea& a) { a.outline[0] = a.outline[0] + mm(3, 3); }); });
    same("an area with a corner moved");
    c.change([&](Design& d) { d.layout.keepOuts.remove(d.layout.keepOuts.begin()->id); });
    same("a keep-out taken away");
    c.change([&](Design& d) { d.circuit.components.front().value = "changed"; });
    same("another value");
    c.change([&](Design& d) { d.layout.stack = stackOf(4); });
    same("four layers");
    EXPECT_EQ(c.page.look().layers.size(), lookOf(stackOf(4)).layers.size());
    // An outline that is open shows no board, and closed again it does.
    const auto boards = [&] {
        const auto numbers = c.page.layout().scene().meeting({mm(-1000, -1000), mm(1000, 1000)});
        return std::ranges::count_if(numbers, [&](int n) { return c.page.layout().scene().shape(n).layer == sceneLayer(Extra::Base); });
    };
    EXPECT_EQ(boards(), 1);
    ASSERT_TRUE(c.document.form().transact("Edit Outline", [&](doc::PartModel& m) {
        sketch::Sketch& s = m.sketch(c.document.design().form.outline)->sketch;
        s.remove(s.curves().front().id);
        return true;
    }));
    c.follow();
    EXPECT_EQ(boards(), 0);
    same("the outline open");
    c.document.undo();
    c.follow();
    EXPECT_EQ(boards(), 1);
    same("the outline closed again");
    c.document.redo();
    c.follow();
    EXPECT_EQ(boards(), 0);
    same("redone");
}

TEST(BoardLayoutView, AnAreaKeepsTheCopperOfBeforeWhileThatCanStandForIt) {
    Canvas c(sample(7, 40));
    LayoutScene scene;
    scene.follow(c.document.design());
    const QUuid area = c.layout().areas.begin()->id;
    const auto filled = [&] {
        const auto numbers = scene.scene().of(area);
        return std::ranges::any_of(numbers, [&](int n) { return std::holds_alternative<Filled>(scene.scene().shape(n).figure); });
    };
    EXPECT_FALSE(filled());
    scene.setCopper(area, planar::Area::clean(std::vector<planar::Ring>{{mm(0, 0), mm(5, 0), mm(5, 5), mm(0, 5)}}));
    EXPECT_TRUE(filled());
    Design changed = c.document.design();
    changed.layout.areas.edit(area, [](CopperArea& a) { a.distance += 1000; });
    scene.follow(changed);
    EXPECT_TRUE(filled());
    changed.layout.areas.edit(area, [](CopperArea& a) { a.layer.bottom = !a.layer.bottom; });
    scene.follow(changed);
    EXPECT_FALSE(filled()) << "that is copper of the other side";
}

TEST(BoardLayoutView, AnAreaIsShownWithItsArcsAndCutsAndMarkedWhenItIsOutOfDate) {
    Canvas c(sample(7, 40));
    const QUuid area = c.layout().areas.begin()->id;
    c.change([&](Design& d) {
        d.layout.areas.edit(area, [](CopperArea& a) {
            a.outline.bends.insert(0, {(a.outline[0].x + a.outline[1].x) / 2, a.outline[0].y - 3 * kPerMm});
            a.cuts = {Contour({mm(2, 2), mm(6, 2), mm(6, 6)})};
        });
    });
    const Scene& scene = c.page.layout().scene();
    int arcs = 0;
    for (const int n : scene.of(area)) arcs += std::holds_alternative<Bend>(scene.shape(n).figure);
    EXPECT_EQ(arcs, 1);
    c.page.changeLook([](Look& look) { show(LayoutPreset::All, look); });
    const auto amber = [&] { // pixels of the marks
        QImage image(800, 800, QImage::Format_RGB32);
        image.fill(Qt::black);
        QPainter p(&image);
        const auto pixel = [](drawing::P2 at) { return QPointF(300 + 8 * at.x, 500 - 8 * at.y); };
        c.page.paintOver(p, {{-300 / 8.0, -300 / 8.0, 500 / 8.0, 500 / 8.0}, 8.0, pixel});
        p.end();
        int count = 0;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) count += image.pixelColor(x, y) == QColor(255, 206, 84);
        }
        return count;
    };
    EXPECT_GT(amber(), 100) << "it is not filled";
    EXPECT_EQ(troubleOf(c.document, *c.layout().areas.find(area), false), "not filled");
    c.document.copper().fill();
    c.follow();
    EXPECT_EQ(troubleOf(c.document, *c.layout().areas.find(area), false), QString());
    const int rings = amber(); // round pads with too few spokes, if there are any
    EXPECT_LT(rings, 1500);
    c.change([&](Design& d) { d.layout.vias.edit(d.layout.vias.sorted().front()->id, [](Via& v) { v.at.x += 500'000; }); });
    c.document.copper().look();
    if (c.document.copper().stateOf(area) == CopperFill::State::OutOfDate) {
        EXPECT_EQ(troubleOf(c.document, *c.layout().areas.find(area), false), "out of date");
        EXPECT_GT(amber(), 100);
    }
    // With its layer hidden nothing of it is marked.
    c.page.changeLook([](Look& look) { for (LayerLook& l : look.layers) l.visible = false; });
    EXPECT_EQ(amber(), 0);
}

// --- selecting ------------------------------------------------------------------------------------------

LayoutFilter filterOf(unsigned bits) { return {(bits & 1) != 0, (bits & 2) != 0, (bits & 4) != 0, (bits & 8) != 0, (bits & 16) != 0}; }

TEST(BoardLayoutView, ClicksAndRectanglesTakeWhatASlowSearchFinds) {
    Canvas c(sample());
    const LayoutScene& layout = c.page.layout();
    std::vector<int> numbers = layout.scene().meeting({{-planar::kLimit, -planar::kLimit}, {planar::kLimit, planar::kLimit}});
    const Bounds all = layout.scene().bounds();
    std::mt19937 random(5);
    const auto within = [&](Length low, Length high) { return std::uniform_int_distribution<Length>(low, high)(random); };
    int found = 0, several = 0;
    for (int round = 0; round < 400; ++round) {
        const LayoutPreset preset = static_cast<LayoutPreset>(round % 4);
        c.page.changeLook([&](Look& look) {
            show(preset, look);
            if (round % 3 == 0) {
                goThrough(look, round % 2 ? 1 : -1);
            }
        });
        c.page.filter = filterOf(round % 5 == 0 ? 31u : static_cast<unsigned>(random() % 32));
        const std::vector<int> layers = c.page.look().frontToBack();
        const auto visible = [&](int layer) { return std::ranges::find(layers, layer) != layers.end(); };
        const auto allowed = [&](const QUuid& id) { return !id.isNull() && c.page.filter.allows(*layout.kindOf(id)); };

        const Point at{within(all.low.x, all.high.x), within(all.low.y, all.high.y)};
        const double reach = 0.05 * (1 + round % 6);
        QSet<QUuid> expected;
        for (const int n : numbers) {
            const Shape& s = layout.scene().shape(n);
            if (allowed(s.id) && visible(s.layer) && distanceTo(s.figure, at) <= static_cast<double>(planar::fromMm(reach))) {
                expected.insert(s.id);
            }
        }
        const drawing::P2 place{planar::toMm(at.x), planar::toMm(at.y)};
        const QList<QUuid> under = c.under(place, reach);
        EXPECT_EQ(QSet<QUuid>(under.begin(), under.end()), expected) << round;
        EXPECT_EQ(under.size(), expected.size());
        EXPECT_EQ(c.hit(place, reach).annotation, under.isEmpty() ? QUuid() : under.front());
        found += !expected.isEmpty(), several += expected.size() > 1;

        const Point other = at + Point{within(-30 * kPerMm, 30 * kPerMm), within(-30 * kPerMm, 30 * kPerMm)};
        Bounds box;
        box.add(at), box.add(other);
        std::map<QUuid, bool> inside;
        for (const int n : numbers) {
            const Shape& s = layout.scene().shape(n);
            if (allowed(s.id) && visible(s.layer)) {
                const Bounds own = boundsOf(s.figure);
                const auto [it, first] = inside.try_emplace(s.id, true);
                it->second = it->second && box.contains(own.low) && box.contains(own.high);
            }
        }
        expected.clear();
        for (const auto& [id, whole] : inside) {
            if (whole) {
                expected.insert(id);
            }
        }
        drawing::Box2 rectangle;
        rectangle.add(place);
        rectangle.add(drawing::P2{planar::toMm(other.x), planar::toMm(other.y)});
        const QList<QUuid> taken = c.page.chosen(c.inRectangle(rectangle));
        EXPECT_EQ(QSet<QUuid>(taken.begin(), taken.end()), expected) << round;
    }
    EXPECT_GT(found, 40);
    EXPECT_GT(several, 5);
}

TEST(BoardLayoutView, MoreClicksAtOnePlaceGoDown) {
    Canvas c(sample());
    // On a pad: the part, the track that ends there, and the copper area below it all.
    const Placement& part = *c.layout().placements.sorted().at(6);
    const PlacedPad pad = c.page.layout().parts().pads(part).front();
    const drawing::P2 at{planar::toMm(pad.pad.at.x), planar::toMm(pad.pad.at.y)};
    const QList<QUuid> all = c.under(at, 0.01);
    ASSERT_GE(all.size(), 3);
    EXPECT_TRUE(all.contains(part.id));
    c.select({});
    for (int round = 0; round < 2; ++round) {
        for (const QUuid& id : all) {
            c.select({c.below(at, 0.01)});
            EXPECT_EQ(c.selected(), QList<QUuid>{id});
        }
    }
    c.page.filter = {.tracks = false, .vias = false, .parts = true, .areas = false, .texts = false};
    c.select({});
    c.select({c.below(at, 0.01)});
    EXPECT_EQ(c.selected(), QList<QUuid>{part.id});
    EXPECT_EQ(c.below(at, 0.01), part.id); // there is nothing else to go to
    EXPECT_TRUE(c.below({-500, -500}, 0.01).isNull());
}

TEST(BoardLayoutView, ANetLightsUp) {
    Canvas c(sample());
    const Track& track = *c.layout().tracks.sorted().front();
    const auto lit = [&] {
        QSet<QUuid> nets;
        for (const int n : c.page.layout().scene().meeting(c.page.layout().scene().bounds())) {
            if (c.page.layout().scene().marksOf(n) & Lit) {
                nets.insert(c.page.layout().scene().shape(n).group);
            }
        }
        return nets;
    };
    EXPECT_TRUE(lit().isEmpty());
    c.page.light({track.id});
    EXPECT_EQ(lit(), QSet<QUuid>{track.net});
    // A click on a pad lights up what is joined to it.
    const Placement& part = *c.layout().placements.sorted().at(3);
    const PlacedPad pad = c.page.layout().parts().pads(part).back();
    ASSERT_FALSE(pad.net.isNull());
    ui::SheetHit hit;
    hit.annotation = part.id;
    hit.at = {planar::toMm(pad.pad.at.x), planar::toMm(pad.pad.at.y)};
    c.page.clicked(hit, 0.05);
    EXPECT_EQ(lit(), QSet<QUuid>{pad.net});
    c.page.light({});
    EXPECT_TRUE(lit().isEmpty());
}

// --- layers ---------------------------------------------------------------------------------------------

TEST(BoardLayoutView, PresetsAndGoingThroughLayers) {
    Look look = lookOf(stackOf(4));
    const auto shown = [&] {
        QStringList names;
        for (const LayerLook& l : look.layers) {
            const auto layer = boardLayer(l.layer);
            if (l.visible && layer && layer->kind != LayerKind::Outline) {
                names << titleOf(l.layer);
            }
        }
        names.sort();
        return names;
    };
    const QStringList copper{"Bottom copper", "Inner copper 1", "Inner copper 2", "Top copper"};
    show(LayoutPreset::Copper, look);
    EXPECT_EQ(shown(), copper);
    EXPECT_FALSE(look.fromBelow);
    show(LayoutPreset::Bottom, look);
    EXPECT_EQ(shown(), (QStringList{"Bottom copper", "Bottom silkscreen", "Notes, bottom"}));
    EXPECT_TRUE(look.fromBelow);
    show(LayoutPreset::Top, look);
    EXPECT_EQ(shown(), (QStringList{"Notes, top", "Top copper", "Top silkscreen"}));
    EXPECT_FALSE(look.fromBelow);
    show(LayoutPreset::All, look);
    EXPECT_EQ(shown().size(), 8);
    EXPECT_FALSE(shown().contains("Top mask openings"));

    QStringList way;
    for (int i = 0; i < 5; ++i) {
        goThrough(look, 1);
        way << titleOf(*look.active);
    }
    EXPECT_EQ(way, (QStringList{"Top copper", "Inner copper 1", "Inner copper 2", "Bottom copper", "Top copper"}));
    goThrough(look, -1);
    EXPECT_EQ(titleOf(*look.active), "Bottom copper");
    const std::vector<int> order = look.frontToBack();
    const auto nearest = std::ranges::find_if(order, [&](int layer) {
        return std::ranges::find(look.layers, layer, &LayerLook::layer)->place == LayerLook::Place::Between;
    });
    EXPECT_EQ(*nearest, look.active);
    show(LayoutPreset::Bottom, look);
    EXPECT_FALSE(look.active);
    goThrough(look, 1);
    EXPECT_EQ(titleOf(*look.active), "Bottom copper"); // the nearest from there

    // Every layer has a name and a number of its own.
    std::set<QString> titles;
    for (const LayerLook& l : look.layers) {
        EXPECT_FALSE(titleOf(l.layer).isEmpty());
        EXPECT_TRUE(titles.insert(titleOf(l.layer)).second) << titleOf(l.layer).toStdString();
        if (const auto layer = boardLayer(l.layer)) {
            EXPECT_EQ(sceneLayer(*layer), l.layer);
        }
    }
}

TEST(BoardLayoutView, HowLayersLookIsKept) {
    Look look = lookOf(stackOf(2));
    look.layers[5].colour = QColor(1, 2, 3);
    look.layers[5].opacity = 0.3;
    look.layers[6].visible = !look.layers[6].visible;
    look.fromBelow = true;
    const nlohmann::json j = nlohmann::json::parse(toJson(look).dump());
    Look back = lookOf(stackOf(4)); // of a board with more layers
    readLook(j, back);
    for (const LayerLook& l : look.layers) {
        const auto same = std::ranges::find(back.layers, l.layer, &LayerLook::layer);
        ASSERT_NE(same, back.layers.end());
        EXPECT_EQ(same->colour, l.colour);
        EXPECT_DOUBLE_EQ(same->opacity, l.opacity);
        EXPECT_EQ(same->visible, l.visible);
    }
    EXPECT_TRUE(back.fromBelow);
    const Look before = back;
    for (const char* bad : {"[]", R"({"from below":"no"})", "3", R"({"copper":7})", R"({"holes":{"colour":4,"opacity":"x","visible":2}})", R"({"holes":{"colour":"nothing"}})"}) {
        readLook(nlohmann::json::parse(bad), back);
        EXPECT_EQ(toJson(back), toJson(before)) << bad;
    }
}

// --- snapping -------------------------------------------------------------------------------------------

TEST(BoardLayoutView, SnapsToTheNearestThing) {
    Design d = sample(7, 0);
    d.layout.tracks = {};
    d.layout.vias = {};
    const Placement part = *d.layout.placements.sorted().front();
    const Point pad = Parts(d).pads(part).front().pad.at;
    const QUuid arc = QUuid::createUuid();
    d.layout.tracks.put({.id = arc, .layer = kTop, .width = 200'000, .from = mm(-30, -30), .to = mm(-28, -28), .over = mm(-28.585786, -29.414214)});
    Canvas c(std::move(d));
    SnapTo& to = c.page.snapping;
    const Look& look = c.page.look();
    to.pitch = 1'000'000;
    const auto at = [&](Point p) { return c.page.layout().snap(p, 300'000, look, to); };
    Snapped s = at(pad + mm(0.1, 0.05));
    EXPECT_EQ(s.to, SnapKind::Pad);
    EXPECT_EQ(s.at, pad);
    to.pads = false;
    EXPECT_NE(at(pad + mm(0.1, 0.05)).to, SnapKind::Pad);
    s = at(mm(-30.1, -29.95));
    EXPECT_EQ(s.to, SnapKind::End);
    EXPECT_EQ(s.at, mm(-30, -30));
    s = at(mm(-29.9, -28.1)); // the middle of the arc
    EXPECT_EQ(s.to, SnapKind::Centre);
    EXPECT_NEAR(static_cast<double>(s.at.x), -30e6, 2e3);
    EXPECT_NEAR(static_cast<double>(s.at.y), -28e6, 2e3);
    to.centres = to.ends = false;
    // The grid goes through the origin.
    to.origin = mm(0.25, -0.25);
    s = at(mm(-29.9, -28.1));
    EXPECT_EQ(s.to, SnapKind::Grid);
    EXPECT_EQ(s.at, mm(-29.75, -28.25));
    to.grid = false;
    EXPECT_EQ(at(mm(-29.9, -28.1)).at, mm(-29.9, -28.1));
    EXPECT_EQ(at(mm(-29.9, -28.1)).to, SnapKind::Nothing);
    // What cannot be seen holds nothing.
    to.pads = true;
    c.page.changeLook([](Look& l) { std::ranges::for_each(l.layers, [](LayerLook& one) { one.visible = false; }); });
    EXPECT_EQ(at(pad).to, SnapKind::Nothing);
}

// --- names ----------------------------------------------------------------------------------------------

TEST(BoardLayoutView, NamesStandOnTheirCopper) {
    Canvas c(sample());
    const LayoutScene& layout = c.page.layout();
    const Bounds all = layout.scene().bounds();
    EXPECT_TRUE(layout.names(all, c.page.look(), 2.0).empty()); // far away
    for (const bool below : {false, true}) {
        c.page.changeLook([&](Look& look) { look.fromBelow = below; });
        const auto names = layout.names(all, c.page.look(), 60.0);
        EXPECT_GT(names.size(), 100u);
        for (const CopperName& n : names) {
            EXPECT_GE(planar::toMm(n.height) * 60.0, 7.99);
            EXPECT_GT(n.angle, -90.0 - 1e-6);
            EXPECT_LE(n.angle, 90.0 + 1e-6);
            // Its middle lies on copper.
            const auto under = layout.scene().at(n.middle, 0, c.page.look().frontToBack());
            EXPECT_TRUE(std::ranges::any_of(under, [&](int s) {
                const auto layer = boardLayer(layout.scene().shape(s).layer);
                return layer && layer->kind == LayerKind::Copper;
            })) << n.text.toStdString();
        }
    }
    // Of a long track that is seen in part, the name stands in that part.
    Design d = bench::boardOf(2);
    d.layout.placements = {};
    const Net& net = d.circuit.nets.front();
    d.layout.tracks.put({.id = QUuid::createUuid(), .net = net.id, .layer = kTop, .width = 1'000'000, .from = mm(0, 0), .to = mm(100, 0)});
    Canvas one(std::move(d));
    const auto names = one.page.layout().names({mm(60, -5), mm(80, 5)}, one.page.look(), 40.0);
    ASSERT_EQ(names.size(), 1u);
    EXPECT_EQ(names.front().text, net.name);
    EXPECT_EQ(names.front().middle, mm(70, 0));
}

// --- properties -----------------------------------------------------------------------------------------

TEST(BoardLayoutView, PropertiesOfOneAndOfMany) {
    Design d = sample(7, 40);
    d.layout.origin = mm(10, 20);
    const auto tracks = d.layout.tracks.sorted();
    const QUuid a = tracks[0]->id, b = tracks[1]->id, via = d.layout.vias.begin()->id, part = d.layout.placements.sorted().front()->id;
    const auto of = [&](const QSet<QUuid>& ids, const char* key) -> Property {
        const auto all = propertiesOf(d, ids);
        const auto it = std::ranges::find(all, QLatin1String(key), &Property::key);
        return it == all.end() ? Property{} : *it;
    };
    EXPECT_EQ(titleOf(d, {a}), "Track");
    EXPECT_EQ(titleOf(d, {a, b}), "2 tracks");
    EXPECT_EQ(titleOf(d, {a, b, via}), "3 things");
    EXPECT_EQ(titleOf(d, {part}), "Part " + component(d.circuit, d.layout.placements.find(part)->component)->reference);
    EXPECT_TRUE(titleOf(d, {}).isEmpty());
    EXPECT_TRUE(propertiesOf(d, {}).isEmpty());

    EXPECT_EQ(of({a}, "from.x").value.toLongLong(), tracks[0]->from.x - mm(10, 20).x);
    EXPECT_TRUE(of({a}, "length").fixed);
    ASSERT_TRUE(setProperty(d, {a}, "width", QVariant::fromValue<qint64>(333'000)));
    EXPECT_EQ(d.layout.tracks.find(a)->width, 333'000);
    EXPECT_FALSE(of({a, b}, "width").value.isValid()) << "they differ";
    ASSERT_TRUE(setProperty(d, {a, b}, "width", QVariant::fromValue<qint64>(444'000)));
    EXPECT_EQ(of({a, b}, "width").value.toLongLong(), 444'000);
    EXPECT_FALSE(setProperty(d, {a, b}, "width", QVariant::fromValue<qint64>(444'000))) << "it is so already";

    // Of different kinds, what both have.
    EXPECT_EQ(of({a, via}, "locked").key, "locked");
    EXPECT_TRUE(of({a, via}, "width").key.isEmpty());
    ASSERT_TRUE(setProperty(d, {a, via}, "locked", true));
    EXPECT_TRUE(d.layout.tracks.find(a)->locked && d.layout.vias.find(via)->locked);
    EXPECT_TRUE(of({a}, "width").fixed);
    EXPECT_FALSE(setProperty(d, {a}, "width", QVariant::fromValue<qint64>(100'000))) << "it is locked";
    ASSERT_TRUE(setProperty(d, {a, b}, "width", QVariant::fromValue<qint64>(150'000)));
    EXPECT_EQ(d.layout.tracks.find(a)->width, 444'000);
    EXPECT_EQ(d.layout.tracks.find(b)->width, 150'000);

    // What cannot be is refused with the reason, and changes nothing.
    const Design before = d;
    QString why;
    EXPECT_FALSE(setProperty(d, {b}, "width", QVariant::fromValue<qint64>(0), &why));
    EXPECT_FALSE(why.isEmpty());
    why.clear();
    EXPECT_FALSE(setProperty(d, {b}, "to.x", QVariant::fromValue<qint64>(planar::kLimit), &why));
    EXPECT_FALSE(why.isEmpty());
    EXPECT_EQ(d.layout, before.layout);

    ASSERT_TRUE(setProperty(d, {part}, "side", QString("bottom")));
    ASSERT_TRUE(setProperty(d, {part}, "angle", -45.0));
    ASSERT_TRUE(setProperty(d, {part}, "at.y", QVariant::fromValue<qint64>(5'000'000)));
    const Placement& p = *d.layout.placements.find(part);
    EXPECT_TRUE(p.place.bottom);
    EXPECT_DOUBLE_EQ(p.place.angle, 315.0);
    EXPECT_EQ(p.place.at.y, planar::fromMm(25));
    EXPECT_FALSE(setProperty(d, {part}, "reference", QString("R99")));

    // Every property of every kind can be set to what it is, which changes nothing.
    const Design now = d;
    std::vector<QUuid> all;
    for (const auto& t : d.layout.areas) all.push_back(t.id);
    for (const auto& t : d.layout.drawings) all.push_back(t.id);
    for (const auto& t : d.layout.keepOuts) all.push_back(t.id);
    all.insert(all.end(), {a, b, via, part});
    for (const QUuid& id : all) {
        const auto properties = propertiesOf(d, {id});
        EXPECT_FALSE(properties.isEmpty());
        for (const Property& q : properties) {
            EXPECT_FALSE(q.label.isEmpty());
            EXPECT_FALSE(setProperty(d, {id}, q.key, q.value)) << q.key.toStdString();
        }
    }
    EXPECT_EQ(d.layout, now.layout);
}

TEST(BoardLayoutView, LengthsAreReadAndWritten) {
    EXPECT_EQ(shown(250'000, BoardUnit::Millimetre), "0.25 mm");
    EXPECT_EQ(shown(254'000, BoardUnit::Mil), "10 mil");
    EXPECT_EQ(shown(-1'500'000, BoardUnit::Millimetre, false), "-1.5");
    EXPECT_EQ(shown(-10, BoardUnit::Millimetre), "0 mm");
    EXPECT_EQ(shown(20'000'000, BoardUnit::Millimetre), "20 mm");
    EXPECT_EQ(readLength("0.2", BoardUnit::Millimetre), 200'000);
    EXPECT_EQ(readLength(" 0,2 ", BoardUnit::Millimetre), 200'000);
    EXPECT_EQ(readLength("10", BoardUnit::Mil), 254'000);
    EXPECT_EQ(readLength("10 mil", BoardUnit::Millimetre), 254'000);
    EXPECT_EQ(readLength("0.1 in", BoardUnit::Millimetre), 2'540'000);
    EXPECT_EQ(readLength("35 um", BoardUnit::Mil), 35'000);
    EXPECT_EQ(readLength("-1.27mm", BoardUnit::Mil), -1'270'000);
    for (const char* bad : {"", "mm", "1..2", "1e9", "1 2", "99999999999", "2 apples", "."}) {
        EXPECT_FALSE(readLength(bad, BoardUnit::Millimetre)) << bad;
    }
    for (const Length l : {1'000, 123'400, 99'999'900}) {
        EXPECT_EQ(readLength(shown(l, BoardUnit::Millimetre), BoardUnit::Mil), l);
    }
}

TEST(BoardLayoutView, TheOriginIsKeptInTheFile) {
    Design d = sample(2, 0);
    d.layout.origin = mm(12.5, -3);
    d.layout.keepOuts = {}; // whose lines are not in the layout's part of the file: they are sketches
    const Layout back = layoutFrom(nlohmann::json::parse(toJson(d.layout).dump()));
    EXPECT_EQ(back.origin, d.layout.origin);
    EXPECT_EQ(back, d.layout);
    d.layout.origin = {};
    EXPECT_FALSE(toJson(d.layout).contains("origin"));
}

TEST(BoardLayoutView, APictureOfABoard) { // to be looked at: build/layout-view.png
    Canvas c(sample());
    const Bounds all = c.page.layout().scene().bounds();
    const QSize size(1400, 1100);
    const double scale = std::min(size.width() / planar::toMm(all.high.x - all.low.x), size.height() / planar::toMm(all.high.y - all.low.y)) * 0.96;
    const QPointF middle(planar::toMm((all.low.x + all.high.x) / 2), planar::toMm((all.low.y + all.high.y) / 2));
    QImage picture = pictureOf(c.page.layout().scene(), c.page.look(), {middle, scale, false}, size);
    ASSERT_EQ(picture.size(), size);
    QPainter painter(&picture);
    c.page.paintOver(painter, {{planar::toMm(all.low.x), planar::toMm(all.low.y), planar::toMm(all.high.x), planar::toMm(all.high.y)}, scale, [&](drawing::P2 p) {
                                   return QPointF(0.5 * size.width() + (p.x - middle.x()) * scale, 0.5 * size.height() - (p.y - middle.y()) * scale);
                               }});
    painter.end();
    if (qEnvironmentVariableIsSet("BL_UPDATE_GOLDEN")) {
        EXPECT_TRUE(picture.save(QStringLiteral(BL_GOLDEN "/../../build/layout-view.png")));
    }
    QSet<QRgb> colours;
    for (int y = 0; y < size.height(); y += 3) {
        for (int x = 0; x < size.width(); x += 3) {
            colours.insert(picture.pixel(x, y));
        }
    }
    EXPECT_GT(colours.size(), 50);
}

} // namespace
} // namespace bl::board
