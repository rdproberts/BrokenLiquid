#pragma once

#include <GProp_GProps.hxx>
#include <TopoDS_Face.hxx>
#include <gp_Pnt.hxx>

#include <array>

namespace bl::kernel {

// Adds up faces towards the volume they enclose, or their area, with the first and second moments:
// integrated along the outlines of the faces, each knot span of a freeform face or outline by itself,
// halving where the error is not small enough. The modelling library's own integration is off by percents
// on some freeform patches, and its adaptive kind on others.
class FaceIntegrals {
public:
    enum class Kind { Volume, Area };

    // `size`: how large the whole is, which the error is measured by.
    FaceIntegrals(Kind kind, const gp_Pnt& about, double size) : m_kind(kind), m_about(about), m_size(size) {}
    void add(const TopoDS_Face& face);
    // For the volume: the strips between the rim of the face and its edges, where they do not lie on it.
    // A freeform patch, or the offset of one, can miss its neighbours by tenths of a millimetre, and what
    // is not closed has no volume: it came out different by where the body was cut.
    void addGaps(const TopoDS_Face& face);
    GProp_GProps properties() const;

private:
    Kind m_kind;
    gp_Pnt m_about;
    double m_size;
    std::array<double, 10> m_sums{}; // 1, x, y, z, xx, yy, zz, xy, xz, yz
};

} // namespace bl::kernel
