#pragma once

#include "board/Chosen.h"

#include <QWidget>

class QStackedWidget;

namespace bl::doc {
class DocumentBase;
}
namespace bl::board {
class BoardDocument;
}

namespace bl::ui {

class CircuitPanel;
class CommandRegistry;
class FilesPanel;
class DocumentView;
class FindBar;
class LayoutView;
class SchematicView;
class SheetCanvas;
class SolidPage;

// The middle of a circuit board's tab: the pages of its circuit, with what the electrical check finds beside them, its layout with a panel beside it, the board in three
// dimensions, or its outline and keep-outs while one of them is open in the sketch editor.
class BoardPage : public QWidget {
    Q_OBJECT
public:
    BoardPage(board::BoardDocument* document, QWidget* parent);

    SchematicView* schematic() const { return m_schematic; }
    LayoutView* layout() const { return m_layout; }
    SheetCanvas* canvas() const; // the one shown, or the pages of the circuit
    bool showsLayout() const;
    CircuitPanel* circuitPanel() const { return m_check; } // hidden until somebody asks for it
    FilesPanel* filesPanel() const { return m_files; }     // likewise, beside the layout

    QWidget* shown() const; // without what stands beside it

    DocumentView* sketchView() const { return m_sketches; } // null until it is made
    DocumentView* makeSketchView(CommandRegistry& registry);
    bool sketching() const;
    void showSketches(bool on); // off: the layout again

    SolidPage* solidPage() const { return m_solid; } // null until it is made
    SolidPage* makeSolidPage(CommandRegistry& registry);
    bool showsSolid() const;
    void showSolid();
    DocumentView* inner() const; // the view with a 3D viewer that is shown; null: it is a canvas

    void showLayout(bool layout);
    void showPage(const QUuid& page); // of the circuit
    // Selects this component where it can be seen: in the layout, if that is shown and has it, or else on its page.
    void reveal(const QUuid& component);
    // Shows it in the view that is open. False: nothing of it is there.
    bool bringUp(const board::Chosen& chosen);

    FindBar* findBar() const { return m_find; }
    void startFinding();

signals:
    void switched(); // the other one is shown now
    void solidRequested(); // by its tab

private:
    SchematicView* m_schematic;
    LayoutView* m_layout;
    CircuitPanel* m_check;
    FilesPanel* m_files;
    FindBar* m_find;
    QStackedWidget* m_stack;
    DocumentView* m_sketches = nullptr;
    SolidPage* m_solid = nullptr;
};

QWidget* boardPage(doc::DocumentBase* document, QWidget* parent);

} // namespace bl::ui
