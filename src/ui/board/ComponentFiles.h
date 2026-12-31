#pragma once

#include <QString>

namespace bl::ui {

// What an assembly or a drawing can use, for file dialogs, trees and menus. Circuit boards are among it for those who have
// turned their preview on; files that use one open without it.
bool isModelFile(const QString& path);  // of these kinds
QString modelFilter();                  // "Parts, assemblies and circuit boards (*.blpart *.blasm *.blpcb);;…"
QString filterFor(const QString& file); // only its own kind: for one that has to be found again
QString modelIcon(const QString& file);
QString openModelText(const QString& file); // "Open Part"

} // namespace bl::ui
