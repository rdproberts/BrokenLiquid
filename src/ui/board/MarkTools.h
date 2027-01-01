#pragma once

// Tools for what is printed on a board or helps to make it: texts, logos, alignment marks, tooling holes, dimensions and tables.
// What they make follows the pointer until it is clicked into its place.

#include "ui/board/CopperTools.h"

class QLineEdit;

namespace bl::ui {

class LengthField;

class MarkCommand : public CopperTool {
    Q_OBJECT
public:
    enum class Kind { Text, Logo, Making };
    MarkCommand(CommandHost& host, Kind kind) : CopperTool(host), m_kind(kind) {}

    QString id() const override;
    QString title() const override;
    QString iconName() const override;
    bool confirms() const override { return false; } // each click is a step of its own that can be undone
    void start() override;
    bool accept() override;
    void cancel() override;
    void unitsChanged() override;
    void open(const QString& file); // a logo

    bool escapePressed() override;
    void deletePressed() override { back(); }
    bool handlesUndo() const override { return true; }
    bool canUndo() const override { return !m_points.isEmpty() || (document() && document()->canUndo()); }
    bool canRedo() const override { return m_points.isEmpty() && document() && document()->canRedo(); }
    void undo() override;
    void redo() override;

    void sheetMoved(const SheetHit& hit) override;
    void sheetClicked(const SheetHit& hit) override;
    void sheetDoubleClicked(const SheetHit&) override {} // the click has done it

protected:
    void show() override;

private:
    enum What { Alignment, Tooling, LayerName, Dimensions, Layers, Drills }; // as they stand in the list
    bool isWhat(What what) const;
    board::Drawing* drawing() const; // what is chosen for it; null: it is none
    void showRows();
    void set(const board::Property& property, const QVariant& to);
    void remake(); // what follows the pointer
    void back();
    void place(planar::Point at);
    QString hint() const;

    Kind m_kind;
    std::vector<planar::Ring> m_ghost; // round (0, 0)
    QList<planar::Point> m_points;     // of the alignment marks that have been clicked
    QString m_trouble, m_warning;      // why there is no ghost; and what is not good about it
    QLineEdit* m_words = nullptr;
    PropertyRows* m_rows = nullptr;
    QPushButton* m_open = nullptr;
    QLabel* m_text = nullptr;
};

// The names and values of the parts put in order.
class LabelsCommand : public CopperTool {
    Q_OBJECT
public:
    using CopperTool::CopperTool;

    QString id() const override { return QStringLiteral("board.labels"); }
    QString title() const override { return tr("Arrange Labels"); }
    QString iconName() const override { return QStringLiteral("board-labels"); }
    void start() override;
    bool accept() override;

protected:
    void show() override {}

private:
    QSet<QUuid> m_chosen; // parts that were selected
    LengthField *m_height = nullptr, *m_width = nullptr;
    QComboBox* m_way = nullptr;
    QCheckBox *m_values = nullptr, *m_only = nullptr;
};

} // namespace bl::ui
