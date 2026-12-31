#include "assembly/Bom.h"
#include "bench/PlugFixture.h"

#include <gtest/gtest.h>

namespace bl {
namespace {

TEST(ElectricalPlug, OneLockHoldsAllTwentyPinsFromAnArbitraryStart) {
    auto m = bench::connectorPair();
    const auto before = m.components.front().placement.trsf();
    bench::joinPair(m);
    ASSERT_EQ(m.mates.size(), 1u);
    ASSERT_TRUE(bench::joinedPair(m)) << m.mates[0].message.toStdString();
    const auto& plug = m.components.back();
    const auto& a = plug.part->connections.front();
    const auto& b = m.components.front().part->connections.front();
    EXPECT_NEAR(a.axes.Direction().Transformed(plug.shown()).Dot(b.axes.Direction().Transformed(before)), -1.,
                1e-9);
    for (size_t i = 0; i < 20; ++i) {
        EXPECT_EQ(m.mates[0].contacts[i].first, m.mates[0].contacts[i].second);
        EXPECT_LT(a.pins[i].at.Transformed(plug.shown()).Distance(b.pins[i].at.Transformed(before)), 1e-7);
    }
    auto items = assembly::billOfMaterials(m, assembly::BomKind::TopLevel, false);
    ASSERT_EQ(items.size(), 2u);
    EXPECT_EQ(items.back().maker, "Field");
    EXPECT_EQ(items.back().partNumber, "H1");
    EXPECT_THROW(bench::joinPair(m), std::runtime_error);
    assembly::unplug(m, plug.id);
    assembly::solve(m);
    EXPECT_TRUE(m.mates.empty());
    EXPECT_EQ(plug.freedom, 6);
}

TEST(ElectricalPlug, IncompatibleHalvesLeaveNoMateOrMovement) {
    for (int i = 0; i < 5; ++i) {
        auto m = bench::connectorPair();
        auto& c = m.components.back();
        const auto before = c.placement;
        auto p = std::make_shared<doc::PartModel>(*c.part);
        c.part = p;
        switch (i) {
        case 0:
            p->electrical.spec.kind = "socket";
            break;
        case 1:
            p->electrical.spec.matingNumber = "B2";
            break;
        case 2:
            p->electrical.spec.series = "Other";
            break;
        case 3:
            p->connections.front().pins.pop_back();
            break;
        case 4:
            p->connections.front().pins.back().at.SetX(4.2);
            break;
        }
        EXPECT_THROW(bench::joinPair(m), std::runtime_error);
        EXPECT_TRUE(m.mates.empty());
        EXPECT_EQ(before, c.placement);
    }
}

// Models of parts are rounded, and how deep a contact is modelled is the maker's business.
TEST(ElectricalPlug, RoundedPlacesAndDepthsStillFit) {
    auto m = bench::connectorPair();
    auto& c = m.components.back();
    auto p = std::make_shared<doc::PartModel>(*c.part);
    c.part = p;
    auto& group = p->connections.front();
    for (size_t i = 0; i < group.pins.size(); ++i) {
        const double side = i % 2 ? 1 : -1;
        group.pins[i].at.Translate(gp_Vec(group.axes.XDirection()) * (0.04 * side) + gp_Vec(group.axes.Direction()) * (0.5 * side));
    }
    bench::joinPair(m);
    ASSERT_EQ(m.mates.size(), 1u);
    EXPECT_EQ(m.mates.front().contacts.size(), 20u);
    EXPECT_EQ(m.mates.front().state, assembly::MateState::Ok);
    for (const auto& [socket, plug] : m.mates.front().contacts) {
        EXPECT_EQ(socket, plug);
    }
}

TEST(ElectricalPlug, AChangedPartBreaksItsOldContacts) {
    auto m = bench::connectorPair();
    bench::joinPair(m);
    auto& c = m.components.back();
    auto p = std::make_shared<doc::PartModel>(*c.part);
    c.part = p;
    p->electrical.number = "Replacement";
    assembly::solve(m);
    EXPECT_NE(m.mates.front().state, assembly::MateState::Ok);
    EXPECT_FALSE(m.mates.front().message.isEmpty());
}
} // namespace
} // namespace bl
