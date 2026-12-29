#include "assembly/AssemblyRebuild.h"
#include "assembly/MateGeometry.h"
#include "bench/BoardReload.h"
#include "doc/Document.h"
#include "doc/PartExchange.h"
#include "doc/PartFile.h"
#include "drawing/Projection.h"
#include "kernel/Export.h"
#include "spikes/board-reload/Board.h"

#include <BRepAdaptor_Surface.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <GProp_GProps.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Cylinder.hxx>

#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <numbers>

namespace bl::doc {
namespace {

constexpr auto mm = planar::kPerMm;

Feature boardFeature(std::shared_ptr<const BoardShape> data) {
    Feature f;
    f.type = FeatureType::Board;
    f.name = QStringLiteral("Board1");
    f.board = std::move(data);
    return f;
}

kernel::FaceRef target(const PartModel& part, const std::string& role) {
    for (const auto& body : part.bodies) {
        for (const auto& [face, name] : body.named.faces) {
            if (kernel::boardRole(name) == role) return kernel::referenceTo(body.named, face);
        }
    }
    ADD_FAILURE() << "Missing board face " << role;
    return {};
}

TEST(BoardShape, Reload) {
    using namespace assembly;
    auto card = std::make_shared<PartModel>();
    card->features.push_back(boardFeature(trial::card(false)));
    rebuild(*card);
    ASSERT_EQ(card->bodies.size(), 3u) << card->features[0].message.toStdString();
    const auto socket = card->bodies.back().id;
    const auto side = target(*card, "outline.3");

    // A locating pin on H3 and the plate top, and two free gauges on component faces.
    auto pin = std::make_shared<PartModel>();
    addImport(*pin, BRepPrimAPI_MakeCylinder(1.5, 5).Shape(), QStringLiteral("Pin"), {}, {});
    rebuild(*pin);
    kernel::FaceRef axis, base;
    for (const auto& [face, name] : pin->bodies.at(0).named.faces) {
        BRepAdaptor_Surface surface(face);
        if (surface.GetType() == GeomAbs_Cylinder) axis = kernel::referenceTo(pin->bodies[0].named, face);
        if (surface.GetType() == GeomAbs_Plane && surface.Plane().Location().Z() == 0) {
            base = kernel::referenceTo(pin->bodies[0].named, face);
        }
    }

    AssemblyModel a;
    a.components.resize(4);
    a.components[0].part = card;
    a.components[0].fixed = true;
    for (size_t i = 1; i < 4; ++i) a.components[i].part = pin;
    const auto mate = [&](int i, MateType type, const kernel::FaceRef& face, const std::string& role) {
        Mate m;
        m.type = type;
        m.name = mateName(a, type);
        m.refs[0].component = a.components[i].id;
        m.refs[0].face = face;
        if (i == 2) {
            m.refs[0].kind = MateRef::Kind::Plane;
            m.refs[0].plane = 2; // the gauge's YZ plane
        }
        m.refs[1].component = a.components[0].id;
        m.refs[1].face = target(*card, role);
        orient(a, m);
        a.mates.push_back(m);
    };
    mate(1, MateType::Concentric, axis, "H3");
    mate(1, MateType::Coincident, base, "top");
    std::string wall;
    for (const auto& [face, name] : card->bodies.back().named.faces) {
        if (std::abs(kernel::signatureOf(face).centroid.X() - 29) < 1e-6) wall = kernel::boardRole(name);
    }
    ASSERT_FALSE(wall.empty());
    mate(2, MateType::Coincident, {}, wall);
    mate(3, MateType::Coincident, base, "R1");
    solve(a);
    for (const auto& m : a.mates) ASSERT_EQ(m.state, MateState::Ok) << m.message.toStdString();

    EXPECT_NEAR(a.components[2].placement.position.X(), 29, 1e-5);
    auto changed = std::make_shared<PartModel>(*card);
    changed->features.front().board = trial::card(true);
    rebuild(*changed, card.get());
    ASSERT_EQ(changed->bodies.size(), 2u);
    EXPECT_EQ(changed->bodies.back().id, socket);
    EXPECT_EQ(kernel::resolve({&changed->bodies.front().named}, side).status, kernel::RefStatus::Exact);
    a.components.front().part = changed;
    solve(a);
    for (int i = 0; i < 3; ++i) EXPECT_EQ(a.mates[i].state, MateState::Ok) << a.mates[i].message.toStdString();
    EXPECT_EQ(a.mates.back().state, MateState::Broken);
    EXPECT_TRUE(a.mates.back().message.contains(QStringLiteral("R1"))) << a.mates.back().message.toStdString();
    EXPECT_NEAR(a.components[2].placement.position.X(), 36, 1e-5);
    EXPECT_LT(gp_Pnt(a.components[1].placement.position).Distance(gp_Pnt(5, 5, 1.6)), 1e-5);
}

TEST(BoardShape, EqualGeometryCannotReplaceAReference) {
    PartModel m;
    auto board = trial::card(false);
    m.features.push_back(boardFeature(board));
    rebuild(m);
    ASSERT_EQ(m.bodies.size(), 3u);
    const auto face = target(m, "R1");
    const auto& resistor = m.bodies[1].named;
    TopExp_Explorer it(resistor.shape, TopAbs_EDGE);
    const auto edge = kernel::edgeReferenceTo(resistor, TopoDS::Edge(it.Current()));
    auto next = std::make_shared<BoardShape>(*board);
    next->placements.front().reference = "R2";
    m.features.front().board = next;
    rebuild(m);
    EXPECT_EQ(kernel::resolve({&m.bodies.at(1).named}, face).status, kernel::RefStatus::Missing);
    EXPECT_EQ(kernel::resolveEdge({&m.bodies.at(1).named}, edge).status, kernel::RefStatus::Missing);
}

TEST(BoardShape, ArcsHolesAndSection) {
    PartModel m;
    auto b = trial::card(false);
    b->cutouts.push_back({{"a", {10 * mm, 20 * mm}, {14 * mm, 20 * mm}, planar::Point{12 * mm, 18 * mm}},
                          {"b", {14 * mm, 20 * mm}, {10 * mm, 20 * mm}, planar::Point{12 * mm, 22 * mm}}});
    m.features.push_back(boardFeature(b));
    rebuild(m);
    ASSERT_EQ(m.bodies.size(), 3u) << m.features.front().message.toStdString();
    GProp_GProps properties;
    BRepGProp::VolumeProperties(m.bodies[0].shape, properties);
    EXPECT_NEAR(properties.Mass(), (2400 - std::numbers::pi * (4 + 2.25)) * 1.6, 1e-6);
    EXPECT_NEAR(target(m, "bottom").signature.centroid.Z(), 0, 1e-6);
    EXPECT_NEAR(target(m, "top").signature.centroid.Z(), 1.6, 1e-6);
    EXPECT_NEAR(target(m, "J1").signature.centroid.Z(), 7.6, 1e-6);
    EXPECT_NEAR(target(m, "R1").signature.centroid.Z(), -1, 1e-6);
    const auto hole = kernel::resolve({&m.bodies[0].named}, target(m, "H3"));
    ASSERT_EQ(hole.status, kernel::RefStatus::Exact);
    EXPECT_NEAR(BRepAdaptor_Surface(hole.face).Cylinder().Radius(), 1.5, 1e-7);
    std::vector<kernel::NamedShape> bodies;
    for (auto& body : m.bodies) bodies.push_back(body.named);
    drawing::ProjectionOptions options;
    options.section = gp_Pln(gp_Pnt(0, 0, 0.8), gp::DZ());
    const auto view = drawing::project(bodies, {}, options);
    EXPECT_TRUE(view.error.empty()) << view.error;
    EXPECT_FALSE(view.cuts.empty());
    EXPECT_FALSE(view.lines.empty());
    QTemporaryDir dir;
    const auto path = dir.filePath("card.step").toStdWString();
    const auto out = kernel::exportBodies(exportBodiesOf(m, false), path, kernel::ExportFormat::Step);
    ASSERT_TRUE(out.ok) << out.error;
    EXPECT_GT(std::filesystem::file_size(path), 0u);
}

TEST(BoardShape, HolesAcrossTheEdgeAndEachOther) {
    PartModel m;
    auto b = trial::card(false);
    b->placements.clear();
    // Two half holes on the left edge, a quarter on a corner, and two that make a figure of eight.
    b->holes = {{"H3", {5 * mm, 5 * mm}, 3 * mm, true}, {"P1", {0, 10 * mm}, 2 * mm, true}, {"P2", {0, 14 * mm}, 2 * mm, true},
                {"C1", {60 * mm, 40 * mm}, 2 * mm, false}, {"S1", {30 * mm, 20 * mm}, 2 * mm, false},
                {"S2", {31 * mm, 20 * mm}, 2 * mm, false}};
    m.features.push_back(boardFeature(b));
    rebuild(m);
    ASSERT_EQ(m.bodies.size(), 1u) << m.features.front().message.toStdString();
    GProp_GProps properties;
    BRepGProp::VolumeProperties(m.bodies[0].shape, properties);
    constexpr double pi = std::numbers::pi;
    const double eight = 2 * pi - (2 * std::acos(0.5) - 0.5 * std::sqrt(3)); // two circles less what they share
    EXPECT_NEAR(properties.Mass(), (2400 - 2.25 * pi - pi - pi / 4 - eight) * 1.6, 1e-6);
    for (const auto* name : {"top", "bottom", "outline.4", "H3", "P1", "P2", "C1", "S1", "S2"}) {
        EXPECT_EQ(kernel::resolve({&m.bodies[0].named}, target(m, name)).status, kernel::RefStatus::Exact) << name;
    }
    // A hole that is nowhere on the board is said to be so, by its name.
    b = std::make_shared<BoardShape>(*b);
    b->holes.push_back({"H9", {200 * mm, 5 * mm}, 2 * mm, false});
    m.features.front().board = b;
    rebuild(m);
    EXPECT_EQ(m.features.front().state, FeatureState::Error);
    EXPECT_TRUE(m.features.front().message.contains("H9")) << m.features.front().message.toStdString();
}

TEST(BoardShape, NamesOfOtherFeaturesAreNotTheBoards) {
    EXPECT_EQ(kernel::boardRole("key/Board/J1/left"), "J1/left");
    EXPECT_TRUE(kernel::boardRole("other/Blend(key/Board/top)").empty());
    EXPECT_TRUE(kernel::boardRole("Board").empty());
}

TEST(BoardShape, SavedModelsAndUndo) {
    Document d(DocumentType::Part, QStringLiteral("Board"), {});
    auto b = trial::card(false);
    b->models["socket"] = BRepPrimAPI_MakeCylinder(1, 5).Shape();
    b->areas = {{b->outline, true, {}}, {b->outline, false, 8 * mm}};
    d.transact(QStringLiteral("Board"), [&](PartModel& m) {
        m.features.push_back(boardFeature(b));
        return true;
    });
    ASSERT_EQ(d.model().bodies.size(), 3u);
    QTemporaryDir folder;
    for (const bool plain : {true, false}) {
        const auto path = folder.filePath("card.blpart");
        QString error;
        ASSERT_TRUE(savePart(d.model(), path, &error, {}, plain, false)) << error.toStdString();
        auto opened = loadPart(path);
        ASSERT_TRUE(opened.ok) << opened.error.toStdString();
        rebuild(opened.model);
        ASSERT_EQ(opened.model.bodies.size(), 3u);
        const auto& data = *opened.model.features.at(0).board;
        EXPECT_EQ(opened.model.bodies[2].id, d.model().bodies[2].id);
        EXPECT_EQ(data.placements.at(1).pins.at(0).signal, "Supply");
        EXPECT_EQ(data.areas.at(1).height, 8 * mm);
        EXPECT_FALSE(data.areas.at(0).height);
        EXPECT_TRUE(data.holes.at(0).plated);
        EXPECT_TRUE(opened.model.bodies[2].shape.IsPartner(data.models.at("socket")));
    }
    d.transact(QStringLiteral("Replace"), [](PartModel& m) {
        m.features.front().board = trial::card(true);
        return true;
    });
    EXPECT_EQ(d.model().bodies.size(), 2u);
    d.undo();
    EXPECT_EQ(d.model().bodies.size(), 3u);
    d.redo();
    EXPECT_EQ(d.model().bodies.size(), 2u);
}

TEST(BoardShape, ArrayOfFiveHundred) {
    auto m = bench::boardArray();
    bench::buildAndMove(m);
    ASSERT_TRUE(bench::boardMoved(m)) << m.features[0].message.toStdString();
}

} // namespace
} // namespace bl::doc
