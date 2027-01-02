#pragma once

#include "electrical/WiringDocument.h"

class QTableView;
class QWidget;

namespace bl::ui {

QWidget* connectionGrid(electrical::WiringDocument& document, QWidget* parent);
// Selects the rows of these wires in the table that connectionGrid() has made, and brings the first into view.
void selectWires(QTableView& table, const QSet<QUuid>& wires);
void importConnections(electrical::WiringDocument& document, const QByteArray& bytes, QWidget* parent);

QWidget* wiringFiles(electrical::WiringDocument& document, QWidget* parent, std::function<bool()> ready);
void showWiringImport(electrical::WiringDocument& document, QWidget* parent);

} // namespace bl::ui
