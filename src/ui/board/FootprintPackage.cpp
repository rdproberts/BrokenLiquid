#include "ui/board/FootprintDialog.h"
#include "ui/board/PartPicture.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>

namespace bl::ui {
namespace {

using namespace board;

// Letters in the drawing follow the fields actually used by this kind of package.
class Dimensions final : public QWidget {
public:
    Package package;
    Footprint drawing;
    QString message;

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const int w = width();
        const QRectF top(62, 47, w - 124, height() * .46);
        const auto fields = fieldsOf(package.kind);
        const auto letter = [&](Range Package::* field) {
            for (int i = 0; i < fields.size(); ++i)
                if (fields[i].range == field)
                    return QString(QChar('A' + i));
            return QString();
        };
        if (!drawing.pads.empty()) {
            p.save();
            paintFootprint(p, top, drawing);
            p.restore();
        } else {
            p.drawText(top, Qt::AlignCenter | Qt::TextWordWrap, message);
        }
        const auto dim = [&](QPointF a, QPointF b, QString label) {
            if (label.isEmpty())
                return;
            p.save();
            p.setPen(QPen(QColor("#249FC2"), 1.4));
            p.drawLine(a, b);
            const QPointF tick = a.x() == b.x() ? QPointF(4, 0) : QPointF(0, 4);
            for (auto at : {a, b})
                p.drawLine(at - tick, at + tick);
            p.setPen(palette().text().color());
            const QPointF at = (a + b) * .5 + tick * 3;
            p.drawText(QRectF(at - QPointF(28, 10), QSizeF(56, 20)), Qt::AlignCenter, label);
            p.restore();
        };
        using P = Package;
        dim({top.left(), 15}, {top.right(), 15}, letter(&P::span));
        dim({w - 34., top.top()}, {w - 34., top.bottom()}, letter(&P::spanAlong));
        const double y = height() * .74, x = w * .25;
        p.drawRect(QRectF(x, y - 36, 2 * x, 36));
        for (double pos : {x - 30., 3 * x})
            p.drawRect(QRectF(pos, y - 8, 30, 8));
        dim({x, y - 62}, {3 * x, y - 62}, letter(&P::bodyAcross));
        dim({3 * x + 45, y - 36}, {3 * x + 45, y}, letter(&P::height));
        dim({x - 30, y + 7}, {x, y + 7}, letter(&P::foot));
        dim({x - 42, y - 8}, {x - 42, y}, letter(&P::leadThickness));
        dim({top.left() - 25, top.center().y() - 15}, {top.left() - 25, top.center().y() + 15},
            letter(&P::leadWidth));
        dim({top.left() - 42, top.top()}, {top.left() - 42, top.bottom()}, letter(&P::bodyAlong));
        QStringList more;
        for (auto f : {&P::thermalAcross, &P::thermalAlong, &P::tab}) {
            if (!letter(f).isEmpty())
                more << letter(f) + "  " + fields[letter(f).front().unicode() - 'A'].name;
        }
        p.drawText(QRectF(8, y + 30, w - 16., height() - y - 30), Qt::AlignCenter | Qt::TextWordWrap,
                   more.join("    ") + (more.empty() ? "" : "\n") +
                       tr("Side view schematic · dimensions in mm"));
    }
};

} // namespace

