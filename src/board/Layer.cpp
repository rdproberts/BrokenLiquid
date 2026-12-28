#include "board/Layer.h"

#include <algorithm>
#include <array>
#include <charconv>

namespace bl::board {
namespace {
constexpr std::array<std::string_view, kLayerKinds> kKinds{"copper",    "mask",  "paste",  "silkscreen",
                                                           "courtyard", "notes", "outline"};
} // namespace

Layer flipped(Layer layer, int copperLayers) {
    if (layer.kind == LayerKind::Outline) return layer;
    if (layer.inner > 0) {
        layer.inner = copperLayers - 1 - layer.inner;
        return layer;
    }
    layer.bottom = !layer.bottom;
    return layer;
}

std::string keyOf(Layer layer) {
    if (layer.kind == LayerKind::Outline) return "outline";
    if (layer.inner > 0) return "inner-" + std::to_string(layer.inner);
    return (layer.bottom ? "bottom-" : "top-") + std::string(kKinds[static_cast<std::size_t>(layer.kind)]);
}

std::optional<Layer> layer(std::string_view key) {
    if (key == "outline") return Layer{LayerKind::Outline};
    if (key.starts_with("inner-")) {
        key.remove_prefix(6);
        Layer found;
        const auto read = std::from_chars(key.data(), key.data() + key.size(), found.inner);
        if (read.ec != std::errc{} || read.ptr != key.data() + key.size()) return std::nullopt;
        if (found.inner < 1 || found.inner > kMostCopper - 2) return std::nullopt;
        return found;
    }
    const bool bottom = key.starts_with("bottom-");
    if (!bottom && !key.starts_with("top-")) return std::nullopt;
    key.remove_prefix(bottom ? 7 : 4);
    const auto kind = std::ranges::find(kKinds, key);
    if (kind == kKinds.end() || key == "outline") return std::nullopt;
    return Layer{static_cast<LayerKind>(kind - kKinds.begin()), bottom};
}

} // namespace bl::board
