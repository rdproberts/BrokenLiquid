#include "ui/MainWindow.h"

#include "assembly/AssemblyDocument.h"
#include "board/BoardHousing.h"
#include "doc/BoardShape.h"
#include "ui/DocumentView.h"

#include <TopoDS.hxx>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QVBoxLayout>

#include <algorithm>

namespace bl::ui {

void MainWindow::housingFeature(bool bosses, QUuid edit) {
    auto* part = activeDocument();
    if (!part || m_command) return;
    const auto title = bosses ? tr("Bosses on Board Holes") : tr("Connector Openings");
    struct Source {
        assembly::AssemblyDocument* assembly;
        QUuid component, feature;
        std::shared_ptr<const doc::BoardShape> board;
    };
    auto* previous = part->model().feature(edit);
    doc::Feature f;
    f.type = bosses ? doc::FeatureType::Plastic : doc::FeatureType::Openings;
    doc::BoardFit fit;
    fit.keepMissing = !bosses;
    if (previous && previous->boardFit) {
        f = *previous;
        fit = *f.boardFit;
    }
    for (const auto& pick : m_activeView->viewer()->selection()) {
        if (pick.local.IsNull() || pick.local.ShapeType() != TopAbs_FACE) continue;
        auto id = m_activeView->bodyOf(pick.object);
        for (const auto& body : part->model().bodies) {
            if (body.id == id) f.plastic.face = kernel::referenceTo(body.named, TopoDS::Face(pick.local));
        }
    }
    if (!bosses && f.plastic.face.isNull()) {
        refuse(tr("Select a flat outside wall of the housing first."));
        return;
    }
    QDialog window(this);
    window.setWindowTitle(title);
    auto* layout = new QVBoxLayout(&window);
    auto* form = new QFormLayout;
    auto* boards = new QComboBox;
    std::vector<Source> sources;
    for (auto* view : views()) {
        auto* a = view->assembly();
        if (!a || !a->usesFile(part->filePath())) continue;
        for (const auto& c : a->model().components) {
            if (!c.part || c.suppressed || c.fileId == part->model().fileId) continue;
            for (const auto& b : c.part->features) {
                if (!b.board || b.suppressed) continue;
                boards->addItem(a->title() + " / " + c.name + " / " + b.name);
                sources.push_back({a, c.id, b.id, b.board});
                for (const auto& r : part->model().external) {
                    if (r.feature == edit && r.source == c.id && r.datum.feature == b.id)
                        boards->setCurrentIndex(boards->count() - 1);
                }
            }
        }
    }
    if (sources.empty()) {
        refuse(tr("Open the assembly containing both the housing and the board."));
        return;
    }
    form->addRow(tr("Board"), boards);
    layout->addLayout(form);
    layout->addWidget(new QLabel(bosses ? tr("Fixing holes") : tr("Connector references")));
    auto* list = new QListWidget;
    layout->addWidget(list);
    auto fill = [&] {
        list->clear();
        const auto& b = *sources.at(boards->currentIndex()).board;
        auto row = [&](const std::string& name, const std::string& key, bool checked) {
            auto* item = new QListWidgetItem(QString::fromStdString(name), list);
            if (previous) checked = std::ranges::find(fit.places, key, &doc::BoardFit::Place::key) != fit.places.end();
            item->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
            item->setData(Qt::UserRole, QString::fromStdString(name));
        };
        if (bosses) {
            for (const auto& h : b.holes)
                if (h.owner.empty()) row(h.reference.empty() ? h.name : h.reference, h.name, true);
        } else {
            for (const auto& c : b.placements) row(c.reference, c.identity(), false);
        }
        for (const auto& p : fit.places) {
            if (!p.missing) continue;
            auto* item = new QListWidgetItem(tr("%1 (missing)").arg(QString::fromStdString(p.label)), list);
            item->setCheckState(Qt::Checked);
            item->setData(Qt::UserRole + 1, QString::fromStdString(p.key));
        }
    };
    fill();
    connect(boards, &QComboBox::currentIndexChanged, &window, fill);
    auto* options = new QFormLayout;
    layout->addLayout(options);
    const auto length = [&](const QString& label, double value) {
        auto* box = new QDoubleSpinBox;
        box->setRange(0, 10000);
        box->setDecimals(3);
        box->setSingleStep(0.1);
        box->setValue(value);
        box->setSuffix(tr(" mm"));
        options->addRow(label, box);
        return box;
    };
    QDoubleSpinBox *diameter = nullptr, *clearance = nullptr, *radius = nullptr, *recess = nullptr;
    QLineEdit* screw = nullptr;
    QComboBox *profile = nullptr, *axis = nullptr, *edge = nullptr;
    if (bosses) {
        layout->addWidget(new QLabel(f.plastic.face.isNull() ? tr("Base from nearest support below the first hole")
                                                             : tr("Base from selected face")));
        diameter = length(tr("Outside diameter"), f.plastic.diameter);
        screw = new QLineEdit(f.plastic.size);
        options->addRow(tr("Screw size"), screw);
    } else {
        profile = new QComboBox;
        profile->addItems({tr("Rectangle"), tr("Round"), tr("Connector outline")});
        profile->setCurrentIndex(int(fit.profile));
        options->addRow(tr("Shape"), profile);
        axis = new QComboBox;
        axis->addItems({tr("Nearest connector axis"), "+X", "+Y", "+Z", "-X", "-Y", "-Z"});
        axis->setCurrentIndex(fit.direction < 0 ? 3 - fit.direction : fit.direction);
        options->addRow(tr("Direction"), axis);
        clearance = length(tr("Clearance"), fit.clearance);
        radius = length(tr("Corner radius"), fit.radius);
        radius->setEnabled(profile->currentIndex() == 0);
        connect(profile, &QComboBox::currentIndexChanged, radius, [radius](int i) { radius->setEnabled(i == 0); });
        edge = new QComboBox;
        edge->addItems({tr("Plain"), tr("Step"), tr("Chamfer")});
        edge->setCurrentIndex(fit.step > 0 ? 1 : fit.chamfer > 0 ? 2 : 0);
        options->addRow(tr("Outside edge"), edge);
        recess = length(tr("Width and depth"), std::max(fit.step, fit.chamfer));
        recess->setEnabled(edge->currentIndex() != 0);
        connect(edge, &QComboBox::currentIndexChanged, recess, [recess](int i) { recess->setEnabled(i != 0); });
    }
    auto* keep = new QCheckBox(bosses ? tr("Keep bosses for missing holes") : tr("Keep openings for missing connectors"));
    keep->setChecked(fit.keepMissing);
    layout->addWidget(keep);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, &window, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &window, &QDialog::reject);
    layout->addWidget(buttons);
    while (window.exec() == QDialog::Accepted) {
        auto settings = std::make_shared<doc::BoardFit>();
        for (int i = 0; i < list->count(); ++i) {
            auto* item = list->item(i);
            if (!item->checkState()) continue;
            const auto key = item->data(Qt::UserRole + 1).toString().toStdString();
            if (key.empty()) settings->places.emplace_back().label = item->data(Qt::UserRole).toString().toStdString();
            else settings->places.push_back(*std::ranges::find(fit.places, key, &doc::BoardFit::Place::key));
        }
        if (settings->places.empty()) {
            QMessageBox::warning(this, title, tr("Choose at least one place."));
            continue;
        }
        settings->keepMissing = keep->isChecked();
        if (bosses) {
            f.plastic.diameter = diameter->value();
            f.plastic.size = screw->text().trimmed();
        } else {
            settings->profile = doc::BoardFit::Profile(profile->currentIndex());
            settings->direction = axis->currentIndex() > 3 ? 3 - axis->currentIndex() : axis->currentIndex();
            settings->clearance = clearance->value();
            settings->radius = radius->value();
            if (edge->currentIndex() == 1) settings->step = recess->value();
            if (edge->currentIndex() == 2) settings->chamfer = recess->value();
        }
        f.boardFit = settings;
        auto& source = sources.at(boards->currentIndex());
        source.assembly->watchPart(*part);
        auto why = board::fitHousing(*part, source.assembly->model(), source.component, source.feature, f, previous != nullptr);
        if (!why.isEmpty()) {
            QMessageBox::warning(this, title, why);
            continue;
        }
        if (auto* result = part->model().feature(f.id); result && !result->message.isEmpty())
            showStatus(result->message, 15000);
        return;
    }
}

} // namespace bl::ui
