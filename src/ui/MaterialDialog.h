#pragma once

#include "doc/Materials.h"
#include "doc/PartModel.h"

#include <QDialog>

class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QTreeWidget;

namespace bl::ui {

// Edit Material (PLAN.md 6.7): pick a material from the library or type a custom one. The main
// window applies the result as an undoable transaction.
class MaterialDialog : public QDialog {
    Q_OBJECT
public:
    MaterialDialog(const doc::Material& current, const Units& units, QWidget* parent = nullptr);

    doc::Material material() const; // after exec(): what the user picked
    void selectByName(const QString& name); // also used by the demo

private:
    void libraryPicked();
    void updateNote();

    std::vector<doc::MaterialInfo> m_library;
    Units m_units;
    QTreeWidget* m_tree;
    QLineEdit* m_name;
    QDoubleSpinBox* m_density;
    QLabel* m_note;
    bool m_updating = false;
};

} // namespace bl::ui
