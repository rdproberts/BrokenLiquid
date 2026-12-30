#pragma once

// Tools for the copper areas of a layout: drawing one, or a piece to be cut out of one; changing its corners; and copying it to
// other layers. What they make is seen on the board while it is chosen.

#include "board/AreaEdit.h"
#include "ui/InteractiveCommand.h"
#include "ui/board/LayoutView.h"

#include <QPointer>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;

namespace bl::ui {

class PanelGroup;
class PropertyRows;

// What the tools for areas have in common: the view, the document, and the places somebody points at.
class CopperTool : public InteractiveCommand, public SheetTool {
    Q_OBJECT
public:
    using InteractiveCommand::InteractiveCommand;

    void cancel() override;
    void sheetLeft() override;

protected:
    bool begin(); // false: no layout is shown
    board::BoardDocument* document() const { return m_view ? m_view->document() : nullptr; }
    const board::CopperArea* area(const QUuid& id) const;
    static planar::Point placeOf(const SheetHit& hit) { return LayoutPage::pointOf(hit.snap.value_or(hit.at)); }
    double pixels(planar::Point a, planar::Point b) const; // between them on the screen
    double reach(double pixels) const;                     // nanometres on the board
    virtual void show() = 0;                               // on the board, as it is now

    QPointer<LayoutView> m_view;
    std::optional<planar::Point> m_at; // where the pointer is, on the grid or whatever there is
};

class DrawAreaCommand : public CopperTool {
    Q_OBJECT
public:
    // Of an area: the piece is cut out of that one. Without: a new area.
    explicit DrawAreaCommand(CommandHost& host, const QUuid& cutFrom = {}) : CopperTool(host), m_cutFrom(cutFrom) {}

    QString id() const override { return cuts() ? QStringLiteral("board.copper.cut") : QStringLiteral("board.copper"); }
    QString title() const override { return cuts() ? tr("Cut Piece Out") : tr("Copper Area"); }
    QString iconName() const override { return cuts() ? QStringLiteral("copper-cut") : QStringLiteral("copper-area"); }
    void start() override;
    bool accept() override;
    bool keepOnInterrupt() const override { return m_drawn.size() > 2; } // what is drawn that far is worth having
    void unitsChanged() override;

    bool enterPressed() override;
    bool escapePressed() override;
    void deletePressed() override { back(); }
    bool handlesUndo() const override { return !m_drawn.isEmpty(); }
    bool canUndo() const override { return !m_drawn.isEmpty(); }
    void undo() override { back(); }

    void sheetMoved(const SheetHit& hit) override;
    void sheetClicked(const SheetHit& hit) override;
    void sheetDoubleClicked(const SheetHit& hit) override;

protected:
    void show() override;

private:
    enum Sides { Any, Steps, Arcs };
    bool cuts() const { return !m_cutFrom.isNull(); }
    bool alongEdge() const { return !cuts() && m_area.fromEdge.has_value(); }
    void back(); // one click less
    bool make(); // what has been drawn. False: it cannot be, and why has been told
    void setAlongEdge(bool on);
    void showRows();
    board::CopperArea firstArea() const; // before anything has been chosen
    planar::Point aimed() const;         // where a click would put the next point
    bool canClose() const;
    int sides() const;

    QUuid m_cutFrom;
    board::CopperArea m_area; // with all that is chosen for it
    board::Contour m_drawn;
    std::optional<planar::Point> m_over; // of the arc that is being drawn
    bool m_done = false;
    QComboBox *m_where = nullptr, *m_sides = nullptr;
    PropertyRows* m_rows = nullptr;
    QLabel* m_text = nullptr;
    std::vector<planar::Ring> m_edge; // of an area along the board's edge, as it would be
};

class EditAreaCommand : public CopperTool {
    Q_OBJECT
public:
    EditAreaCommand(CommandHost& host, const QUuid& of) : CopperTool(host), m_of(of) {}

    QString id() const override { return QStringLiteral("board.copper.edit"); }
    QString title() const override { return tr("Edit Boundary"); }
    QString iconName() const override { return QStringLiteral("copper-corners"); }
    bool confirms() const override { return false; } // each change is a step of its own that can be undone
    void start() override;

    bool escapePressed() override;
    void deletePressed() override { remove(); }
    bool handlesUndo() const override { return true; }
    bool canUndo() const override { return document() && document()->canUndo(); }
    bool canRedo() const override { return document() && document()->canRedo(); }
    void undo() override;
    void redo() override;

    void sheetMoved(const SheetHit& hit) override;
    void sheetClicked(const SheetHit& hit) override;
    void sheetDoubleClicked(const SheetHit&) override {} // the clicks have done it
    void sheetReleased(const SheetHit& hit) override;

protected:
    void show() override;

private:
    struct Handle {
        int contour = 0; // among contours()
        int number = 0;  // of the corner, or of the side
        bool side = false;

        bool operator==(const Handle&) const = default;
    };
    struct Held {
        Handle handle;
        planar::Point from; // where it was taken
        bool dragged = false;
    };
    QList<board::Contour> contours() const; // the outline, unless that follows the board's edge, and what is cut out
    bool hasOutline() const;
    std::optional<Handle> handleAt(planar::Point at) const;
    planar::Point placeOf(const Handle& handle) const;
    std::optional<std::pair<Handle, board::Contour>> changed() const; // with what is held where the pointer is
    void take(const Handle& handle, planar::Point at);
    void drop();
    void remove(); // the corner somebody points at, or the last one that was changed
    void removeCut();
    bool put(const QString& label, int contour, const std::optional<board::Contour>& to); // nothing: the piece is not cut out any more
    void documentChanged();
    void told();

    QUuid m_of;
    std::optional<Held> m_held;
    std::optional<Handle> m_near, m_last;
    QComboBox* m_middles = nullptr;
    QLabel* m_text = nullptr;
    QPushButton *m_remove = nullptr, *m_removeCut = nullptr;
};

class CopyAreaCommand : public CopperTool {
    Q_OBJECT
public:
    CopyAreaCommand(CommandHost& host, QSet<QUuid> areas) : CopperTool(host), m_areas(std::move(areas)) {}

    QString id() const override { return QStringLiteral("board.copper.copy"); }
    QString title() const override { return tr("Copy to Layers"); }
    QString iconName() const override { return QStringLiteral("copper-copy"); }
    void start() override;
    bool accept() override;

protected:
    void show() override;

private:
    QSet<QUuid> m_areas;
    std::vector<std::pair<board::Layer, QCheckBox*>> m_layers;
};

} // namespace bl::ui
