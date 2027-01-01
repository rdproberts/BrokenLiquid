#pragma once

// Tools for tracks and vias of a layout: drawing them, and dragging what is there. What they make is seen on the board first.

#include "board/HandRoute.h"
#include "ui/board/CopperTools.h"

#include <array>

namespace bl::ui {

// Copper of a net near the pointer, and the place on it that is meant: the middle of a pad or a via, or a place on a track.
struct RouteTarget {
    planar::Point at;
    QUuid id, net;
    board::Layer layer;
    board::Piece piece;
};

class RouteTool : public CopperTool {
    Q_OBJECT
public:
    using CopperTool::CopperTool;

    bool confirms() const override { return false; } // each track and each change is a step of its own that can be undone
    void cancel() override;

protected:
    // `net` and `layer`: only what a track of that net could end on. `pads` false: only what can be dragged.
    std::optional<RouteTarget> target(planar::Point at, const QUuid& net, board::Layer layer, bool pads = true, const QSet<QUuid>& without = {}) const;
    planar::Point onGrid(planar::Point at) const;
    std::optional<board::Layer> activeLayer() const; // of copper
    bool enforces() const;
    void addRules(PanelGroup* group);

    QCheckBox* m_enforce = nullptr;
    QLabel* m_text = nullptr;
};

class TrackCommand : public RouteTool {
    Q_OBJECT
public:
    using RouteTool::RouteTool;

    QString id() const override { return QStringLiteral("board.track"); }
    QString title() const override { return tr("Route Track"); }
    QString iconName() const override { return QStringLiteral("board-track"); }
    void start() override;
    void cancel() override;
    bool accept() override;
    bool keepOnInterrupt() const override { return !m_route.empty(); } // what is drawn that far is worth having
    bool hasChanges() const override { return !m_route.empty(); }
    void unitsChanged() override;

    bool enterPressed() override;
    bool escapePressed() override;
    void deletePressed() override { back(); }
    bool handlesUndo() const override { return true; }
    bool canUndo() const override { return isDrawing() || (document() && document()->canUndo()); }
    bool canRedo() const override { return !isDrawing() && document() && document()->canRedo(); }
    void undo() override;
    void redo() override;

    void sheetMoved(const SheetHit& hit) override;
    void sheetClicked(const SheetHit& hit) override;
    void sheetDoubleClicked(const SheetHit& hit) override;

protected:
    void show() override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    enum Size { Width, ViaSize, ViaHole };
    struct Step { // before a click
        std::size_t tracks, vias;
        planar::Point last;
        board::Layer layer;
    };
    bool isDrawing() const { return !m_net.isNull(); }
    void begin(const RouteTarget& from);
    void keep();      // what follows the pointer
    void nextLayer(); // with a via
    void back();      // one click less
    bool finish();    // false: it cannot be made, and why has been told
    void clear();
    void workOn(board::Layer layer);
    void fillSizes(bool fresh); // false: what somebody has chosen stays
    std::optional<planar::Length> sizeOf(Size which) const;
    bool isJoinedAt(planar::Point at) const; // by a via or a plated hole, from layer to layer
    void tell(const QString& why);

    QUuid m_net; // null: nothing is being drawn
    board::Layer m_layer;
    planar::Point m_last; // where the next piece begins
    board::RouteEdit m_route;
    board::RouteStroke m_live;
    std::vector<Step> m_steps;
    std::vector<planar::Point> m_open; // where the net still has to go from here
    QString m_trouble;
    QComboBox* m_style = nullptr;
    std::array<QComboBox*, 3> m_sizes{};
    std::array<std::optional<planar::Length>, 3> m_usual; // what the rules say
    QCheckBox *m_diagonal = nullptr, *m_replace = nullptr;
};

class DragCopperCommand : public RouteTool {
    Q_OBJECT
public:
    using RouteTool::RouteTool;

    QString id() const override { return QStringLiteral("board.track.drag"); }
    QString title() const override { return tr("Drag Tracks"); }
    QString iconName() const override { return QStringLiteral("board-track-drag"); }
    void start() override;

    bool escapePressed() override;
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
    struct Held {
        RouteTarget what;
        planar::Point from; // on it
        planar::Point pointer;
    };
    void drop();

    std::optional<Held> m_held;
    board::RouteEdit m_edit;
};

} // namespace bl::ui
