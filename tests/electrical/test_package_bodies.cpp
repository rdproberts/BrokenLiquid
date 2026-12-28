// 3D bodies of packages: as large as the data sheets say, and with their leads on the pads.

#include "bench/PackageFixture.h"
#include "board/PackageForm.h"
#include "kernel/Mesher.h"

#include <BRepAlgoAPI_Common.hxx>
#include <BRepBndLib.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopoDS.hxx>
#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <iostream>
#include <map>
#include <set>

using namespace bl;
using namespace bl::board;
using namespace bl::bench;
using kernel::PackageBody;
using kernel::PackageMaterial;

namespace {

struct Size {
    double x, y, z;
};
Bnd_Box boxOf(const TopoDS_Shape& shape) {
    Bnd_Box box;
    BRepBndLib::AddOptimal(shape, box, false, false);
    return box;
}
PackageBody bodyOf(const Package& p, BodySize size = BodySize::Largest) { return kernel::packageBody(formOf(p, size)); }

double volumeOf(const TopoDS_Shape& shape) {
    GProp_GProps props;
    BRepGProp::VolumeProperties(shape, props);
    return props.Mass();
}

template <class F> std::string reason(F&& f) {
    try {
        f();
    } catch (const std::runtime_error& e) {
        return e.what();
    }
    return "accepted";
}

int trianglesOf(const TopoDS_Shape& shape) { // with those of one shape counted wherever it is
    int count = 0;
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        TopLoc_Location at;
        if (const auto mesh = BRep_Tool::Triangulation(TopoDS::Face(it.Current()), at); !mesh.IsNull()) {
            count += mesh->NbTriangles();
        }
    }
    return count;
}

std::string faults(const Package& p, const PackageBody& body, double fillet = 0.0) { return faultsOf(footprintOf(p), body, fillet).join("; ").toStdString(); }

} // namespace

TEST(BoardPackageBodies, SizesAreTheDataSheets) {
    // Over everything, from the drawings named in PackageFixture.h: the greatest size and the middle one.
    const std::vector<std::tuple<Package, Size, Size>> known{
        {resistor0603(), {1.70, 0.90, 0.55}, {1.60, 0.80, 0.45}},   {resistor1206(), {3.15, 1.65, 0.65}, {3.05, 1.55, 0.575}},
        {sma(), {5.28, 2.79, 2.29}, {5.105, 2.665, 2.135}},          {smf(), {3.90, 1.90, 1.08}, {3.70, 1.80, 0.98}},
        {sot23(), {3.00, 3.10, 1.25}, {2.80, 2.95, 1.075}},          {soic8(), {6.20, 5.00, 1.75}, {6.00, 4.90, 1.55}},
        {soic16(), {10.65, 10.50, 2.65}, {10.325, 10.30, 2.50}},     {tssop8(), {6.40, 3.10, 1.20}, {6.40, 3.00, 1.20}},
        {lqfp48(), {9.00, 9.00, 1.60}, {9.00, 9.00, 1.60}},          {qfn32(), {5.05, 5.05, 1.00}, {5.00, 5.00, 0.90}},
        {dfn8(), {3.10, 3.10, 0.80}, {3.00, 3.00, 0.75}},            {bga100(), {9.10, 9.10, 1.19}, {9.00, 9.00, 1.09}},
        {plcc44(), {17.65, 17.65, 4.57}, {17.525, 17.525, 4.385}},
    };
    for (const auto& [p, largest, usual] : known) {
        for (const auto& [size, expected] : {std::pair(BodySize::Largest, largest), std::pair(BodySize::Usual, usual)}) {
            const Bnd_Box box = boxOf(bodyOf(p, size).shape.shape);
            const gp_Pnt low = box.CornerMin(), high = box.CornerMax();
            SCOPED_TRACE(p.name.toStdString() + (size == BodySize::Usual ? ", usual" : ", largest"));
            EXPECT_NEAR(high.X() - low.X(), expected.x, 2e-6);
            EXPECT_NEAR(high.Y() - low.Y(), expected.y, 2e-6);
            EXPECT_NEAR(high.Z(), expected.z, 2e-6);
            EXPECT_NEAR(low.Z(), 0.0, 2e-6); // it stands on the board
            EXPECT_NEAR(high.X() + low.X(), 0.0, 2e-6);
            EXPECT_NEAR(high.Y() + low.Y(), 0.0, 2e-6);
        }
    }
    // With leads in holes.
    const Bnd_Box dip = boxOf(bodyOf(dip8()).shape.shape), diode = boxOf(bodyOf(do41()).shape.shape), can = boxOf(bodyOf(upright(6.3, 11.0, 2.5, 0.5)).shape.shape);
    EXPECT_NEAR(dip.CornerMax().X() - dip.CornerMin().X(), 7.62 + 0.355, 2e-6);
    EXPECT_NEAR(dip.CornerMax().Z(), 5.33, 2e-6);
    EXPECT_LT(dip.CornerMin().Z(), -2.0);
    EXPECT_NEAR(diode.CornerMax().X() - diode.CornerMin().X(), 10.16 + 0.86, 1e-3);
    EXPECT_NEAR(diode.CornerMax().Z(), 2.7, 1e-3);
    EXPECT_NEAR(can.CornerMax().X() - can.CornerMin().X(), 6.3, 1e-3);
    EXPECT_NEAR(can.CornerMax().Z(), 11.0, 2e-6);
}

