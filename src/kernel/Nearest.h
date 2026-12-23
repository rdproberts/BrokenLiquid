#pragma once

// The nearest point on the faces of shapes, for thousands of points one after another: scans, deviation.

#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Pnt.hxx>
#include <gp_Vec.hxx>

#include <array>
#include <vector>

namespace bl::kernel {

class NearestPoint {
public:
    struct Hit {
        gp_Pnt point;
        gp_XYZ normal; // of the face there, out of the material
        double distance = 0;
        bool inside = false; // behind the face it lies on: in the material of a solid

        double signedDistance() const { return inside ? -distance : distance; }
    };

    // Throws when there is no face.
    explicit NearestPoint(const std::vector<TopoDS_Shape>& shapes);

    // Exact, but for the search: that goes over a fine mesh of the faces, which is not changed on the shapes.
    Hit to(const gp_Pnt& p) const;
    // For all of `points`, on several threads.
    std::vector<Hit> to(const std::vector<gp_Pnt>& points) const;

private:
    struct Triangle {
        std::array<gp_XYZ, 3> corners;
        std::array<gp_XY, 3> uv;
        gp_XYZ normal;
        int face = 0;
        std::array<bool, 3> rim{}; // side i, from corner i, lies on the outline of the face
    };
    struct Face {
        TopoDS_Face face;
        double sag = 0; // how far the mesh is off it, at most
        bool curvedRim = false;
    };
    struct Node {
        gp_XYZ low, high;
        int first = 0, count = 0; // triangles of a leaf
        int right = 0;            // the left one follows its parent
    };
    struct OnMesh {
        double distance = 0;
        gp_XYZ point;
        std::array<double, 3> weights{};
        int triangle = -1;
        bool rim = false;
    };

    int build(int first, int count);
    OnMesh onTriangle(int index, const gp_XYZ& p) const;
    Hit exact(const OnMesh& seen, const gp_Pnt& p) const;

    std::vector<Face> m_faces;
    std::vector<Triangle> m_triangles;
    std::vector<Node> m_nodes;
    double m_sag = 0;
};

} // namespace bl::kernel
