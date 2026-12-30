#pragma once
#include <QStringList>

class QWidget;
namespace bl::ui {
void importParts(QWidget* window, const QStringList& paths = {}, bool demo = false);
bool partFiles(const QStringList& paths);
} // namespace bl::ui
