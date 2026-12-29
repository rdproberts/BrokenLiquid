#pragma once

#include <QGuiApplication>

namespace bl::bench {

// Texts are drawn and measured only while there is an application. Made by the first test or scenario that needs it.
inline void needFonts() {
    if (!QCoreApplication::instance()) {
        static int argc = 1;
        static char name[] = "bl";
        static char* argv[] = {name, nullptr};
        new QGuiApplication(argc, argv); // stays until the program ends
    }
}

} // namespace bl::bench
