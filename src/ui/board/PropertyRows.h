#pragma once

// Properties of things on a board as rows of a group: a box for each, that shows what it is and tells what somebody made of it.

#include "board/LayoutEdit.h"
#include "board/Lengths.h"

#include <QObject>

#include <functional>
#include <vector>

class QWidget;

namespace bl::ui {

class PanelGroup;

class PropertyRows : public QObject {
    Q_OBJECT
public:
    PropertyRows(PanelGroup* group, std::function<board::BoardUnit()> unit);

    // The rows for these, with what they are now. The boxes stay as long as the rows are the same.
    void show(const QList<board::Property>& properties);

signals:
    void changed(const bl::board::Property& property, const QVariant& to);
    void said(const QString& why);

private:
    QWidget* editorFor(const board::Property& property);
    void fill(QWidget* editor, const board::Property& property);

    PanelGroup* m_group;
    std::function<board::BoardUnit()> m_unit;
    QList<board::Property> m_shown;
    std::vector<QWidget*> m_editors; // of m_shown
};

} // namespace bl::ui
