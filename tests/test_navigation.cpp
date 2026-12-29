// The mouse schemes for turning, moving and zooming the view (render/Navigation.h).

#include "render/Navigation.h"

#include <gtest/gtest.h>

#include <set>

using namespace bl::render;

TEST(Navigation, EverySchemeTurnsMovesAndZoomsWithoutTakingSelection) {
    std::set<std::string> keys;
    for (const NavigationScheme scheme : navigationSchemes()) {
        const std::vector<NavigationBinding> bindings = bindingsOf(scheme);
        std::set<ViewGesture> gestures;
        std::set<std::pair<int, int>> used;
        for (const NavigationBinding& b : bindings) {
            gestures.insert(b.gesture);
            EXPECT_TRUE(used.insert({b.button, b.modifiers.toInt()}).second) << schemeKey(scheme); // one gesture each
            EXPECT_EQ(gestureFor(scheme, b.button, b.modifiers), b.gesture);
            // A left click or drag selects, with Ctrl too: no scheme takes them.
            if (b.button == Qt::LeftButton) {
                EXPECT_NE(b.modifiers, Qt::NoModifier);
                EXPECT_NE(b.modifiers, Qt::ControlModifier);
            }
            EXPECT_FALSE(bindingText(b).isEmpty());
        }
        EXPECT_EQ(gestures, (std::set<ViewGesture>{ViewGesture::Turn, ViewGesture::Move, ViewGesture::Zoom})) << schemeKey(scheme);
        EXPECT_EQ(schemeFromKey(schemeKey(scheme)), scheme);
        EXPECT_TRUE(keys.insert(schemeKey(scheme)).second);
        EXPECT_FALSE(schemeLabel(scheme).isEmpty());
    }
    EXPECT_EQ(schemeFromKey("something else"), NavigationScheme::Middle);
}

TEST(Navigation, TheDefaultIsTheMiddleButton) {
    EXPECT_EQ(gestureFor(NavigationScheme::Middle, Qt::MiddleButton, Qt::NoModifier), ViewGesture::Turn);
    EXPECT_EQ(gestureFor(NavigationScheme::Middle, Qt::MiddleButton, Qt::ControlModifier), ViewGesture::Move);
    EXPECT_EQ(gestureFor(NavigationScheme::Middle, Qt::MiddleButton, Qt::ShiftModifier), ViewGesture::Zoom);
    EXPECT_EQ(gestureFor(NavigationScheme::Middle, Qt::RightButton, Qt::NoModifier), ViewGesture::None);
    EXPECT_EQ(gestureFor(NavigationScheme::Middle, Qt::LeftButton, Qt::NoModifier), ViewGesture::None);
    // Keypad keys held down do not change what a button does.
    EXPECT_EQ(gestureFor(NavigationScheme::Middle, Qt::MiddleButton, Qt::KeypadModifier), ViewGesture::Turn);
    EXPECT_EQ(gestureFor(NavigationScheme::RightTurns, Qt::RightButton, Qt::NoModifier), ViewGesture::Turn);
    EXPECT_EQ(gestureFor(NavigationScheme::AltButtons, Qt::LeftButton, Qt::AltModifier), ViewGesture::Turn);
    EXPECT_EQ(gestureFor(NavigationScheme::MiddleMoves, Qt::MiddleButton, Qt::NoModifier), ViewGesture::Move);
#ifdef __APPLE__
    EXPECT_EQ(bindingText({Qt::MiddleButton, Qt::ControlModifier, ViewGesture::Move}), QStringLiteral("Cmd + middle drag"));
#else
    EXPECT_EQ(bindingText({Qt::MiddleButton, Qt::ControlModifier, ViewGesture::Move}), QStringLiteral("Ctrl + middle drag"));
#endif
    EXPECT_EQ(bindingText({Qt::RightButton, Qt::NoModifier, ViewGesture::Turn}), QStringLiteral("Right drag"));
}

TEST(Navigation, TwoFingersOnATrackpadReachEveryGestureInEveryScheme) {
    for (const NavigationScheme scheme : navigationSchemes()) {
        const std::set<ViewGesture> reached{trackpadGesture(scheme, Qt::NoModifier), trackpadGesture(scheme, Qt::ControlModifier),
                                            trackpadGesture(scheme, Qt::ShiftModifier)};
        EXPECT_EQ(reached, (std::set<ViewGesture>{ViewGesture::Turn, ViewGesture::Move, ViewGesture::Zoom})) << schemeKey(scheme);
    }
    EXPECT_EQ(trackpadGesture(NavigationScheme::Middle, Qt::NoModifier), ViewGesture::Turn);
    EXPECT_EQ(trackpadGesture(NavigationScheme::AltButtons, Qt::NoModifier), ViewGesture::Turn);
    EXPECT_EQ(trackpadGesture(NavigationScheme::MiddleMoves, Qt::NoModifier), ViewGesture::Move);
    EXPECT_EQ(trackpadGesture(NavigationScheme::MiddleMoves, Qt::AltModifier), ViewGesture::Zoom);
}
