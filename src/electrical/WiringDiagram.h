#pragma once

#include "drawing/Output.h"
#include "electrical/Project.h"

namespace bl::electrical {

// The layout is all that is kept with a project. Columns face each other across
// a space for wire numbers. Pin rows count from the top of their own box.
DiagramLayout arrangeDiagram(const Project& project);

enum class DiagramKind { Device, Pin, Splice, Wire };
struct DiagramPart {
    DiagramKind kind;
    QUuid id;
    QString name;
    drawing::Box2 area;
    DiagramPlace place;
    QUuid device;
};
struct WiringDiagram {
    DiagramLayout layout;
    QList<Page> pages;
    QList<DiagramPart> parts;
    drawing::SheetSet sheets;
};
WiringDiagram wiringDiagram(const Project& project);
// `page` may be one more than there are: a new one.
QString moveInDiagram(Project& project, const WiringDiagram& diagram, QUuid id, int page, int column,
                      int row);
// To the first free place on another page, next to the rows it has now if they are free there.
QString moveToPage(Project& project, const WiringDiagram& diagram, QUuid id, int page);
int diagramRow(double y);
QStringList exportDiagram(const WiringDiagram& diagram, const QString& path, QString* error);

} // namespace bl::electrical
