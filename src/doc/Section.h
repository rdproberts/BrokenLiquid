#pragma once

#include <gp_Pln.hxx>
#include <QString>

namespace bl::doc {

// A section view as the user set it up (PLAN.md 6.10). The cut plane is a reference plane or a
// planar face, moved `offset` mm along its normal; `flip` keeps the other side.
struct SectionSpec {
    enum Reference { Front, Top, Right, Face };
    Reference reference = Front;
    gp_Pln face;          // used when reference == Face
    double offset = 0.0;  // mm along the reference normal
    bool flip = false;
    bool cap = true;

    gp_Pln basePlane() const;
    gp_Pln plane() const; // the actual cut plane

    bool operator==(const SectionSpec& other) const {
        return reference == other.reference && offset == other.offset && flip == other.flip && cap == other.cap &&
               (reference != Face || (face.Location().IsEqual(other.face.Location(), 1e-10) &&
                                      face.Axis().Direction().IsEqual(other.face.Axis().Direction(), 1e-10)));
    }
};

inline gp_Pln SectionSpec::basePlane() const {
    switch (reference) {
    case Front: return gp_Pln(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1));
    case Top: return gp_Pln(gp_Pnt(0, 0, 0), gp_Dir(0, 1, 0));
    case Right: return gp_Pln(gp_Pnt(0, 0, 0), gp_Dir(1, 0, 0));
    case Face: return face;
    }
    return face;
}

inline gp_Pln SectionSpec::plane() const {
    const gp_Pln base = basePlane();
    const gp_Dir n = base.Axis().Direction();
    const gp_Pnt origin = base.Location().Translated(gp_Vec(n) * offset);
    return gp_Pln(origin, flip ? n.Reversed() : n);
}

} // namespace bl::doc
