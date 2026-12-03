#pragma once

#include "assembly/Bom.h"

#include <QDialog>

class QTableWidget;

namespace bl::ui {

// The bill of materials of an assembly (PLAN.md 6.8): one row per part file. Copies to the clipboard
// as a table and saves as CSV; drawings will show the same data.
class BomDialog : public QDialog {
    Q_OBJECT
public:
    BomDialog(const QString& assemblyName, std::vector<assembly::BomItem> items, const Units& units,
              const QString& folder, QWidget* parent = nullptr);

private:
    void saveCsv();
    void copy();

    QString m_name;
    std::vector<assembly::BomItem> m_items;
    Units m_units;
    QString m_folder;
    QTableWidget* m_table;
};

} // namespace bl::ui
