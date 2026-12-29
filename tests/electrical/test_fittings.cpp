#include "assembly/StandardParts.h"
#include "doc/Fitting.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/ShapeInfo.h"

#include <QTemporaryDir>
#include <gtest/gtest.h>

namespace bl::doc {
namespace {

TEST(ElectricalFittings, BothEndsOfEveryRange) {
    ASSERT_EQ(fittingFamilies().size(), 13u);
    for (const auto& family : fittingFamilies()) {
        for (auto p : family.choices) {
            for (bool angled : {false, true}) {
                if (angled && p.kind != "header" && p.kind != "socket") continue;
                p.angled = angled;
                SCOPED_TRACE(fittingDescription(p).toStdString());
                assembly::StandardPart request;
                request.fitting = p;
                QString why;
                auto m = assembly::standardPart(request, &why);
                ASSERT_TRUE(m) << why.toStdString();
                ASSERT_EQ(m->bodies.size(), 1u);
                const auto& shape = m->bodies.front().shape;
                EXPECT_TRUE(kernel::isValid(shape));
                EXPECT_EQ(kernel::computeStats(shape).solids, 1);
                EXPECT_TRUE(m->material.isSet());
                EXPECT_TRUE(m->color.has_value());
                ASSERT_EQ(m->connections.size(), 1u);
                const auto& c = m->connections.front();
                EXPECT_EQ(c.id, m->features.front().id);
                const auto& s = p.sizes;
                if (s.contains("Diameter")) {
                    EXPECT_EQ(c.kind, ConnectionKind::Clip);
                    EXPECT_TRUE(c.pins.empty());
                    EXPECT_EQ(c.largest, s["Diameter"]);
                    const double z = p.kind == "gland" ? (s["Height"] - s["Tail"]) / 2 : 0;
                    EXPECT_LT(c.axes.Location().Distance(gp_Pnt(0, 0, z)), 1e-8);
                    continue;
                }
                ASSERT_EQ(c.pins.size(), size_t(p.count * p.rows));
                const double pitch = s["Pitch"];
                const double z = p.kind == "block" ? s["Height"] * .4
                               : s["Height"] + (p.kind == "header" ? s["Body"] : 0) + (angled ? pitch * p.rows : 0);
                for (int i = 0; i < p.count * p.rows; ++i) {
                    const auto& pin = c.pins[i];
                    EXPECT_EQ(pin.number, QString::number(i + 1));
                    EXPECT_LT(pin.at.Distance(gp_Pnt((i / p.rows) * pitch, (i % p.rows) * pitch, z)), 1e-8);
                }
            }
        }
    }
}

TEST(ElectricalFittings, HeaderAndLastingPins) {
    const auto& header = fittingFamily(QStringLiteral("header"))->choices.back();
    auto m = fittingPart(header, nullptr);
    ASSERT_TRUE(m);
    ASSERT_EQ(m->bodies.size(), 1u);
    ASSERT_EQ(m->connections.size(), 1u);
    ASSERT_EQ(m->connections.front().pins.size(), 40u);
    auto before = *m;
    m->features.front().fitting->count = 6;
    rebuild(*m, &before);
    ASSERT_EQ(m->connections.size(), 1u);
    ASSERT_EQ(m->connections.front().pins.size(), 12u);
    EXPECT_EQ(m->connections.front().id, before.connections.front().id);
    for (size_t i = 0; i < 12; ++i) {
        EXPECT_EQ(m->connections.front().pins[i].number, before.connections.front().pins[i].number);
        EXPECT_LT(m->connections.front().pins[i].at.Distance(before.connections.front().pins[i].at), 1e-8);
    }
    int kept = 0;
    for (const auto& [face, name] : before.bodies.front().named.faces) {
        if (name.find("/Pin12/") == std::string::npos) continue;
        EXPECT_FALSE(m->bodies.front().named.find(name).empty());
        ++kept;
    }
    EXPECT_GT(kept, 0);
    QTemporaryDir dir;
    const auto path = dir.filePath(QStringLiteral("header.blpart"));
    ASSERT_TRUE(savePart(*m, path));
    auto loaded = loadPart(path);
    ASSERT_TRUE(loaded.ok);
    rebuild(loaded.model);
    EXPECT_EQ(loaded.model.features.front().fitting, m->features.front().fitting);
    ASSERT_EQ(loaded.model.connections.size(), 1u);
    EXPECT_EQ(loaded.model.connections.front().pins.size(), 12u);
}

} // namespace
} // namespace bl::doc