std::optional<board::Package> packageDialog(QWidget* parent, const board::Package& initial) {
    using namespace board;
    QDialog box(parent);
    const auto tr = [](const char* text) { return QCoreApplication::translate("FootprintPackage", text); };
    box.setWindowTitle(tr("From Package"));
    box.resize(930, 650);
    auto* main = new QVBoxLayout(&box);
    auto* row = new QHBoxLayout;
    main->addLayout(row);
    auto* pane = new QWidget;
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setWidget(pane);
    row->addWidget(scroll, 5);
    auto* picture = new Dimensions;
    picture->setMinimumWidth(280);
    row->addWidget(picture, 4);
    auto* fields = new QFormLayout(pane);
    fields->setRowWrapPolicy(QFormLayout::WrapLongRows);
    auto* name = new QLineEdit(initial.name);
    auto* kind = new QComboBox;
    kind->addItems({tr("Chip"), tr("Moulded"), tr("Small outline"), tr("Quad"), tr("No leads, two sides"),
                    tr("No leads, four sides"), tr("Ball grid"), tr("Dual in line"), tr("Header"),
                    tr("Upright"), tr("Lying")});
    kind->setCurrentIndex(int(initial.kind));
    fields->addRow(tr("Name"), name);
    fields->addRow(tr("Package"), kind);
    auto* pins = new QSpinBox;
    pins->setRange(1, 5000);
    pins->setValue(initial.pins);
    auto* across = new QSpinBox;
    across->setRange(0, 5000);
    across->setValue(initial.pinsAcross);
    auto* pitch = new QDoubleSpinBox;
    pitch->setRange(0, 500);
    pitch->setDecimals(4);
    pitch->setValue(initial.pitch);
    fields->addRow(tr("Pin positions"), pins);
    fields->addRow(tr("Columns (0 for auto)"), across);
    fields->addRow(tr("Pitch"), pitch);
    auto* leads = new QComboBox;
    leads->addItems({tr("Bent"), tr("Flat"), tr("J lead")});
    leads->setCurrentIndex(int(initial.lead));
    fields->addRow(tr("Lead form"), leads);
    auto* without = new QLineEdit(initial.without.join(","));
    fields->addRow(tr("Skip positions"), without);
    auto* closeUp = new QCheckBox(tr("Close gaps in numbering"));
    closeUp->setChecked(initial.closeUp);
    fields->addRow(closeUp);
    auto* polarity = new QCheckBox(tr("Mark pin 1"));
    polarity->setChecked(initial.polarised);
    fields->addRow(polarity);
    fields->addRow(new QLabel(tr("Minimum and maximum (leave maximum at zero for exact).")));
    int fixed = fields->rowCount();
    auto* status = new QLabel;
    status->setWordWrap(true);
    main->addWidget(status);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    main->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &box, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &box, &QDialog::reject);
    QList<std::pair<QDoubleSpinBox*, QDoubleSpinBox*>> rows;
    const auto refresh = [&] {
        Package p;
        p.name = name->text().trimmed();
        p.kind = PackageKind(kind->currentIndex());
        p.pins = pins->value();
        p.pinsAcross = across->value();
        p.pitch = pitch->value();
        p.lead = LeadForm(leads->currentIndex());
        p.polarised = polarity->isChecked();
        if (!fields->isRowVisible(without)) {
            p.pitch = 0;
            p.pinsAcross = 0;
        } else {
            for (const auto& s : without->text().split(',', Qt::SkipEmptyParts))
                p.without << s.trimmed();
        }
        p.closeUp = closeUp->isChecked();
        const auto list = fieldsOf(p.kind);
        for (int i = 0; i < rows.size(); ++i) {
            const auto [lo, hi] = rows[i];
            p.*(list[i].range) = Range(lo->value(), hi->value() ? hi->value() : lo->value());
        }
        picture->package = p;
        try {
            picture->drawing = footprintOf(p);
            status->setText(picture->drawing.description);
            buttons->button(QDialogButtonBox::Ok)->setEnabled(!p.name.isEmpty());
        } catch (const std::exception& e) {
            picture->drawing = {};
            picture->message = QString::fromUtf8(e.what());
            status->setText(picture->message);
            buttons->button(QDialogButtonBox::Ok)->setEnabled(false);
        }
        picture->update();
    };
    const auto reset = [&] {
        rows.clear();
        while (fields->rowCount() > fixed)
            fields->removeRow(fixed);
        const auto k = PackageKind(kind->currentIndex());
        const bool two = k == PackageKind::Chip || k == PackageKind::Moulded || k == PackageKind::Upright ||
                         k == PackageKind::Lying;
        for (QWidget* input : QList<QWidget*>{pins, across, pitch, without, closeUp})
            fields->setRowVisible(input, !two);
        if (two) {
            QSignalBlocker block(pins);
            pins->setValue(2);
        }
        for (auto field : fieldsOf(k)) {
            auto* pair = new QHBoxLayout;
            auto make = [&](double value) {
                auto* spin = new QDoubleSpinBox;
                spin->setDecimals(4);
                spin->setRange(0, 500);
                spin->setSingleStep(.05);
                spin->setValue(value);
                pair->addWidget(spin);
                QObject::connect(spin, &QDoubleSpinBox::valueChanged, &box, refresh);
                return spin;
            };
            const auto r = initial.*(field.range);
            auto* lo = make(r.least);
            auto* hi = make(r.most == r.least ? 0 : r.most);
            fields->addRow(QString(QChar('A' + int(rows.size()))) + "  " + field.name +
                               (field.needed ? " *" : ""),
                           pair);
            rows.emplaceBack(lo, hi);
        }
        refresh();
    };
    QObject::connect(kind, &QComboBox::currentIndexChanged, &box, reset);
    for (auto* s : {pins, across})
        QObject::connect(s, &QSpinBox::valueChanged, &box, refresh);
    for (auto* s : {name, without})
        QObject::connect(s, &QLineEdit::textChanged, &box, refresh);
    for (auto* s : {polarity, closeUp})
        QObject::connect(s, &QCheckBox::toggled, &box, refresh);
    QObject::connect(pitch, &QDoubleSpinBox::valueChanged, &box, refresh);
    QObject::connect(leads, &QComboBox::currentIndexChanged, &box, refresh);
    reset();
    if (box.exec() != QDialog::Accepted)
        return {};
    return picture->package;
}
} // namespace bl::ui
