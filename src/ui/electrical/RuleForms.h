#pragma once

// What the rules of the checks are set with: a weight for each thing that is looked for, and which kinds of pin may be joined. The
// checks of circuits and of wiring both use them.

#include "electrical/PinRules.h"

#include <QTableWidget>

#include <functional>

class QComboBox;

namespace bl::ui {

class WeightForm : public QWidget {
public:
    WeightForm(const QStringList& titles, std::function<electrical::FindingWeight(int)> weight, std::function<void(int, electrical::FindingWeight)> set, QWidget* parent = nullptr);
    void fill(); // again, after they were changed elsewhere

private:
    std::function<electrical::FindingWeight(int)> m_weight;
    QList<QComboBox*> m_boxes;
};

class PinPairTable : public QWidget { // a click on a field changes it
public:
    PinPairTable(electrical::PinPairs& pairs, const QString& hint, QWidget* parent = nullptr);
    void fill();

private:
    electrical::PinPairs& m_pairs;
    QTableWidget* m_table;
};

} // namespace bl::ui
