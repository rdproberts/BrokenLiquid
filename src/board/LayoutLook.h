#pragma once

// How the layers of a layout are shown: the numbers they have in the scene, their colours, and which can be seen.

#include "board/Layout.h"
#include "board/Scene.h"

#include <nlohmann/json_fwd.hpp>

namespace bl::board {

// What a view shows beside the layers of the board.
enum class Extra { Base = 1000, Holes, KeepOuts, OpenLines };

int sceneLayer(Layer layer);
constexpr int sceneLayer(Extra extra) { return static_cast<int>(extra); }
std::optional<Layer> boardLayer(int sceneLayer); // nothing for an Extra
QString titleOf(int sceneLayer);                 // "Top copper", "Holes"

// Everything a board with these layers has, the nearest first, in our own colours. Mask, paste and courtyards are hidden.
Look lookOf(const Stack& stack);
Look lookOf(const Stack& stack, const Look& before); // the same colours and the rest, for more or fewer layers

enum class LayoutPreset { All, Top, Bottom, Copper };
// Shows and hides layers. Top and Bottom are what somebody sees who holds the board, with its holes, keep-outs and open lines;
// Bottom turns it over. All and Copper leave the side as it is. Nothing is active then.
void show(LayoutPreset preset, Look& look);
// The copper layer after the active one, or before it: -1. From none, the nearest. It is made visible.
void goThrough(Look& look, int step);

// Colours, opacities and what is visible, by the layers' names, and the side it is seen from, for the settings of the user.
nlohmann::json toJson(const Look& look);
void readLook(const nlohmann::json& j, Look& look); // passes over what it does not know

} // namespace bl::board
