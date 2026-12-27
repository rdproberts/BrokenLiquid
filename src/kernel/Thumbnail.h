#pragma once

// A small picture of shapes for file lists (PLAN.md 7.5), drawn without a graphics card: it is also
// made where there is no window.

#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Trsf.hxx>
#include <gp_XYZ.hxx>

#include <array>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace bl::kernel {

struct ThumbnailItem {
    TopoDS_Shape shape;
    std::array<double, 3> color{0.72, 0.76, 0.81}; // sRGB, 0 to 1
    std::vector<std::pair<TopoDS_Face, std::array<double, 3>>> faces; // with a colour of their own
    gp_Trsf placement;
};

// Where a picture is seen from: `eye` points from the model to the eye, `up` is up in the picture
// (it must not be along `eye`). The isometric direction by default, Y up.
struct ViewDirection {
    gp_XYZ eye{1, 1, 1};
    gp_XYZ up{0, 1, 0};
};

// What a picture shows: the point of the model at its middle and how many millimetres its width
// holds (with a margin).
struct ThumbnailFrame {
    gp_XYZ centre;
    double extent = 0.0; // 0: none yet
};

// The triangles of a picture, kept for the next one: the same shapes seen from elsewhere are not meshed again.
// It holds what the last picture showed.
class PictureMeshes {
public:
    PictureMeshes();
    ~PictureMeshes();
    PictureMeshes(PictureMeshes&&) noexcept;
    PictureMeshes& operator=(PictureMeshes&&) noexcept;

    struct Data;
    Data& data() { return *m_data; }

private:
    std::unique_ptr<Data> m_data;
};

// The shapes seen from `view`, filling a square of `size` pixels: RGBA, 4 bytes a pixel, transparent
// where there is nothing. Empty when there is nothing to draw. Uses the triangles the shapes have;
// faces without any are meshed in a copy. With `frame`, what the picture shows is given back in it;
// with `keep` as well, the picture shows what `frame` says (when it says anything) instead of
// fitting the shapes, so that pictures one after another can be compared. Meshes are as fine as the picture shows:
// a small part of a large assembly gets few triangles, and each part is meshed once for all its places. `coarse`:
// a quick look, with fewer of them.
std::vector<std::uint8_t> drawThumbnail(const std::vector<ThumbnailItem>& items, int size, const ViewDirection& view = {},
                                        ThumbnailFrame* frame = nullptr, bool keep = false,
                                        PictureMeshes* meshes = nullptr, bool coarse = false);
// Where the model point `p` is in a picture drawn so, in pixels from its top left corner.
std::array<double, 2> thumbnailPoint(const gp_XYZ& p, int size, const ViewDirection& view, const ThumbnailFrame& frame);

} // namespace bl::kernel
