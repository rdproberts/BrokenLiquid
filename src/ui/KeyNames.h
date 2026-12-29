#pragma once

// The keys as they are called on a Mac, whose Command key does what Ctrl does elsewhere.

#include <QKeyEvent>
#include <QString>

namespace bl::ui {

// "Ctrl+K" as a Mac writes it; elsewhere the text as it is.
inline QString keyNames(QString text) {
#ifdef Q_OS_MACOS
    text.replace(QLatin1String("Ctrl+"), QLatin1String("Cmd+"));
    text.replace(QLatin1String("Ctrl"), QLatin1String("Cmd"));
    text.replace(QLatin1String("Alt+"), QLatin1String("Option+"));
#endif
    return text;
}

// The key that deletes: a Mac's keyboard has it where others have Backspace, and Delete only on large ones.
inline bool deletes(const QKeyEvent& event) {
#ifdef Q_OS_MACOS
    if (event.key() == Qt::Key_Backspace) {
        return true;
    }
#endif
    return event.key() == Qt::Key_Delete;
}

#ifdef Q_OS_MACOS
inline constexpr Qt::Key kDeleteKey = Qt::Key_Backspace; // shown in menus
#else
inline constexpr Qt::Key kDeleteKey = Qt::Key_Delete;
#endif

} // namespace bl::ui
