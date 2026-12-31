#pragma once

#include <QPointF>
#include <QUuid>

class QWidget;

namespace bl {
namespace assembly {
class AssemblyDocument;
}
namespace doc {
class Document;
}
namespace ui {
class DocumentView;
void editElectrical(QWidget* parent, doc::Document& part);
QString chooseConnector(QWidget* parent, const assembly::AssemblyDocument& assembly);
void choosePair(QWidget* parent, assembly::AssemblyDocument& assembly);
// After a plug was dragged. True: it is in the socket below the pointer, and the drag is done. False: it stays where it was
// put, with `why` when there is a socket that does not take it.
bool dropPlug(DocumentView& view, QUuid moving, QPointF at, QString& why);
void runPlugDemo(DocumentView& view); // drags the pair of the demo `mating-pair` with the mouse
} // namespace ui
} // namespace bl
