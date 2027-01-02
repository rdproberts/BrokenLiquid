#include "ui/board/PinPicker.h"

#include "board/Library.h"
#include "board/ModelFootprint.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/Thumbnail.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSet>
#include <QStringListModel>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QVBoxLayout>
#include <spdlog/spdlog.h>

namespace bl::ui {
namespace {
using namespace board;

// The same projection draws the solids and maps their measured centres
// to pixels. Look straight down the pins, so that the tips stay pickable.
class PinView final : public QWidget {
public:
    explicit PinView(const PinModel& m) : model(m) {
        setMinimumSize(350, 350);
        for (const auto& shape : m.shapes)
            items.push_back({shape});
    }
    std::function<void(int)> picked;
    std::function<QString(int)> label; // of a row
    QList<int> selected;
    void look(gp_Dir out) {
        normal = out;
        picture = {};
        update();
    }

private:
    void paintEvent(QPaintEvent*) override {
        int side = std::min(width(), height());
        QPointF origin((width() - side) / 2., (height() - side) / 2.);
        if (picture.width() != side) {
            const kernel::ViewDirection view{normal.XYZ(),
                                             std::abs(normal.Y()) < .99 ? gp::DY().XYZ() : gp::DZ().XYZ()};
            kernel::ThumbnailFrame frame;
            auto rgba = kernel::drawThumbnail(items, side, view, &frame, false, &mesh);
            if (rgba.empty())
                return;
            picture = QImage(rgba.data(), side, side, 4 * side, QImage::Format_RGBA8888).copy();
            tips.clear();
            for (int i = 0; i < int(model.ends.size()); ++i) {
                const auto& end = model.ends[i];
                if (end.out.Dot(normal) < .999999)
                    continue;
                auto p = kernel::thumbnailPoint(end.at.XYZ(), side, view, frame);
                tips.append({i, QPointF(p[0], p[1])});
            }
            std::ranges::sort(tips, [&](const auto& a, const auto& b) {
                return model.ends[a.first].at.XYZ().Dot(normal.XYZ()) <
                       model.ends[b.first].at.XYZ().Dot(normal.XYZ());
            });
        }
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.translate(origin);
        painter.drawImage(QPointF(), picture);
        for (const auto& [i, p] : tips) {
            const int slot = selected.indexOf(i);
            painter.setPen(QPen(palette().base().color(), 1.5));
            painter.setBrush(slot < 0 ? palette().text() : palette().highlight());
            const int r = slot < 0 ? 4 : 9;
            painter.drawEllipse(p, r, r);
            if (slot >= 0) {
                painter.setPen(palette().highlightedText().color());
                painter.drawText(QRectF(p - QPointF(14, 10), QSizeF(28, 20)), Qt::AlignCenter,
                                 label(slot));
            }
        }
    }
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton)
            return;
        const int side = std::min(width(), height());
        const auto at = event->position() - QPointF((width() - side) / 2., (height() - side) / 2.);
        int hit = -1;
        double best = 12;
        for (const auto& [i, p] : tips) {
            const auto distance = QLineF(p, at).length();
            if (distance <= best) {
                hit = i;
                best = distance;
            }
        }
        if (hit >= 0)
            picked(hit);
    }
    const PinModel& model;
    gp_Dir normal = gp::DZ();
    QImage picture;
    kernel::PictureMeshes mesh;
    std::vector<kernel::ThumbnailItem> items;
    QList<std::pair<int, QPointF>> tips;
};