TEST(BoardPackageBodies, EveryLeadIsOnItsPad) {
    int looked = 0;
    for (const auto& all : {manyPackages(), thirtyPackages()}) {
        for (const Package& p : all) {
            for (const BodySize size : {BodySize::Largest, BodySize::Usual}) {
                const PackageBody body = bodyOf(p, size);
                ASSERT_EQ(faults(p, body), "") << p.name.toStdString() << " with " << p.pins << " pins, pitch " << p.pitch;
                std::set<std::string> feet;
                for (const kernel::PackageFoot& foot : kernel::feetOf(body)) {
                    feet.insert(foot.name);
                }
                ASSERT_EQ(feet.size(), leadsOf(p).size()) << p.name.toStdString();
                ++looked;
            }
        }
    }
    EXPECT_GT(looked, 400);
}

// The solder needs its room all round a lead: at the end, at the heel and at the sides.
TEST(BoardPackageBodies, LeadsLeaveRoomForTheSolder) {
    const LandRules rules;
    const auto look = [&](const Package& p, LandRules::Lead lead) {
        SCOPED_TRACE(p.name.toStdString());
        const auto& goals = rules.goals[lead][1];
        const Footprint f = footprintOf(p);
        for (const BodySize size : {BodySize::Largest, BodySize::Usual}) {
            int found = 0;
            for (const kernel::PackageFoot& foot : kernel::feetOf(bodyOf(p, size))) {
                if (foot.name != "Pin(1)") {
                    continue;
                }
                ++found;
                const Pad& pad = f.pads[0]; // on the left
                double left = 1e9, right = -1e9, low = 1e9, high = -1e9;
                for (const gp_Pnt& at : foot.outline) {
                    left = std::min(left, at.X()), right = std::max(right, at.X());
                    low = std::min(low, at.Y()), high = std::max(high, at.Y());
                }
                const double x = planar::toMm(pad.at.x), y = planar::toMm(pad.at.y), w = 0.5 * planar::toMm(pad.size.x), h = 0.5 * planar::toMm(pad.size.y);
                EXPECT_GE(left - (x - w), goals.toe - 0.011);
                EXPECT_GE(x + w - right, goals.heel - 0.011);
                EXPECT_GE(low - (y - h), goals.side - 0.011);
                EXPECT_GE(y + h - high, goals.side - 0.011);
            }
            EXPECT_EQ(found, 1);
        }
        EXPECT_EQ(faults(p, bodyOf(p), std::min({goals.toe, goals.heel, goals.side}) - 0.001), "");
    };
    look(resistor0402(), LandRules::SmallChipEnd);
    look(resistor0603(), LandRules::ChipEnd);
    look(resistor1206(), LandRules::ChipEnd);
    look(sma(), LandRules::Inward);
    look(smf(), LandRules::FlatOut);
    look(sot23(), LandRules::Gull);
    look(soic8(), LandRules::Gull);
    look(soic16(), LandRules::Gull);
    look(tssop8(), LandRules::Gull);
    look(plcc44(), LandRules::Rolled);
}

