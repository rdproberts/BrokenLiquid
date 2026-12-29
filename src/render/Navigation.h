#pragma once

// Which mouse buttons turn, move and zoom the 3D view (PLAN.md 7.6 and 12.1): BrokenLiquid's own
// scheme, and the ones people bring from other tools. Free of the viewer, so it is tested alone.

#include <QString>
#include <Qt>

#include <string_view>
#include <vector>

namespace bl::render {

enum class NavigationScheme {
    Middle,      // the default: middle drag turns, Ctrl + middle moves, Shift + middle zooms
    MiddleMoves, // middle drag moves, Shift + middle turns, Ctrl + middle zooms
    RightTurns,  // right drag turns, middle moves, Shift + right zooms; a right click still opens menus
    AltButtons,  // Alt + left turns, Alt + middle moves, Alt + right zooms
};

enum class ViewGesture { None, Turn, Move, Zoom };

struct NavigationBinding {
    Qt::MouseButton button;
    Qt::KeyboardModifiers modifiers;
    ViewGesture gesture;
};

std::vector<NavigationScheme> navigationSchemes();
std::vector<NavigationBinding> bindingsOf(NavigationScheme scheme);
// What pressing `button` with exactly `modifiers` does to the view (None: it is not navigation).
// Keypad and group-switch modifiers do not count.
ViewGesture gestureFor(NavigationScheme scheme, Qt::MouseButton button, Qt::KeyboardModifiers modifiers);
// Two fingers sliding on a trackpad (macOS): what a drag of the middle button does, and in the schemes
// that use the other buttons what it does in the default one. Zoom too for anything else held down.
ViewGesture trackpadGesture(NavigationScheme scheme, Qt::KeyboardModifiers modifiers);

// For settings ("middle", "middle-moves", "right-turns", "alt-buttons"); unknown names are the default.
const char* schemeKey(NavigationScheme scheme);
NavigationScheme schemeFromKey(std::string_view key);
QString schemeLabel(NavigationScheme scheme);
// "Ctrl + middle drag", for the shortcut list.
QString bindingText(const NavigationBinding& binding);

} // namespace bl::render