class Picker final : public QDialog {
public:
    Picker(QWidget* parent, PinModel m, FootprintEdit& edit, bool make)
        : QDialog(parent), model(std::move(m)), view(new PinView(model)) {
        setWindowTitle(make ? tr("Footprint from Model") : tr("Fit Model to Pads"));
        resize(940, 610);
        auto* column = new QVBoxLayout(this);
        auto* note =
            new QLabel(make ? tr("Select a row or pick the board-facing ends. The line from the first to the second "
                                 "is X. Pins in holes are placed by the first, flat ones by their middle. Click a "
                                 "selected end to remove it.")
                            : tr("Pick two pin ends and choose their pads below. The first two rows set the "
                                 "position and angle. Add the remaining pins to check their fit."));
        note->setWordWrap(true);
        column->addWidget(note);
        auto* choices = new QHBoxLayout;
        column->addLayout(choices);
        auto* groups = new QComboBox;
        for (const auto& bank : model.banks) {
            const auto& v = model.ends[bank.ends.first()].out;
            groups->addItem(tr("%1, facing (%2, %3, %4)").arg(bank.title)
                                .arg(v.X(), 0, 'g', 3).arg(v.Y(), 0, 'g', 3).arg(v.Z(), 0, 'g', 3));
        }
        for (const auto& end : model.ends) {
            if (std::ranges::none_of(views, [&](const auto& v) { return v.Dot(end.out) > .999999; })) {
                views.push_back(end.out);
                groups->addItem(tr("Pick facing %1, %2, %3")
                                    .arg(end.out.X(), 0, 'g', 3)
                                    .arg(end.out.Y(), 0, 'g', 3)
                                    .arg(end.out.Z(), 0, 'g', 3));
            }
        }
        choices->addWidget(groups, 1);
        auto* clear = new QPushButton(tr("Clear picks"));
        choices->addWidget(clear);
        auto* density = new QComboBox;
        density->addItems({tr("Compact"), tr("Normal"), tr("Generous")});
        density->setCurrentIndex(1);
        if (make)
            choices->addWidget(density);
        else {
            density->setParent(this);
            density->hide();
        }
        auto* body = new QHBoxLayout;
        column->addLayout(body, 1);
        body->addWidget(view, 1);
        body->addWidget(table, 1);
        table->setColumnCount(3);
        table->setHorizontalHeaderLabels({tr("End (mm)"), tr("Pad"), tr("Contact")});
        table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
        table->setColumnWidth(1, 85);
        table->setColumnWidth(2, 100);
        QStringList pads;
        for (const auto& p : edit.drawing().pads)
            if (!p.number.isEmpty())
                pads << p.number;
        pads.removeDuplicates();
        if (!make)
            available.setStringList(pads);
        view->label = [this](int row) {
            const bool peg = static_cast<QComboBox*>(table->cellWidget(row, 2))->currentIndex() == 3;
            return peg ? QString() : static_cast<QComboBox*>(table->cellWidget(row, 1))->currentText();
        };
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        column->addWidget(buttons);
        auto choose = [this](int i) {
            reset();
            if (i < model.banks.size()) {
                const auto& bank = model.banks[i];
                view->look(model.ends[bank.ends.first()].out);
                for (int j = 0; j < bank.ends.size(); ++j)
                    append(bank.ends[j], bank.numbers[j]);
            } else
                view->look(views[i - model.banks.size()]);
        };
        connect(groups, &QComboBox::activated, this, choose);
        connect(clear, &QPushButton::clicked, this, [this] { reset(); });
        view->picked = [this](int index) {
            const auto row = view->selected.indexOf(index);
            if (row < 0) {
                QSet<QString> used;
                for (int i = 0; i < table->rowCount(); ++i)
                    used.insert(static_cast<QComboBox*>(table->cellWidget(i, 1))->currentText());
                QString next;
                for (const auto& pad : available.stringList())
                    if (next.isEmpty() && !used.contains(pad))
                        next = pad;
                for (int i = 1; next.isEmpty(); ++i)
                    if (!used.contains(QString::number(i)))
                        next = QString::number(i);
                append(index, next);
            } else {
                table->removeRow(row);
                view->selected.removeAt(row);
                view->update();
            }
        };
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(buttons, &QDialogButtonBox::accepted, this, [this, &edit, density, make] {
            try {
                QList<PickedEnd> picked;
                for (int i = 0; i < table->rowCount(); ++i) {
                    const auto number =
                        static_cast<QComboBox*>(table->cellWidget(i, 1))->currentText().trimmed();
                    const auto kind = static_cast<QComboBox*>(table->cellWidget(i, 2))->currentIndex();
                    PickedEnd p{view->selected[i], number};
                    if (kind == 3)
                        p.number.clear();
                    else if (number.isEmpty())
                        throw std::runtime_error(
                            tr("Give each pin a pad number or choose Peg.").toStdString());
                    if (kind == 1 || kind == 2)
                        p.flat = kind == 2;
                    picked << p;
                }
                edit.set(fitModel(edit.work(), model, picked, make, Density(density->currentIndex())));
                accept();
            } catch (const std::exception& e) {
                QMessageBox::warning(this, windowTitle(), QString::fromUtf8(e.what()));
            }
        });
        choose(0);
    }

private:
    void reset() {
        table->setRowCount(0);
        view->selected.clear();
        view->update();
    }
    void append(int index, const QString& number) {
        int i = table->rowCount();
        table->insertRow(i);
        const auto& pin = model.ends[index];
        auto* where = new QTableWidgetItem(tr("%1, %2, %3").arg(pin.at.X()).arg(pin.at.Y()).arg(pin.at.Z()));
        where->setFlags(where->flags() & ~Qt::ItemIsEditable);
        where->setToolTip(tr("End %1, %2 × %3 mm").arg(index).arg(pin.size).arg(pin.length));
        table->setItem(i, 0, where);
        auto* pad = new QComboBox;
        pad->setEditable(true);
        pad->setModel(&available);
        pad->setInsertPolicy(QComboBox::NoInsert);
        pad->setCurrentText(number);
        table->setCellWidget(i, 1, pad);
        auto* contact = new QComboBox;
        contact->addItems({tr("Auto"), tr("Hole"), tr("Flat"), tr("Peg")});
        table->setCellWidget(i, 2, contact);
        view->selected << index; // now that its row can be read
        view->update();
        connect(contact, &QComboBox::currentIndexChanged, pad, [this, pad](int k) {
            pad->setEnabled(k != 3);
            view->update();
        });
        connect(pad, &QComboBox::currentTextChanged, view, qOverload<>(&QWidget::update));
    }
    const PinModel model;
    PinView* view;
    QTableWidget* table = new QTableWidget;
    QStringListModel available;
    QList<gp_Dir> views;
};
} // namespace

