#pragma once

#include <compare>
#include <optional>
#include <string>
#include <string_view>

namespace bl::board {

enum class LayerKind { Copper, Mask, Paste, Silkscreen, Courtyard, Notes, Outline };
inline constexpr int kLayerKinds = 7;
inline constexpr int kMostCopper = 8;

// One layer of a board. Footprints are drawn for the top; on the bottom they use the mirrored layer.
struct Layer {
    LayerKind kind = LayerKind::Copper;
    bool bottom = false;
    int inner = 0; // copper inside the board, counted from the top: 1, 2, ...; 0: one of the two outside

    auto operator<=>(const Layer&) const = default;
};

// The same layer seen from the other side of a board with that many copper layers.
Layer flipped(Layer layer, int copperLayers);

// The word files use: "top-copper", "inner-2", "bottom-mask", "outline".
std::string keyOf(Layer layer);
std::optional<Layer> layer(std::string_view key);

} // namespace bl::board
