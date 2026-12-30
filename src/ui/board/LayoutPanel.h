#pragma once

// Beside a layout: its layers, what clicks take, the grid, and the properties of what is selected.

#include "ui/board/LayoutView.h"

class QComboBox;
class QCheckBox;
class QGridLayout;
class QLabel;
class QPushButton;
class QSpinBox;
class QToolButton;

namespace bl::ui {

class PanelGroup;

class LayoutPanel : public QWidget {
    Q_OBJECT
public:
    explicit LayoutPanel(LayoutView* view, QWidget* parent = nullptr);

private:
    struct LayerRow {
        int layer = 0;
        QCheckBox* visible = nullptr;
        QToolButton* colour = nullptr;
        QPushButton* name = nullptr;
        QSpinBox* opacity = nullptr;
    };

    void makeLayers();     // a row for each layer there is
    void showLook();       // the rows, the filter and the grid as they are now
    void showProperties(); // of what is selected
    QWidget* editorFor(const board::Property& property);
    void fill(QWidget* editor, const board::Property& property);

    LayoutView* m_view;
    QGridLayout* m_layers;
    std::vector<LayerRow> m_rows;
    QCheckBox *m_below, *m_tracks, *m_vias, *m_parts, *m_areas, *m_texts, *m_board, *m_grid, *m_pads, *m_ends, *m_centres;
    QComboBox* m_pitch;
    PanelGroup* m_propertyGroup;
    QLabel *m_title, *m_place;
    QList<board::Property> m_shown;
    std::vector<QWidget*> m_editors; // of m_shown
};

} // namespace bl::ui
