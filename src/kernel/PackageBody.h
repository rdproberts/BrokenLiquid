#pragma once

// 3D bodies of electronic parts, put together from a few simple pieces so that a board can have hundreds of them. Who knows
// packages (src/board) says which pieces; the making is here, for everyone who has shapes. Millimetres; the board's surface is
// z = 0 with the part above it, and leads in holes go below.

#include "kernel/Import.h"
#include "kernel/Naming.h"

#include <gp_Trsf.hxx>

#include <array>

namespace bl::kernel {

enum class PackageMaterial { Mould, Ceramic, Metal, Mark };
inline constexpr int kPackageMaterials = 4;

struct PackageForm {
    // A box, or a moulded one: above and below an upright band its sides lean in.
    struct Block {
        std::string name;
        PackageMaterial material = PackageMaterial::Mould;
        double x = 0.0, y = 0.0, width = 0.0, depth = 0.0; // its middle, and its size at the band
        double bottom = 0.0, top = 0.0;
        double lean = 0.0;            // how far the sides come in, for each millimetre up or down from the band
        double from = 0.0, to = 0.0;  // the band; not needed without `lean`
    };
    // A cylinder, upright or lying along x.
    struct Round {
        std::string name;
        PackageMaterial material = PackageMaterial::Mould;
        double x = 0.0, y = 0.0, z = 0.0; // the middle of its lower or left end
        double diameter = 0.0, length = 0.0;
        bool lying = false;
    };
    // A lead cut from sheet and bent. It leaves (x, y) at an angle; the path is how far out and how high the middle of the
    // sheet is.
    struct Strip {
        std::string name;
        double x = 0.0, y = 0.0, angle = 0.0; // degrees
        std::vector<std::array<double, 2>> path;
        double thickness = 0.0, width = 0.0;
    };
    struct Wire { // a round lead, the same way, with rounded corners
        std::string name;
        double x = 0.0, y = 0.0, angle = 0.0;
        std::vector<std::array<double, 2>> path;
        double diameter = 0.0, bend = 0.0; // radius of its middle
    };
    struct Ball { // flat where it is soldered, below and above; made simpler than round
        std::string name;
        double x = 0.0, y = 0.0, diameter = 0.0, height = 0.0;
    };

    std::vector<Block> blocks;
    std::vector<Round> rounds;
    std::vector<Strip> strips;
    std::vector<Wire> wires;
    std::vector<Ball> balls;
};

struct PackageBody {
    struct Piece {
        std::string name; // "Body", "Pin(3)", "Mark"
        PackageMaterial material = PackageMaterial::Mould;
        TopoDS_Shape solid;
    };
    std::vector<Piece> pieces; // which touch each other and do not overlap
    // All of them as one shape. Faces are called after their piece: "Pin(3)/Bottom", "Body/Top", "Body/Side".
    NamedShape shape;

    ShapeColors colors(const std::array<Rgb, kPackageMaterials>& of) const;
};
// Pieces that are alike share one shape, and so its triangles. Throws std::runtime_error when a piece has no size.
PackageBody packageBody(const PackageForm& form);

// Where metal meets the board: the outline of what stands on it, or of what goes through it.
struct PackageFoot {
    std::string name; // of the piece
    bool through = false;
    std::vector<gp_Pnt> outline; // points round it, close enough that nothing of it is further out by more than 0.01 mm
};
std::vector<PackageFoot> feetOf(const PackageBody& body, const gp_Trsf& place = {});

} // namespace bl::kernel
