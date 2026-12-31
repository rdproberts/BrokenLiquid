// Every complete component in the built-in library has to fit its own pads.
#include "board/Library.h"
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
        auto inside = [&](const gp_Pnt& p) {
            return std::hypot(p.X() - planar::toMm(pad.at.x), p.Y() - planar::toMm(pad.at.y)) <
                   0.5 * planar::toMm(pad.hole->width);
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
                EXPECT_EQ(footprintOf(*choice.package).pads, fp->pads);
                const auto faults = faultsOf(*fp, kernel::packageBody(formOf(*choice.package)));
                EXPECT_TRUE(faults.empty()) << faults.join("; ").toStdString();
            } else {
                checkModel(whole.models.value(choice.model), *fp);
            }
        }
    }
    EXPECT_GE(count, 50);
}

} // namespace
