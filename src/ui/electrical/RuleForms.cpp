#include "ui/electrical/RuleForms.h"

#include <QComboBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QScrollArea>
#include <QVBoxLayout>

namespace bl::ui {

using electrical::FindingWeight;
using electrical::kPinKinds;
using electrical::PinKind;

WeightForm::WeightForm(const QStringList& titles, std::function<FindingWeight(int)> weight, std::function<void(int, FindingWeight)> set, QWidget* parent)
    : QWidget(parent), m_weight(std::move(weight)) {
    auto* area = new QScrollArea(this); // there are many of them, and screens are not all high
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    auto* inside = new QWidget;
    auto* form = new QFormLayout(inside);
    for (int i = 0; i < titles.size(); ++i) {
        auto* box = new QComboBox;
        box->addItems({tr("Off"), tr("Warning"), tr("Error")});
        connect(box, &QComboBox::activated, this, [set, i](int at) { set(i, FindingWeight(at)); });
        form->addRow(titles[i], box);
        m_boxes << box;
    }
    area->setWidget(inside);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(area);
    fill();
}

void WeightForm::fill() {
    for (int i = 0; i < m_boxes.size(); ++i) {
        m_boxes[i]->setCurrentIndex(int(m_weight(i)));
    }
}

PinPairTable::PinPairTable(electrical::PinPairs& pairs, const QString& hint, QWidget* parent)
    : QWidget(parent), m_pairs(pairs), m_table(new QTableWidget(kPinKinds, kPinKinds, this)) {
    auto* column = new QVBoxLayout(this);
    auto* text = new QLabel(hint);
    text->setWordWrap(true);
    column->addWidget(text);
    QStringList names;
    for (int i = 0; i < kPinKinds; ++i) {
        names << electrical::titleOf(PinKind(i));
    }
    QStringList narrow = names;
    for (QString& name : narrow) {
        name.replace(QLatin1Char(' '), QLatin1Char('\n'));
    }
    m_table->setHorizontalHeaderLabels(narrow);
    m_table->setVerticalHeaderLabels(names);
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    m_table->verticalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionMode(QAbstractItemView::NoSelection);
    for (int a = 0; a < kPinKinds; ++a) {
        for (int b = 0; b < kPinKinds; ++b) {
            auto* cell = new QTableWidgetItem;
            cell->setTextAlignment(Qt::AlignCenter);
            m_table->setItem(a, b, cell);
        }
    }
    connect(m_table, &QTableWidget::cellClicked, this, [this](int a, int b) {
        const auto one = PinKind(a), other = PinKind(b);
        m_pairs.set(one, other, FindingWeight((int(m_pairs.of(one, other)) + 1) % 3));
        fill();
    });
    column->addWidget(m_table, 1);
    fill();
}

void PinPairTable::fill() {
    const QString words[]{QString(), tr("Warning"), tr("Error")};
    const QColor colours[]{Qt::transparent, QColor(214, 138, 0, 90), QColor(214, 58, 42, 110)};
    for (int a = 0; a < kPinKinds; ++a) {
        for (int b = 0; b < kPinKinds; ++b) {
            const int weight = int(m_pairs.of(PinKind(a), PinKind(b)));
            m_table->item(a, b)->setText(words[weight]);
            m_table->item(a, b)->setBackground(colours[weight]);
        }
    }
}

} // namespace bl::ui
