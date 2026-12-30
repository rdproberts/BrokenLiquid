#pragma once

#include "electrical/WiringDocument.h"

class QWidget;

namespace bl::ui {

QWidget* connectionGrid(electrical::WiringDocument& document, QWidget* parent);
void importConnections(electrical::WiringDocument& document, const QByteArray& bytes, QWidget* parent);

QWidget* wiringFiles(electrical::WiringDocument& document, QWidget* parent, std::function<bool()> ready);
void showWiringImport(electrical::WiringDocument& document, QWidget* parent);

} // namespace bl::ui
