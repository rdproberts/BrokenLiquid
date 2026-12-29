#pragma once

#include <QWidget>

namespace bl::doc {
class DocumentBase;
}
namespace bl::board {
class BoardDocument;
}

namespace bl::ui {

class SchematicView;
class SheetCanvas;

// The middle of a circuit board's tab: the pages of its circuit.
class BoardPage : public QWidget {
    Q_OBJECT
public:
    BoardPage(board::BoardDocument* document, QWidget* parent);

    SchematicView* schematic() const { return m_schematic; }
    SheetCanvas* canvas() const; // the one shown

private:
    SchematicView* m_schematic;
};

QWidget* boardPage(doc::DocumentBase* document, QWidget* parent);

} // namespace bl::ui
