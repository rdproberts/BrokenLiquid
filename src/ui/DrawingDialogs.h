#pragma once

#include "drawing/DrawingModel.h"

#include <QDialog>
#include <QStringList>
#include <QUuid>

#include <optional>
#include <vector>

class QComboBox;
class QLineEdit;
class QRadioButton;
class QTableWidget;

namespace bl::ui {

// Where Save As Template puts drawing templates, and New Drawing looks for them.
QString drawingTemplateFolder();

// A choice of scales to pick from or type into ("1:2"), with the preferred ones of the standard.
// `unset`: the text of a first entry that stands for no scale of its own; empty: there is none.
void fillScales(QComboBox* box, drawing::DraftingStandard standard, std::optional<double> current, const QString& unset = {});
// What is picked or typed; nullopt: the first entry, or nothing that makes sense.
std::optional<double> scaleOf(const QComboBox* box);

struct NewDrawingChoice {
    enum class Start { AutoDrawing, ThreeViews, Empty };

    QString model;       // the part or assembly file; empty: none yet
    QUuid unsaved;       // a document that has to be saved first, instead of `model`
    QString templateFile; // empty: the standard's own sheet
    drawing::DraftingStandard standard = drawing::DraftingStandard::Iso;
    std::optional<drawing::Paper> paper; // unset: whatever fits
    Start start = Start::AutoDrawing;
};

// New Drawing / Make Drawing: of what, on which sheet, and how much is done right away.
class NewDrawingDialog : public QDialog {
    Q_OBJECT
public:
    struct Model {
        QString text;
        QString file;
        QUuid unsaved;
    };
    // `models`: the parts and assemblies that are open; the first one is suggested.
    NewDrawingDialog(const std::vector<Model>& models, drawing::DraftingStandard standard, QWidget* parent);

    NewDrawingChoice choice() const;

private:
    void fillPapers();
    void updateChoices();

    QComboBox* m_model;
    QComboBox* m_template;
    QComboBox* m_paper;
    QRadioButton* m_auto;
    QRadioButton* m_three;
    QRadioButton* m_empty;
};

// One sheet's name, size and scale, and the standard the whole drawing follows.
class SheetPropertiesDialog : public QDialog {
    Q_OBJECT
public:
    // `circuit`: a page of a schematic, which has no scale and no projection.
    SheetPropertiesDialog(const drawing::DrawingModel& model, int sheet, QWidget* parent, bool circuit = false);

    // Puts what was chosen into the model.
    void apply(drawing::DrawingModel& model, int sheet) const;

private:
    QLineEdit* m_name;
    QComboBox* m_paper;
    QComboBox* m_portrait;
    QComboBox* m_scale;
    QComboBox* m_format;
    QComboBox* m_standard;
    QComboBox* m_angle;
};

// The title block's fields. Left empty, a field shows what the model says (in grey here).
class TitleBlockDialog : public QDialog {
    Q_OBJECT
public:
    TitleBlockDialog(const drawing::DrawingModel& model, const drawing::Sheet& sheet, const QString& fileName, QWidget* parent,
                     bool circuit = false);

    std::vector<doc::CustomProperty> properties() const; // the drawing's, with the changes

private:
    std::vector<doc::CustomProperty> m_old;
    std::vector<std::pair<QString, QLineEdit*>> m_fields;
};

// The texts of a table; the first row is its header.
class TableDialog : public QDialog {
    Q_OBJECT
public:
    TableDialog(const std::vector<QStringList>& cells, QWidget* parent);

    std::vector<QStringList> cells() const;

private:
    QTableWidget* m_table;
};

} // namespace bl::ui
