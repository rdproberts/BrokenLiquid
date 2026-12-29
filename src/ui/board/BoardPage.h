#pragma once

#include <QWidget>

class QStackedWidget;

namespace bl::doc {
class DocumentBase;
}
namespace bl::board {
class BoardDocument;
}

namespace bl::ui {

class LayoutView;
class SchematicView;
class SheetCanvas;

// The middle of a circuit board's tab: the pages of its circuit, or its layout with a panel beside it.
class BoardPage : public QWidget {
    Q_OBJECT
public:
    BoardPage(board::BoardDocument* document, QWidget* parent);

    SchematicView* schematic() const { return m_schematic; }
    LayoutView* layout() const { return m_layout; }
    SheetCanvas* canvas() const; // the one shown
    bool showsLayout() const;

    void showLayout(bool layout);
    void showPage(const QUuid& page); // of the circuit
    // Selects this component where it can be seen: in the layout, if that is shown and has it, or else on its page.
    void reveal(const QUuid& component);

signals:
    void switched(); // the other one is shown now

private:
    SchematicView* m_schematic;
    LayoutView* m_layout;
    QStackedWidget* m_stack;
};

QWidget* boardPage(doc::DocumentBase* document, QWidget* parent);

} // namespace bl::ui
