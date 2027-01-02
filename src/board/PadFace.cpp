#include "board/PadFace.h"

#include <algorithm>

namespace bl::board {

bool isOn(const Pad& pad, Layer layer) {
    switch (layer.kind) {
    case LayerKind::Copper: return pad.hole || (layer.inner == 0 && layer.bottom == pad.bottom);
    case LayerKind::Mask: return pad.hasMask && (pad.hole || layer.bottom == pad.bottom);
    case LayerKind::Paste: return pad.hasPaste && !pad.hole && layer.bottom == pad.bottom;
    default: return false;
    }
}

Length maskGrowth(const Pad& pad) { return pad.mask.value_or(kMaskGrowth); }

std::optional<PadFace> faceOf(const Pad& pad, Layer layer) {
    if (!isOn(pad, layer)) {
        return std::nullopt;
    }
    const bool copper = layer.kind == LayerKind::Copper;
    if (copper && pad.hole && !pad.hole->plated && copperOf(pad).empty()) {
        return std::nullopt; // nothing but a hole
    }
    const Length growth = copper ? 0 : layer.kind == LayerKind::Mask ? maskGrowth(pad) : pad.paste.value_or(0);
    PadFace face{.shape = pad.shape, .at = pad.at, .angle = pad.angle};
    if (pad.shape == PadShape::Polygon) {
        Pad whole = pad;
        whole.hole.reset();
        face.polygon = growth == 0 ? copperOf(whole) : copperOf(whole).offset(growth);
        return face.polygon.empty() ? std::nullopt : std::optional(std::move(face));
    }
    face.size = Point{pad.size.x, pad.shape == PadShape::Circle ? pad.size.x : pad.size.y} + Point{2 * growth, 2 * growth};
    if (face.size.x <= 0 || face.size.y <= 0) {
        return std::nullopt;
    }
    if (pad.shape == PadShape::Rectangle || pad.shape == PadShape::Rounded) { // everywhere as far away: round corners
        const Length before = pad.shape == PadShape::Rounded ? std::min({pad.corner, pad.size.x / 2, pad.size.y / 2}) : 0;
        face.corner = std::clamp<Length>(before + growth, 0, std::min(face.size.x, face.size.y) / 2);
        face.shape = face.corner > 0 ? PadShape::Rounded : PadShape::Rectangle;
    }
    return face;
}

planar::Area PadFace::area() const {
    return shape == PadShape::Polygon ? polygon : copperOf(Pad{.shape = shape, .at = at, .size = size, .angle = angle, .corner = corner});
}

Bore boreOf(const Pad& pad) {
    const Hole& hole = *pad.hole;
    const Length size = std::min(hole.width, hole.height), half = (std::max(hole.width, hole.height) - size) / 2;
    const Point end = planar::turned(hole.width > hole.height ? Point{half, 0} : Point{0, half}, pad.angle);
    return {pad.at - end, pad.at + end, size};
}

} // namespace bl::board
