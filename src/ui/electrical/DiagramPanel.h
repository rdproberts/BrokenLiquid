#pragma once

#include <QList>
#include <QUuid>

class QWidget;
namespace bl::electrical {
class WiringDocument;
}
namespace bl::ui {
QWidget* diagramPanel(electrical::WiringDocument& project, QWidget* parent);
// Selects the first of these that the diagram somewhere in this widget has, and brings it into view.
void revealInDiagram(const QWidget* in, const QList<QUuid>& ids);
} // namespace bl::ui