TEST(BoardPackageBodies, PiecesAreSoundAndFew) {
    for (const Package& p : thirtyPackages()) {
        SCOPED_TRACE(p.name.toStdString());
        const PackageBody body = bodyOf(p);
        std::map<const TopoDS_TShape*, int> shapes;
        std::map<PackageMaterial, int> materials;
        int faces = 0;
        for (const PackageBody::Piece& piece : body.pieces) {
            ++materials[piece.material];
            NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> own;
            TopExp::MapShapes(piece.solid, TopAbs_FACE, own);
            faces += own.Extent();
            if (shapes[piece.solid.TShape().get()]++) {
                continue; // the same as one before
            }
            ASSERT_EQ(piece.solid.ShapeType(), TopAbs_SOLID) << piece.name;
            ASSERT_TRUE(BRepCheck_Analyzer(piece.solid).IsValid()) << piece.name;
            ASSERT_GT(volumeOf(piece.solid), 0.0) << piece.name;
            for (TopExp_Explorer it(piece.solid, TopAbs_SHELL); it.More(); it.Next()) {
                ASSERT_TRUE(BRep_Tool::IsClosed(it.Current())) << piece.name;
            }
            ASSERT_LE(own.Extent(), 18) << piece.name;
        }
        EXPECT_EQ(static_cast<int>(body.shape.faces.size()), faces);
        EXPECT_GE(materials[PackageMaterial::Metal], p.pins - static_cast<int>(p.without.size()));
        EXPECT_LE(shapes.size(), 9u);
        EXPECT_FALSE(body.shape.find("Body/Top").empty() && p.kind != PackageKind::Lying);
        EXPECT_FALSE(body.shape.find(p.kind == PackageKind::BallGrid ? "Pin(A1)/Bottom" : "Pin(1)/Bottom").empty());

        // They touch, and do not go into each other.
        if (body.pieces.size() < 60) {
            for (std::size_t i = 0; i < body.pieces.size(); ++i) {
                for (std::size_t k = i + 1; k < body.pieces.size(); ++k) {
                    Bnd_Box a = boxOf(body.pieces[i].solid);
                    a.SetGap(-1e-5);
                    if (!a.IsOut(boxOf(body.pieces[k].solid))) {
                        EXPECT_LT(volumeOf(BRepAlgoAPI_Common(body.pieces[i].solid, body.pieces[k].solid).Shape()), 1e-6)
                            << body.pieces[i].name << " and " << body.pieces[k].name;
                    }
                }
            }
        }
    }
}