void pickModel(QWidget* parent, FootprintEdit& edit, bool make) {
    const auto path =
        QFileDialog::getOpenFileName(parent, QObject::tr("Choose a body"), {},
                                     QObject::tr("Parts and STEP files (*.blpart *.step *.stp)"));
    if (path.isEmpty())
        return;
    Picker(parent, readPinModel(path), edit, make).exec();
}

void refreshMountedModel(QWidget* parent, FootprintEdit& edit) {
    auto change = refreshModel(edit.work());
    const auto title = QObject::tr("Changes to the model");
    if (change.notes.empty()) {
        QMessageBox::information(parent, title, QObject::tr("The model is up to date."));
        return;
    }
    QMessageBox dialog(QMessageBox::Question, title,
                       QObject::tr("Update from %1?").arg(edit.drawing().seat->source),
                       QMessageBox::Yes | QMessageBox::Cancel, parent);
    dialog.setDefaultButton(QMessageBox::Cancel);
    dialog.setInformativeText(change.notes.mid(0, 6).join("\n"));
    if (change.notes.size() > 6)
        dialog.setDetailedText(change.notes.join("\n"));
    if (dialog.exec() == QMessageBox::Yes)
        edit.set(std::move(change.work));
}

void saveMountedPart(QWidget* parent, const FootprintEdit& edit) {
    const auto title = QObject::tr("Save component");
    if (!edit.symbol() || !edit.drawing().seat)
        throw std::runtime_error(QObject::tr("Choose a symbol and fit a model first.").toStdString());
    const auto name = QInputDialog::getText(parent, title, QObject::tr("Component in My components"),
                                            QLineEdit::Normal, edit.drawing().name)
                          .trimmed();
    if (name.isEmpty())
        return;
    auto& libraries = Libraries::global();
    libraries.refresh();
    libraries.wait();
    auto own = libraries.entries().at(1).library;
    WholePart whole;
    if (auto previous = own->find(name)) {
        whole = own->whole(*previous);
        if (QMessageBox::question(
                parent, title, QObject::tr("Update the symbol and footprint of %1?").arg(name),
                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
            return;
    }
    whole.part.name = name;
    whole.part.symbol = edit.symbol()->name;
    whole.symbol = std::make_shared<const electrical::Symbol>(*edit.symbol());
    addModel(whole, edit.work());
    auto faults = faultsOf(whole);
    if (!faults.empty())
        throw std::runtime_error(faults.join("\n").toStdString());
    libraries.save(whole);
    QMessageBox::information(parent, title, QObject::tr("Saved %1 in My components.").arg(name));
}

namespace {
PinModel exampleHeader() {
    doc::PartModel part;
    auto box = [&](double x, double y, double w, double d, double h, bool back) {
        auto& f = part.features.emplace_back();
        f.type = doc::FeatureType::Primitive;
        f.body = QUuid::createUuid();
        f.name = QStringLiteral("Box%1").arg(part.features.size());
        auto& p = f.primitive;
        p.width = w;
        p.depth = d;
        p.height = h;
        p.x = x;
        p.y = y;
        p.reverse = back;
        p.merge = false;
    };
    box(0, 0, 12, 6, 2, true);
    for (int i = 0; i < 8; ++i)
        box((i % 4 - 1.5) * 2.54, (i / 4 - .5) * 2.54, .64, .64, 4, false);
    doc::rebuild(part);
    QTemporaryDir folder;
    const auto path = folder.filePath("Header.blpart");
    QString why;
    if (!folder.isValid() || !doc::savePart(part, path, &why))
        throw std::runtime_error(why.toStdString());
    auto model = readPinModel(path);
    model.source.clear();
    return model;
}
} // namespace

void pickExample(QWidget* parent) {
    static FootprintEdit edit("Header");
    auto* dialog = new Picker(parent, exampleHeader(), edit, true);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->open();
}

void exampleModel(FootprintEdit& edit) {
    const auto model = exampleHeader();
    for (const auto& bank : model.banks) {
        if (bank.ends.size() != 8 || model.ends[bank.ends.first()].out.Z() < .99)
            continue;
        QList<PickedEnd> ends;
        for (int i = 0; i < bank.ends.size(); ++i)
            ends.append({bank.ends[i], bank.numbers[i]});
        auto work = edit.work();
        work.symbol = "connector-08";
        work.drawing.name = "Header";
        edit.set(fitModel(work, model, ends, true));
        const auto report = checkSeat(edit.drawing());
        spdlog::info("demo footprint-from-part: {} pads, {} clearances, {} problems",
                     edit.drawing().pads.size(), report.spaces.size(), edit.problems().size());
        return;
    }
    spdlog::error("demo footprint-from-part: no bank of eight pins");
}

} // namespace bl::ui
