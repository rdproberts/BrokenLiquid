#pragma once

// Commands that put annotations on a sheet (PLAN.md 6.9), and change the ones that are there: pick what
// they hold on to, then the place of the text.

#include "ui/DrawingCommands.h"

#include <optional>
#include <vector>

class QComboBox;
class QDoubleSpinBox;
class QLineEdit;
class QPlainTextEdit;
class QSpinBox;

namespace bl::ui {

// Dimension: one edge or two edges or points, then the text. What it measures follows from the picks
// and from where the text goes, unless a type is chosen. Stays active for the next one.
class DimensionCommand : public SheetCommand {
    Q_OBJECT
public:
    // `editing`: a dimension to change instead.
    explicit DimensionCommand(CommandHost& host, const QUuid& editing = {}) : SheetCommand(host), m_editing(editing) {}

    QString id() const override { return QStringLiteral("annotate.dimension"); }
    QString title() const override { return m_editing.isNull() ? tr("Dimension") : tr("Edit Dimension"); }
    QString iconName() const override { return QStringLiteral("dimension"); }
    int wanted() const override { return m_editing.isNull() && !m_second ? Lines : Nothing; }
    bool accept() override;
    void sheetMoved(const SheetHit& hit) override;
    void sheetClicked(const SheetHit& hit) override;
    void sheetLeft() override;
    bool escapePressed() override; // lets go of the picks first

    // As if clicked (demos and tests).
    bool pick(const QUuid& view, int line, std::optional<drawing::P2> end = std::nullopt);
    bool place(drawing::P2 at); // on the sheet

protected:
    void begin() override;

private:
    void readInto(drawing::Annotation& n) const; // the panel's values
    void fill(const drawing::Annotation& n);
    void unitsFor(drawing::DimensionType type);
    void enableTolerance();
    // The dimension of the picks (and `extra`, a second one under the mouse) with its text at `at`.
    bool show(drawing::P2 at, const drawing::Anchor* extra = nullptr);
    void changed();
    void prompt();

    QUuid m_editing;
    QUuid m_view;
    std::optional<drawing::Anchor> m_first, m_second;
    drawing::P2 m_at;

    QComboBox* m_type = nullptr;
    QLineEdit* m_prefix = nullptr;
    QLineEdit* m_suffix = nullptr;
    QLineEdit* m_text = nullptr;
    QComboBox* m_decimals = nullptr;
    QSpinBox* m_count = nullptr;
    QComboBox* m_tolerance = nullptr;
    QDoubleSpinBox* m_upper = nullptr;
    QDoubleSpinBox* m_lower = nullptr;
    double m_factor = 1.0; // of the tolerance fields, to mm or degrees
    bool m_filling = false;
};

// Note, Hole Callout, Balloon: a text with a leader to an edge (a note can do without).
class LeaderCommand : public SheetCommand {
    Q_OBJECT
public:
    LeaderCommand(CommandHost& host, drawing::AnnotationType type, const QUuid& editing = {})
        : SheetCommand(host), m_type(type), m_editing(editing) {}

    QString id() const override;
    QString title() const override;
    QString iconName() const override;
    int wanted() const override { return m_editing.isNull() && !m_anchor ? Lines : Nothing; }
    bool accept() override;
    void sheetMoved(const SheetHit& hit) override;
    void sheetClicked(const SheetHit& hit) override;
    void sheetLeft() override;
    bool escapePressed() override;

protected:
    void begin() override;

private:
    void readInto(drawing::Annotation& n) const;
    void show(drawing::P2 at);
    void changed();
    void prompt();
    void insertField();

    drawing::AnnotationType m_type;
    QUuid m_editing;
    QUuid m_view;
    QUuid m_component;
    std::optional<drawing::Anchor> m_anchor;
    drawing::P2 m_at;
    QPlainTextEdit* m_text = nullptr;
    QSpinBox* m_count = nullptr;
    QDoubleSpinBox* m_height = nullptr;
};

// Centre Mark and Centreline: a click for each; beside every line, all of a view's at once.
class CentreCommand : public SheetCommand {
    Q_OBJECT
public:
    CentreCommand(CommandHost& host, drawing::AnnotationType type) : SheetCommand(host), m_type(type) {}

    QString id() const override;
    QString title() const override;
    QString iconName() const override;
    int wanted() const override { return Lines; }
    void sheetClicked(const SheetHit& hit) override;
    bool escapePressed() override;

protected:
    void begin() override;

private:
    void prompt();

    drawing::AnnotationType m_type;
    QUuid m_view;
    std::optional<drawing::Anchor> m_first; // Centreline: the first of two edges
};

// Lines, rectangles and circles drawn on the sheet, or on the view they start in.
class SheetSketchCommand : public SheetCommand {
    Q_OBJECT
public:
    enum class Shape { Line, Rectangle, Circle };

    // `editing`: a sketch whose line style to change.
    SheetSketchCommand(CommandHost& host, Shape shape, const QUuid& editing = {}) : SheetCommand(host), m_shape(shape), m_editing(editing) {}

    QString id() const override;
    QString title() const override;
    QString iconName() const override;
    int wanted() const override { return Lines; }
    bool accept() override;
    void sheetMoved(const SheetHit& hit) override;
    void sheetClicked(const SheetHit& hit) override;
    bool escapePressed() override;
    std::vector<drawing::Item> overlay() const override;

protected:
    void begin() override;

private:
    drawing::P2 pointFor(const SheetHit& hit) const; // on the sheet
    std::vector<drawing::Curve2> curves(drawing::P2 a, drawing::P2 b) const;

    Shape m_shape;
    QUuid m_editing;
    QUuid m_view;
    std::optional<drawing::P2> m_from;
    drawing::P2 m_to;
    QComboBox* m_style = nullptr;
};

} // namespace bl::ui