TEST(BoardPackageBodies, WhatDoesNotFitIsTold) {
    const Package p = soic8();
    const PackageBody body = bodyOf(p);
    Footprint f = footprintOf(p);
    const auto told = [&] { return faultsOf(f, body).join("; ").toStdString(); };
    EXPECT_EQ(told(), "");

    f.body.offset[1] = 0.2; // the leads are 0.51 mm wide, the pads 0.66
    EXPECT_NE(told().find("Lead 1 of the 3D body reaches 0.06 mm"), std::string::npos) << told();
    f.body.offset[1] = 5.0;
    EXPECT_NE(told().find("reaches out of the courtyard"), std::string::npos) << told();
    f.body.offset[1] = 0.0;
    f.body.turn[2] = 180.0; // pin 1 on pad 5: nothing is beside its pad but every lead
    EXPECT_NE(told().find("Lead 1 of the 3D body reaches"), std::string::npos) << told();
    f.body.turn[2] = 0.0;
    f.body.offset[2] = 1.0; // in the air
    EXPECT_NE(told().find("No lead of the 3D body stands on pad 1"), std::string::npos) << told();
    f.body.offset[2] = 0.0;
    f.pads[2].number = "9";
    EXPECT_NE(told().find("Lead 3 of the 3D body has no pad to stand on"), std::string::npos) << told();
    EXPECT_NE(told().find("No lead of the 3D body stands on pad 9"), std::string::npos) << told();
    EXPECT_NE(faults(p, body, 0.3), "");

    Footprint holes = footprintOf(dip8());
    EXPECT_EQ(faultsOf(holes, bodyOf(dip8())).size(), 0);
    holes.pads[3].hole->width = holes.pads[3].hole->height = 400'000;
    EXPECT_NE(faultsOf(holes, bodyOf(dip8())).join("; ").toStdString().find("Lead 4 of the 3D body does not go through its hole"), std::string::npos);

    Package close = do41();
    close.span = 6.0;
    EXPECT_EQ(reason([&] { formOf(close); }), "The holes are too close to the body for leads that are bent down. Put them further apart.");
    Package beside = upright(5.0, 11.0, 5.0, 0.5);
    EXPECT_EQ(reason([&] { formOf(beside); }), "The leads come out beside the body. Check its diameter, and the distance of the holes.");
    Package flat = bga100();
    flat.height = 0.3;
    EXPECT_EQ(reason([&] { formOf(flat); }), "The package is hardly higher than its balls. Check its height and their diameter.");
    EXPECT_NE(reason([] { kernel::packageBody({}); }), "accepted");
    kernel::PackageForm wrong;
    wrong.blocks.push_back({"Body", PackageMaterial::Mould, 0, 0, 1, 1, 2, 1});
    EXPECT_NE(reason([&] { kernel::packageBody(wrong); }).find("Body"), std::string::npos);
}

TEST(BoardPackageBodies, AFullBoardIsLight) {
    const auto start = std::chrono::steady_clock::now();
    std::vector<PackageBody> kinds;
    for (const Package& p : thirtyPackages()) {
        kinds.push_back(bodyOf(p));
        kernel::triangulate(kinds.back().shape.shape, 0.05, 0.5);
    }
    ASSERT_EQ(kinds.size(), 30u);
    std::vector<TopoDS_Shape> placed;
    for (int i = 0; i < 500; ++i) {
        gp_Trsf at;
        at.SetTranslation(gp_Vec(20.0 * (i % 25), 20.0 * (i / 25), 0.0));
        placed.push_back(kinds[static_cast<std::size_t>(i % 30)].shape.shape.Moved(TopLoc_Location(at)));
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    int triangles = 0, own = 0;
    std::ostringstream list;
    std::set<const void*> seen;
    for (std::size_t i = 0; i < kinds.size(); ++i) {
        const int count = trianglesOf(kinds[i].shape.shape);
        for (const PackageBody::Piece& piece : kinds[i].pieces) {
            if (seen.insert(piece.solid.TShape().get()).second) {
                own += trianglesOf(piece.solid);
            }
        }
        list << thirtyPackages()[i].name.toStdString() << " " << count << ", ";
        const Package& p = thirtyPackages()[i];
        const bool round = p.kind == PackageKind::Upright || p.kind == PackageKind::Lying;
        EXPECT_LT(count, round ? 1500 : p.pins * 60 + 150) << p.name.toStdString();
    }
    for (const TopoDS_Shape& shape : placed) {
        triangles += trianglesOf(shape);
        ASSERT_TRUE(shape.IsPartner(kinds[(&shape - placed.data()) % 30].shape.shape)); // shared, not copied
    }
    RecordProperty("seconds", std::to_string(seconds));
    RecordProperty("triangles", triangles);
    RecordProperty("trianglesKept", own);
    RecordProperty("kinds", list.str());
    EXPECT_LT(seconds, 5.0);       // 0.2 s when nothing else runs
    EXPECT_LT(triangles, 1'000'000);
    EXPECT_LT(own, 20'000);
}
