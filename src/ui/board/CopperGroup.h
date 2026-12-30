#pragma once

// Beside a layout: whether its copper areas are filled, and the pads they hold with too few spokes. Nothing on a board
// without areas.

#include "board/Continuity.h"

#include <QPointer>
#include <QWidget>

#include <vector>

class QCheckBox;
class QLabel;
class QListWidget;
class QPushButton;

namespace bl::ui {

class LayoutView;

class CopperGroup : public QWidget {
    Q_OBJECT
public:
    explicit CopperGroup(LayoutView* view, QWidget* parent = nullptr);

private:
    void show(); // as it is now

    QPointer<LayoutView> m_view;
    QLabel *m_state, *m_weakTitle;
    QPushButton* m_fill;
    QCheckBox* m_byItself;
    QListWidget* m_weak;
    struct Weak {
        QUuid part;
        planar::Point at;
        bool operator==(const Weak&) const = default;
    };
    std::vector<Weak> m_places; // of the rows
};

} // namespace bl::ui
