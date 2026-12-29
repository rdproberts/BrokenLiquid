#include "render/Navigation.h"

#include <QCoreApplication>

namespace bl::render {

std::vector<NavigationScheme> navigationSchemes() {
    return {NavigationScheme::Middle, NavigationScheme::MiddleMoves, NavigationScheme::RightTurns, NavigationScheme::AltButtons};
}

std::vector<NavigationBinding> bindingsOf(NavigationScheme scheme) {
    using G = ViewGesture;
    switch (scheme) {
    case NavigationScheme::Middle: break;
    case NavigationScheme::MiddleMoves:
        return {{Qt::MiddleButton, Qt::NoModifier, G::Move},
                {Qt::MiddleButton, Qt::ShiftModifier, G::Turn},
                {Qt::MiddleButton, Qt::ControlModifier, G::Zoom}};
    case NavigationScheme::RightTurns:
        return {{Qt::RightButton, Qt::NoModifier, G::Turn},
                {Qt::MiddleButton, Qt::NoModifier, G::Move},
                {Qt::RightButton, Qt::ShiftModifier, G::Zoom}};
    case NavigationScheme::AltButtons:
        return {{Qt::LeftButton, Qt::AltModifier, G::Turn},
                {Qt::MiddleButton, Qt::AltModifier, G::Move},
                {Qt::RightButton, Qt::AltModifier, G::Zoom}};
    }
    return {{Qt::MiddleButton, Qt::NoModifier, G::Turn},
            {Qt::MiddleButton, Qt::ControlModifier, G::Move},
            {Qt::MiddleButton, Qt::ShiftModifier, G::Zoom}};
}

ViewGesture gestureFor(NavigationScheme scheme, Qt::MouseButton button, Qt::KeyboardModifiers modifiers) {
    const Qt::KeyboardModifiers counted = modifiers & (Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
    for (const NavigationBinding& b : bindingsOf(scheme)) {
        if (b.button == button && b.modifiers == counted) {
            return b.gesture;
        }
    }
    return ViewGesture::None;
}

ViewGesture trackpadGesture(NavigationScheme scheme, Qt::KeyboardModifiers modifiers) {
    const NavigationScheme by = scheme == NavigationScheme::MiddleMoves ? scheme : NavigationScheme::Middle;
    const ViewGesture gesture = gestureFor(by, Qt::MiddleButton, modifiers);
    return gesture == ViewGesture::None ? ViewGesture::Zoom : gesture;
}

const char* schemeKey(NavigationScheme scheme) {
    switch (scheme) {
    case NavigationScheme::Middle: return "middle";
    case NavigationScheme::MiddleMoves: return "middle-moves";
    case NavigationScheme::RightTurns: return "right-turns";
    case NavigationScheme::AltButtons: return "alt-buttons";
    }
    return "middle";
}

NavigationScheme schemeFromKey(std::string_view key) {
    for (const NavigationScheme s : navigationSchemes()) {
        if (key == schemeKey(s)) {
            return s;
        }
    }
    return NavigationScheme::Middle;
}

QString schemeLabel(NavigationScheme scheme) {
    const auto tr = [](const char* text) { return QCoreApplication::translate("Navigation", text); };
    switch (scheme) {
    case NavigationScheme::Middle: return tr("Middle button turns (BrokenLiquid)");
    case NavigationScheme::MiddleMoves: return tr("Middle button moves, Shift + middle turns");
    case NavigationScheme::RightTurns: return tr("Right button turns, middle moves");
    case NavigationScheme::AltButtons: return tr("Alt + left, middle and right buttons");
    }
    return {};
}

QString bindingText(const NavigationBinding& binding) {
    const auto tr = [](const char* text) { return QCoreApplication::translate("Navigation", text); };
    QString out;
    if (binding.modifiers & Qt::ControlModifier) {
#ifdef Q_OS_MACOS
        out += tr("Cmd + ");
#else
        out += tr("Ctrl + ");
#endif
    }
    if (binding.modifiers & Qt::ShiftModifier) {
        out += tr("Shift + ");
    }
    if (binding.modifiers & Qt::AltModifier) {
#ifdef Q_OS_MACOS
        out += tr("Option + ");
#else
        out += tr("Alt + ");
#endif
    }
    out += binding.button == Qt::LeftButton    ? tr("left drag")
           : binding.button == Qt::RightButton ? tr("right drag")
                                               : tr("middle drag");
    if (!out.isEmpty()) {
        out[0] = out[0].toUpper();
    }
    return out;
}

} // namespace bl::render
