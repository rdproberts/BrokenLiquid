// Every complete component in the built-in library has to fit its own pads.
#include "bench/Starter.h"
#include "board/Library.h"
#include <QElapsedTimer>
#include "board/PackageForm.h"

#include <BRepBndLib.hxx>
#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <Bnd_Box.hxx>
#include <TopExp_Explorer.hxx>
#include <algorithm>
#include <cmath>
#include <gtest/gtest.h>
#include <sstream>

using namespace bl;
using namespace bl::board;

namespace {

// The mechanical models have separate solids for the pins or locating boss.
// Check their actual cross sections, including the unplated hole of a spacer.
void checkModel(const QByteArray& data, const Footprint& footprint) {
    TopoDS_Shape shape;
    std::istringstream stream(data.toStdString());
    BRepTools::Read(shape, stream, BRep_Builder());
    ASSERT_FALSE(shape.IsNull());
    kernel::PackageBody leads;
    bool seated = false;
    for (TopExp_Explorer it(shape, TopAbs_SOLID); it.More(); it.Next()) {
        Bnd_Box box;
        BRepBndLib::AddOptimal(it.Current(), box, false, false);
        if (box.CornerMin().Z() < -0.001) {
            leads.pieces.push_back({"Lead", kernel::PackageMaterial::Metal, it.Current()});
        } else {
            seated |= std::abs(box.CornerMin().Z()) < .001;
        }
    }
    EXPECT_TRUE(seated);
    const auto feet = kernel::feetOf(leads);
    ASSERT_EQ(feet.size(), footprint.pads.size());
    for (const Pad& pad : footprint.pads) {
        ASSERT_TRUE(pad.hole);
        const auto opening = holeOf(pad);
        auto inside = [&](const gp_Pnt& p) {
            return opening.contains(planar::Point{planar::fromMm(p.X()), planar::fromMm(p.Y())});
        };
        EXPECT_EQ(std::ranges::count_if(feet,
                                        [&](const auto& f) {
                                            return f.through && !f.outline.empty() &&
                                                   std::ranges::all_of(f.outline, inside);
                                        }),
                  1);
    }
}

TEST(BoardStarter, SymbolsFootprintsAndBodies) {
    const auto library = Library::program();
    ASSERT_TRUE(library->faults().empty()) << library->faults().join("; ").toStdString();
    int count = 0;
    for (const auto& part : library->parts()) {
        if (part->footprints.empty()) { // the separate symbols are in the same picker
            continue;
        }
        ++count;
        SCOPED_TRACE(part->name.toStdString());
        const auto whole = library->whole(*part);
        EXPECT_TRUE(part->built.isEmpty());
        EXPECT_TRUE(faultsOf(whole).empty()) << faultsOf(whole).join("; ").toStdString();
        ASSERT_TRUE(whole.symbol);
        EXPECT_TRUE(faultsOf(*whole.symbol).empty());
        for (const auto& unit : whole.symbol->units) {
            EXPECT_FALSE(unit.drawing(electrical::SymbolStyle::Iec).empty());
            EXPECT_FALSE(unit.drawing(electrical::SymbolStyle::Ansi).empty());
        }
        for (const auto& choice : part->footprints) {
            const auto fp = whole.footprints.value(choice.footprint);
            ASSERT_TRUE(fp);
            EXPECT_TRUE(faultsOf(*fp).empty()) << faultsOf(*fp).join("; ").toStdString();
            if (choice.package) {
                auto calculated = footprintOf(*choice.package);
                // The SN and SL drawings limit the heel extension. Keep the
                // calculated pitch, number and shape, and check the limits too.
                if (fp->name == "SOIC-8-SN" || fp->name == "SOIC-14-SL") {
                    for (auto& pad : calculated.pads) {
                        pad.at.x = planar::fromMm(pad.at.x < 0 ? -2.70 : 2.70);
                        pad.size = {planar::fromMm(fp->name == "SOIC-8-SN" ? 1.55 : 1.50), planar::fromMm(.60)};
                        pad.corner = planar::fromMm(.15);
                    }
                }
                EXPECT_EQ(calculated.pads, fp->pads);
                EXPECT_EQ(starterFootprint(*choice.package)->pads, fp->pads);
                const auto faults = faultsOf(*fp, kernel::packageBody(formOf(*choice.package)));
                EXPECT_TRUE(faults.empty()) << faults.join("; ").toStdString();
            } else {
                checkModel(whole.models.value(choice.model), *fp);
            }
        }
    }
    EXPECT_GE(count, 100);
}

TEST(BoardStarter, RegulatorOrder) {
    const auto part = Library::program()->find("Voltage regulator SOT-23");
    ASSERT_TRUE(part);
    EXPECT_TRUE(part->description.contains("SOT23R"));
    const auto* choice = part->choice("SOT-23");
    ASSERT_TRUE(choice);
    EXPECT_EQ(choice->pinOf("1"), "2"); // ground
    EXPECT_EQ(choice->pinOf("2"), "3"); // output
    EXPECT_EQ(choice->pinOf("3"), "1"); // input
}

TEST(BoardStarter, LoadAndMakeComponent) {
    QElapsedTimer timer;
    timer.start();
    const int complete = bench::readStarter();
    RecordProperty("load_us", int(timer.nsecsElapsed() / 1000));
    EXPECT_GE(complete, 100);
    const auto made = bench::dualAmplifier();
    EXPECT_TRUE(faultsOf(made).empty());
    ASSERT_TRUE(made.footprints.contains("SOIC-8"));
    EXPECT_EQ(made.footprints.value("SOIC-8")->pads.size(), 8);
}

} // namespace
